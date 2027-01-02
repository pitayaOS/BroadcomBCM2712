//
//  PlugThread.cpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include "PlugThread.hpp"
#include "../BroadcomBCM2712Watchdog/GuardCalls.h"

#define Log(format, ...) IOLog("BroadcomBCM2712Display: " format "\n", ##__VA_ARGS__)

bool PlugThread::start(IOService *service, IOService *provider, BroadcomBCM2712HdmiPort *const (&ports)[2], bool mayGoAndCome)
{
    static_assert(sizeof(kPlaces) / sizeof(kPlaces[0]) == 7 && sizeof(Display::kPlugAddresses) / sizeof(Display::kPlugAddresses[0]) == 7 && areAll(), "each place has its address");
    uint64_t blocks = BroadcomBCM2712HdmiPort::kBlocks;
    if (OSData *where = OSDynamicCast(OSData, provider->getProperty("display-blocks")); where != nullptr && where->getLength() == sizeof(blocks)) {
        memcpy(&blocks, where->getBytesNoCopy(), sizeof(blocks));
    }
    const bool isOurs = ports[0] != nullptr || ports[1] != nullptr;
    const bool isInvented = provider->getProperty("plug-memory") != nullptr, arePlayed = blocks != BroadcomBCM2712HdmiPort::kBlocks;
    if (OSData *where = OSDynamicCast(OSData, provider->getProperty("plug-memory")); where != nullptr) {
        uint64_t place[2] = {};
        if (where->getLength() == sizeof(place)) {
            memcpy(place, where->getBytesNoCopy(), sizeof(place));
        }
        _invented = place[1] >= Invented::kSize ? map(place[0], place[1]) : nullptr;
    }
    bool isThere = isInvented ? _invented != nullptr && (!isOurs || arePlayed) : !arePlayed;        // one played without the other: that would mix a test with the Pi's own registers
    for (uint32_t i = isInvented ? 1 : 0; i < 5 && isThere && (!isInvented || arePlayed); i++) {
        _windows[i] = map(i == 0 ? kWindows[i].address : kWindows[i].address - BroadcomBCM2712HdmiPort::kBlocks + blocks, kWindows[i].size);
        isThere = _windows[i] != nullptr;
    }
    if (!isThere) {
        Log("the plugs are not watched: their registers cannot be mapped");
        free();
        return false;
    }
    _service = service;
    _service->retain();                                                     // for run()
    _mayGoAndCome = mayGoAndCome;
    for (Side &side : _sides) {
        side.thread = this;
    }
    for (BroadcomBCM2712HdmiPort *port : ports) {
        if (port != nullptr) {
            port->retain();
            _sides[port->number()].port = port;
            _pair = &port->pair();
        }
    }
    if (kernel_thread_start(&PlugThread::run, this, &_thread) != KERN_SUCCESS) {
        _service->release();
        _service = nullptr;
        letGo();
        free();
        return false;
    }
    return true;
}

void PlugThread::letGo()
{
    for (Side &side : _sides) {
        OSSafeReleaseNULL(side.port);
    }
    _pair = nullptr;                                                        // the ports held it
}

void PlugThread::free()
{
    if (_thread != nullptr) {
        thread_deallocate(_thread);
        _thread = nullptr;
    }
    for (IOMemoryMap *&window : _windows) {
        OSSafeReleaseNULL(window);
    }
    OSSafeReleaseNULL(_invented);
}

IOMemoryMap *PlugThread::map(uint64_t address, uint64_t size)
{
    IOMemoryDescriptor *memory = IOMemoryDescriptor::withAddressRange(address, size, kIODirectionOutIn, nullptr);
    IOMemoryMap *map = memory != nullptr ? memory->map(kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(memory);                                              // the map holds it
    return map;
}

uint64_t PlugThread::now()
{
    uint64_t time = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &time);
    return time / 1'000'000;
}

#pragma mark - The thread

void PlugThread::run(void *self, wait_result_t)
{
    auto *thread = static_cast<PlugThread *>(self);
    if (thread->findWatchdog()) {
        thread->watch();
    }
    OSSafeReleaseNULL(thread->_watchdog);
    OSSafeReleaseNULL(thread->_guard);
    thread->letGo();
    IOService *service = thread->_service;
    service->release();                                                     // the last one may free this object, too
    thread_terminate(current_thread());
}

bool PlugThread::findWatchdog()
{
    _guard = OSSymbol::withCString(kGuardCall);
    OSDictionary *match = IOService::serviceMatching(kGuardService);
    for (uint32_t second = 0; match != nullptr && _watchdog == nullptr && second < (_invented != nullptr ? 1 : kGuardComes) && !__c11_atomic_load(&_isOver, __ATOMIC_ACQUIRE); second++) {
        _watchdog = IOService::waitForMatchingService(match, 1'000'000'000);
    }
    OSSafeReleaseNULL(match);
    IOReturn why = _guard == nullptr ? kIOReturnNoMemory : kIOReturnNoDevice;
    for (uint32_t n = 0; _guard != nullptr && _watchdog != nullptr && n < 200; n++) {           // once before it counts: an older one does not know the call. 3 s for somebody who has it
        why = arm(kLimit);
        if (why == kIOReturnSuccess) {
            _isArmed = true;
            leave();
            return true;
        }
        if (why != kIOReturnExclusiveAccess) {
            break;
        }
        IOSleep(15);
    }
    OSSafeReleaseNULL(_watchdog);
    if (_invented != nullptr) {                                             // nothing real is read
        Log("the plugs are invented ones, and nobody guards the reads: 0x%x", why);
        return true;
    }
    Log("the plugs are not watched: nobody guards the reads (the watchdog: 0x%x), so monitors do not go and come", why);
    return false;
}

/// A port that had no monitor when the Pi started is asked whether one has come since, and goes off, as after a pull. The pair is locked first, as somebody may switch the other port for some hundred milliseconds; and
/// whoever has the watchdog has it for a moment
Display::PlugWatch::Seen PlugThread::switchOff(uint32_t port)
{
    Log("HDMI %u: no monitor, so from here on it is asked once more and switched off, with the watchdog armed", port);
    IOSleep(_plugs.kSettles);                                               // as after any line: begin() may just have acknowledged one
    Display::PlugWatch::Seen said = Display::PlugWatch::Seen::nothing;
    bool isAsked = false, isDone = false;
    for (uint32_t n = 1; !isDone && !__c11_atomic_load(&_isOver, __ATOMIC_ACQUIRE); n++) {
        _pair->lock();
        isAsked = isAsked || _plugs.askLast(port, said) || n >= _plugs.kPatience;
        if (isAsked && enter()) {
            _sides[port].port->switchOff();
            leave();
            isDone = true;
        }
        _pair->unlock();
        IOSleep(isDone ? 0 : 5);
    }
    return said;
}

/// Before the first read at a port after each switching, and before all others: after a hang the log's last line is all that there is
void PlugThread::announces()
{
    for (uint32_t port = 0; port < 2; port++) {
        if (_sides[port].port == nullptr) {
            continue;
        }
        _pair->lock();
        const uint32_t switchings = _sides[port].port->switchings();
        const bool isOn = _sides[port].port->isOn();
        _pair->unlock();
        if (isOn && _seen[port] != 1 + switchings) {
            Log("HDMI %u: its own bit is read from here on, with the watchdog armed", port);
            IOSleep(100);
        }
        _seen[port] = 1 + switchings;
    }
}

void PlugThread::watch()
{
    IOSleep(_invented != nullptr ? 500 : kFirst);                           // first the picture
    Log("the plugs' lines are read from here on, at 0x%llx, with the watchdog armed", Display::kPlugAddresses[0]);
    IOSleep(100);
    announces();
    if (_pair != nullptr) {                                                 // nobody switches a port while it is asked
        _pair->lock();
    }
    uint32_t known = 0, empty = 0;
    for (uint32_t port = 0; port < 2; port++) {
        if (_sides[port].port != nullptr) {
            (_sides[port].port->wasEmpty() ? empty : known) |= 1u << port;
        }
    }
    const bool runs = _plugs.begin(known, empty);
    if (_pair != nullptr) {
        _pair->unlock();
    }
    for (uint32_t port = 0; port < 2; port++) {
        if (isHot(port) && _sides[port].port->wasEmpty()) {
            const auto said = switchOff(port);
            _hot[port].beginsOut(now(), said);
        }
    }
    if (!runs) {
        Log("the firmware does not say that the display's clocks run: only the lines are watched, no port is asked for its plug");
    }
    for (uint32_t port = 0; port < 2; port++) {
        Log("HDMI %u: %s at the start", port, _plugs.isIn(port) ? "a monitor" : "no monitor that is on");
        show(port);
    }
    for (uint32_t port = 0; port < 2; port++) {
        if (_sides[port].port != nullptr) {
            Log("HDMI %u is ours; its monitor %s", port, _mayGoAndCome ? "may go and come" : "is only watched");
        }
    }
    bool isDeaf = false;
    while (!__c11_atomic_load(&_isOver, __ATOMIC_ACQUIRE)) {
        announces();
        if (_pair != nullptr) {
            _pair->lock();
        }
        _now = now();
        _hasRead = false;
        _pull.passes(_now);
        for (uint32_t port = 0; port < 2; port++) {
            if (const uint32_t time = isHot(port) ? _sides[port].port->takePull() : 0; time != 0 && _pull.pull(port, time, _now)) {
                Log("HDMI %u: for the test its monitor is out for %u ms", port, time);
            }
            if (Side &side = _sides[port]; isHot(port) && side.switchings != side.port->switchings()) {
                side.switchings = side.port->switchings();
                _hot[port].switched(_now);
            }
        }
        uint32_t wait = _plugs.round(_now, (isHot(0) && _hot[0].isDoubted()) || (isHot(1) && _hot[1].isDoubted()));
        for (uint32_t n = 0; n < 2; n++) {
            const uint32_t port = (_rounds + n) % 2;                        // each is the first in every other round, as only one of them may read
            if (isHot(port)) {
                _hot[port].step(_now, _plugs.look(port), _plugs.isDeaf(), _sides[port].port->isGivenUp(), !_hasRead, _sides[port].port->isMuteNow());
            }
            wait = isHot(port) && _hot[port].isBusy() && wait > _plugs.kBusy ? _plugs.kBusy : wait;
        }
        _rounds++;
        if (_pair != nullptr) {
            _pair->unlock();
        }
        if (_plugs.isDeaf() && !isDeaf) {
            isDeaf = true;
            Log("the plugs' lines cannot be acknowledged: only the ports are asked from now on, every two seconds");
        }
        if (_invented != nullptr) {
            word(_invented, Invented::kRounds) = _rounds;
        }
        IOSleep(wait > kLeast ? wait : kLeast);
    }
}

void PlugThread::show(uint32_t port)
{
    static const char *const kNames[2][1 + kCounts] = { { "Monitor at HDMI 0", "Gone at HDMI 0", "Come at HDMI 0", "Gaps at HDMI 0" }, { "Monitor at HDMI 1", "Gone at HDMI 1", "Come at HDMI 1", "Gaps at HDMI 1" } };
    _service->setProperty(kNames[port][0], _plugs.isIn(port));
    for (uint32_t i = 0; i < kCounts; i++) {
        _service->setProperty(kNames[port][1 + i], _counts[port][i], 32);
    }
}

void PlugThread::tell(uint32_t port, Display::PlugWatch::Event event, uint32_t lasted)
{
    using Event = Display::PlugWatch::Event;
    _counts[port][event == Event::went ? kGone : event == Event::came ? kCome : kGaps]++;
    if (event == Event::gap && lasted == 0) {                               // only its lines said so
        Log("HDMI %u: the monitor was gone for a moment", port);
    } else if (event == Event::gap) {
        Log("HDMI %u: the monitor was gone for %u ms", port, lasted);
    } else {
        Log("HDMI %u: a monitor %s", port, event == Event::went ? "has gone" : "has come");
    }
    show(port);
    if (event != Event::went && isHot(port)) {                              // also one that comes late after a waking, and of which macOS hears nothing. At a port that is off nothing is asked
        _sides[port].port->doubt();
    }
    if (isHot(port)) {
        _hot[port].event(_now, event);
    }
}

void PlugThread::atOff(uint32_t port, bool hasCome, bool isGone)
{
    if (hasCome) {
        Log("HDMI %u: something was plugged in; the port is off, so it cannot be asked%s", port, isHot(port) ? "" : ", and it is not ours: it stays dark until the next start");
    }
    if (isHot(port)) {
        _hot[port].line(_now, hasCome, isGone);
    }
}

Display::Judged PlugThread::readEDID(BroadcomBCM2712HdmiPort &port)
{
    _hasRead = true;
    if (_pull.isOut(port.number())) {
        return Display::Judged::nobody;
    }
    for (uint32_t n = 0; !enter(); n++) {                                   // whoever else has the watchdog has it for some milliseconds. The pair's lock is held: not for long
        if (n == 100) {
            return Display::Judged::unclear;
        }
        IOSleep(5);
    }
    const volatile uint32_t *const lines = _plugs.isDeaf() ? nullptr : _invented != nullptr ? &word(_invented, Invented::kPlaces) : &word(_windows[0], kPlaces[0].offset);
    const Display::Judged judged = port.readEDID(lines, _invented != nullptr ? &word(_invented, Invented::kEDID + Invented::kEach * port.number()) : nullptr);
    leave();
    return judged;
}

#pragma mark - The board

/// 0: taken back
IOReturn PlugThread::arm(uint32_t milliseconds)
{
    return _watchdog->callPlatformFunction(_guard, false, reinterpret_cast<void *>(static_cast<uintptr_t>(milliseconds)), this, nullptr, nullptr);
}

bool PlugThread::enter()
{
    if (_watchdog != nullptr && arm(kLimit) != kIOReturnSuccess) {
        return false;
    }
    _isArmed = true;
    return true;
}

void PlugThread::leave()
{
    asm volatile("dsb sy" : : : "memory");
    _isArmed = false;
    if (_watchdog == nullptr) {
        return;
    }
    for (uint32_t n = 0; n < 2; n++) {
        if (arm(0) == kIOReturnSuccess) {
            return;
        }
    }
    Log("THE WATCHDOG COULD NOT BE TAKEN BACK: the Pi starts anew within 15 s");
}

/// The firmware's own measurement
bool PlugThread::clock(uint32_t number, uint32_t &hertz)
{
    if (_invented != nullptr) {
        hertz = word(_invented, Invented::kClocks + (number == 13 ? 0 : number == 14 ? 4 : 8));
        return word(_invented, Invented::kAnswers) != 0;
    }
    uint32_t words[2] = { number, 0 };
    const OSSymbol *name = OSSymbol::withCString("bcm2712-firmware");
    const bool isAnswered = name != nullptr && IOService::getPlatform()->callPlatformFunction(name, false, reinterpret_cast<void *>(0x00030047ul), words, reinterpret_cast<void *>(2ul), nullptr) == kIOReturnSuccess;
    OSSafeReleaseNULL(name);
    hertz = words[1];
    return isAnswered;
}

uint32_t PlugThread::read(Display::PlugPlace place)
{
    const uint32_t i = static_cast<uint32_t>(place);
    if (!_isArmed && !_saysUnarmed) {                                       // a test looks for this line
        _saysUnarmed = true;
        Log("read without the watchdog");
    }
    if (const uint32_t port = place == Display::PlugPlace::plugged1 ? 1 : 0; place == Display::PlugPlace::plugged0 || port == 1) {
        if (_sides[0].port != nullptr || _sides[1].port != nullptr) {
            (_sides[port].port != nullptr ? _sides[port] : _sides[1 - port]).port->checkLock();
        }
    }
    IOMemoryMap *const window = _windows[kPlaces[i].window];
    const uint32_t value = window != nullptr ? word(window, kPlaces[i].offset) : word(_invented, Invented::kPlaces + 4 * i);
    asm volatile("dsb sy" : : : "memory");                                  // the next read may be of another block, for which this one was the condition
    return _pull.reads(place, value);
}

void PlugThread::acknowledge(uint32_t lines)
{
    const Place place = kPlaces[static_cast<uint32_t>(Display::PlugPlace::lines)];
    lines = _pull.acknowledges(lines, _windows[place.window] != nullptr ? word(_windows[place.window], place.offset) : word(_invented, Invented::kPlaces));
    if (lines == 0) {
        return;
    }
    if (_invented != nullptr) {
        word(_invented, Invented::kAcknowledged) = lines;
        asm volatile("dsb sy" : : : "memory");
        word(_invented, Invented::kAcknowledges) = word(_invented, Invented::kAcknowledges) + 1;
    } else {
        word(_windows[kAcknowledge.window], kAcknowledge.offset) = lines;
    }
    asm volatile("dsb sy" : : : "memory");
}
