//
//  BroadcomBCM2712HdmiPort.cpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include <IOKit/IOLib.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include "BroadcomBCM2712HdmiPort.hpp"
#include "Compositor.hpp"
#include "MemoryType.hpp"
#include "PlugPull.hpp"
#include "../BroadcomBCM2712Sound/SoundInterface.hpp"

#define super BroadcomBCM2712DisplayPort
OSDefineMetaClassAndStructors(BroadcomBCM2712HdmiPort, BroadcomBCM2712DisplayPort)

#define Log(format, ...) IOLog("BroadcomBCM2712Display: " format "\n", ##__VA_ARGS__)

using namespace Display;

#pragma mark - What a port program needs

void BroadcomBCM2712HdmiPort::World::wait(uint32_t microseconds) const
{
    asm volatile("dsb sy" : : : "memory");
    microseconds >= 1000 ? IOSleep((microseconds + 999) / 1000 + 1) : IODelay(microseconds);
}

uint64_t BroadcomBCM2712HdmiPort::World::microseconds() const
{
    uint64_t now;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &now);
    return now / 1000;
}

/// The kernel's call. What it gives is the kernel's or the firmware's word, but for kIOReturnTimeout, kIOReturnBusy and kIOReturnNoMemory: those pass
static IOReturn askFirmware(uint32_t tag, uint32_t *words, uintptr_t count)
{
    const OSSymbol *name = OSSymbol::withCString("bcm2712-firmware");
    const IOReturn result = name != nullptr ? IOService::getPlatform()->callPlatformFunction(name, false, reinterpret_cast<void *>(static_cast<uintptr_t>(tag)), words, reinterpret_cast<void *>(count), nullptr) : kIOReturnNoMemory;
    OSSafeReleaseNULL(name);
    return result;
}

static ClockAnswer answerOf(IOReturn result)
{
    return result == kIOReturnSuccess ? ClockAnswer::yes : result == kIOReturnTimeout || result == kIOReturnBusy || result == kIOReturnNoMemory ? ClockAnswer::none : ClockAnswer::no;
}

/// Clock 13 is the HDMI blocks' own. The kernel lets 120 to 600 MHz through. The pair is locked, and its other port and the thread of the plugs wait meanwhile: untilAnswered() has the limit. Nobody has the watchdog's guard
ClockAnswer BroadcomBCM2712HdmiPort::World::setClock(uint32_t hertz) const
{
    hertz = port->_pair->clockFor(number, hertz);
    const uint64_t since = microseconds();
    const ClockAnswer answer = untilAnswered(*this, since, [this, hertz] { return askClock(hertz); }, port->_isLitAnew ? kOnce : kLast);      // whoever asks for the kernel's text waits for this, and it is tried again
    if (answer == ClockAnswer::yes) {
        port->_pair->clockWasSet();
        return answer;
    }
    uint32_t runsAt = 0;
    if (answer == ClockAnswer::none || untilAnswered(*this, since, [this, &runsAt] { return measureClock(runsAt); }) == ClockAnswer::none) {
        return ClockAnswer::none;
    }
    port->_pair->clockWasRefused(runsAt, blockClock(port->_firmwares.rate));
    const bool isEnough = BroadcomBCM2712PortPair::isEnough(runsAt, hertz);
    Log("port %u: the clock stays at %u Hz, which is %s for this mode", number, runsAt, isEnough ? "enough" : "not enough");
    return isEnough ? ClockAnswer::yes : ClockAnswer::no;
}

/// As the firmware measures it; 0 if nobody says. Read only, and the kernel answers for it whether a port is on or not
uint32_t BroadcomBCM2712HdmiPort::measuredClock()
{
    uint32_t words[2] = { 13, 0 };
    return askFirmware(0x00030047, words, 2) == kIOReturnSuccess ? words[1] : 0;
}

/// The same for a port, which has to know whether anybody has answered. 0 hertz: the kernel does not let it be asked
ClockAnswer BroadcomBCM2712HdmiPort::World::measureClock(uint32_t &hertz) const
{
    uint32_t words[2] = { 13, standIn != nullptr ? standIn[0] : 0 };
    const ClockAnswer answer = answerOf(standIn != nullptr ? silence(11) : askFirmware(0x00030047, words, 2));
    hertz = answer == ClockAnswer::yes ? words[1] : 0;
    return answer;
}

/// no: the kernel or the firmware refuses it
ClockAnswer BroadcomBCM2712HdmiPort::World::askClock(uint32_t hertz) const
{
    if (standIn != nullptr) {
        standIn[1] = standIn[1] + 1;
        if (const ClockAnswer answer = answerOf(silence(10)); answer != ClockAnswer::yes) {
            return answer;
        }
        standIn[0] = standIn[2] != 0 ? hertz : standIn[0];
        return standIn[2] != 0 ? ClockAnswer::yes : ClockAnswer::no;
    }
    uint32_t words[3] = { 13, hertz, 0 };                       // the last: a turbo setting that others need not follow
    const IOReturn result = askFirmware(0x00038002, words, 3);
    const ClockAnswer answer = answerOf(result) == ClockAnswer::yes && words[1] < hertz / 100 * 99 ? ClockAnswer::no : answerOf(result);
    if (answer == ClockAnswer::no) {
        Log("the firmware does not give %u Hz for HDMI: 0x%x, %u Hz", hertz, result, words[1]);
    }
    return answer;
}

/// A test's: this word of the stand-in is 0, or the kernel gives up after half a second (1) or still owes an earlier caller's answer after it (2)
IOReturn BroadcomBCM2712HdmiPort::World::silence(uint32_t which) const
{
    const uint32_t how = standIn[which];
    if (how != 0) {
        wait(500'000);
    }
    return how == 0 ? kIOReturnSuccess : how == 1 ? kIOReturnTimeout : kIOReturnBusy;
}

bool BroadcomBCM2712HdmiPort::World::tellMonitor(bool isScrambled) const
{
    if (standIn != nullptr) {
        volatile uint32_t *monitor = theirs();
        monitor[3] = isScrambled ? 1 : 0;
        monitor[4] = monitor[4] + 1;
        return monitor[5] == 0;
    }
    if (functions == nullptr || lines == nullptr) {
        return false;
    }
    const Pins pins { *this };
    const auto end = DataLine<const Pins>(pins, number).tellScrambled(isScrambled);
    if (end != DataLine<const Pins>::End::done) {
        Log("port %u: %s", number, DataLine<const Pins>::text(end));
    }
    return end == DataLine<const Pins>::End::done;
}

/// Whether it answers, and with what: DataLine::look(). In a test the stand-in's word, and no answer if that is 0x80000000
bool BroadcomBCM2712HdmiPort::World::askState(uint32_t &state) const
{
    state = 0;
    if (standIn != nullptr) {
        state = theirs()[6];
        return state >> 31 == 0;
    }
    if (functions == nullptr || lines == nullptr) {
        return false;
    }
    const Pins pins { *this };
    return DataLine<const Pins>(pins, number).look(state) == DataLine<const Pins>::End::done;
}

const char *BroadcomBCM2712HdmiPort::World::askMonitor(uint32_t &state, uint32_t (&errors)[3]) const
{
    using Line = DataLine<const Pins>;
    if (standIn != nullptr) {
        state = theirs()[6];
        for (uint32_t i = 0; i < 3; i++) {
            errors[i] = theirs()[7 + i];
        }
        return nullptr;
    }
    if (functions == nullptr || lines == nullptr) {
        return "no way to it";
    }
    const Pins pins { *this };
    auto end = Line(pins, number).look(state);
    if (end == Line::End::done) {
        end = Line(pins, number).countErrors(errors);
    }
    return end == Line::End::done ? nullptr : Line::text(end);
}

#pragma mark - The start

BroadcomBCM2712HdmiPort *BroadcomBCM2712HdmiPort::make(const Picture &screen, uint64_t address, screen::FirmwareScreen &firmware, uint64_t base, BroadcomBCM2712PortPair *pair, uint32_t number, bool isOneOfTwo, OSData *edid,
                                                      const Display::Ways &ways, bool isOnTrial, const BroadcomBCM2712HdmiPort *lit, const char **whyNot, bool isNobodyAtZero, bool wasTold)
{
    const char *none = nullptr;
    const char *&said = whyNot != nullptr ? *whyNot : none;
    auto *port = OSTypeAlloc(BroadcomBCM2712HdmiPort);
    if (port == nullptr || !port->init()) {
        OSSafeReleaseNULL(port);
        return nullptr;
    }
    port->_ways = ways;
    port->_lock = IOLockAlloc();
    port->_pair = pair;
    pair->retain();
    port->_isOneOfTwo = isOneOfTwo;
    port->_firmware = &firmware;
    if (port->_lock == nullptr) {
        port->release();
        return nullptr;
    }
    if (edid != nullptr && Display::Monitor::blocksOf(static_cast<const uint8_t *>(edid->getBytesNoCopy()), edid->getLength()) == 0) {
        Log("the monitor's EDID is damaged, so the firmware's mode stays");     // none of its bytes: they can hold a serial number
        edid = nullptr;                                 // the caller's reference stays the caller's
    }
    port->_isTrial = isOnTrial;
    uint32_t pulls = 0;
    PE_parse_boot_argn("bcm2712-display-pull", &pulls, sizeof(pulls));
    port->_mayPull = pulls == 1;
    if (port->_mayPull) {
        port->setProperty("Number", number, 32);        // for whoever asks for it
    }
    port->_mostWidth = kSizes[0].width;                     // allocateAll() takes less if there is not enough
    port->_mostHeight = kSizes[0].height;
    port->_edid = edid;
    port->_isFirmwaresWord = true;
    if (edid != nullptr) {
        edid->retain();
    }
    if (const char *why = lit != nullptr ? port->takeEmpty(base, number, *lit) : port->take(screen, address, base, number, isNobodyAtZero, wasTold); why != nullptr) {
        said = why;
        Log("the port stays as the firmware has set it up: %s", why);
        port->endLists();
        port->release();
        return nullptr;
    }
    if (isOnTrial && !port->beginTrial()) {
        said = "no timer for a trial";
        Log("the port stays as the firmware has set it up: %s", said);
        port->endLists();
        port->release();
        return nullptr;
    }
    port->_goingDown = registerPrioritySleepWakeInterest(&BroadcomBCM2712HdmiPort::systemSays, port);
    port->askForSound();
    port->offerSound();
    return port;
}

/// Before our pictures' memory is given back: no list of ours names it any more, and nobody reads it. Each time a picture's time at 24 Hz
void BroadcomBCM2712HdmiPort::endLists()
{
    if (_world.maps[PortStep::kUnit] == nullptr) {
        return;
    }
    _flip.release();
    IOSleep(50);
    _flip.clear();
    IOSleep(50);
}

/// It was to be one of two, and the other one cannot be ours: if that shows the same picture it gets our lists, too. Before macOS sees the port
void BroadcomBCM2712HdmiPort::staysAlone()
{
    using Refusal = PictureFlip<Unit>::Refusal;
    _isOneOfTwo = false;
    if (_isAlone) {                                             // its pictures are its own, whatever the other one shows
        return;
    }
    _flip.release();
    bool isNoted = false;
    if (_flip.adopt(_address, _addresses[1], _screen.width, _screen.height, _screen.rowBytes, _addresses[2]) != Refusal::none || _flip.prove(isNoted, [] { IOSleep(1); }) != Refusal::none) {
        _flip.release();
        (void)_flip.adopt(_address, _addresses[1], _screen.width, _screen.height, _screen.rowBytes, _addresses[2], 1u << _place.number);      // as it was
    }
}

bool BroadcomBCM2712HdmiPort::beginTrial()
{
    _loop = IOWorkLoop::workLoop();
    _timer = IOTimerEventSource::timerEventSource(this, [](OSObject *owner, IOTimerEventSource *) { static_cast<BroadcomBCM2712HdmiPort *>(owner)->tick(); });
    if (_loop == nullptr || _timer == nullptr || _loop->addEventSource(_timer) != kIOReturnSuccess) {
        return false;
    }
    Log("other modes only on trial (bcm2712-display-modes=2)");
    return true;
}

void BroadcomBCM2712HdmiPort::free()
{
    if (_goingDown != nullptr) {
        _goingDown->remove();                                   // waits until leave() is over, if that runs just now
        _goingDown = nullptr;
    }
    if (_loop != nullptr && _timer != nullptr) {
        _timer->cancelTimeout();
        _loop->removeEventSource(_timer);
    }
    OSSafeReleaseNULL(_timer);
    OSSafeReleaseNULL(_loop);
    if (_lock != nullptr) {
        IOLockFree(_lock);
        _lock = nullptr;
    }
    if (_world.maps[PortStep::kUnit] != nullptr && !_isLeft) {
        _flip.release();
    }
    for (IOMemoryMap *&map : _world.maps) {
        OSSafeReleaseNULL(map);
    }
    _images.release();
    for (uint32_t i = 0; i < kMost; i++) {
        OSSafeReleaseNULL(_pictures[i]);
        OSSafeReleaseNULL(_memory[i]);
    }
    _world.closeWires();
    OSSafeReleaseNULL(_edid);
    OSSafeReleaseNULL(_ourReading);
    OSSafeReleaseNULL(_pair);
    super::free();
}

static IOMemoryMap *mapRegisters(uint64_t address, IOByteCount size)
{
    IOMemoryDescriptor *memory = IOMemoryDescriptor::withAddressRange(address, size, kIODirectionOutIn, nullptr);
    IOMemoryMap *map = memory != nullptr ? memory->map(kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(memory);
    return map;
}

bool BroadcomBCM2712HdmiPort::map(PortStep::Block block, uint64_t address, IOByteCount size)
{
    _world.maps[block] = mapRegisters(address, size);
    return _world.maps[block] != nullptr;
}

bool BroadcomBCM2712HdmiPort::World::openWires(uint64_t base)
{
    if (base != kBlocks) {
        maps[PortStep::kNone] = mapRegisters(base + 0x330000, 0x100);
        standIn = maps[PortStep::kNone] != nullptr ? word(PortStep::kNone, 0) : nullptr;
        return standIn != nullptr;
    }
    functions = mapRegisters(DataLine<const Pins>::kFunctions, 0x20);
    lines = mapRegisters(DataLine<const Pins>::kLines, 0x40);
    return true;
}

void BroadcomBCM2712HdmiPort::World::closeWires()
{
    OSSafeReleaseNULL(functions);
    OSSafeReleaseNULL(lines);
    OSSafeReleaseNULL(maps[PortStep::kNone]);
    standIn = nullptr;
}

/// The picture unit, for this port: what may be read whether the port is on or off
bool BroadcomBCM2712HdmiPort::mapUnit(uint64_t base, uint32_t number)
{
    _place = { number };
    _world.number = number;
    _world.port = this;
    return map(PortStep::kUnit, base + 0x180000, decltype(_flip)::kBytes);
}

/// The port's own blocks, and the pins of its monitor's data line. Nothing is read. Null, or why not
const char *BroadcomBCM2712HdmiPort::mapPort(uint64_t base)
{
    const uint32_t number = _place.number;
    if (!map(PortStep::kValve, base + 0x10000 + 0x1000 * number, 0x100) || !map(PortStep::kColours, base + 0x300000, 0x200) || !map(PortStep::kPort, base + 0x301000 + 0x5000 * number, 0x2900) ||
        !map(PortStep::kShared, base + 0x320000, 0x100)) {
        return "its registers do not map";
    }
    return _world.openWires(base) ? nullptr : "the test's stand-in does not map";
}

/// Null, or why not. Nothing is written before all has been looked at
const char *BroadcomBCM2712HdmiPort::take(const Picture &screen, uint64_t address, uint64_t base, uint32_t number, bool isNobodyAtZero, bool wasTold)
{
    if (!mapUnit(base, number)) {
        return "the picture unit does not map";
    }
    // Whether it is on is asked first: a port that is off may have no clock, and a read there would hang the bus
    if (!_flip.isOn(number)) {
        return "it shows no picture";
    }
    if (_flip.isEmpty(number)) {
        return "it has no monitor";
    }
    // At HDMI 1 beside a port with a monitor: pictures of its own, whatever it shows. The kernel's text stays at HDMI 0, and nothing is written for that port
    const bool isBeside = number == 1 && _flip.isOn(0) && !_flip.isEmpty(0);
    const uint32_t rowBytes = 4 * ((screen.width + 15) & ~15u), most = 4 * _mostWidth * _mostHeight;
    if (!isBeside && (screen.rowBytes > most / screen.height || rowBytes > most / screen.height)) {
        return "its picture is larger than the memory for ours";
    }
    if (const char *why = mapPort(base); why != nullptr) {
        return why;
    }
    if (isHeld()) {                                     // its registers may have no clock then
        return "it is held";
    }
    if (!knowsClockOfOther(base)) {
        return "the other port's mode cannot be read, and one clock serves both";
    }
    _firmwares = PortNow::of(_world);
    _settings = PortSettings::of(_world, _firmwares.rate);
    if (_settings.rate == 0) {
        return "the firmware has left no settings in it";
    }
    if (_settings.rate > PortSettings::kSlow) {         // for no other mode the strength is known then, and the monitor's own list would end up empty
        return "the firmware's mode is faster than those that we can set";
    }
    _screen = _shown = screen;
    _address = address;
    const bool isQueued = _ways.queue != 0 || _ways.pointer;        // then a third picture is drawn while one waits and one is shown
    if (!allocateAll(isBeside ? 0 : screen.rowBytes > rowBytes ? screen.rowBytes * screen.height : rowBytes * screen.height, isQueued || isBeside ? 3 : 2, isBeside ? 3 : 2)) {
        return "no memory for our pictures";
    }
    if (_count == 2 && isQueued) {
        Log("port %u: no memory for a third picture: two in turn", number);
    }
    _images.prepare(_flip, _ways.pointer);
    _isFirmwares = true;
    using Refusal = PictureFlip<Unit>::Refusal;
    const Refusal why = isBeside ? Refusal::anotherPicture : _flip.adopt(_address, _addresses[1], _screen.width, _screen.height, _screen.rowBytes, _addresses[2], _isOneOfTwo ? 1u << number : 3);
    if (why == Refusal::anotherPicture || (why == Refusal::none && (_flip.ports() >> number & 1) == 0)) {       // only the other port shows our picture, or none
        _flip.release();
        if (number == 0) {                              // where the kernel's text is, or should be
            return _flip.text(Refusal::anotherPicture);
        }
        if (const char *whyNot = takeAlone(!isBeside || isNobodyAtZero); whyNot != nullptr) {
            return whyNot;
        }
    } else if (why != Refusal::none) {
        return _flip.text(why);
    }
    bool isNoted = false;
    if (const auto why = _flip.prove(isNoted, [] { IOSleep(1); }); why != PictureFlip<Unit>::Refusal::none) {
        _flip.release();
        return _flip.text(why);
    }
    _isWritten = _isLit = true;
    if (_isTextOurs) {
        _flip.show(0);
    }
    Log("port %u is ours, %u x %u at %u Hz as the firmware left it%s", number, _screen.width, _screen.height, _firmwares.rate,
        _isTextOurs ? ", with the kernel's screen in place of the firmware's other picture" : _isAlone ? ", with pictures of its own" : "");
    const bool hasPins = _world.functions != nullptr && _world.lines != nullptr;
    if (hasPins) {                                      // only asked, nothing told: whether the way to the monitor is there before a mode needs it
        const Pins pins { _world };
        uint32_t state = 0;
        const auto end = DataLine<const Pins>(pins, number).look(state);
        Log("port %u: the monitor's data line: %s, state 0x%x", number, DataLine<const Pins>::text(end), state);
    }
    uint32_t state = 0;
    lockPort();
    _search.renews(wasTold);
    _search.begins(_world.microseconds());
    const bool isTold = _world.takeBack(_search, true, false, state) || wasTold;        // it may not have answered to takeBackWord(), and does now
    unlockPort();
    if (isTold) {
        mendSignal();
    }
    if (hasPins) {
        readAtStart();
    }
    return nullptr;
}

#pragma mark - What a monitor was told before the restart

/// Asks the monitor, and tells it that the signal is plain if it believes something else: true then. `state`: what it said before. Only at the start there is time to wait for its answer
bool BroadcomBCM2712HdmiPort::World::takeBack(LeftWord::Search &search, bool isPlain, bool isAtStart, uint32_t &state) const
{
    bool isAnswered = isAtStart ? LeftWord::ask(*this, state) : askState(state);
    bool isLeft = search.finds(isAnswered, state, isPlain, microseconds());
    if (isAtStart && search.isInDoubt()) {
        wait(LeftWord::kAgain);
        isAnswered = askState(state);
        isLeft = search.finds(isAnswered, state, isPlain, microseconds());
    }
    if (isLeft) {
        const bool isTaken = tellMonitor(false);
        Log("port %u: the monitor %s, state 0x%x, and %s that this one is plain", number, isAtStart ? "was told of a scrambled signal before the restart" : "still has the word of a scrambled signal", state,
            isTaken ? "is told now" : "does not take the word");
    }
    return isLeft;
}

bool BroadcomBCM2712HdmiPort::takeBackWord(uint64_t base, uint32_t number, bool isPlain, LeftWord::Search &search, bool isAtStart)
{
    World world = {};
    world.number = number;
    uint32_t state = 0;
    const bool isLeft = world.openWires(base) && world.takeBack(search, isPlain, isAtStart, state);
    world.closeWires();
    return isLeft;
}

void BroadcomBCM2712HdmiPort::sayWhatCame(uint64_t base, uint32_t number)
{
    World world = {};
    world.number = number;
    uint32_t state = 0;
    const bool hasSignal = world.openWires(base) && LeftWord::hasSignal(world, LeftWord::kForWord, state);
    Log("port %u: the monitor %s, state 0x%x", number, hasSignal ? "has the firmware's signal now" : "does not have the firmware's signal, which stays as it is", state);
    world.closeWires();
}

/// The port runs as the firmware left it, and its monitor's word has just been taken back. If that alone does not bring the picture the signal is begun anew, once
void BroadcomBCM2712HdmiPort::mendSignal()
{
    uint32_t state = 0;
    lockPort();
    bool hasSignal = LeftWord::hasSignal(_world, LeftWord::kForWord, state);
    if (!hasSignal) {
        Log("port %u: the monitor does not have the signal, state 0x%x: the same mode is begun anew", _place.number, state);
        hasSignal = beginAnew(LeftWord::isTold(state)) && LeftWord::hasSignal(_world, LeftWord::kForSignal, state);
    }
    Log("port %u: the monitor %s the firmware's mode, state 0x%x", _place.number, hasSignal ? "has" : "does not have", state);
    unlockPort();
}

/// While a plain signal runs: a monitor that did not answer before may have such a word, too. What it did not understand begins anew at once, as nobody waits here with the framebuffer's gate closed. In the firmware's mode that
/// is done here, as the kernel's text stays then, also while it waits for macOS's first picture. The pair is locked
BroadcomBCM2712DisplayPort::Shown BroadcomBCM2712HdmiPort::searchWord()
{
    uint32_t state = 0;
    if (!_world.takeBack(_search, true, false, state) || ModeJudge::isLocked(state)) {
        return Shown::right;
    }
    if (!_isFirmwares) {
        endSignal();
        _isLit = false;
        _world.wait(LeftWord::kDark);                           // the framebuffer lights it at once
        return Shown::lost;
    }
    (void)beginAnew(false);
    return _isLit ? Shown::right : Shown::lost;
}

/// The firmware's mode once more, with the list that the port has: so the same picture, whoever draws in it. `tellsAgain`: the monitor has not taken the word, and is told in the dark, as HDMI 2.0 has it. Nothing is switched off
/// if it is not certain that it can be switched on. The pair is locked
bool BroadcomBCM2712HdmiPort::beginAnew(bool tellsAgain)
{
    const Timing *timing = nullptr;
    const auto apart = [this](const Timing &t) { return t.clock > _firmwares.rate ? t.clock - _firmwares.rate : _firmwares.rate - t.clock; };
    for (const TimingOfCodes &row : Tables::kShortCodes) {
        if (_firmwares.is(row.timing) && (timing == nullptr || apart(row.timing) < apart(*timing))) {        // 60 and 59.94 Hz lie closer together than is() looks
            timing = &row.timing;
        }
    }
    if (timing == nullptr) {
        Log("port %u: the firmware's mode is none that is known: it stays as it is", _place.number);
        return false;
    }
    const PortMode mode = PortMode::of(*timing, kRGB8);
    if (!_settings.areFor(mode.rate()) || _world.setClock(blockClock(mode.rate())) != ClockAnswer::yes) {
        Log("port %u: nobody gives its clock: the signal stays as it is", _place.number);
        return false;
    }
    const uint32_t list = _world.read(PortStep::kUnit, _place.unit(0x110));
    const bool wasUp = _isUp;                                   // macOS has the mode already, and sound perhaps
    _isScrambled = tellsAgain;                                  // as endSignal() goes by that
    endSignal();
    _isScrambled = false;
    _world.wait(LeftWord::kDark);
    const auto end = PortRunner<World>(_world).light(_place, mode, list, _settings);
    _pair->needs(_place.number, blockClock(mode.rate()));
    if (end != PortRunner<World>::End::done) {
        Log("port %u: the signal does not come again: %s", _place.number, PortRunner<World>::text(end));
        endSignal();
        _isLit = false;                                         // so that macOS's first mode is lit whole, also this one
        return false;
    }
    _firmwares = PortNow::of(_world);
    if (wasUp) {
        _isUp = true;
        soundAgain();
    }
    return true;
}

#pragma mark - The way down

/// To whoever has asked for it the kernel says that it restarts or switches off, by command or by the power button, after the last disk is unmounted: IOPMrootDomain::handlePlatformHaltRestart(). In a panic nobody is told
IOReturn BroadcomBCM2712HdmiPort::systemSays(void *target, void *, UInt32 message, IOService *, void *, vm_size_t)
{
    if (message == kIOMessageSystemWillRestart || message == kIOMessageSystemWillPowerOff) {
        static_cast<BroadcomBCM2712HdmiPort *>(target)->leave();
    }
    return kIOReturnSuccess;
}

/// A monitor may keep its word until the next start, whose signal is a plain one: so a scrambled signal ends here, and the word with it, by the steps of every other dark. Without the framebuffer's gate, and only if the pair's
/// lock can be had soon: a thread that hangs may have either. What is not done here the next start does
void BroadcomBCM2712HdmiPort::leave()
{
    constexpr uint32_t kMost = 1'000'000;                       // microseconds
    __c11_atomic_store(&_isLeaving, true, __ATOMIC_RELEASE);
    for (const uint64_t since = _world.microseconds(); !_pair->tryLock();) {
        if (_world.microseconds() - since >= kMost) {
            Log("port %u: macOS goes down, and somebody is at the ports: the monitor is not told", _place.number);
            return;
        }
        IOSleep(10);
    }
    const bool isTold = _isLit && _isScrambled && !_isLeft;
    if (isTold) {
        endSignal();
        _isLit = _isScrambled = false;
    }
    unlockPort();
    if (isTold) {
        Log("port %u: macOS goes down, and the scrambled signal ends here", _place.number);
    }
}

/// What the monitor says of itself, by our own reading, before macOS hears of it: the firmware leaves something out (EDIDJudge.hpp), and else it would be missing until the next plugging. It takes some 20 ms for each block, twice
/// if it is not what the firmware gave. The registers are the pins' alone, those of the look just before, and nothing of the port is touched, so no watchdog is needed; the plugs' lines are left out for that. The same is done
/// after each waking with a picture lit. If nobody answers the firmware's counts as before
void BroadcomBCM2712HdmiPort::readAtStart()
{
    const uint32_t given = _edid != nullptr ? _edid->getLength() : 0;
    const uint64_t since = _world.microseconds();
    Wires wires { { _world }, { nullptr, _place.number } };
    EDIDReader<Wires> reader(wires, _place.number);
    lockPort();                                                 // the two ports' pins share their registers
    const Judged judged = judgeEDID(reader, _read, _readBytes, given != 0 ? static_cast<const uint8_t *>(_edid->getBytesNoCopy()) : nullptr, given);
    unlockPort();
    const bool isSameBegin = given >= Monitor::kBlock && _readBytes >= Monitor::kBlock && memcmp(_edid->getBytesNoCopy(), _read, Monitor::kBlock) == 0;
    // Only numbers: the blocks can hold a serial number
    Log("port %u: what the monitor says of itself: %u blocks by the firmware, %u by our own reading, %s, in %llu ms", _place.number, given / Monitor::kBlock, judged != Judged::nobody ? _readBytes / Monitor::kBlock : 0,
        judged == Judged::nobody ? "which counts for nothing" : judged == Judged::same ? "the same" : isSameBegin ? "the first one the same" : "the first one another", (_world.microseconds() - since) / 1000);
    if (judged == Judged::nobody) {
        return;
    }
    if (judged == Judged::other) {
        OSData *edid = OSData::withBytes(_read, _readBytes);
        if (edid == nullptr) {
            return;
        }
        OSSafeReleaseNULL(_edid);
        _edid = edid;
    }
    _isFirmwaresWord = false;
}

/// Of a port at which the firmware shows other memory (HDMI 1 of a Pi with a D0 chip): three pictures in its mode. What it showed stays untouched. `isTextWanted`: nobody is at HDMI 0, so number 0 is the kernel's screen, with its
/// text, if that has the size of the mode; else all three are ours. Null, or why not
const char *BroadcomBCM2712HdmiPort::takeAlone(bool isTextWanted)
{
    const uint32_t width = _flip.width(_place.number), height = _flip.height(_place.number);
    if (width > _mostWidth || height > _mostHeight) {
        return "its picture is larger than the memory for ours";
    }
    if (_count < 3 && !allocate(2)) {                           // of the size that allocateAll() has chosen
        return "no memory for three pictures";
    }
    _count = 3;
    _isAlone = true;
    _isTextOurs = isTextWanted && _screen.width == width && _screen.height == height && PictureList::isPossible(_address, width, height, _screen.rowBytes) && _screen.rowBytes * height <= 4 * _mostWidth * _mostHeight;
    if (!_isTextOurs) {
        if (isTextWanted) {
            Log("port %u is black until macOS's first picture: the kernel's screen has %u x %u and rows of %u bytes, and the port shows %u x %u", _place.number, _screen.width, _screen.height, _screen.rowBytes, width, height);
        }
        _screen = _shown = { reinterpret_cast<uint32_t *>(_pictures[0]->getVirtualAddress()), width, height, 4 * ((width + 15) & ~15u) };
    }
    for (uint32_t i = _isTextOurs ? 1 : 0; i < _count; i++) {
        Compositor::Screen { pixels(i), width, height, _screen.rowBytes }.black();
    }
    const uint64_t addresses[] = { _isTextOurs ? _address : _addresses[0], _addresses[1], _addresses[2] };
    const auto why = _flip.adoptAlone(_place.number, addresses, _screen.rowBytes);
    return why != PictureFlip<Unit>::Refusal::none ? _flip.text(why) : nullptr;
}

/// Of a port without a monitor, beside `lit`, which has one. macOS hears of nobody here, and all goes on as after a pull. Null, or why not.
///   The firmware has such a port on. It stays so, and nothing of it is read, until the thread that watches the plugs has the watchdog: switchOff().
///   The settings are the ones of the lit port, which are seen to work: in the recordings both ports have the same ten of the output, and the strength goes by the data rate alone, the same from 25 to 202.5 MHz.
const char *BroadcomBCM2712HdmiPort::takeEmpty(uint64_t base, uint32_t number, const BroadcomBCM2712HdmiPort &lit)
{
    if (!mapUnit(base, number)) {
        return "the picture unit does not map";
    }
    if (const char *why = mapPort(base); why != nullptr) {
        return why;
    }
    if (!knowsClockOfOther(base)) {
        return "the other port's mode cannot be read, and one clock serves both";
    }
    _firmwares = lit._firmwares;
    _settings = lit._settings;
    if (!allocateAll(0, 3, 3)) {
        return "no memory for our pictures";
    }
    _wasEmpty = _isAlone = _isOut = true;
    Log("port %u is ours; it has no monitor yet", number);
    return nullptr;
}

/// What the firmware's mode at the other port needs, which stays as it is as long as that is not ours. Nothing if it is off, held or sends nothing. False if it runs, and nobody can say how fast
bool BroadcomBCM2712HdmiPort::knowsClockOfOther(uint64_t base)
{
    const PortPlace other = { 1 - _place.number };
    if (!_flip.isOn(other.number) || _flip.isEmpty(other.number) || (_world.read(PortStep::kColours, 0x8) & other.hold()) != 0) {
        return true;
    }
    if (_isTrial) {                                     // nothing is read there. If the plugs are looked at, the clock has to be enough for each mode
        _pair->needs(other.number, _ways.plug != 0 ? blockClock(kMostRate) : 0);
        return true;
    }
    IOMemoryDescriptor *memory = IOMemoryDescriptor::withAddressRange(base + 0x301000 + 0x5000 * other.number, 0x2900, kIODirectionOutIn, nullptr);
    IOMemoryMap *map = memory != nullptr ? memory->map(kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(memory);
    if (map == nullptr) {
        return false;
    }
    World world = _world;
    world.maps[PortStep::kPort] = map;
    const uint32_t rate = PortNow::of(world).rate;
    const bool runs = (world.read(PortStep::kPort, Port::kOscillator) & 0x7fffffff) != 0;
    OSSafeReleaseNULL(map);
    _pair->needs(other.number, rate != 0 ? blockClock(rate) : 0);
    return rate != 0 || !runs;
}

/// So many pictures of the largest size for which there is memory, but room for `least` bytes in each; or else `fewest`. A smaller size only takes the larger modes off the list
bool BroadcomBCM2712HdmiPort::allocateAll(uint32_t least, uint32_t wanted, uint32_t fewest)
{
    for (const Size &size : kSizes) {
        for (_count = wanted; _count >= fewest && 4 * size.width * size.height >= least; _count--) {
            _mostWidth = size.width;
            _mostHeight = size.height;
            bool isThere = true;
            for (uint32_t i = 0; i < _count; i++) {
                isThere = isThere && allocate(i);
            }
            if (isThere) {
                return true;
            }
            for (uint32_t i = 0; i < kMost; i++) {
                OSSafeReleaseNULL(_pictures[i]);
                OSSafeReleaseNULL(_memory[i]);
                _addresses[i] = 0;
            }
        }
    }
    return false;
}

/// In one piece, as the unit reads it by its physical address; below 40 bits, all that a list can name
bool BroadcomBCM2712HdmiPort::allocate(uint32_t which)
{
    const IOByteCount size = round_page(4ul * _mostWidth * _mostHeight);
    IOByteCount piece = 0;
    _memory[which] = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous) | static_cast<IOOptionBits>(kIOMapWriteCombineCache), size, 0xffffffc000ull);
    _pictures[which] = _memory[which] != nullptr ? _memory[which]->map(kIOMapWriteCombineCache) : nullptr;
    _addresses[which] = _memory[which] != nullptr ? _memory[which]->getPhysicalSegment(0, &piece, kIOMemoryMapperNone) : 0;
    if (_pictures[which] == nullptr || _addresses[which] == 0 || piece < size) {
        return false;
    }
    const uint32_t type = memoryType(reinterpret_cast<const volatile uint32_t *>(_pictures[which]->getVirtualAddress()));
    return type == 0x44 || type <= 0x0c;                        // else drawing would go through the caches, which the unit does not look into
}

#pragma mark - A mode on trial

/// Every half second as long as one is. From then on the framebuffer sees the monitor go, and come back with the firmware's mode alone
void BroadcomBCM2712HdmiPort::tick()
{
    IOLockLock(_lock);
    const bool isOver = _trial.isOver(_world.microseconds()), isOnTrial = _trial.isOnTrial();
    _changes += isOver ? 1 : 0;
    IOLockUnlock(_lock);
    if (isOver) {
        Log("port %u: nobody has said that the picture is there: back to the firmware's mode", _place.number);
        setProperty("Mode on Trial", kOSBooleanFalse);
        tell(kPlugChanged);
    }
    if (isOnTrial) {
        _timer->setTimeoutMS(500);
    }
}

IOReturn BroadcomBCM2712HdmiPort::setProperties(OSObject *properties)
{
    auto *given = OSDynamicCast(OSDictionary, properties);
    auto *pull = given != nullptr && _mayPull ? OSDynamicCast(OSNumber, given->getObject("Pull Monitor")) : nullptr;       // milliseconds
    if (given == nullptr || (!_isTrial && pull == nullptr)) {
        return super::setProperties(properties);
    }
    if (IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) != kIOReturnSuccess) {
        return kIOReturnNotPrivileged;
    }
    if (pull != nullptr) {
        const uint32_t time = pull->unsigned32BitValue();
        if (time == 0 || time > Display::PlugPull::kMost) {
            return kIOReturnBadArgument;
        }
        __c11_atomic_store(&_pull, time, __ATOMIC_RELAXED);
        return kIOReturnSuccess;
    }
    if (given->getObject("Keep Mode") == kOSBooleanTrue) {
        IOLockLock(_lock);
        const bool isKept = _trial.keep(_world.microseconds());
        IOLockUnlock(_lock);
        if (isKept) {
            Log("port %u: the picture is there, the mode stays", _place.number);
            setProperty("Mode on Trial", kOSBooleanFalse);
        }
        return isKept ? kIOReturnSuccess : kIOReturnNotReady;
    }
    auto *mode = OSDynamicCast(OSString, given->getObject("Try Mode"));
    if (mode == nullptr) {
        return kIOReturnBadArgument;
    }
    auto *seconds = OSDynamicCast(OSNumber, given->getObject("Try Seconds"));
    const uint32_t wait = seconds != nullptr ? seconds->unsigned32BitValue() : ModeTrial::kSeconds;
    const bool isTry = given->getObject("Try Strength") == kOSBooleanTrue;
    if (_isLeft || _wasOther || _isFixed) {                     // somebody else is at the port, too; or its monitor may go and come
        return kIOReturnNotReady;
    }
    ModeTrial asked;
    if (!asked.ask(mode->getCStringNoCopy(), wait, isTry, 0)) {
        return kIOReturnBadArgument;
    }
    if (!hasMode(asked)) {
        Log("port %u: the monitor has no mode %s", _place.number, mode->getCStringNoCopy());        // ask() has read it, see below
        return kIOReturnUnsupported;
    }
    IOLockLock(_lock);
    const bool isTaken = _trial.ask(mode->getCStringNoCopy(), wait, isTry, _world.microseconds());
    _changes += isTaken ? 1 : 0;
    IOLockUnlock(_lock);
    if (!isTaken) {
        return kIOReturnBadArgument;
    }
    Log("port %u: %s is on trial for %u s%s", _place.number, mode->getCStringNoCopy(), wait, isTry ? ", with the firmware's strength" : "");      // it is only digits, x, @ and a point: ask() has read it
    setProperty("Mode on Trial", kOSBooleanTrue);
    _timer->setTimeoutMS(500);
    tell(kPlugChanged);
    return kIOReturnSuccess;
}

bool BroadcomBCM2712HdmiPort::hasMode(const ModeTrial &trial) const
{
    for (const TimingOfCodes &row : Tables::kShortCodes) {
        if (_firmwares.is(row.timing) && trial.allows(row.timing, true)) {
            return true;
        }
    }
    auto *monitor = _edid != nullptr ? IONew(Monitor, 1) : nullptr;     // some kilobytes: not on the stack
    if (monitor == nullptr) {
        return false;
    }
    const uint32_t bytes = _edid->getLength() < Plug::kMostBytes ? _edid->getLength() : Plug::kMostBytes;
    monitor->read(static_cast<const uint8_t *>(_edid->getBytesNoCopy()), bytes, { kMostRate, kMostRate, kRGB8 }, [&trial](const Timing &timing) { return trial.allows(timing, false); });
    const bool has = monitor->modeCount != 0;
    IODelete(monitor, Monitor, 1);
    return has;
}

#pragma mark - The monitor goes and comes

/// In place of the wires: how many bytes a test gives, and these
struct GivenEDID {
    enum class Result : uint32_t { whole, part, none };
    const volatile uint32_t *given;
    template <uint32_t kMost>
    Result read(uint8_t (&bytes)[kMost], uint32_t &size) const
    {
        size = given[0] <= kMost ? given[0] & ~3u : 0;
        for (uint32_t i = 0; i < size / 4; i++) {
            const uint32_t word = given[1 + i];
            memcpy(bytes + 4 * i, &word, 4);
        }
        return size != 0 ? Result::whole : Result::none;
    }
    template <uint32_t kMost>
    bool isSameAgain(const uint8_t (&)[kMost], uint32_t) const { return true; }
};

/// Over the monitor's wires, which need no clock of the port's: EDIDJudge.hpp. If only the firmware has told of the monitor so far, and this is the same one, macOS keeps what it knows, with some modes less until the next
/// plugging perhaps, and later readings are compared with this one
Judged BroadcomBCM2712HdmiPort::readEDID(const volatile uint32_t *lines, const volatile uint32_t *given)
{
    using Reader = EDIDReader<Wires>;
    static_assert(sizeof(_read) == Reader::kMostBlocks * Reader::kBlock, "room for all that is read");
    const OSData *const last = _ourReading != nullptr ? _ourReading : _edid;     // only this thread changes them now
    const bool isFirmwares = _isFirmwaresWord && _ourReading == nullptr;
    const uint32_t known = last != nullptr ? last->getLength() : 0;
    const auto *bytes = known != 0 ? static_cast<const uint8_t *>(last->getBytesNoCopy()) : nullptr;
    Judged judged = Judged::nobody;
    _readBytes = 0;
    if (given != nullptr) {
        GivenEDID reader { given };
        judged = judgeEDID(reader, _read, _readBytes, bytes, known, isFirmwares);
    } else if (_world.functions != nullptr && _world.lines != nullptr) {
        Wires wires { { _world }, { lines, _place.number } };
        Reader reader(wires, _place.number);
        judged = judgeEDID(reader, _read, _readBytes, bytes, known, isFirmwares);
    }
    if (judged == Judged::same && isFirmwares) {
        Log("port %u: the monitor is the one that the firmware has told of: %u blocks by the firmware, %u by our own reading", _place.number, known / Monitor::kBlock, _readBytes / Monitor::kBlock);
        _ourReading = OSData::withBytes(_read, _readBytes);     // no memory: the next reading does it
    }
    if (judged == Judged::nobody && _readBytes != 0) {          // a part of it, or not twice the same: somebody is there
        return Judged::unclear;
    }
    return judged;
}

void BroadcomBCM2712HdmiPort::giveUp(uint32_t count)
{
    IOLockLock(_lock);
    _givenUp = count;
    IOLockUnlock(_lock);
}

bool BroadcomBCM2712HdmiPort::isGivenUp()
{
    IOLockLock(_lock);
    const bool is = _givenUp == 1 + _changes && !_isOut;        // as copyPlug() counts
    IOLockUnlock(_lock);
    return is;
}

void BroadcomBCM2712HdmiPort::checkLock() const
{
    if (!_pair->isMine() && !_saysNoLock) {
        _saysNoLock = true;
        Log("port %u: read or switched without its lock", _place.number);
    }
}

void BroadcomBCM2712HdmiPort::unplug()
{
    IOLockLock(_lock);
    _isOut = true;
    IOLockUnlock(_lock);
    __c11_atomic_store(&_isMute, false, __ATOMIC_RELEASE);
    Log("port %u: the monitor has gone", _place.number);
    tell(kPlugChanged);
}

void BroadcomBCM2712HdmiPort::plug(bool isAsRead)
{
    OSData *edid = isAsRead && _readBytes != 0 ? OSData::withBytes(_read, _readBytes) : nullptr, *old = nullptr;
    _pair->clockIsAskedAgain();
    _search.renews();
    __c11_atomic_store(&_isMute, false, __ATOMIC_RELEASE);
    IOLockLock(_lock);
    if (edid != nullptr) {                                      // no memory: the one from before, as if nobody had answered
        old = _edid;
        _edid = edid;
        _isFirmwaresWord = false;
    }
    _isOut = false;
    _changes++;
    _plugged++;
    IOLockUnlock(_lock);
    OSSafeReleaseNULL(old);
    if (edid != nullptr) {
        OSSafeReleaseNULL(_ourReading);
    }
    if (offerSound()) {
        registerService();                                      // once more: BroadcomBCM2712Sound finds it only now
    }
    Log("port %u: a monitor has come%s%s", _place.number, edid != nullptr ? "" : ", and does not say what it can show: ", edid != nullptr ? "" : _wasEmpty && _edid == nullptr ? "it gets the firmware's mode" : "taken for the one from before");
    tell(kPlugChanged);
}

#pragma mark - What the framebuffer asks

BroadcomBCM2712DisplayPort::Kind BroadcomBCM2712HdmiPort::kind() const { return { _place.number, false, false, hasText(), false, _isOneOfTwo && _place.number == 1 }; }

/// Without an EDID there is the firmware's mode alone
void BroadcomBCM2712HdmiPort::copyPlug(Plug &plug)
{
    IOLockLock(_lock);
    if (_isTrial) {
        _allowed = _trial;
    }
    plug.count = 1 + _changes;
    plug.isIn = !_isGone && !_isOut;
    plug.bytes = 0;
    plug.isFixed = _edid == nullptr;
    if (_edid != nullptr) {
        plug.bytes = _edid->getLength() < Plug::kMostBytes ? _edid->getLength() : Plug::kMostBytes;
        memcpy(plug.edid, _edid->getBytesNoCopy(), plug.bytes);
    }
    const uint32_t plugged = _plugged;
    IOLockUnlock(_lock);
    meetMonitor(plug, plugged);
    if (!plug.isFixed) {
        return;
    }
    const uint32_t width = _firmwares.size & 0x3fff, height = _firmwares.field & 0xffff;
    plug.fixed = { { static_cast<uint16_t>(width), 88, 44, 148, true }, { static_cast<uint16_t>(height), 4, 5, 36, true }, _firmwares.rate, 60 << 16 };
    for (const TimingOfCodes &row : Tables::kShortCodes) {
        if (_firmwares.is(row.timing)) {
            plug.fixed = row.timing;
        }
    }
}

/// Whether it can be asked later whether it shows a mode. `plugged`: how often one has been plugged in
void BroadcomBCM2712HdmiPort::meetMonitor(const Plug &plug, uint32_t plugged)
{
    uint64_t sum = 14695981039346656037ull, first = 0;          // FNV-1a. first: of the first block, which says who it is; the others may come and go (EDIDJudge.hpp)
    for (uint32_t i = 0; i < plug.bytes; i++) {
        sum = (sum ^ plug.edid[i]) * 1099511628211ull;
        first = i < Monitor::kBlock ? sum : first;
    }
    if (_isTrial || !plug.isIn) {
        _judge.pulledOut(_world.microseconds());
        return;
    }
    if (sum == _known && plugged == _met) {                     // somebody else at the port, or the end of a rest: no plugging
        return;
    }
    bool answers = false;
    for (uint32_t attempt = 0; attempt < 5 && !answers; attempt++) {            // one that has just been plugged in, or that changes its input, may not answer at once
        uint32_t state;
        if (attempt != 0) {
            IOSleep(100);
        }
        lockPort();
        answers = _world.askState(state);
        unlockPort();
    }
    first == _knownFirst ? _judge.beginAgain(answers) : _judge.begin(answers);
    if (first != _knownFirst) {
        _channels = {};
    }
    _known = sum;
    _knownFirst = first;
    _met = plugged;
    Log("port %u: the monitor %s", _place.number, answers ? "can say whether it has a signal" : "cannot say whether it has a signal: it gets no mode that is faster than the firmware's");
}

/// The EDID has come after all, and it is the one that the monitor was taken for: whether it says something at the data line now, and did not before. Then its fast modes are to be listed. The pair is locked
bool BroadcomBCM2712HdmiPort::saysMore()
{
    uint32_t state;
    return !_isTrial && !_judge.answers() && _world.askState(state);
}

void BroadcomBCM2712HdmiPort::doubt()
{
    IOLockLock(_lock);
    _isDoubted = true;
    IOLockUnlock(_lock);
}

/// Whether the monitor shows the mode. The pair is locked
BroadcomBCM2712DisplayPort::Shown BroadcomBCM2712HdmiPort::judge()
{
    IOLockLock(_lock);
    const bool isDoubted = _isDoubted;
    _isDoubted = false;
    IOLockUnlock(_lock);
    if (_isTrial || _isLeft) {
        return Shown::right;
    }
    const uint64_t now = _world.microseconds();
    if (!_isLit) {
        offerAgain(now);
        return Shown::right;
    }
    if (!_isScrambled && _search.asks(now)) {
        if (const Shown shown = searchWord(); shown != Shown::right) {
            return shown;
        }
    }
    uint32_t state = 0;
    if (isDoubted) {                                            // it was gone for a moment, and may have forgotten that the signal is scrambled
        _judge.doubts(now);
    }
    if (!_judge.asks(now)) {
        if (_judge.offers(now)) {                               // nobody asks the monitor any more by now
            offerAgain(now);
        }
        return Shown::right;
    }
    const bool isAnswered = _world.askState(state);
    const auto verdict = _judge.word(isAnswered, state, _world.microseconds());
    const auto after = static_cast<uint32_t>(_judge.litFor(now) / 1000);
    const uint32_t says = isAnswered ? state : kNoAnswer;
    for (uint32_t i = 0; isAnswered && i < MissingChannels::kCount; i++) {
        if (const auto what = _channels.word(i, state, now); what == MissingChannels::Says::missing) {
            Log("port %u: channel %u of the signal is missing at the monitor", _place.number, i);
        } else if (what == MissingChannels::Says::back) {
            Log("port %u: channel %u is there again after %llu s", _place.number, i, _channels.lasted(i) / 1'000'000);
        }
    }
    if (verdict == ModeJudge::Verdict::lost) {
        Log("port %u: the monitor %s: lit anew, number %u for this mode, state 0x%x, %u ms after the light; the port %s", _place.number,
            _judge.why() == ModeJudge::Why::hasForgotten ? "has forgotten that the signal is scrambled" : "does not have the signal in full", _judge.anew(), state, after, scrambles());
        _said = kNoAnswer;
        return Shown::lost;
    }
    const bool wasLeftAlone = _saysLeftAlone;
    _saysLeftAlone = _judge.isLeftAlone();
    if (verdict != ModeJudge::Verdict::waits) {
        Log("port %u: the monitor %s %u x %u, state 0x%x, %u ms after the light%s%s", _place.number, verdict == ModeJudge::Verdict::good ? "has" : "does not take", _shown.width, _shown.height, state, after,
            verdict == ModeJudge::Verdict::good ? "" : "; the port ", verdict == ModeJudge::Verdict::good ? "" : scrambles());
    } else if (_saysLeftAlone && !wasLeftAlone) {
        Log("port %u: the monitor does not say that it has %u x %u, state 0x%x%s, %u ms after the light: it may sleep or show something else, and keeps the mode", _place.number, _shown.width, _shown.height, state,
            isAnswered ? "" : ", no answer", after);
    } else if (says != _said && !(isAnswered && ModeJudge::isRight(state, _isScrambled))) {         // each change, so that a log tells the whole way
        Log("port %u: the monitor says 0x%x%s, %u ms after the light", _place.number, state, isAnswered ? "" : ", no answer", after);
    }
    _said = says;
    if (verdict == ModeJudge::Verdict::good) {                  // it may have slept until now, in a mode that it only got because of that
        offerAgain(now);
    }
    return verdict != ModeJudge::Verdict::refused ? Shown::right : Shown::refused;
}

/// While the port is dark, because macOS wants it so or for want of a mode, and when a slower mode is right: whether a mode comes back that was refused only for now. Then the monitor's modes are listed anew
void BroadcomBCM2712HdmiPort::offerAgain(uint64_t now)
{
    IOLockLock(_lock);
    const bool isBack = !_isOut && !_isGone && _givenUp != 1 + _changes && _judge.pardons(now);
    _changes += isBack ? 1 : 0;
    IOLockUnlock(_lock);
    if (isBack) {
        Log("port %u: a mode that the monitor did not take is offered once more", _place.number);
        tell(kPlugChanged);
    }
}

void BroadcomBCM2712HdmiPort::tookNothing(const Timing &timing)
{
    if (!_isTrial) {
        _judge.tookNothing(timing, _firmwares.rate, _world.microseconds());
    }
}

bool BroadcomBCM2712HdmiPort::isMute()
{
    uint32_t state;
    if (_isTrial || _isLeft) {
        return false;
    }
    lockPort();
    const bool isAnswered = _world.askState(state);
    __c11_atomic_store(&_isMute, !isAnswered, __ATOMIC_RELEASE);        // with the lock, as the plugs' thread goes by it
    unlockPort();
    return !isAnswered;
}

/// macOS has it dark, or the machine sleeps: nobody waits for the monitor
void BroadcomBCM2712HdmiPort::rests()
{
    _judge.rests();
    __c11_atomic_store(&_isMute, false, __ATOMIC_RELEASE);
}

/// For the log: whether the port itself scrambles, so that a monitor that does not see it is told from a port that does not do it. Only while it sends: else it may have no clock
const char *BroadcomBCM2712HdmiPort::scrambles() const
{
    return !isSending() || isHeld() ? "is off" : (_world.read(PortStep::kPort, Port::kScramble) & 1) != 0 ? "scrambles" : "does not scramble";
}

/// So far 8 bits, and what the known strength reaches to
Limits BroadcomBCM2712HdmiPort::limits() const
{
    const uint32_t most = _allowed.isTry() || _settings.areFor(kMostRate) ? kMostRate : PortSettings::kSlow;       // canShow() looks at each rate
    return { most, most, kRGB8 };
}

bool BroadcomBCM2712HdmiPort::canShow(const Timing &timing) const
{
    const PortMode mode = PortMode::of(timing, kRGB8);
    const bool isPossible = mode.isPossible() && _pair->canHave(blockClock(mode.rate())) && (_settings.areFor(mode.rate()) || _allowed.isTry()) && timing.h.active <= _mostWidth && timing.v.active <= _mostHeight;
    if (_wasOther || _isLeft) {                                 // no other mode any more, on trial or not
        return _firmwares.is(timing) || isStill(timing);
    }
    return (_firmwares.is(timing) || (isPossible && (_isTrial || _judge.allows(timing, _firmwares.rate)))) && (!_isTrial || _allowed.allows(timing, _firmwares.is(timing)));
}

IOReturn BroadcomBCM2712HdmiPort::light(const Timing &timing, Form form, bool isOnly, Picture &picture)
{
    if (!canShow(timing) || form != kRGB8) {
        return kIOReturnUnsupported;
    }
    if (_isLeft && !isStill(timing)) {
        return kIOReturnNotReady;
    }
    if (isStill(timing)) {                                     // it runs already
        lockSound();
        // The port's own clock, not that of macOS's timing: the two may lie 1/400 apart (PortNow::is()), which the monitor's sound does not forgive
        _characters = _isFirmwares ? Sound::PortRate::of(_firmwares.rate) : Sound::PortRate { PortMode::of(timing, form).rate(), false };
        _isUp = true;
        if (!_isSounding) {
            soundAgain();
        }
        unlockSound();
        picture = _shown;
        picture.pixels = pixels(_drawn);
        return kIOReturnSuccess;
    }
    darken();
    if (_isFirmwares) {                                         // for good. The other port shows this picture, too, until it is ours: better black than old
        _flip.release();
        _isFirmwares = _isLitAnew = false;
        Compositor::Screen { _screen.pixels, _screen.width, _screen.height, _screen.rowBytes }.black();
    }
    _shown.width = timing.h.active;
    _shown.height = timing.v.active;
    _shown.rowBytes = 4 * ((timing.h.active + 15u) & ~15u);
    for (uint32_t i = 0; i < _count; i++) {
        Compositor::Screen { pixels(i), _shown.width, _shown.height, _shown.rowBytes }.black();
    }
    if (const IOReturn why = lightPages(timing, form, _addresses[0]); why != kIOReturnSuccess) {
        return why;
    }
    _judge.lit(timing, isOnly || _firmwares.is(timing), _firmwares.rate, _isScrambled, _world.microseconds());
    Log("port %u shows %u x %u at %u Hz", _place.number, _shown.width, _shown.height, PortMode::of(timing, form).rate());
    picture = _shown;
    picture.pixels = pixels(0);
    return kIOReturnSuccess;
}

/// The port is dark, and its pictures are as _shown says, the first one at `first`: lists, mode and signal
IOReturn BroadcomBCM2712HdmiPort::lightPages(const Timing &timing, Form form, uint64_t first)
{
    lockPort();                                                 // from here on, as the place in the row buffer is chosen by the other port's
    if (isLeaving()) {
        unlockPort();
        return kIOReturnNotReady;
    }
    if (const auto why = _flip.begin(_place.number, first, _addresses[1], _shown.width, _shown.height, _shown.rowBytes, _addresses[2]); why != PictureFlip<Unit>::Refusal::none) {
        unlockPort();
        Log("port %u: %s", _place.number, _flip.text(why));
        return kIOReturnDeviceError;
    }
    const PortMode mode = PortMode::of(timing, form);
    _switchings++;
    const auto end = PortRunner<World>(_world).light(_place, mode, _flip.place(_place.number, 0), _settings, _allowed.isTry());
    _pair->needs(_place.number, blockClock(mode.rate()));       // also if it failed: darken() comes next
    _characters = { mode.rate(), false };
    _isUp = end == PortRunner<World>::End::done;
    if (_isUp) {
        __c11_atomic_store(&_isMute, false, __ATOMIC_RELEASE);
        _flip.runs(_place.number);
        soundAgain();
    }
    _isLit = true;                                              // also if it stopped on the way: then darken() has something to do. With the lock, as leave() goes by these two
    _isScrambled = isScrambled(mode.rate());
    _isScrambled ? _search.ends() : _search.begins(_world.microseconds());      // of a plain signal nobody tells the monitor else
    unlockPort();
    forgetColours();
    _drawn = 0;
    _isWritten = true;
    const bool wasUnanswered = _isUnanswered;
    _isUnanswered = end == PortRunner<World>::End::clockUnanswered;
    if (end != PortRunner<World>::End::done) {
        if (!_isUnanswered || !wasUnanswered) {                 // this one comes again and again for as long as the firmware is silent
            Log("port %u does not show %u x %u: %s", _place.number, _shown.width, _shown.height, PortRunner<World>::text(end));
        }
        return _isUnanswered ? kIOReturnTimeout : end == PortRunner<World>::End::monitorSilent ? kIOReturnNotReady : kIOReturnDeviceError;
    }
    _lit = timing;
    _asks = 0;
    _said = kNoAnswer;
    _saysLeftAlone = false;
    _channels.lit();
    putColours();
    return kIOReturnSuccess;
}

/// By the monitor's own list, which has more than one rate for a size perhaps
bool BroadcomBCM2712HdmiPort::isTextMode(const Timing &timing) const
{
    return hasText() && !_isLeft && _firmwares.is(timing) && canShow(timing) && PictureList::isPossible(_address, timing.h.active, timing.v.active, _screen.rowBytes);
}

/// The kernel's screen is page 0 again, as it was at the start, with a list of ours. What the kernel has written since this was called before stays, also if nobody saw it; else the screen begins empty, and
/// so does what the kernel knows of it. As in the firmware's own mode the monitor is not asked what it makes of it
IOReturn BroadcomBCM2712HdmiPort::lightText(const Timing &timing)
{
    if (!isTextMode(timing)) {
        return kIOReturnUnsupported;
    }
    if (!_isLitAnew) {
        _firmware->beforePicture();                             // no picture of WindowServer's has ended the text perhaps, but another mode has made its memory black
    }
    darken();
    _isFirmwares = _isLitAnew = true;
    _shown = _screen;
    for (uint32_t i = _firmware->canTextWrite() ? 1 : 0; i < _count; i++) {
        const Compositor::Screen page { pixels(i), _shown.width, _shown.height, _shown.rowBytes };
        page.black();
    }
    if (const IOReturn why = lightPages(timing, kRGB8, _address); why != kIOReturnSuccess) {
        return why;
    }
    _firmwares.rate = PortMode::of(timing, kRGB8).rate();
    _firmware->textAgain();
    Log("port %u shows the kernel's text again, %u x %u at %u Hz", _place.number, _shown.width, _shown.height, _firmwares.rate);
    return kIOReturnSuccess;
}

/// Of the firmware's mode, which lightText() sets up anew
BroadcomBCM2712DisplayPort::Text BroadcomBCM2712HdmiPort::keepsText(const Timing *mode)
{
    _keepsText = showsText() && mode != nullptr;
    return !showsText() ? Text::none : _keepsText ? Text::kept : Text::stays;
}

/// The pair is locked
PortRunner<BroadcomBCM2712HdmiPort::World>::End BroadcomBCM2712HdmiPort::endSignal()
{
    _switchings++;
    _isUp = false;                                              // the first steps end the sound's packets, too
    auto end = PortRunner<World>::End::done;
    if (isHeld()) {                                             // light() was stopped before it let the port go, for want of the clock perhaps: nothing of the port itself may be touched
        _world.write(PortStep::kUnit, _place.unit(0x100), _world.read(PortStep::kUnit, _place.unit(0x100)) & ~(1u << 31));
    } else {
        end = PortRunner<World>(_world).darken(_place, _isScrambled);
    }
    _pair->needs(_place.number, 0);
    return end;
}

/// A port that had no monitor, as the firmware has left it: off and held, as after a pull, as endSignal() goes by that. One that is off already, or held, may have no clock, and nothing of it is read or written; its
/// hold bit is in a block that both ports share. Whether the firmware has set up the signal there, too, at 640 x 480, is not known: that is only compared, and said
void BroadcomBCM2712HdmiPort::switchOff()
{
    checkLock();
    if (!_wasEmpty || _isLit) {
        return;
    }
    if (!_flip.isOn(_place.number)) {
        _world.write(PortStep::kColours, 0x8, _world.read(PortStep::kColours, 0x8) | _place.hold());
        return;
    }
    if (!isHeld()) {
        Log("port %u: the firmware's settings for its signal are %s port %u's", _place.number, PortSettings::of(_world, _settings.rate).areSameAs(_settings) ? "the same as" : "other than", 1 - _place.number);
    }
    endSignal();
}

void BroadcomBCM2712HdmiPort::darken()
{
    if (!_isLit || _isLeft) {                                   // left: the port is not ours to switch off. The framebuffer has made the picture black before this
        return;
    }
    const bool isHeld = _pair->isMine();                        // holds()
    if (!isHeld) {
        lockPort();
    }
    const auto end = endSignal();
    _isLit = _isScrambled = false;
    if (!isHeld) {
        unlockPort();
    }
    if (_keepsText) {                                           // from here on as after lightText(): the kernel writes on in its screen, which nobody sees, and the firmware's list is nothing to go back to
        _keepsText = false;
        if (!_isLitAnew) {
            _flip.release();
        }
        _isLitAnew = true;
    }
    if (_isFirmwares) {                                         // the other monitor may show the same pictures, with our lists or the firmware's, and nobody draws there now
        for (uint32_t i = _isLitAnew && _firmware->canTextWrite() ? 1 : 0; i < _count; i++) {       // the kernel's text comes back with the light
            Compositor::Screen { pixels(i), _screen.width, _screen.height, _screen.rowBytes }.black();
        }
    }
    if (end != PortRunner<World>::End::done) {
        Log("port %u was not switched off: %s", _place.number, PortRunner<World>::text(end));
    }
    _judge.ends(_world.microseconds());
}

#pragma mark - Sound

void BroadcomBCM2712HdmiPort::askForSound()
{
    uint32_t sounds = 1;
    PE_parse_boot_argn("bcm2712-hdmi-sound", &sounds, sizeof(sounds));
    _maySound = sounds != 0;
}

/// For the monitor that is there now: at the start, before the port is registered, and with the pair's lock at each plugging. True if the port has become one with sound just now: BroadcomBCM2712Sound looks for the two
/// properties when it is registered. Its device stays when another monitor comes, and is silent there if that takes no sound
bool BroadcomBCM2712HdmiPort::offerSound()
{
    if (!_maySound) {
        return false;
    }
    _hasEars = _edid != nullptr && Sound::Monitor::of(static_cast<const uint8_t *>(_edid->getBytesNoCopy()), _edid->getLength()).plays(2, 48'000, 16);
    if (!_hasEars) {
        Log("port %u: %s", _place.number, _isOut ? "no monitor yet, so no sound" : "the monitor says nothing of sound");
    }
    if (!_hasEars || _hasSound) {
        return false;
    }
    setProperty(Sound::kPortNumber, _place.number, 32);
    setProperty(Sound::kPortEntrance, _world.maps[PortStep::kShared]->getPhysicalAddress() + Sound::SoundPort::entrance(_place.number), 64);
    _hasSound = true;
    return true;
}

IOReturn BroadcomBCM2712HdmiPort::callPlatformFunction(const OSSymbol *name, bool mayWait, void *a, void *b, void *c, void *d)
{
    if (_hasSound && name != nullptr && name->isEqualTo(Sound::kReady)) {
        if (!_pair->tryLock()) {
            return kIOReturnBusy;
        }
        const bool isTold = _isSounding && !_isLeft;
        if (a != nullptr) {
            *static_cast<uint32_t *>(a) = _lightings;
        }
        unlockPort();
        return isTold ? kIOReturnSuccess : kIOReturnNotReady;
    }
    if (!_hasSound || name == nullptr || !name->isEqualTo(Sound::kPlay)) {
        return super::callPlatformFunction(name, mayWait, a, b, c, d);
    }
    const uint32_t rate = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(a));
    if (rate != 0 && Sound::SoundPort::format(rate) == 0) {
        return kIOReturnUnsupported;
    }
    lockPort();
    IOReturn result = kIOReturnSuccess;
    if (_isSounding) {
        endSound();
    }
    _soundRate = rate;
    if (rate != 0) {
        result = beginSound();
        _soundRate = result == kIOReturnSuccess ? rate : 0;
    }
    unlockPort();
    return result;
}

/// With the lock. The first time all of it, after a change of mode the packets alone. In the dark, or if the monitor takes no sound, nothing yet: light() comes here
IOReturn BroadcomBCM2712HdmiPort::beginSound()
{
    if (_isLeft) {
        return kIOReturnNotReady;
    }
    if (!_isUp || !_hasEars) {
        return kIOReturnSuccess;
    }
    const auto clock = Sound::ClockPacket::of(_characters.hz, _characters.isSlow, _soundRate);
    const auto packet = Sound::SoundPacket::of(2, 0);
    const auto program = _isSounding ? Sound::SoundPort::again(clock, packet) : Sound::SoundPort::start(_place.number, _soundRate, clock, packet);
    if (program.count == 0) {
        return kIOReturnUnsupported;
    }
    const bool wasSounding = _isSounding;
    _isSounding = true;
    if (!wasSounding) {                                         // start() sets the sound up from its beginning. The end that was owed would come at the next lighting, with the channel running
        _isEndOwed = false;
    }
    const auto end = runSound(program);
    Log("port %u: sound at %u Hz%s, N %u, CTS %u: %s", _place.number, _soundRate, wasSounding ? " again" : "", clock.n, clock.cts, PortRunner<World>::text(end));
    if (end == PortRunner<World>::End::done) {
        return kIOReturnSuccess;
    }
    if (!wasSounding) {                                         // else its channel runs and only the packets are missing, until the next lighting: the end comes when the channel stands, by kPlay
        endSound();
    }
    return end == PortRunner<World>::End::gone ? kIOReturnNotReady : kIOReturnTimeout;
}

/// With the lock. A port that is dark is told at the next lighting; one that is somebody else's is not written to any more
void BroadcomBCM2712HdmiPort::endSound()
{
    _isSounding = false;
    _isEndOwed = !_isUp || _isLeft || runSound(Sound::SoundPort::stop(_place.number)) == PortRunner<World>::End::gone;
}

/// With the lock, when the port has been lit: first what it was not told in the dark, then the sound that is wanted
void BroadcomBCM2712HdmiPort::soundAgain()
{
    _lightings++;
    if (_isEndOwed && !_isLeft) {
        endSound();
    }
    if (_soundRate != 0) {
        beginSound();
    }
}

/// With the lock. Somebody else, the firmware perhaps, may switch the port off at any time, and watch() sees it up to a quarter of a second later: so the picture unit is asked before each word, and whether the port is held,
/// as then it may have no clock. Both can be read whatever the port does
PortRunner<BroadcomBCM2712HdmiPort::World>::End BroadcomBCM2712HdmiPort::runSound(const Sound::SoundPort &program)
{
    return PortRunner<World>(_world).play(program, [this] { return isSending() && !isHeld(); });
}

/// At the next picture's begin the unit takes it
void BroadcomBCM2712HdmiPort::wrote()
{
    if (_isLit && !_isLeft) {
        _flip.show(_drawn);
        _isWritten = true;
        putColours();
    }
}

#pragma mark - Colours

/// The mode has its own words again, or there is no mode
void BroadcomBCM2712HdmiPort::forgetColours()
{
    _range = Range::unknown;
    _hasOurColours = false;
    _areColoursDue = !_colours.changesNothing();
}

/// Refused is what the port's numbers do not hold in one of the two ranges, whichever the mode has, and everything at a port whose words are not as we know them
bool BroadcomBCM2712HdmiPort::setColours(const PictureColours &colours)
{
    PortColours words;
    if (!colours.words(false, words) || !colours.words(true, words) || ((_isLeft || _range == Range::other) && !colours.changesNothing())) {
        return false;
    }
    _colours = colours;
    _areColoursDue = true;
    putColours();
    return _range != Range::other || colours.changesNothing();
}

/// Puts _colours onto the port, if that is still to be done. Nobody waits here: if somebody is at one of the ports, which can take half a second, it is done with the next picture or the next look of the timer.
/// The first time the port's words are only read: unless they are, each of them, what we would have written for RGB in the full or the limited range, nothing of it is touched. So the firmware's mode can have a filter,
/// too, and a mode of another form of the colours cannot. Back to the picture's own colours means the words that were read. Without a filter nothing is read or written at all. Only the six words with the numbers are
/// written; a change is as quick as they are, and may show in one picture from some row on.
/// A port that is left keeps what it has: it is not ours any more
void BroadcomBCM2712HdmiPort::putColours()
{
    if (!_areColoursDue || !_isLit || _isLeft || _range == Range::other) {
        return;
    }
    const bool isPlain = _colours.changesNothing();
    if (isPlain && !_hasOurColours) {
        _areColoursDue = false;
        return;
    }
    if (isLeaving() || !_pair->tryLock()) {
        return;
    }
    if (isHeld()) {
        _pair->unlock();
        return;
    }
    const uint16_t base = _place.matrix(0x100);
    if (_range == Range::unknown) {
        for (uint32_t i = 0; i < ColoursNow::kWords; i++) {
            _foundColours.words[i] = _world.read(PortStep::kColours, base + ColoursNow::offset(i));
        }
        const uint32_t full = _foundColours.other(false), limited = _foundColours.other(true);
        _range = full == ColoursNow::kWords ? Range::full : limited == ColoursNow::kWords ? Range::limited : Range::other;
        if (_range == Range::other) {
            const uint32_t i = full > limited ? full : limited;
            Log("port %u: its colours are not as we know them, +0x%x is 0x%x: no filter in this mode", _place.number, base + ColoursNow::offset(i), _foundColours.words[i]);
        } else {
            Log("port %u: its colours have the %s range, and can be changed", _place.number, _range == Range::full ? "full" : "limited");
        }
    }
    PortColours words;
    if (_range != Range::other && _colours.words(_range == Range::limited, words)) {
        for (uint32_t i = 1; i <= 6; i++) {
            _world.write(PortStep::kColours, base + ColoursNow::offset(i), isPlain ? _foundColours.words[i] : ColoursNow::word(words, i));
        }
        _hasOurColours = !isPlain;
    }
    _areColoursDue = false;
    _pair->unlock();
}

/// Waits until the picture before is not read any more. If the unit stands, the swap goes on all the same, and may tear: nothing here depends on it
bool BroadcomBCM2712HdmiPort::turn(Picture &picture)
{
    if (_isBack) {
        _isBack = false;
        picture = _shown;
        picture.pixels = pixels(_drawn);
        picture.isOther = true;
        return true;
    }
    if (!_isLit || _isLeft) {
        return false;
    }
    if (!_isWritten) {                                          // the framebuffer has thrown away what it drew
        _flip.waitForList([] { IOSleep(1); });
        return false;
    }
    uint32_t next = (_drawn + _count - 1) % _count;             // the one that was shown before the last lacks least
    for (unsigned milliseconds = 0; !isFree(next) && milliseconds < 200; milliseconds++) {
        IOSleep(1);
    }
    _drawn = next;
    _isWritten = false;
    picture = _shown;
    picture.pixels = pixels(_drawn);
    return true;
}

/// Whether some picture is read no more, and which
bool BroadcomBCM2712HdmiPort::isFree(uint32_t &next)
{
    for (uint32_t back = 1; back < _count; back++) {
        const uint32_t n = (_drawn + _count - back) % _count;
        if (_flip.isFree(n)) {
            next = n;
            return true;
        }
    }
    return false;
}

bool BroadcomBCM2712HdmiPort::mayTurn()
{
    uint32_t next;
    return _isBack || !_isLit || _isLeft || (_isWritten ? isFree(next) : !_flip.hasPointer() || _flip.hasFreeList());
}

/// Somebody else at our lists or at the port, the firmware after a plugging perhaps.
///   In the firmware's mode, as it left it: its own list again, with what is shown now in its picture, and it stays so.
///   In a mode of ours there is no list of the firmware's to go back to. The first time the port is set up anew, whole, with the firmware's mode; a second time nobody fights over it, and it is left as it is.
///   A port that is off is left, too: it may have no clock, and then the next word read from it would hang the bus. For macOS the monitor is gone.
BroadcomBCM2712DisplayPort::Shown BroadcomBCM2712HdmiPort::watch()
{
    using Change = PictureFlip<Unit>::Change;
    if (_hasLists) {                                            // a quarter of a second later
        _flip.clear();
        _hasLists = false;
        return Shown::right;
    }
    if (__c11_atomic_load(&_isLeaving, __ATOMIC_ACQUIRE)) {      // a dark port is right then, and nothing is lit anew
        return Shown::right;
    }
    if (!_pair->tryLock()) {                                    // the other port is being switched, and its list may be half there: in a quarter of a second
        return Shown::right;
    }
    const Change change = _isLit && (_isWritten || _flip.hasPointer()) && !_isLeft ? _flip.watch() : Change::none;      // a page that was thrown away may wait for long while others are shown
    Shown shown = Shown::right;
    if (change == Change::none) {
        askMonitor();
        shown = judge();
    }
    _pair->unlock();
    if (change == Change::none) {
        putColours();
        return shown;
    }
    const char *why = _flip.text(change);
    lockSound();                                                // no step of the sound's is on its way then, and none comes after it
    _isGone = !isSending();
    if (_isFirmwares && !_isAlone && !_isLitAnew) {
        if (_drawn != 0) {
            Compositor::Screen { pixels(0), _screen.width, _screen.height, _screen.rowBytes }.copyFrom(pixels(_drawn));
            _drawn = 0;
        }
        _flip.letGo();
        _isBack = _hasLists = _isLeft = true;
        Log("port %u: the firmware's picture and mode until the next start: %s", _place.number, why);
    } else if (_isGone || _wasOther) {
        _flip.leaveWith(_drawn);                                // the framebuffer draws there from now on, and WindowServer may have its own picture back
        _isLeft = true;
        _isGone = _isGone || _isAlone || _isLitAnew;            // it may show the firmware's memory again: better no screen for macOS than one that nobody sees
        Log("port %u is left as it is: %s", _place.number, why);
    } else {
        _wasOther = true;
        Log("port %u: set up anew with the firmware's mode: %s", _place.number, why);
    }
    unlockSound();
    setProperty("Somebody Else", why);
    if (_isLeft && !_isGone) {                                  // its mode is not known any more: the clock has to be enough for each
        lockPort();
        _pair->needs(_place.number, blockClock(kMostRate));
        unlockPort();
    }
    if (_isLeft && !_isGone) {                                  // the mode runs on, so macOS need not hear of it
        return Shown::right;
    }
    IOLockLock(_lock);
    if (_isTrial) {
        _trial.end();
    }
    _changes++;
    IOLockUnlock(_lock);
    if (_isTrial) {
        setProperty("Mode on Trial", kOSBooleanFalse);
    }
    tell(kPlugChanged);
    return Shown::right;
}

/// While a mode is on trial, once a second: what the monitor makes of the signal. In the log only the first five times, a second apart; the registry always has the last
void BroadcomBCM2712HdmiPort::askMonitor()
{
    if (!_isLit || _isLeft || !_isTrial) {
        return;
    }
    IOLockLock(_lock);
    const bool isOnTrial = _trial.isOnTrial();                  // not once it is kept: each time takes the gate for some milliseconds
    IOLockUnlock(_lock);
    if (!isOnTrial || _asks++ % 4 != 3) {
        return;
    }
    uint32_t state = 0, errors[3] = { ~0u, ~0u, ~0u };
    const char *why = _world.askMonitor(state, errors);
    char text[120];
    if (why != nullptr) {
        snprintf(text, sizeof(text), "%s, state 0x%x", why, state);
    } else {
        snprintf(text, sizeof(text), "%s clock, channels %u%u%u, %s, told %u, errors %d %d %d", (state & 1) != 0 ? "has a" : "no", state >> 1 & 1, state >> 2 & 1, state >> 3 & 1,
                 (state >> 8 & 1) != 0 ? "scrambled" : "not scrambled", state >> 9 & 3, static_cast<int>(errors[0]), static_cast<int>(errors[1]), static_cast<int>(errors[2]));
    }
    setProperty("Monitor Says", text);
    if (_asks <= 20) {
        Log("port %u: the monitor says: %s", _place.number, text);
    }
}

/// Not for a port with only pictures of its own: the kernel's text is at HDMI 0 then, and stays there, where a panic is seen
void BroadcomBCM2712HdmiPort::endConsole()
{
    if (hasText()) {
        _firmware->beforePicture();
    }
}
