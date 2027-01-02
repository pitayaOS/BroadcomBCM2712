//
//  BroadcomBCM2712Display.cpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Which of these methods Apple's class calls during a swap, and in which order, is taken from the machine code of IOMobileGraphicsFamily in the Kernel Debug Kits for macOS 26.5 and 27.3.1.
//

#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <sys/proc.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/debug.h>
#include <kern/thread_call.h>
#include <libkern/OSKextLib.h>
#include <ptrauth.h>
#include "BoardFacts.hpp"
#include "BroadcomBCM2712Display.hpp"
#include "DisplayNumbers.hpp"
#include "LayerHooks.hpp"
#include "MemoryType.hpp"

/// Where the kernel sees physical memory, write-back. Apple exports it in com.apple.kpi.private, which only Apple's kexts may name; a kernel built for the Pi can have it in com.apple.kpi.unsupported.
/// So it may be missing: then there is no cached view
extern "C" vm_offset_t ml_static_ptovirt(vm_offset_t physical) __attribute__((weak_import));

/// Not OSKextSymbolIsResolved(): that says yes always. It compares with what gOSKextUnresolved contains, but kmutil leads a missing symbol to gOSKextUnresolved itself
/// (seen in a collection that it made), and on arm64e the address of a function is signed besides
static bool kernelOffersCachedView()
{
    const void *at = ptrauth_strip(reinterpret_cast<const void *>(&ml_static_ptovirt), ptrauth_key_function_pointer);
    return at != static_cast<const void *>(&gOSKextUnresolved) && at != gOSKextUnresolved;
}

#define super IOMobileFramebufferLegacy
OSDefineMetaClassAndStructors(BroadcomBCM2712Display, IOMobileFramebufferLegacy)

/// Port 0's lines name no port: tests look for them so
#define Log(format, ...) IOLog("BroadcomBCM2712Display: %s" format "\n", _kind.number == 1 ? "port 1: " : "", ##__VA_ARGS__)

/// The start and its end, dark and awake: what a person or a test program looks for, by the display's number
#define LogLife(format, ...) IOLog("BroadcomBCM2712Display: display %u: " format "\n", _kind.number, ##__VA_ARGS__)

static_assert(frame::kGeneralError == uint32_t(kIOReturnError));
static_assert(frame::kBadArgument == uint32_t(kIOReturnBadArgument));
static_assert(frame::kUnsupported == uint32_t(kIOReturnUnsupported));
static_assert(frame::kNoMonitor == uint32_t(kIOReturnNotAttached));
static_assert(frame::kModeRefused == uint32_t(kIOReturnIOError));
static_assert(frame::kStopped == uint32_t(kIOReturnOffline));
static_assert(frame::kNoDots == uint32_t(kIOReturnNotFound));
static_assert(Display::Monitor::kMostModes < frame::kColourNumber);

namespace places = frame::apple::display;               // in Apple's class
namespace swaps = frame::apple::swap;                   // in a request of WindowServer's
using swapparts::apple;
using swapparts::part;
using swapparts::PictureKind;

namespace {

/// What a swap brings for this layer, or null
IOSurface *surfaceOf(const IOMFBSwapIORequest *request, unsigned layer) { return static_cast<IOSurface *>(swaps::Surface::read(request, layer)); }

/// The size of a surface, which Apple's methods give in 64 bits: none that is mapped comes near 32
struct Extent {
    uint32_t width, height, rowBytes;
    explicit Extent(const IOSurface *surface)
        : width(static_cast<uint32_t>(surface->getWidth())), height(static_cast<uint32_t>(surface->getHeight())), rowBytes(static_cast<uint32_t>(surface->getBytesPerRow())) { }
};

constexpr uint32_t kAgainMilliseconds = 200;            // after it, until macOS has switched off the display whose monitor went (PortState::restOver())
constexpr uint32_t kRestMilliseconds = 1000;            // between a monitor that went and one that comes: without it macOS misses that anything happened
constexpr uint32_t kMostPixels = 4096 * 2160;           // of one picture
constexpr unsigned kMostWaits = 5;                      // a monitor that wakes may not take at once what it is told before a fast mode: so many seconds
constexpr unsigned kMostWaitsOfKnown = 15;              // for a mode that it has shown before; those after the first five are two seconds apart
constexpr const char *kSleepAction = "IOPlatformSleepAction", *kWakeAction = "IOPlatformWakeAction";        // XNU's names (IOPlatformExpert.h)
constexpr uint32_t kSleepPlace = 1000;                  // among the services that have such a thing to do. The watchdog's is the highest there is: it is the last before a sleep and the first after it
constexpr unsigned kMostRetries = 3;                    // all of a monitor's modes have failed: so often they are tried once more

uint64_t microseconds(uint64_t absolute)
{
    uint64_t result;
    absolutetime_to_nanoseconds(absolute, &result);
    return result / 1000;
}

/// Throws these rows of the picture's cached view out of all caches. By address, so that it counts for all cores. First whatever this core has written uncached must have arrived in memory: a line that is read
/// again too early, by speculation, would have what was there before
void forget(const Compositor::Image &picture, Compositor::Strip rows)
{
    asm volatile("dsb sy" : : : "memory");
    picture.eachRun(rows.first, rows.last, [](const uint8_t *from, uint64_t size) {
        for (uint64_t at = reinterpret_cast<uint64_t>(from) & ~63ull, end = reinterpret_cast<uint64_t>(from) + size; at < end; at += 64) {
            asm volatile("dc civac, %0" : : "r"(at) : "memory");
        }
    });
    asm volatile("dsb sy" : : : "memory");
}

/// Only an event source may open and close the gate of its work loop. Never made: it is there for its right to do so
struct Gate : IOInterruptEventSource {
    static void open(IOInterruptEventSource *source) { (source->*&Gate::openGate)(); }
    static void close(IOInterruptEventSource *source) { (source->*&Gate::closeGate)(); }
};

}  // namespace

#pragma mark - Beginning and end of a display

bool BroadcomBCM2712Display::start(IOService *provider)
{
    _port = OSDynamicCast(BroadcomBCM2712DisplayPort, provider);
    if (_port == nullptr) {
        IOLog("BroadcomBCM2712Display: did not start: the provider is not an output\n");
        return false;
    }
    _kind = _port->kind();
    _withoutDesktop = Display::isRecovery() ? "macOS Recovery" : Display::isAfterInstalling() ? "this start, which ends an installation," : nullptr;
    const char *failed = nullptr;
    if (!readArguments()) {
        failed = "no memory";
    } else if (!publishLimits()) {
        failed = "its properties cannot be written";
    } else if (!addEventSources()) {
        failed = "the work loop took no event source";
    }
    if (failed == nullptr) {
        prepareStraight();
        prepareFill();
        _port->listen(_events);
        setProperty(kSleepAction, kSleepPlace, 32);     // the kernel looks for them when this service is registered
        setProperty(kWakeAction, kSleepPlace, 32);
        if (!super::start(provider)) {
            failed = "Apple's class did not start";
        }
    }
    if (failed != nullptr) {
        ignorePort();
        LogLife("did not start: %s", failed);
        _port->displayHasStarted();                     // the other port's display is none the worse for it
        return false;
    }

    // Whatever has changed so far, this look sees it. Nobody has been told of a monitor before
    uint64_t size = 0;
    withGate([&] {
        _isLive = true;
        look();
        size = places::Size::read(this);
    });
    LogLife("started, %u x %u", static_cast<uint32_t>(size), static_cast<uint32_t>(size >> 32));
    _port->displayHasStarted();
    return true;
}

/// What the boot arguments say, and the numbers in the registry. False: no memory for them
bool BroadcomBCM2712Display::readArguments()
{
    uint32_t all = 0;
    PE_parse_boot_argn("bcm2712-log", &all, sizeof(all));
    _logsAll = all != 0;
    _kernel.start(this);
    _wanted.start(_kernel);
    _onScreen.start(_kernel);
    _inOthers.start(_kernel);
    _pointerRead.start(_kernel);
    _painter.display = this;
    _course.start(_kernel, _next, _beat, _painter);
    _firstSwaps.start(_logsAll);
    _teller = thread_call_allocate(&BroadcomBCM2712Display::tellOfFirstSwaps, this);        // refused: whoever takes the swap writes the line
    _painting.start(_kind.hasConsole);
    setRate(0);
    static const char *const names[kNumbers] = { "Swaps", "Copies of the Whole Picture", "Copies of What Changed", "Copies of Nothing", "Pixels That Changed", "Whole Picture (us)", "What Changed (us)",
        "Checks of the Cached View", "Pixels That Differed There", "Memory Type of the Picture",
        "Checks (us)", "Longest Whole Picture (us)", "Longest What Changed (us)", "Longest Check (us)", "Pictures With a Cached View", "Pictures Without a Cached View", "Pages Below 1 GB in Cached Views",
        "Dark Changes", "Plugs", "Mode Changes", "Modes Refused", "Swaps While Dark", "Empty Swaps While Lit", "Swaps of Another Size", "Swaps That the Class Dropped", "Swaps With Another Layer", "Pictures of a Format Not Known", "Moves of the Pointer Alone",
        "Pictures Given After the Port's Own" };
    static_assert(kNumbers == 29, "one name each");
    for (unsigned i = 0; i < kNumbers; i++) {
        if (_kind.isAsBefore && ((i >= kDarkChanges && i < kDroppedSwaps) || (i == kPointerMoves && !_port->hasPointer()))) {
            continue;                                   // about plugs, modes and the dark, which that screen has never told
        }
        _numbers[i] = OSNumber::withNumber(0ull, 64);
        if (_numbers[i] == nullptr) {
            return false;
        }
        setProperty(names[i], _numbers[i]);
    }
    uint32_t cached = 1;
    PE_parse_boot_argn("bcm2712-display-cached", &cached, sizeof(cached));
    uint32_t most = 0;
    PE_parse_boot_argn("maxmem", &most, sizeof(most));
    const char *line = PE_boot_args();
    const bool isKnown = _physical.setKernels(line != nullptr ? reinterpret_cast<const uint8_t *>(line) - Display::PhysicalMemory::kLineAt : nullptr, most);
    _readsCached = cached != 0 && kernelOffersCachedView() && isKnown;
    if (!isKnown) {
        Log("the boot arguments do not say where the kernel's memory is: pictures are read as they are mapped");
    }
    if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane); chosen != nullptr) {
        auto *low = OSDynamicCast(OSData, chosen->getProperty("low-memory"));
        _physical.setLow(low != nullptr ? static_cast<const uint8_t *>(low->getBytesNoCopy()) : nullptr, low != nullptr ? low->getLength() : 0);
        chosen->release();
    }
    setProperty("Compares Through the Caches", _readsCached);
    uint32_t follows = 0;
    PE_parse_boot_argn("bcm2712-display-refresh", &follows, sizeof(follows));
    _tellsTimes = follows == 1;
    swapReport.setTimesAreTrue(_tellsTimes);            // before Apple's class starts, as they are true ones only if the port is followed
    if (_tellsTimes) {
        publishWay(_reportsGivenUp, "Swap Reports Given Up");
        publishWay(_reportsLost, "Swap Reports Not Delivered");
    }
    const uint32_t queues = _port->ways().queue;
    _queues = queues != 0;
    _copiesItself = queues >= 2;
    _opens = queues == 3;
    _followsPort = _tellsTimes || _queues;
    uint32_t pace = 0;
    PE_parse_boot_argn("bcm2712-display-pace", &pace, sizeof(pace));
    if (pace == 1 || pace == 2) {
        _paceData = OSData::withCapacity(Display::SwapPace::kBytes);
        if (_paceData != nullptr && _paceData->appendBytes(nullptr, Display::SwapPace::kBytes)) {          // null: zeros. It never grows, so its bytes stay where they are
            _pace.use(const_cast<void *>(_paceData->getBytesNoCopy()), pace == 2 && !_queues);
            setProperty("Pace", _paceData);
        }
    }
    if (_logsAll) {
        Log("pictures are compared %s",
            _readsCached ? "through the kernel's cached view" : cached == 0 ? "as they are mapped, as asked" : "as they are mapped: this kernel does not offer its cached view");
    }
    return true;
}

void BroadcomBCM2712Display::stop(IOService *provider)
{
    ignorePort();
    super::stop(provider);
}

void BroadcomBCM2712Display::free()
{
    for (OSNumber *&number : _numbers) {
        OSSafeReleaseNULL(number);
    }
    for (OSNumber *&number : _ways) {
        OSSafeReleaseNULL(number);
    }
    OSSafeReleaseNULL(_reportsGivenUp);
    OSSafeReleaseNULL(_reportsLost);
    OSSafeReleaseNULL(_unfinished);
    OSSafeReleaseNULL(_drawnIn);
    OSSafeReleaseNULL(_stillRead);
    forgetPictures();
    forgetOthers();
    holdNothing();
    OSSafeReleaseNULL(_filled);
    OSSafeReleaseNULL(_fillMost);
    OSSafeReleaseNULL(_fillForgotten);
    OSSafeReleaseNULL(_paceData);
    if (_teller != nullptr) {
        thread_call_free(_teller);                      // not pending: it would hold us
        _teller = nullptr;
    }
    super::free();
}

/// Apple's class has its work loop since init()
bool BroadcomBCM2712Display::addEventSources()
{
    _events = IOInterruptEventSource::interruptEventSource(this, &BroadcomBCM2712Display::portHasTold);
    _rest = IOTimerEventSource::timerEventSource(this, &BroadcomBCM2712Display::restIsOver);
    if (_events == nullptr || _rest == nullptr || getWorkLoop()->addEventSource(_events) != kIOReturnSuccess || getWorkLoop()->addEventSource(_rest) != kIOReturnSuccess) {
        return false;
    }
    _afterSleep = IOTimerEventSource::timerEventSource(this, &BroadcomBCM2712Display::sleepIsOver);
    if (_afterSleep == nullptr || getWorkLoop()->addEventSource(_afterSleep) != kIOReturnSuccess) {
        OSSafeReleaseNULL(_afterSleep);                 // then the picture comes back with any wake
    }
    _end = IOTimerEventSource::timerEventSource(this, &BroadcomBCM2712Display::refreshIsDue);
    if (_end == nullptr || getWorkLoop()->addEventSource(_end) != kIOReturnSuccess) {
        OSSafeReleaseNULL(_end);                        // without a queue it is only for a swap that is too early
        if (_queues) {
            _queues = false;
            Log("each swap is waited for: no timer");
        }
    }
    _copiesItself = _copiesItself && _queues;
    if (_copiesItself) {
        _begin = IOInterruptEventSource::interruptEventSource(this, &BroadcomBCM2712Display::swapHasCome);
        if (_begin == nullptr || getWorkLoop()->addEventSource(_begin) != kIOReturnSuccess) {
            OSSafeReleaseNULL(_begin);
            _copiesItself = false;
            Log("pictures are copied by whoever brings them: no event source");
        }
    }
    _opens = _opens && _copiesItself;
    if (_port->isWatched()) {                           // without it all goes on as before, only unwatched
        _watch = IOTimerEventSource::timerEventSource(this, &BroadcomBCM2712Display::watchPort);
        if (_watch == nullptr || getWorkLoop()->addEventSource(_watch) != kIOReturnSuccess) {
            OSSafeReleaseNULL(_watch);
            Log("nobody watches the port: no timer");
        } else {
            _watch->setTimeoutMS(kWatchMilliseconds);
        }
    }
    return true;
}

/// The end, or a start that has failed
void BroadcomBCM2712Display::ignorePort()
{
    if (_port != nullptr) {
        _port->listen(nullptr);
        getWorkLoop()->runAction(&BroadcomBCM2712Display::letGo, this);
    }
    if (_events != nullptr) {
        getWorkLoop()->removeEventSource(_events);
    }
    if (_rest != nullptr) {
        _rest->cancelTimeout();
        getWorkLoop()->removeEventSource(_rest);
    }
    if (_watch != nullptr) {
        _watch->cancelTimeout();
        getWorkLoop()->removeEventSource(_watch);
    }
    if (_afterSleep != nullptr) {
        _afterSleep->cancelTimeout();
        getWorkLoop()->removeEventSource(_afterSleep);
    }
    if (_end != nullptr) {
        _end->cancelTimeout();
        getWorkLoop()->removeEventSource(_end);
    }
    if (_begin != nullptr) {
        getWorkLoop()->removeEventSource(_begin);
    }
    if (_teller != nullptr && thread_call_cancel(_teller)) {
        writeFirstSwaps();
        release();                                      // for it
    }
    OSSafeReleaseNULL(_begin);
    OSSafeReleaseNULL(_afterSleep);
    OSSafeReleaseNULL(_end);
    OSSafeReleaseNULL(_events);
    OSSafeReleaseNULL(_rest);
    OSSafeReleaseNULL(_watch);
}

/// With the gate closed: the signal off and the pictures given back. A call that comes later must not reach the port or the timer, which are not there any more
IOReturn BroadcomBCM2712Display::letGo(OSObject *owner, void *, void *, void *, void *)
{
    auto *that = static_cast<BroadcomBCM2712Display *>(owner);
    while (that->_isCopying || that->_waiting != 0) {   // also until all others are out that have slept on this gate: it goes soon, and _begin with it
        if (!that->_isCopying) {
            that->gate()->commandSleep(&that->_waiting, THREAD_UNINT);
        } else {
            that->waitForCopy();
        }
    }
    that->leaveStraight(100);                           // WindowServer gets its picture back, so the port must not go on reading it
    that->endSwaps();
    that->_opens = false;
    that->_copiesItself = false;
    that->_queues = false;                              // the timer goes: from now on each swap is waited for, and those that are queued yet
    that->_showsStraight = false;                       // so they are copied
    that->swap_begin_gated();
    if (swapparts::firstOf(that) != nullptr) {
        that->clear_up_swap_queue_gated();              // too early yet, and nobody will come for them
    }
    if (that->_state.lit) {
        that->_port->darken();
    }
    that->forgetPictures();
    that->endStraight(100, true);
    that->_state = { };
    that->_isStopped = true;
    that->_isLive = false;
    return kIOReturnSuccess;
}

#pragma mark - Properties

/// What user space reads once, when it first sees the display, monitor or not. So it is there before Apple's class registers the display, and is never taken away. DisplayProperties.h has what is in it
bool BroadcomBCM2712Display::publishLimits()
{
#ifndef LOOK_AT_PIECES
    PE_parse_boot_argn("bcm2712-display-films", &_filmWay, sizeof(_filmWay));
    _filmWay = _filmWay <= 2 ? _filmWay : 0;
    _takesFilms = _filmWay == 1;                        // WindowServer would hand us a film's pictures as they are, and we show them black
#else
    _takesFilms = true;
#endif
    if (!_kind.isAsBefore) {
        setProperty("Port", _kind.number, 32);
        setProperty("Dark", false);
    }
    return displayPropertiesPrepare(this, place(), { 4096, 4096, kMostPixels, _takesFilms });
}

DisplayPlace BroadcomBCM2712Display::place() const
{
    return { .number = _kind.number, .isMain = !_kind.isSecond, .isFirmwareScreen = _kind.isAsBefore, .uuid = frame::kDisplayUUID[_kind.number] };
}

DisplayMode BroadcomBCM2712Display::describe(unsigned mode) const
{
    const Display::Timing &t = _monitor.modes[mode].timing;
    return { frame::numberOfMode(mode), { t.h.active, t.h.front, t.h.sync, t.h.back, t.h.isPositive }, { t.v.active, t.v.front, t.v.sync, t.v.back, t.v.isPositive }, t.clock, t.rate, _monitor.modes[mode].isPreferred };
}

/// False if there is no memory for it: then nothing of the monitor is there, and macOS is not told of it. What tells it is hotPlug_notify() alone, also in 27.3.1: why no messageClients(), see Documents/BroadcomBCM2712Display.md
bool BroadcomBCM2712Display::publishMonitor()
{
    DisplayMonitor monitor = {};
    const Display::Monitor::Size size = _monitor.sizeToTell(_withoutDesktop != nullptr, _kind.isAsBefore, _kind.loadersScale);
    monitor.hasEDID = _monitor.hasEDID;
    if (_monitor.hasEDID) {
        monitor.maker = _monitor.maker;
        static_assert(sizeof(monitor.makerLetters) == sizeof(_monitor.makerLetters) && sizeof(monitor.name) == sizeof(_monitor.name) && sizeof(monitor.serialText) == sizeof(_monitor.serialText));
        memcpy(monitor.makerLetters, _monitor.makerLetters, sizeof(monitor.makerLetters));
        memcpy(monitor.name, _monitor.name, sizeof(monitor.name));
        memcpy(monitor.serialText, _monitor.serialText, sizeof(monitor.serialText));
        monitor.product = _monitor.product;
        monitor.serial = _monitor.serial;
        monitor.week = _monitor.week;
        monitor.year = _monitor.year;
        monitor.isModelYear = _monitor.isModelYear;
        monitor.widthCm = size.widthCm;
        monitor.heightCm = size.heightCm;
    }
    monitor.colorID = frame::kColourNumber;
    monitor.modeCount = _monitor.modeCount;
    for (unsigned i = 0; i < _monitor.modeCount; i++) {
        _described[i] = describe(i);
    }
    monitor.modes = _described;
    if (!displayPropertiesSetMonitor(this, place(), monitor, &_widthCm)) {
        return false;
    }
    if (size.widthCm != _monitor.widthCm) {
        Log("%s is not told the monitor's size, or its first page would be enlarged", _withoutDesktop);
    } else if (_kind.loadersScale == 2 && _monitor.widthCm != 0 && _monitor.sizeToTell(_withoutDesktop != nullptr, _kind.isAsBefore, 1).widthCm == 0) {
        Log("%s is told the monitor's size: the loader's picture is drawn at twice the size, and so is the first page", _withoutDesktop);
    }
    return true;
}

/// The mode that is set. False: the registry took nothing of it, and Apple's class has the size as it was
bool BroadcomBCM2712Display::writeSetMode()
{
    const DisplayMode mode = describe(currentMode());
    if (!displayPropertiesSetMode(this, mode)) {
        return false;
    }
    _apple.setSize(mode.h.active, mode.v.active, _widthCm);
    setRate(mode.rate);
    return true;
}

/// Pictures a second with 16 bits after the point; as at 60 Hz if nobody knows
void BroadcomBCM2712Display::setRate(uint32_t rate)
{
    _pictureTime = Display::pictureTime(rate);
    uint64_t second;
    nanoseconds_to_absolutetime(1'000'000'000, &second);
    _period = swapparts::periodOf(second, rate >> 16 != 0 ? rate : 60 << 16, 1 << 16);
}

void BroadcomBCM2712Display::unpublish()
{
    displayPropertiesClearMonitor(this);
    _apple.setSize(0, 0, 0);
}

#pragma mark - The port

void BroadcomBCM2712Display::portHasTold(OSObject *owner, IOInterruptEventSource *, int)
{
    auto *that = static_cast<BroadcomBCM2712Display *>(owner);
    const uint32_t events = that->_port->takeEvents();
    if ((events & BroadcomBCM2712DisplayPort::kAwake) != 0) {
        that->machineRuns();
    }
    if ((events & BroadcomBCM2712DisplayPort::kPlugChanged) != 0) {
        that->look();
    }
}

void BroadcomBCM2712Display::restIsOver(OSObject *owner, IOTimerEventSource *)
{
    static_cast<BroadcomBCM2712Display *>(owner)->hasRested();
}

void BroadcomBCM2712Display::hasRested()
{
    waitForCopy();
    if (!_state.restOver()) {
        _rest->setTimeoutMS(kAgainMilliseconds);
        return;
    }
    if (_state.awaitsDark) {
        _state.awaitsDark = false;
        Log("macOS has not switched the display off since its monitor went: the next one is told all the same");
    }
    look();
}

/// Until the port has let go
void BroadcomBCM2712Display::watchPort(OSObject *owner, IOTimerEventSource *timer)
{
    auto *that = static_cast<BroadcomBCM2712Display *>(owner);
    that->waitForCopy();                                // the port is promised that it is never looked at between turn() and wrote()
    using Shown = BroadcomBCM2712DisplayPort::Shown;
    const Shown shown = that->_port->watch();
    that->offerText();                                  // the port may have been left just now
    if (that->_state.isWaiting && that->wantedPicture() != nullptr) {
        that->run(that->_state.firstPicture());
    } else if (that->_state.isPutOff ? now() >= that->_anewAt : shown != Shown::right && (that->_state.lit || that->_state.isAsked) && that->_state.plugged) {
        if (that->_state.isPutOff && that->_waits >= kMostWaits && that->_port->isMute()) {      // it is off, so this says nothing of the mode. Whenever it answers it has all its tries
            that->_waits = kMostWaits;
            that->_anewAt = now() + 2000ull * kRestMilliseconds;
        } else {
            shown == Shown::refused ? that->lightHasFailed(false) : that->run(that->_state.again());
        }
    }
    that->sweepStraight();
    if ((that->_isLayered || that->_isStraight) && !that->_port->hasPointer()) {        // the port has gone back to one picture, which it gave what was drawn last; the pointer was not in that, nor what was shown straight
        that->_isLayered = false;
        if (that->_state.lit) {
            that->show(true);
        }
    } else if (that->_isLayered && that->_state.lit && that->_port->isPointerMisplaced() && that->_port->mayTurn()) {
        that->show(true);
    }
    that->missGPU();
    if (that->_port->isWatched() || that->sweepStraight()) {             // the second: of a port that is left as it is WindowServer's picture has yet to be let go
        timer->setTimeoutMS(kWatchMilliseconds);
    }
}

void BroadcomBCM2712Display::count(Shown which)
{
    if (_numbers[which] != nullptr) {                   // else nobody is shown it
        _numbers[which]->addValue(1);
    }
}

/// Is there a monitor, and another one than before? Its modes are listed once for each plugging, so that one that failed stays off the list
void BroadcomBCM2712Display::look()
{
    waitForCopy();
    if (!_isLive) {                                     // not before Apple's class has started: then the start itself looks. Nor after the end
        return;
    }
    _port->copyPlug(_newPlug);
    const bool isAnother = _newPlug.isIn && (!_plug.isIn || !_newPlug.isSameAs(_plug));
    _plug = _newPlug;
    if (!_plug.isIn) {
        _monitor.modeCount = 0;
    } else if (isAnother) {
        _pluggings++;
        _retries = _waits = 0;
        count(kPlugs);
        listModes();
    }
    if (_plug.isIn && _monitor.modeCount == 0) {
        _port->giveUp(_plug.count);
    }
    // Whoever ends the wait for the first picture is watchPort()
    const bool hasText = _state.isAsked ? textMode() != Display::Monitor::kMostModes : _watch != nullptr && _monitor.modeCount != 0 && _painting.isTextThere() && _port->wouldEndText(_monitor.modes[0].timing);
    const bool wasWaiting = _state.isWaiting;
    run(_state.look(_pluggings, _monitor.modeCount != 0 ? Display::modeNumber(Display::kRGB8, frame::numberOfMode(0)) : 0, hasText));
    if (_state.isWaiting && !wasWaiting) {
        Log("the kernel's text stays on the screen until macOS's first picture");
    }
    offerText();
}

/// What the monitor and the port can both do. The colour is always RGB with 8 bits so far, so a mode that only fits through the cable in another form is not offered
void BroadcomBCM2712Display::listModes()
{
    if (_plug.isFixed) {
        _monitor.modeCount = 0;
        if (_port->canShow(_plug.fixed)) {
            _monitor.readFixed(_plug.fixed, _plug.edid, _plug.size());
        }
        return;
    }
    Display::Limits limits = _port->limits();
    limits.forms &= Display::kRGB8;
    _monitor.read(_plug.edid, _plug.size(), limits, [this](const Display::Timing &timing) {
        return static_cast<uint32_t>(timing.h.active) * timing.v.active <= kMostPixels && _port->canShow(timing);
    });
}

/// Its place in the list. 0 if there is no monitor
uint32_t BroadcomBCM2712Display::currentMode() const
{
    uint32_t index = 0;
    frame::findMode(Display::timingOf(_state.mode), Display::Monitor::kMostModes, &index);
    return index;
}

/// The steps that PortState has decided on. With the gate closed
void BroadcomBCM2712Display::run(const Display::Steps &steps)
{
    using Display::Step;
    if (steps.count != 0) {                             // also one that came while there was no monitor: nothing is under way when the signal changes
        leaveStraight(50);                              // first, as whoever is told of an end may draw in the picture before
        endSwaps();
    }
    for (unsigned i = 0; i < steps.count; i++) {
        switch (steps.step[i]) {
        case Step::complete:                            // done above
            break;
        case Step::black:
            black();
            break;
        case Step::paint:
            if (wantedPicture() != nullptr) {
                noteFirstPicture();                     // the port has waited for it, or it came in the dark: the next one is not the first
                show(true);
            } else {
                black();
            }
            break;
        case Step::light:
            if (const IOReturn why = light(); why != kIOReturnSuccess) {
                lightHasFailed(why == kIOReturnNotReady, why == kIOReturnTimeout);
                return;
            }
            break;
        case Step::text:
            if (const IOReturn why = textMode() != Display::Monitor::kMostModes ? _port->lightText(_monitor.modes[textMode()].timing) : kIOReturnUnsupported; why != kIOReturnSuccess) {
                _state.isAsked = why == kIOReturnTimeout || why == kIOReturnNotReady;
                if (_state.isAsked) {
                    lightHasFailed(false, true);        // nobody has refused anything: once more in two seconds, for as long as it takes
                } else {
                    Log("the port does not show the kernel's text: 0x%x", why);
                    run(_state.failed(_isAnnounced));   // macOS's own mode comes after the rest
                }
                return;
            }
            _painting.start(true);
            _retries = _waits = 0;
            _litAt = 0;
            break;
        case Step::darken:
            _port->darken();
            break;
        case Step::forget:
            forgetPictures();
            endStraight(50, false);                     // black is given, or the signal is off: a picture's time or two
            noteStale();
            break;
        case Step::publish:
            if (!publishMonitor()) {
                publishHasFailed();
                return;
            }
            if (!_kind.isAsBefore) {
                Log("a monitor with %u modes, the first is %u x %u at %u Hz", _monitor.modeCount, _monitor.modes[0].timing.h.active, _monitor.modes[0].timing.v.active,
                    _monitor.modes[0].timing.wholeRate());
            }
            break;
        case Step::setSize:
            if (!writeSetMode()) {
                publishHasFailed();
                return;
            }
            break;
        case Step::unpublish:
            unpublish();
            break;
        case Step::tellIn:
            _isAnnounced = true;                        // properties, mode and size are there: whoever is told reads them at once
            hotPlug_notify(1);
            break;
        case Step::tellOut:
            _isAnnounced = false;
            hotPlug_notify(0);
            _state.awaitsDark = _state.awaitsDark && _firstSwaps.count() != 0;           // before the first swap nobody is there who could switch it off
            break;
        case Step::tellPower:
            if (!_kind.isAsBefore) {
                setProperty("Dark", _state.dark);
            }
            if (_state.dark) {
                _waits = 0;
                _port->rests();
            }
            powerstate_notify(true, _state.dark);
            LogLife("%s", _state.dark ? "dark" : "awake");
            count(kDarkChanges);
            break;
        case Step::rest:
            _rest->setTimeoutMS(kRestMilliseconds);
            break;
        }
    }
    wake();                                             // what was queued behind a swap that was ended here
}

/// In spite of canShow(): the monitor goes, and comes back after the rest without that mode. If it was the last one, the failure may have passed by then: all of them are tried again, a few times.
/// Then the display stays away until the next plugging. `mayPass`: the monitor was only not ready to be told of the mode, as one that wakes may be, so the mode stays for some more tries, and for half a minute if it has shown it before. If macOS knows the monitor already it
/// hears nothing of them: the port is dark meanwhile (PortState::putOff()). With the mode go all others that the port does not let through any more. `isUnanswered`: the firmware was silent, so nobody has refused anything: the
/// same wait, but it counts for nothing, has no end, and the port has said it in the log
void BroadcomBCM2712Display::lightHasFailed(bool mayPass, bool isUnanswered)
{
    const unsigned failed = currentMode();
    if (isUnanswered || (mayPass && _waits < (_port->hasShown(_monitor.modes[failed].timing) ? kMostWaitsOfKnown : kMostWaits))) {
        _waits += isUnanswered ? 0 : 1;
        const uint32_t seconds = !isUnanswered && (_waits < kMostWaits || !_isAnnounced) ? 1 : 2;
        if (!isUnanswered) {
            Log("the monitor is not ready for %u x %u: once more in %u s, if it answers", _monitor.modes[failed].timing.h.active, _monitor.modes[failed].timing.v.active, seconds);
        }
        if (_isAnnounced && _port->isWatched()) {
            const bool isLoose = _isLoose;              // a picture in which WindowServer may draw stays one
            _anewAt = now() + 1000ull * seconds * kRestMilliseconds;
            forgetScreen();
            _pointerRead.forget();
            _pace.forgetPointer();
            _isLoose = isLoose;
            run(_state.putOff());
        } else {
            run(_state.failed(_isAnnounced));
        }
        return;
    }
    if (mayPass) {
        _port->tookNothing(_monitor.modes[failed].timing);
    }
    Log("the port does not show %u x %u after all", _monitor.modes[failed].timing.h.active, _monitor.modes[failed].timing.v.active);
    _monitor.remove(failed);
    for (unsigned i = _monitor.modeCount; i > 0; i--) {
        if (!_port->canShow(_monitor.modes[i - 1].timing)) {
            _monitor.remove(i - 1);
        }
    }
    count(kModesRefused);
    if (_monitor.modeCount == 0 && _retries < kMostRetries) {
        _retries++;
        listModes();
        Log("no mode is left: try %u of %u with all of them", _retries, kMostRetries);
    }
    run(_state.failed(_isAnnounced));
}

/// No memory for what macOS reads of the monitor: it stays away, and comes after a rest, as when it cannot be lit. A few times, and then not until the next plugging
void BroadcomBCM2712Display::publishHasFailed()
{
    Log("no memory for what macOS reads of a monitor");
    if (_retries < kMostRetries) {
        _retries++;
    } else {
        _monitor.modeCount = 0;
    }
    run(_state.failed(_isAnnounced));
}

/// Mode and signal on, and from now on we draw where the port says
IOReturn BroadcomBCM2712Display::light()
{
    BroadcomBCM2712DisplayPort::Picture picture = { };
    if (const IOReturn why = _port->light(_monitor.modes[currentMode()].timing, Display::formOf(_state.mode), _monitor.modeCount == 1, picture); why != kIOReturnSuccess) {
        return why;
    }
    hold(_side, picture);
    isNew(_side);                                       // even if it is where it was: a port makes its memory black when it is lit, and all else has been forgotten only on some of the ways here
    for (Side &other : _others) {
        other.screen.pixels = nullptr;                  // they may be elsewhere now
    }
    leaveTheirs();
    _inOthers.forget();                                 // it is asked in the dark only, and would hold the last picture from there for as long as it is lit
    _straightAt = 0;
    _isPainted = true;                                  // and no picture yet: a move of the pointer alone would leave it so
    _retries = _waits = 0;
    _litAt = now();
    return kIOReturnSuccess;
}

/// There is a picture of macOS's for a port that is lit. If it is the first one since the light, and came late, the log says so: until then the screen was black
void BroadcomBCM2712Display::noteFirstPicture()
{
    if (_litAt == 0) {
        return;
    }
    const uint64_t took = (now() - _litAt) / 1000;
    _litAt = 0;
    if (!_kind.isAsBefore && (_logsAll || took >= 3'000)) {
        Log("macOS's first picture came %llu ms after the light", took);
    }
}

/// `picture` is this side's from now on. Returns whether it was so before
bool BroadcomBCM2712Display::hold(Side &side, const BroadcomBCM2712DisplayPort::Picture &picture)
{
    Compositor::Screen &screen = side.screen;
    const bool isSame = screen.pixels == picture.pixels && screen.width == picture.width && screen.height == picture.height && screen.rowBytes == picture.rowBytes;
    screen.pixels = picture.pixels;
    screen.width = picture.width;
    screen.height = picture.height;
    screen.rowBytes = picture.rowBytes;
    if (_held.pixels == nullptr || _held.width != picture.width || _held.height != picture.height) {
        holdAll(picture.width, picture.height);
    }
    return isSame;
}

/// Memory for one picture of this size, black; before it a word for each row of each page, as all of them lack everything; behind it the pointer's image
void BroadcomBCM2712Display::holdAll(uint32_t width, uint32_t height)
{
    holdNothing();
    const size_t words = static_cast<size_t>(1 + kOthers) * height, pixels = static_cast<size_t>(width) * height;
    _heldWords = words + (pixels + 1) / 2 + kMostOfPointer * kMostOfPointer / 2;
    _heldMemory = IONewZeroData(uint64_t, _heldWords);
    if (_heldMemory == nullptr) {
        Log("no memory to compare pictures: each is copied whole");
        return;
    }
    Side *const sides[] = { &_side, &_others[0], &_others[1] };
    for (unsigned i = 0; i < 1 + kOthers; i++) {
        sides[i]->screen.lacks = _heldMemory + static_cast<size_t>(i) * height;
    }
    memset(_heldMemory, 0xff, words * sizeof(uint64_t));
    _held = { reinterpret_cast<uint32_t *>(_heldMemory + words), width, height };
    _held.blacken();
    _pointerPixels = reinterpret_cast<uint32_t *>(_heldMemory + words + (pixels + 1) / 2);
}

void BroadcomBCM2712Display::holdNothing()
{
    if (_heldMemory != nullptr) {
        IODeleteData(_heldMemory, uint64_t, _heldWords);
    }
    _heldMemory = nullptr;
    _held = { };
    _pointerPixels = nullptr;
    _pointerRead.forget();
    _onScreen.forget();
    _pointerWidth = 0;                                  // so that the next one is another shape
    _side.screen.lacks = _others[0].screen.lacks = _others[1].screen.lacks = nullptr;
    _holdsPicture = _otherPictures.isKnown = false;
}

/// The side that is shown next is black, and what is held. The others still have the picture from before, which they lose when it is their turn, even if only the pointer moves
void BroadcomBCM2712Display::blacken()
{
    _isStraight = false;
    turn();
    _onScreen.begin(nullptr);
    point(nullptr);
    _isPainted = false;
    _side.screen.black();
    _held.blacken();
    _otherPictures.isKnown = false;
    for (Side &other : _others) {
        isNew(other);
    }
    _holdsPicture = false;
    _onScreen.succeeded();
}

/// Nothing is known of what is in its memory: it is painted whole when it is its turn
void BroadcomBCM2712Display::isNew(const Side &side) const
{
    side.screen.lacksAll({ 0, _held.height });              // not its own height, which may be that of the mode before
}

/// Before anything is drawn: a port with more pictures than one shows another while we draw in this one. What it lacks goes with each
void BroadcomBCM2712Display::turn()
{
    BroadcomBCM2712DisplayPort::Picture picture = { };
    if (!_port->turn(picture)) {
        return;
    }
    if (picture.pixels != _side.screen.pixels) {        // else the port has gone back to one
        unsigned which = _others[0].screen.pixels == nullptr || _others[1].screen.pixels != nullptr ? 0 : 1;       // one that was never used
        for (unsigned i = 0; i < kOthers; i++) {
            which = _others[i].screen.pixels == picture.pixels ? i : which;
        }
        const Side side = _side;
        _side = _others[which];
        _others[which] = side;
    }
    if (!hold(_side, picture) || picture.isOther) {     // the first time, or somebody else has painted it
        isNew(_side);
    }
}

void BroadcomBCM2712Display::black()
{
    if (_kind.keepsPicture || _painting.isTextThere()) {       // the kernel's text stays until there is a picture
        return;
    }
    blacken();
    give();
}

/// The pictures, their memory, and what was shown last: the next picture is copied whole
void BroadcomBCM2712Display::forgetPictures()
{
    forgetPicture(PictureKind::NoneYet);
    _wanted.noPointer();
    _pointerRead.forget();
    _cursorSwap = 0;                                    // an older one is better than none
    _pace.forgetPointer();
}

/// All of it but the pointer. `why`: there is none from now on
void BroadcomBCM2712Display::forgetPicture(PictureKind why)
{
    _wanted.noPicture(why);
    _pictureSwap = 0;
    forgetScreen();
}

/// What was shown last, and all memory of it. What the swaps want to be shown stays: after a dark of which macOS hears nothing it is painted again, and no other surface is held meanwhile, as in any dark
void BroadcomBCM2712Display::forgetScreen()
{
    _surfaces.forgetAll(*this);
    _onScreen.forget();
    _inOthers.forget();
    _isOwed = _isLoose = false;
    _holdsPicture = false;
    isNew(_side);
    for (Side &other : _others) {
        isNew(other);
    }
    _isStraight = false;
    sweepStraight();                                    // what is still read goes later: watchPort()
}

/// Our own page is the screen's again, or is about to be. What is held, and with it every page, is older than the picture that the port has shown from where it lies
void BroadcomBCM2712Display::leaveTheirs()
{
    if (_isStraight) {
        _isStraight = false;
        _onScreen.forget();
    }
}

/// Pictures that WindowServer has sent ahead, before the dark, another mode or another monitor. Taken in the dark, such a one would be the first thing to be seen at waking. By their own numbers, as one whose
/// number is smaller may still come afterwards, and that one counts
void BroadcomBCM2712Display::noteStale()
{
    _stales = 0;
    for (const swapparts::Request *request = swapparts::firstOf(this); request != nullptr && _stales < kMostStale; request = swapparts::nextOf(request)) {
        _stale[_stales++] = swapparts::numberOf(request);
    }
}

bool BroadcomBCM2712Display::isStale(uint32_t swap) const
{
    for (unsigned i = 0; i < _stales; i++) {
        if (_stale[i] == swap) {
            return true;
        }
    }
    return false;
}

/// WindowServer has taken its picture away while the display is on. It may use the surface for something else from now on, so none is kept, and the screen is black until another comes.
/// The pointer stays: the caller draws it
void BroadcomBCM2712Display::empty()
{
    forgetPicture(PictureKind::TakenAway);
    blacken();
}

#pragma mark - The kernel's text again

// WindowServer ends the kernel's text with its first picture. If it goes, and none comes after it, its last picture would stay for good, and a login at the console be written where nobody sees it. So root may ask for the text.
// From then on all is as after a start with text on the screen: PortState::isWaiting. Nothing of this runs before somebody asks, but for offerText(); and isServed() after a sleep

/// Whether this is a program's connection to a driver, and the program WindowServer
static bool isWindowServers(IORegistryEntry *entry)
{
    static constexpr char kName[] = ", WindowServer";                   // "pid 138, WindowServer"
    if (OSDynamicCast(IOUserClient, entry) == nullptr) {
        return false;
    }
    OSObject *creator = entry->copyProperty("IOUserClientCreator");
    const OSString *const who = OSDynamicCast(OSString, creator);
    const bool is = who != nullptr && who->getLength() >= sizeof(kName) - 1 && strcmp(who->getCStringNoCopy() + who->getLength() - (sizeof(kName) - 1), kName) == 0;
    OSSafeReleaseNULL(creator);
    return is;
}

/// The firmware's mode, by its place in the monitor's list, if the port can show the kernel's text in it; else kMostModes. Whoever ends the wait for the next picture is watchPort()
uint32_t BroadcomBCM2712Display::textMode() const
{
    uint32_t i = 0;
    while (i < _monitor.modeCount && !_port->isTextMode(_monitor.modes[i].timing)) {
        i++;
    }
    return _watch != nullptr && i < _monitor.modeCount ? i : Display::Monitor::kMostModes;
}

/// For whoever wants to know it before he asks
void BroadcomBCM2712Display::offerText()
{
    const bool isPossible = textMode() != Display::Monitor::kMostModes;
    if (isPossible == _offersText) {
        return;
    }
    _offersText = isPossible;
    if (isPossible) {
        setProperty("Text Console Supported", true);
    } else {
        removeProperty("Text Console Supported");
    }
}

/// Whether WindowServer has this display open, or nobody can say. Without the gate, as whoever looks through the registry
bool BroadcomBCM2712Display::isServed() const
{
    OSIterator *clients = getClientIterator();          // of a list of its own, which does not change
    bool is = clients == nullptr;
    while (OSObject *client = is ? nullptr : clients->getNextObject()) {
        is = isWindowServers(OSDynamicCast(IORegistryEntry, client));
    }
    OSSafeReleaseNULL(clients);
    return is;
}

/// "Text Console", without the gate. A WindowServer that comes after the look finds the display as after a start: its first picture ends the text. One that has given a picture since is seen by its swaps.
/// If the firmware is silent the port tries on by itself, and whoever asks again hears of it. In the dark the display is switched on as WindowServer would do it, since nobody else does, and that is waited for, a second at most
IOReturn BroadcomBCM2712Display::askForText()
{
    IOReturn result = kIOReturnNotReady;
    uint64_t swaps = 0;
    withGate([&] { result = bringText(false, swaps); });
    if (result != kIOReturnBusy) {
        return result;
    }
    OSDictionary *match = serviceMatching("BroadcomBCM2712Display");
    OSIterator *all = match != nullptr ? getMatchingServices(match) : nullptr;          // the other port's display is WindowServer's, too
    bool isFree = !isServed(), isComing = false;
    while (OSObject *one = all != nullptr && isFree ? all->getNextObject() : nullptr) {
        auto *display = OSDynamicCast(BroadcomBCM2712Display, one);
        isFree = display == nullptr || !display->isServed();
    }
    OSSafeReleaseNULL(all);
    if (isFree) {
        bool isDark = false;
        withGate([&] {
            result = bringText(true, swaps);
            isDark = _state.dark;
            isComing = _state.isAsked;
        });
        if (result == kIOReturnNotReady && isDark) {
            (void)setAPIPowerState(1, nullptr);
        }
        for (unsigned n = 0; isDark && result == kIOReturnNotReady && n < 10; n++) {
            IOSleep(100);
            withGate([&] {
                result = !_isStopped && _port->showsText() ? kIOReturnSuccess : kIOReturnNotReady;
                isDark = !_state.isPutOff;              // else it was tried, and is tried again later
            });
        }
    }
    all = match != nullptr && isComing ? getMatchingServices(match) : nullptr;
    while (OSObject *one = all != nullptr ? all->getNextObject() : nullptr) {
        if (auto *display = OSDynamicCast(BroadcomBCM2712Display, one); display != nullptr && display != this) {
            display->leaveBlack();
        }
    }
    OSSafeReleaseNULL(all);
    OSSafeReleaseNULL(match);
    return result;
}

/// With the gate closed. `isFree`: no WindowServer was there since `swaps` was given, and the text may come. Else nothing is touched, and kIOReturnBusy says that it has to be looked for
IOReturn BroadcomBCM2712Display::bringText(bool isFree, uint64_t &swaps)
{
    waitForCopy();
    if (!_isStopped && _port->showsText()) {
        return kIOReturnSuccess;
    }
    if (_isStopped || textMode() == Display::Monitor::kMostModes) {
        return kIOReturnUnsupported;
    }
    if (!isFree || swaps != _firstSwaps.count() || swapparts::firstOf(this) != nullptr) {
        swaps = _firstSwaps.count();
        return kIOReturnBusy;
    }
    if (!_state.plugged || (_state.isPutOff && _state.isAsked) || _port->isLeaving()) {         // the rest after a monitor that went, or the next try, is to come. The last: better the old picture than none
        return kIOReturnNotReady;
    }
    forgetColours();                                    // the text has its own colours
    run(_state.textAgain());
    return _port->showsText() ? kIOReturnSuccess : kIOReturnNotReady;
}

/// The other port's display, when the text has come back at its own: WindowServer's last picture goes, and nothing else. Without the gate
void BroadcomBCM2712Display::leaveBlack()
{
    uint64_t swaps = 0;
    withGate([&] { swaps = _firstSwaps.count(); });
    if (isServed()) {
        return;
    }
    withGate([&] {
        waitForCopy();
        if (_isStopped || _kind.isAsBefore || !_painting.hadPicture() || swaps != _firstSwaps.count() || swapparts::firstOf(this) != nullptr) {
            return;
        }
        Display::Steps steps;
        steps.add(Display::Step::complete);
        if (_state.lit) {
            steps.add(Display::Step::black);
        }
        steps.add(Display::Step::forget);               // also in the dark: it would come with the waking
        run(steps);
    });
}

#pragma mark - Mode, size and power, as macOS sets them

/// WindowServer calls this on a thread of its own, without the gate
uint64_t BroadcomBCM2712Display::set_digital_out_mode(unsigned int color, unsigned int timing)
{
    if (_isStopped) {                                   // Apple's class has given up its work loop, too
        return frame::kStopped;
    }
    return static_cast<uint32_t>(getWorkLoop()->runAction(&BroadcomBCM2712Display::setMode, this, reinterpret_cast<void *>(static_cast<uintptr_t>(color)),
                                                          reinterpret_cast<void *>(static_cast<uintptr_t>(timing))));
}

IOReturn BroadcomBCM2712Display::setMode(OSObject *owner, void *color, void *timing, void *, void *)
{
    auto *that = static_cast<BroadcomBCM2712Display *>(owner);
    that->waitForCopy();
    const uint32_t colourNumber = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(color)), modeNumber = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(timing));
    uint32_t wanted;
    if (!that->_state.plugged) {
        return static_cast<IOReturn>(frame::kNoMonitor);
    }
    if (colourNumber != frame::kColourNumber || !frame::findMode(modeNumber, that->_monitor.modeCount, &wanted)) {
        return static_cast<IOReturn>(frame::kUnknownNumber);
    }
    if (wanted == that->currentMode()) {
        return kIOReturnSuccess;
    }
    const uint32_t number = Display::modeNumber(Display::kRGB8, modeNumber);
    that->run(that->_state.setMode(number));
    if (that->_state.mode != number) {                  // light() has failed
        return static_cast<IOReturn>(frame::kModeRefused);
    }
    that->count(kModeChanges);
    return kIOReturnSuccess;
}

/// Which of the display's outputs is in use: 2 before a mode is set, 1 when the monitor has gone. There is only the one
uint64_t BroadcomBCM2712Display::set_display_device(unsigned int) { return kIOReturnSuccess; }

/// Dots per inch. Apple's own reads a property of the provider that ours does not have, so it cannot be used here. Two more of Apple's calls come through this one
uint64_t BroadcomBCM2712Display::get_dot_pitch(unsigned int *dots) { return _apple.dotPitch(dots); }

uint64_t BroadcomBCM2712Display::start_hardware()
{
    withGate([this] { _apple.startHardware(); });
    return true;
}

uint64_t BroadcomBCM2712Display::do_power_state_change_gated()
{
    if (_isEnding && _powerWaits != 0) {                // from the end of a swap, as the class has noted the dark already, and whoever has asked for it still waits for the copy below: he does it. Another one may be in run()
        return kIOReturnSuccess;
    }
    _powerWaits++;
    waitForCopy();                                      // before the state is asked: what it says is done at once
    _powerWaits--;
    if (!_isStopped) {
        run(_state.power(_apple.wantsDark()));
    }
    return kIOReturnSuccess;
}

#pragma mark - The whole machine sleeps

// powerd lets the system sleep first, and only then tells WindowServer to switch the displays off, without waiting for it; and where there is no WindowServer nobody switches them off. So the picture could stay on for the whole sleep.
// Hence the kernel's IOPlatformSleepAction: once all programs are frozen and the sleep can't be given up any more, it asks each service with a property of that name, one after the other, on a thread that may sleep. If macOS has
// switched the display off before nothing is done here. Else the port goes off as in any dark, but macOS's idea of the display stays as it is: PortState::Machine.
//
// Afterwards the programs run again before all drivers are awake, and perhaps only for a moment, in a wake for mail or a backup in which the screen has to stay dark. WindowServer does not know that its picture has gone, and sends none
// by itself. So it comes back from here, as it was, as soon as the machine may show something, mayShow(); or macOS's belated wish for the dark comes before, and then its next wish for light lights the port as ever

/// Nobody is held up by it but for the time that the port takes to go off. It does not wait for a gate or the ports' lock without an end: whoever has one may wait for a monitor or the firmware
IOReturn BroadcomBCM2712Display::callPlatformFunction(const OSSymbol *name, bool mayWait, void *a, void *b, void *c, void *d)
{
    if (name != nullptr && name->isEqualTo(kSleepAction)) {
        machineSleeps();
        return kIOReturnSuccess;
    }
    if (name != nullptr && name->isEqualTo(kWakeAction)) {
        if (!_isStopped) {
            _port->machineWakes();                      // on the work loop's thread, and before any program can want something of the display: they are still frozen
        }
        return kIOReturnSuccess;
    }
    return super::callPlatformFunction(name, mayWait, a, b, c, d);
}

void BroadcomBCM2712Display::machineSleeps()
{
    bool isDone = _isStopped;
    for (const uint64_t since = now(); !isDone;) {
        gate()->attemptAction([](OSObject *, void *self, void *done, void *, void *) -> IOReturn {
            *static_cast<bool *>(done) = static_cast<BroadcomBCM2712Display *>(self)->goesOff();
            return kIOReturnSuccess;
        }, this, &isDone);
        if (isDone) {
            break;
        }
        if (now() - since >= 1000ull * kSleepPatience) {
            Log("the machine falls asleep, and somebody is at the port: if it is lit it stays so");
            break;
        }
        IOSleep(5);
    }
}

/// With the gate closed. False: not now, as somebody is at the port or copies a picture
bool BroadcomBCM2712Display::goesOff()
{
    using Text = BroadcomBCM2712DisplayPort::Text;
    if (_isStopped) {
        return true;
    }
    _port->forgetWake();                                // the sleep before may not be over yet for this display
    if (_afterSleep != nullptr) {
        _afterSleep->cancelTimeout();
    }
    const bool isOn = _state.lit || _state.isWaiting;
    if (_isCopying || (isOn && !_port->holds())) {
        return false;
    }
    Text text = Text::none;
    if (isOn) {
        const uint32_t mode = textMode();
        text = _port->keepsText(mode != Display::Monitor::kMostModes ? &_monitor.modes[mode].timing : nullptr);
    }
    if (text == Text::stays) {
        Log("the kernel's text stays on while the machine sleeps, as it could not come back");
    } else {
        const Display::Steps steps = _state.fallsAsleep(text == Text::kept && textMode() != Display::Monitor::kMostModes);
        if (!_state.dark) {                             // also a mode that was put off: it has all its tries afterwards
            _port->rests();
            _waits = 0;
        }
        if (steps.count != 0) {
            goesDark(steps);
        }
    }
    if (isOn) {
        _port->lettingGo();
    }
    return true;
}

/// As in lightHasFailed(): what is to be shown stays, and is painted anew
void BroadcomBCM2712Display::goesDark(const Display::Steps &steps)
{
    run(steps);
    const bool isLoose = _isLoose;
    forgetScreen();
    _pointerRead.forget();
    _pace.forgetPointer();
    _isLoose = isLoose;
    LogLife("off while the machine sleeps");
}

/// It has slept, and the picture may have gone with it
void BroadcomBCM2712Display::machineRuns()
{
    waitForCopy();
    if (_isStopped || !_state.wakes()) {
        return;
    }
    _wokeAt = now();
    if (_afterSleep != nullptr) {
        _afterSleep->setTimeoutMS(kAwakeMilliseconds);
    } else {
        run(_state.isAwake());
    }
}

void BroadcomBCM2712Display::sleepIsOver(OSObject *owner, IOTimerEventSource *)
{
    static_cast<BroadcomBCM2712Display *>(owner)->looksAwake();
}

void BroadcomBCM2712Display::looksAwake()
{
    waitForCopy();
    if (_state.machine != Display::PortState::Machine::waking) {        // macOS has asked for the dark, or it sleeps again
        return;
    }
    if (!mayShow()) {
        _afterSleep->setTimeoutMS(kAwakeMilliseconds);
        return;
    }
    const Display::Steps steps = _state.isAwake();
    if (steps.count != 0) {
        LogLife("on again, as macOS did not have it off");
    }
    run(steps);
}

/// Whether the machine may show something, by what the root of power says in the registry. With the gate closed.
///   "System Capabilities" has the bit for pictures from the end of a full wake until the way into the next sleep, and not in a wake for the network or the alarm. If nobody says so it may: better a picture that nobody has asked for
///   than a black screen.
///   Full is a wake only if powerd makes it so. With a WindowServer there is powerd, too. Without one, in single-user mode or a start with text, perhaps nobody does, and then what was on comes back all the same: at once if it was not
///   the alarm that woke the machine. XNU has that in "Wake Reason" from the moment on in which all drivers are awake: "rtc" for the alarm, and else whoever has looked for a button. After an alarm it stays dark for as long as such a
///   wake lasts as a rule. With a WindowServer no time counts: a backup in the night can take hours
bool BroadcomBCM2712Display::mayShow() const
{
    IOService *const root = getPMRootDomain();
    if (root == nullptr) {
        return true;
    }
    OSObject *const abilities = root->copyProperty("System Capabilities"), *const reason = root->copyProperty("Wake Reason");
    const auto *const can = OSDynamicCast(OSNumber, abilities);
    const auto *const why = OSDynamicCast(OSString, reason);
    const bool isFull = can == nullptr || (can->unsigned32BitValue() & kIOPMSystemCapabilityGraphics) != 0;
    const bool isNoAlarm = why != nullptr && why->getLength() != 0 && strcmp(why->getCStringNoCopy(), "rtc") != 0;
    if (abilities != nullptr) {
        abilities->release();
    }
    if (reason != nullptr) {
        reason->release();
    }
    return isFull || ((isNoAlarm || now() - _wokeAt >= kAlarmWake) && !isServed());
}

#pragma mark - Surfaces are read, and a page is drawn

/// Where the picture begins, if all of it is one piece of memory, else 0. Only while its descriptor is prepared
static uint64_t placeOf(IOSurface *surface)
{
    IOMemoryDescriptor *memory = surface->getMemoryDescriptor();
    const uint64_t offset = surface->getBaseOffset(), size = static_cast<uint64_t>(surface->getBytesPerRow()) * surface->getHeight();
    if (size == 0 || offset > memory->getLength() || size > memory->getLength() - offset) {
        return 0;
    }
    IOByteCount length = 0;
    const uint64_t place = memory->getPhysicalSegment(offset, &length, kIOMemoryMapperNone);
    return length >= size ? place : 0;
}

/// The picture's pages as the kernel sees all memory: write-back, whatever type the picture itself has. The picture is made write-combining, which is not cached here, and to read it so takes
/// 8 ms. This view is there already, so nothing has to be mapped for it. We only read there, so nothing of ours is ever written back over what the
/// GPU has drawn. If anything is not as expected, there is no such view, and the picture is read as it is mapped. `offset` and `size`: where the picture lies in its memory, as SurfaceRows.hpp has judged it
void BroadcomBCM2712Display::viewCached(IOSurface *surface, uint64_t offset, uint64_t size, SurfaceNotes &notes)
{
    CachedView &view = notes.view;
    notes.wasViewed = true;
    view.offset = offset;
    view.size = size;
    IOMemoryDescriptor *memory = surface->getMemoryDescriptor();
    const uint64_t pageSize = PAGE_SIZE;
    if (size == 0 || offset > memory->getLength() || size > memory->getLength() - offset || memory->prepare() != kIOReturnSuccess) {
        Log("a picture of %llu bytes at %llu has no cached view", size, offset);
        _numbers[kNoViews]->setValue(++_noViews);
        return;
    }
    memory->retain();
    view.wired = memory;
    IOByteCount length = 0;
#ifdef LOOK_AT_PIECES                                   // For a test, never in a kext for use: in how many pieces does a picture lie?
    static uint32_t looks;
    uint32_t pieces = 0;
    looks++;
    for (uint64_t at = 0; at < size; at += length, pieces++) {
        const uint64_t place = memory->getPhysicalSegment(offset + at, &length, kIOMemoryMapperNone);
        if (place == 0 || length == 0) {
            break;
        }
        if (at == 0) {
            Log("PIECES a picture of %u x %u, surface %u, begins at 0x%llx", static_cast<unsigned>(surface->getWidth()), static_cast<unsigned>(surface->getHeight()),
                looks, place);
        }
    }
    Log("PIECES surface %u lies in %u pieces", looks, pieces);
#endif
    const uint64_t first = memory->getPhysicalSegment(offset, &length, kIOMemoryMapperNone);
    view.start = static_cast<uint32_t>(first % pageSize);
    view.count = static_cast<uint32_t>((view.start + size + pageSize - 1) / pageSize);
    view.pages = IONewZeroData(uint64_t, view.count);
    bool good = first != 0 && view.pages != nullptr;
    uint32_t low = 0;
    for (uint32_t i = 0; good && i < view.count; i++) {
        const uint64_t at = i == 0 ? first : memory->getPhysicalSegment(offset - view.start + i * pageSize, &length, kIOMemoryMapperNone);
        good = at != 0 && (i == 0 || at % pageSize == 0) && _physical.has(at - at % pageSize, pageSize);
        if (good) {
            low += at < Display::PhysicalMemory::kFirst;
            view.pages[i] = ml_static_ptovirt(at - at % pageSize);
            good = memoryType(reinterpret_cast<const volatile uint32_t *>(view.pages[i])) == 0xff;
        }
    }
    if (!good) {
        // In a region of its own (/vram) that is so for each picture, so it is said once
        const bool isOutside = first != 0 && !_physical.has(first - first % pageSize, pageSize);
        if (!isOutside) {
            Log("a picture of %llu bytes has no cached view: its pages are not as expected", size);
        } else if (!_saidOutside) {
            Log("pictures lie in memory that the kernel does not have: one that is copied from there is read uncached, which is slow");
            _saidOutside = true;
        }
        view.letGo();
    }
#ifdef PLANT_WRONG_VIEW                                 // For a test, never in a kext for use: every second picture's view shows the kernel's code
    static unsigned views;
    for (uint32_t i = 0; good && views % 2 == 1 && i < view.count; i++) {
        view.pages[i] = reinterpret_cast<uint64_t>(ptrauth_strip(reinterpret_cast<const void *>(&IOLog), ptrauth_key_function_pointer)) / pageSize * pageSize;
    }
    views += good;
#endif
    _numbers[good ? kViews : kNoViews]->setValue(good ? ++_views : ++_noViews);
    _lowPages += good ? low : 0;
    _numbers[kLowPages]->setValue(_lowPages);
}

/// From _surfaces, just before the memory of one of them is unmapped, because it goes or has got other memory: the view of its pages ends first
void BroadcomBCM2712Display::surfaceGoes(IOSurface *, SurfaceNotes &notes)
{
    notes.view.letGo();
}

/// The memory of one of WindowServer's surfaces, for reading. `bytes` is null if that is not to be had now: the next swap asks again
KeptSurfaces::Reading BroadcomBCM2712Display::readable(IOSurface *surface)
{
    const KeptSurfaces::Reading memory = _surfaces.ask(surface, *this);
    if (!memory) {
        if (_unknowns++ < 3) {                          // it may go on so with every swap
            Log("the memory of a surface cannot be mapped");
        }
        return memory;
    }
    SurfaceNotes &notes = *memory.notes;
    if (notes.isFilledIn) {
        return memory;
    }
    notes.isFilledIn = true;
    notes.type = memoryType(reinterpret_cast<const volatile uint32_t *>(memory.bytes));
    if (_logsAll && _surfacesTold < 8) {
        _surfacesTold++;
        Log("new surface: %u x %u, memory type 0x%02x", static_cast<unsigned>(surface->getWidth()), static_cast<unsigned>(surface->getHeight()), notes.type);
    }
    if (IOMemoryDescriptor *const pages = surface->getMemoryDescriptor(); _straightWay != 0 && pages->prepare() == kIOReturnSuccess) {
        notes.place = placeOf(surface);
        pages->complete();
    }
    return memory;
}

/// SurfaceRows.hpp has refused a surface: why, in the log, but only the first few times. That there is none is nothing to tell, and of a mapping that is missing readable() has told
void BroadcomBCM2712Display::tellRefusal(surface_rows::Reason reason, const surface_rows::Numbers &its)
{
    using surface_rows::Reason;
    const char *why = nullptr;
    switch (reason) {
    case Reason::none:
    case Reason::noSurface:
    case Reason::noMapping:
        return;
    case Reason::tooLarge:
        why = "a size of more than 32 bits";
        break;
    case Reason::outsideMapping:
        why = "it goes on behind its memory";
        break;
    case Reason::pastLastAddress:
        why = "it goes on behind the last address";
        break;
    case Reason::rowTooShort:
        why = "a row does not hold its pixels";
        break;
    case Reason::notAligned:
        why = "its memory takes aligned accesses only, and its pixels are not";
        break;
    }
    if (_unknowns++ < 3) {
        Log("a surface is not read: %s. Format %08x, %llu x %llu, %llu bytes a row, from byte %llu of %llu", why, its.format, its.width, its.height, its.rowBytes, its.baseOffset, its.mappingLength);
    }
}

/// A surface of WindowServer's as Compositor.hpp reads it: put into `image`, whose address comes back, or null if SurfaceRows.hpp finds that it cannot be read. `wantsPages`: with the cached view of its memory, where there can be one.
/// `itsNotes` is set only together with an image. Formats that nobody can draw pass, and compose() deals with them
const Compositor::Image *BroadcomBCM2712Display::imageOf(IOSurface *surface, Compositor::Image &image, bool wantsPages, SurfaceNotes **itsNotes)
{
    const KeptSurfaces::Reading held = surface != nullptr ? readable(surface) : KeptSurfaces::Reading();
    const surface_rows::Mapping mapping = { reinterpret_cast<uintptr_t>(held.bytes), held.length, held && isDeviceMemory(held.notes->type) };
    const auto askForPages = [this, surface, &held](const surface_rows::Rows &judged, surface_rows::CachedPages &pages) {
        const uint64_t offset = judged.firstPixel - reinterpret_cast<uintptr_t>(held.bytes), size = static_cast<uint64_t>(judged.height) * judged.rowBytes;
        const CachedView &view = held.notes->view;
        if (!held.notes->wasViewed) {
            viewCached(surface, offset, size, *held.notes);
        }
        pages = { view.pages, static_cast<uint64_t>(PAGE_SIZE), view.start };
        return pages.list != nullptr && view.offset == offset && view.size == size;     // else the surface says something else now, and the list may end before the picture does
    };
    const auto answer = surface_rows::describe(surface, mapping, wantsPages, askForPages, held.notes);
    if (!answer.readable()) {
        tellRefusal(answer.reason, answer.numbers);
        return nullptr;
    }
    const surface_rows::Rows &rows = answer.description.rows;
    const surface_rows::CachedPages &pages = answer.description.cachedPages;            // all 0 if there are none
    image = { reinterpret_cast<const uint8_t *>(rows.firstPixel), rows.width, rows.height, rows.rowBytes, rows.format, pages.list, static_cast<uint32_t>(pages.pageSize), static_cast<uint32_t>(pages.firstPixel), rows.alignedOnly };
    if (itsNotes != nullptr) {
        *itsNotes = answer.description.notes;
    }
    return &image;
}

/// These rows of the picture have just been read as they are mapped. The cached view must show the same. Its time beside that copy's says what each way costs at the same moment, under the same load. Somebody who draws in the picture meanwhile makes a difference, too, but not again and again
void BroadcomBCM2712Display::check(const Compositor::Image &picture, Compositor::Strip rows, Compositor::Trust &trust, bool opens)
{
    uint64_t before, after;
    clock_get_uptime(&before);
    forget(picture, rows);
    const uint64_t differing = _held.differing(picture, rows);
    forget(picture, rows);
    clock_get_uptime(&after);
    if (opens) {
        closeGate();
        if (isPictureLost()) {                          // a difference would say nothing of the view
            return;
        }
    }
    _checkTime += after - before;
    _checkMost = after - before > _checkMost ? after - before : _checkMost;
    _numbers[kCheckTime]->setValue(microseconds(_checkTime));
    _numbers[kCheckMost]->setValue(microseconds(_checkMost));
    _numbers[kChecks]->setValue(++_checks);
    _numbers[kDiffering]->setValue(_differing += differing);
    if (!trust.wasChecked(differing, rows.first == 0 && rows.last >= picture.height)) {
        _readsCached = false;
        setProperty("Compares Through the Caches", false);
        Log("the cached view of a picture differed three times, last in %llu pixels: from now on all are read as they are mapped", differing);
    } else if (differing != 0 && _differences++ < 8) {
        Log("the cached view of a picture differs in %llu pixels: it is not used until a check finds it right", differing);
    }
}

/// The page that is drawn in now gets what it lacks, and the pointer, if it is to be drawn into the picture. The picture is read only if it is another than what is held. Returns the first row with something new in it, from 1 on, or 0
uint32_t BroadcomBCM2712Display::compose(bool hasCursor)
{
    const bool isOther = screenIsBehind();
    _hasRead = isOther;                                 // here, as with the gate open somebody may draw between any earlier question and this one
    if (isOther) {
        _onScreen.begin(_wanted.picture().surface);     // before anything of it is read, so that what is drawn meanwhile is read the next time. show() says what came of it
    }
    Compositor::Image layer;
    SurfaceNotes *notes = nullptr;
    const Compositor::Image *picture = isOther || _heldMemory == nullptr ? imageOf(wantedPicture(), layer, _readsCached && _heldMemory != nullptr, &notes) : nullptr;
    if (notes != nullptr) {
        _numbers[kMemoryType]->setValue(notes->type);
    }
    if (picture != nullptr && screen::SourceRows::pixelBytes(picture->format) == 0) {
        if (_unknowns++ < 3) {
            Log("the picture has pixels of format %08x, which cannot be read here: black is shown in its place", picture->format);
        }
        count(kNotDrawable);
    }
    // All of it as it is mapped at first and after waking, and whenever all of the cached view has to be checked. Now and then for each row, in case the seed or the view has not told of something new
    const bool isCached = picture != nullptr && notes != nullptr && picture->hasPages();
    Compositor::Reading reading = { isOther, isOther && (!_holdsPicture || _heldMemory == nullptr || (isCached && notes->trust.isDue())), Compositor::Strip::of(_readings, _held.height) };
    bool compares = isCached && !reading.isWhole;
    if (compares) {
        notes->trust.wasUsed();
        if (!notes->trust.mayCompare()) {
            compares = false;
            layer.pages = nullptr;                      // `picture` is `layer`: read as it is mapped
        }
    }
    const Compositor::Strip rows = { 0, _held.height };
    const bool wasHeld = _holdsPicture;
    Compositor::Drawn drawn;
    uint64_t before, after;
    clock_get_uptime(&before);
    if (isOther) {
        _holdsPicture = picture != nullptr;             // without one the screen is black now: show() tries again with the next swap
        _readings++;
    }
    if (compares) {
        forget(*picture, rows);
    }
    uint64_t *const news = _fills && isOther && _heldMemory != nullptr && _others[0].screen.pixels == nullptr ? _others[1].screen.lacks : nullptr;       // a port with one picture has no use for it
    if (news != nullptr) {
        bzero(news, _held.height * sizeof(uint64_t));
    } else if (isOther) {
        _otherPictures.isKnown = false;                 // what is held changes, and nobody tells the others
    }
    if (_heldMemory != nullptr) {
        _side.screen.lacksAll(Compositor::Strip::of(_side.drawings++, _held.height));      // now and then for each row, in case somebody else has written there
        const Compositor::Screen *const pages[] = { &_side.screen, &_others[0].screen, &_others[1].screen };
        drawn = Compositor::draw(_held, picture, reading, pages);
    } else {
        _side.screen.paint(picture);
        drawn = { isOther, isOther };
    }
    if (compares) {
        forget(*picture, rows);                         // so that nobody else's uncached read can meet our lines
    }
    if (news != nullptr) {
        if (const auto *const entry = noteOther(picture); entry != nullptr) {
            fillOthers(*entry, news);
        }
    }
    clock_get_uptime(&after);
    if (isOther) {
        noteReading(reading.isWhole, picture != nullptr, after - before, drawn.news);
    }
    const swapparts::Rect &place = _wanted.pointer().place;
    Compositor::addPointer(_side.screen, _held, !hasCursor ? nullptr : _hasTakenPointer ? _takenPointer : pointer(), place.x, place.y, picture);
    if (isCached && (reading.isWhole || compares)) {    // show() checks it once the port has the page: that takes a while. `notes` still hold: a surface that was asked for stays through 256 calls for one other, and the pointer's image is the only other
        _toCheck = { layer, reading.isWhole ? rows : reading.strip, &notes->trust };
    }
    return isOther && !wasHeld ? 1 : drawn.firstRow;    // nothing to compare with
}

void BroadcomBCM2712Display::noteReading(bool isWhole, bool hasPicture, uint64_t time, uint64_t news)
{
    if (isWhole) {
        _wholeTime += time;
        _wholeMost = time > _wholeMost ? time : _wholeMost;
        _copies += hasPicture;
        if (hasPicture && _copies <= 4 && _logsAll) {
            Log("copy %u of the whole picture: %llu us", _copies, microseconds(time));
        }
    } else {
        _changesTime += time;
        _changesMost = time > _changesMost ? time : _changesMost;
        _changes++;
        _nothing += news == 0;
        _pixels += news;
    }
    _numbers[kCopies]->setValue(_copies);
    _numbers[kChanges]->setValue(_changes);
    _numbers[kNothing]->setValue(_nothing);
    _numbers[kPixels]->setValue(_pixels);
    _numbers[kWholeTime]->setValue(microseconds(_wholeTime));
    _numbers[kChangesTime]->setValue(microseconds(_changesTime));
    _numbers[kWholeMost]->setValue(microseconds(_wholeMost));
    _numbers[kChangesMost]->setValue(microseconds(_changesMost));
}

#pragma mark - WindowServer's other pictures

/// OtherPictures.hpp says why. With the firmware's screen, unless something else is asked for (WhichWay.hpp)
void BroadcomBCM2712Display::prepareFill()
{
    if (!_kind.isAsBefore || !_port->ways().fills) {
        if (BroadcomBCM2712DisplayPort::arguments().fill == 1) {
            Log("bcm2712-display-fill is for the firmware's picture, without bcm2712-display-queue and -two: WindowServer's other pictures are left alone");
        }
        return;
    }
    _filled = OSNumber::withNumber(0ull, 64);
    _fillMost = OSNumber::withNumber(0ull, 64);
    _fillForgotten = OSNumber::withNumber(0ull, 32);
    if (_filled == nullptr || _fillMost == nullptr || _fillForgotten == nullptr) {
        Log("no memory: WindowServer's other pictures are left alone");
        return;
    }
    setProperty("Pixels Put Into Other Pictures", _filled);
    setProperty("Longest Such Copy (us)", _fillMost);
    setProperty("Other Pictures Forgotten", _fillForgotten);
    _fills = _mayFill = _looksForGPU = true;
    Log("what is new in a picture of WindowServer's goes into its others, too, as long as it draws without a GPU");
}

/// Whether WindowServer has something open at a graphics driver that offers Metal. Then it brings its pictures up to date itself, and draws in them when nobody here knows. False: the registry changed all the time while it was
/// looked through, and `is` stays as it was
bool BroadcomBCM2712Display::findGPU(bool &is)
{
    IORegistryIterator *const all = IORegistryIterator::iterateOver(gIOServicePlane, kIORegistryIterateRecursively);
    bool isFound = false, isSure = false;
    for (unsigned round = 0; all != nullptr && !isFound && !isSure && round < 8; round++) {
        all->reset();
        while (IORegistryEntry *const entry = isFound ? nullptr : all->getNextObject()) {
            if (isWindowServers(entry)) {
                IORegistryEntry *driver = entry->copyParentEntry(gIOServicePlane);      // held: it may be going just now
                OSObject *metal = driver != nullptr ? driver->copyProperty("MetalPluginName") : nullptr;
                isFound = metal != nullptr;
                OSSafeReleaseNULL(metal);
                OSSafeReleaseNULL(driver);
            }
        }
        isSure = all->isValid();                        // else it ended early, somewhere
    }
    if (all != nullptr) {
        all->release();
    }
    is = isFound || (is && !isSure);
    return isFound || isSure;
}

/// At a port of the driver's own nobody mends the pictures of a WindowServer without a GPU. The start could not know of it, if the kernel has a driver for the GPU and macOS not its part for programs: so it is said, once. Whoever
/// looks through the registry does that without the gate
void BroadcomBCM2712Display::missGPU()
{
    if (_kind.isAsBefore || _port->ways().hasFirmwaresMode || _teller == nullptr || _gpuLooks == kGPULooks || !_state.lit || !_painting.hadPicture() || ++_gpuLooks != kGPULooks) {
        return;
    }
    __c11_atomic_store(&_asksForGPU, true, __ATOMIC_RELEASE);
    retain();                                           // as in receive()
    if (thread_call_enter(_teller)) {
        release();
    }
}

void BroadcomBCM2712Display::sayWithoutGPU()
{
    bool hasGPU = false;
    if (findGPU(hasGPU) && !hasGPU) {
        Log("the window server draws without the graphics chip: that is slow here, and old content can come back on the screen. If it stays so, start with bcm2712-display-modes=0");
    }
}

void BroadcomBCM2712Display::forgetOthers()
{
    _otherPictures.each([this](Display::OtherPictures<Other>::Entry &entry) {
        OSSafeReleaseNULL(entry.key.map);
        entry.key.surface->release();
        _otherPictures.gone(entry);
    });
    _otherPictures.isKnown = false;
}

/// Whether WindowServer made this surface to draw the screen in. It may hand over a program's own, too, if that fills the screen: we have not seen it do so without a GPU, and have not followed every way to it.
/// Two things have to be right. QuartzCore gives the value to those that it makes for a display's pages, and to no other (read in 26.5). A program can give it to one of its own, but not another maker
bool BroadcomBCM2712Display::isScreenPicture(IOSurface *surface)
{
    unsigned int changes = 0;
    OSObject *mark = surface->copyValue("CAWindowServerSurface", &changes);
    const uint32_t maker = static_cast<uint32_t>(frame::apple::surface::MakerProcess::read(surface));
    const bool isMarked = mark != nullptr, isTheirs = _server != 0 && maker == _server;
    OSSafeReleaseNULL(mark);
    if (_logsAll || (!(isMarked && isTheirs) && _strangers < 3)) {
        Log("a picture made by process %u, handed over by %u, %s: %s", maker, _server, isMarked ? "marked as WindowServer's" : "not marked", isMarked && isTheirs ? "one of its own for the screen" : "nothing is written there");
    }
    _strangers += !(isMarked && isTheirs);
    return isMarked && isTheirs;
}

/// To write in it, with the same type as WindowServer's own. False: from now on all are left alone
bool BroadcomBCM2712Display::mapOther(Display::OtherPictures<Other>::Entry &entry)
{
    entry.key.map = entry.key.surface->getMemoryDescriptor()->map();
    if (entry.key.map != nullptr && !isDeviceMemory(memoryType(reinterpret_cast<const volatile uint32_t *>(entry.key.map->getVirtualAddress())))) {
        entry.pixels = reinterpret_cast<uint32_t *>(entry.key.map->getVirtualAddress() + entry.key.surface->getBaseOffset());
        return true;
    }
    Log("a picture of WindowServer's cannot be written to: from now on all are left alone");
    return _fills = false;
}

/// `picture`, the wanted one, has just come. Its entry, or null if the others are to be left alone; then nothing is known of them any more
Display::OtherPictures<BroadcomBCM2712Display::Other>::Entry *BroadcomBCM2712Display::noteOther(const Compositor::Image *picture)
{
    const bool wasKnown = _otherPictures.isKnown;
    _otherPictures.isKnown = false;
    if (picture == nullptr || picture->format != screen::kFormatBGRA || picture->isStrict || picture->width != _held.width || picture->height != _held.height) {
        return nullptr;
    }
    _otherPictures.each([this](Display::OtherPictures<Other>::Entry &one) {             // of a WindowServer that is gone, or given back: held by nobody but us, so it does not come again
        const swapparts::Surface *const surface = part(one.key.surface);
        const uint32_t ours = 1 + (_surfaces.holds(one.key.surface) ? 1 : 0) + _wanted.references(surface) + _onScreen.references(surface) + _inOthers.references(surface) + _pointerRead.references(surface);
        if (one.key.surface != wantedPicture() && static_cast<uint32_t>(one.key.surface->getRetainCount()) == ours) {
            _surfaces.forget(one.key.surface, *this);
            OSSafeReleaseNULL(one.key.map);
            one.key.surface->release();
            _otherPictures.gone(one);
        }
    });
    IOSurface *const layer = wantedPicture();
    auto *entry = _otherPictures.find({ layer, nullptr });
    if (entry == nullptr && !isScreenPicture(layer)) {         // never into anybody else's memory. This one is shown, and the others get all of the next that is WindowServer's
        return nullptr;
    }
    if (entry == nullptr || (_looksForGPU && ++_fillLooks >= 128)) {        // another WindowServer has other pictures; and one may get its GPU later, once the disk is unlocked. This look takes a while, so not each time, and none is wasted on one that has its GPU
        bool hasGPU = !_mayFill;
        const bool isSure = findGPU(hasGPU);
        _fillLooks = isSure ? 0 : 127;                          // not sure: again with the next picture
        _looksForGPU = !isSure || !hasGPU;
        if (const bool may = !hasGPU; may != _mayFill) {
            Log("WindowServer draws %s", may ? "without a GPU: what is new in a picture goes into its others, too" : "with a GPU: its other pictures are left alone");
            _mayFill = may;
            if (!may) {
                forgetOthers();
                entry = nullptr;
            } else {                                            // those that came while nobody was sure are its own already, and get all of the picture now
                bool isMapped = true;
                _otherPictures.each([this, &isMapped](Display::OtherPictures<Other>::Entry &one) { isMapped = isMapped && (one.key.map != nullptr || mapOther(one)); });
                if (!isMapped) {
                    forgetOthers();
                    return nullptr;
                }
            }
        }
    }
    if (entry == nullptr) {
        const auto room = _otherPictures.makeRoom();
        entry = &room.entry;
        if (room.forgets) {                                     // the one that is forgotten may come again, and then what is old in it goes for new
            _fillForgotten->setValue(_fillForgotten->unsigned64BitValue() + 1);
            OSSafeReleaseNULL(entry->key.map);
            entry->key.surface->release();
        }
        layer->retain();
        *entry = { { layer, nullptr }, nullptr, picture->width, picture->height, picture->rowBytes };
        _otherPictures.handedOver(*entry);                      // also with a GPU, so that a new one is noticed
        if (_mayFill && !mapOther(*entry)) {
            forgetOthers();
            return nullptr;
        }
    }
    _otherPictures.handedOver(*entry);
    _otherPictures.isKnown = _mayFill && wasKnown;
    return _mayFill ? entry : nullptr;
}

/// What has just come, `entry`, is held, and `news` says in which cells it was not as what was held before
void BroadcomBCM2712Display::fillOthers(const Display::OtherPictures<Other>::Entry &entry, const uint64_t *news)
{
    uint64_t before, after;
    clock_get_uptime(&before);
    const uint64_t written = _otherPictures.bringOver(entry, _held, news);
    asm volatile("dsb sy" : : : "memory");                      // before the swap ends: from then on WindowServer may draw there, on whatever core
    clock_get_uptime(&after);
    _filled->setValue(_filled->unsigned64BitValue() + written);
    if (const uint64_t took = microseconds(after - before); took > _fillMost->unsigned64BitValue()) {
        _fillMost->setValue(took);
    }
}

/// The screen is off, and shows nothing of it: but what WindowServer draws meanwhile must be known for its other pictures. With a GPU nobody needs to know what is in it. Waking reads it whole in any case
void BroadcomBCM2712Display::followInTheDark()
{
    if (_heldMemory == nullptr || _others[0].screen.pixels != nullptr) {
        return;
    }
    Compositor::Image layer;
    _inOthers.begin(_wanted.picture().surface);
    const Compositor::Image *const picture = imageOf(wantedPicture(), layer);
    if (const auto *const entry = noteOther(picture); entry != nullptr) {
        uint64_t *const news = _others[1].screen.lacks;
        uint64_t count = 0;
        const Compositor::Rows rows(picture, _held.width);
        for (uint32_t y = 0; y < _held.height; y++) {
            news[y] = _held.take(y, rows, false, count);
            _side.screen.lacks[y] |= news[y];
        }
        fillOthers(*entry, news);
    }
    if (picture != nullptr || wantedPicture() == nullptr) {
        _inOthers.succeeded();
    } else {
        _inOthers.failed();
    }
}

/// The pointer's image out of ordinary memory, as reading it where it is mapped is slow: it is drawn with each move, and changes rarely. Read anew if somebody has written in it since, and now and then in any case, as in the pages
const Compositor::Image *BroadcomBCM2712Display::pointer()
{
    const swapparts::Pointer &wanted = _wanted.pointer();
    const bool isAnother = _pointerRead.needsImage(wanted);
    if (wanted.surface == nullptr) {
        if (isAnother) {
            _pointerRead.begin(wanted);
            _pointerRead.succeeded();
        }
        return nullptr;
    }
    if (isAnother || ++_pointerUses >= screen::kMendingTurns) {
        _pointerRead.begin(wanted);
        const Compositor::Image *image = imageOf(apple(wanted.surface), _pointer);
        const uint32_t size = image != nullptr && image->format == screen::kFormatBGRA && image->width <= kMostOfPointer && _pointerPixels != nullptr ? 4 * image->width : 0;
        if (size == 0 || image->height > kMostOfPointer) {
            _pointerRead.failed();
            return image;                               // larger than any that macOS has, or of a kind that is not drawn: as it is mapped
        }
        bool isOther = _pointerShape == 0 || image->width != _pointerWidth || image->height != _pointerHeight;
        for (uint32_t y = 0; y < image->height; y++) {
            uint32_t row[kMostOfPointer], *const kept = _pointerPixels + static_cast<size_t>(y) * image->width;
            const uint32_t *const from = reinterpret_cast<const uint32_t *>(image->bytes + static_cast<size_t>(y) * image->rowBytes);
            for (uint32_t x = 0; x < image->width; x++) {
                row[x] = Compositor::load(from + x);        // as Compositor::Image::isStrict says
            }
            if (isOther || memcmp(kept, row, size) != 0) {
                memcpy(kept, row, size);
                isOther = true;
            }
        }
        _pointerWidth = image->width;
        _pointerHeight = image->height;
        _pointerShape += isOther ? 1 : 0;
        _pointerShape += _pointerShape == 0 ? 1 : 0;
        _pointer.bytes = reinterpret_cast<const uint8_t *>(_pointerPixels);
        _pointer.rowBytes = size;
        _pointerRead.succeeded();
        _pointerUses = 0;
    }
    return &_pointer;
}

#pragma mark - What Apple's class asks for during a swap

// Whose pictures are prepared, and by whom. Apple's class would prepare each one in swap_layer_map() and complete it when another takes its place, in surface_layer_unmap(). We prepare only what we read, and for as long as we
// do (viewCached(), keepStraight()), so both do nothing here. Two ways of the class do not ask us, though (read in 26.5 and 27.3.1):
// - A swap that it gives up, swap_complete_gated(false), goes to its own surface_unmap() directly, which completes the picture. If nobody has prepared it the kernel stops ("Assertion failed: _wireCount"), at a
//   waking, for example, when WindowServer waits until nothing is queued; or, if it is one that we read just then, our own is taken away. prepareForGivingUp() gives the class what it takes. The GPU's driver has
//   descriptors of its own for the same pages, so his are never touched
// - abort_swap_gated() completes a picture only if it has a DMA command of the class's, which there is none without a translator. So preparing each in swap_layer_map() would leave those prepared for ever.

uint64_t BroadcomBCM2712Display::swap_layer_map(IOMFBSwapIORequest *request, unsigned int layer) { return frame::mapLayer<IOSurface>(this, request, layer); }

uint64_t BroadcomBCM2712Display::surface_layer_map(IOMFB::AP::DisplayedData *, unsigned int, IOSurface *surface) { return frame::mapDefaultPicture(surface); }

uint64_t BroadcomBCM2712Display::surface_layer_unmap(IOMFB::AP::DisplayedData *, unsigned int) { return 0; }

/// Just before the class gives up its current swap: what its surface_unmap() completes is prepared once, by the same conditions as there. Its deviceUnlockSurface(1) changes nothing, so no lock is needed.
/// Memory that cannot be prepared must not be completed: then the class does not get to see that picture, which stays held for good. That is one picture lost, and not the kernel
void BroadcomBCM2712Display::prepareForGivingUp(IOMFBSwapIORequest *request)
{
    for (unsigned i = 0; i < swaps::kLayers; i++) {
        IOSurface *surface = surfaceOf(request, i);
        if ((swaps::ChangedLayers::read(request) >> i & 1) == 0 || surface == nullptr || surface == places::DefaultPicture::read(this) ||
            surface == places::IdlePicture::read(this)) {
            continue;
        }
        IOMemoryDescriptor *memory = surface->getMemoryDescriptor();
        if (memory == nullptr || memory->prepare() != kIOReturnSuccess) {
            Log("a picture of a swap that is given up cannot be prepared: it stays held");
            swaps::ChangedLayers::write(request, swaps::ChangedLayers::read(request) & ~(1u << i));
            continue;
        }
        surface->prepare();
    }
}

/// A swap that was shown. Also ours from inside the class's giving up, when that has come back to us for the dark. Without a queue this is where its record ends: the refresh has been noted, and the class has told nobody yet
uint64_t BroadcomBCM2712Display::swap_complete_gated()
{
    if (!_queues && _pace.isUsed() && _pace.isOpen()) {
        _pace.told(now(), microsecondsTo(places::LastBlankTime::read(this)));
        _pace.end(now());
    }
    const bool gaveUp = _givesUp;
    _givesUp = false;
    const uint64_t result = IOMobileFramebufferLegacy::swap_complete_gated();
    _givesUp = gaveUp;
    publishLostReports();
    return result;
}

/// The current swap and all that wait are given up: WindowServer has waited for 5 s for one, or has been woken three times and still not found the queue empty. The class then calls notify_swap_done_gated() for each
uint64_t BroadcomBCM2712Display::clear_up_swap_queue_gated()
{
    const bool gaveUp = _givesUp;
    _givesUp = true;
    _next.enter();
    const uint64_t result = IOMobileFramebufferLegacy::clear_up_swap_queue_gated();
    _next.leave();
    _givesUp = gaveUp;
    publishLostReports();
    lookAgain();
    return result;
}

/// Each swap that the class itself takes out of the queue, which it must still be in: it never comes to receive(), and WindowServer is told all the same. Those that NextSwap has it sort out above all, but also the
/// class's own. In the dark the class comes back to run() from inside, and when it is done there is no current swap for it: one that was begun there would be lost, and WindowServer would never hear of it
uint64_t BroadcomBCM2712Display::dropSwap_gated(IOMFBSwapIORequest *request, bool isShown)
{
    count(kDroppedSwaps);
    const bool wasEnding = _isEnding, gaveUp = _givesUp;
    _isEnding = true;
    _givesUp = !isShown;
    _next.enter();
    const uint64_t result = IOMobileFramebufferLegacy::dropSwap_gated(request, isShown);
    _next.leave();
    _isEnding = wasEnding;
    _givesUp = gaveUp;
    publishLostReports();
    lookAgain();
    return result;
}

/// The class has ended swaps, and from inside that none is begun. If it did so by itself, nobody else comes for those that are left. beginSwaps() sets the timer anew or takes it back
void BroadcomBCM2712Display::lookAgain()
{
    if (_queues && !_isEnding && !_isUnderWay && !_next.isInside() && swapparts::firstOf(this) != nullptr) {
        _end->setTimeoutUS(1'000);
    }
}

/// Asked by dropNoOpSwaps_gated(): a swap that changes nothing is not begun, and WindowServer is told that it was shown. The class compares the surfaces and their places with what ended as shown last. That is not what is on the
/// screen after swaps were given up that we had taken already, after the dark, or if somebody has drawn in the surface since. Then the swap is taken like any other, which costs one refresh at most. In the dark that matters only
/// to WindowServer's other pictures
uint64_t BroadcomBCM2712Display::swapWillChangeDisplayedData(IOMFBSwapIORequest *request) const
{
    if (const uint64_t changes = IOMobileFramebufferLegacy::swapWillChangeDisplayedData(request); (changes & 1) != 0) {
        return changes;
    }
    swapparts::Swap swap = swapparts::readSwap(part(request));
    if (swap.surface[0] == nullptr && _wanted.picture().kind == PictureKind::NoneYet && keepsUnknown()) {
        swap.changes &= ~swapparts::kPictureBit;        // it would change nothing, now or later
    }
    const swapparts::Seen *const pictures[] = { _state.lit ? &_onScreen : &_inOthers };
    const swapparts::PointerSeen *const pointers[] = { &_pointerRead };
    return swapparts::wouldChange(swap, _wanted, { pictures, _state.lit || _fills ? 1u : 0u, pointers, _state.lit ? 1u : 0u }) ? 1 : 0;
}

/// The port still shows a picture from before the dark that nobody here knows any more. So nothing can be laid over it, and WindowServer's taking away none changes nothing
bool BroadcomBCM2712Display::keepsUnknown() const { return _kind.keepsPicture && _painting.hadPicture(); }

/// One of the queue is Apple's current swap from now on. False: there is one already, or this one is gone
bool BroadcomBCM2712Display::makeCurrent(swapparts::Request *request)
{
    const swapparts::Taking taking = swapparts::makeCurrent(_kernel, request);
    if (taking == swapparts::Taking::Damaged) {
        stopForQueue();
    }
    if (taking != swapparts::Taking::Taken) {
        return false;
    }
    _current = swapparts::numberOf(request);
    return true;
}

/// Whoever goes on writes into memory that is no swap's any more. Apple's class stops the kernel then, too
void BroadcomBCM2712Display::stopForQueue() { panic("BroadcomBCM2712Display: the class's queue of swaps does not hold together"); }

/// WindowServer plans its next picture only when this call is over: whatever is done in it counts for WindowServer's own time, and a picture that ends just after its tick costs a whole refresh more (it needs
/// 15 to 17 ms of its own, and the copy 4 to 5). With a queue of the kind 2 only the work loop's thread is woken here, and that copies. The surface stays in use until the swap is ended
uint64_t BroadcomBCM2712Display::swap_begin_gated()
{
    forgetOldColours();
    if (_pace.isUsed()) {
        noteComing();
    }
    if (_copiesItself) {
        _begin->interruptOccurred(nullptr, nullptr, 0);
        return 0;
    }
    if (_queues) {
        beginSwaps();
        return 0;
    }
    showWaiting();
    return 0;
}

/// Without a queue: all that wait are shown and ended here, one after the other, and whoever has sent one waits for that.
void BroadcomBCM2712Display::showWaiting()
{
    const swapparts::CourseEnd end = _course.run(_period);
    if (end.damaged) {
        stopForQueue();
    }
    if (_state.lit) {
        _port->mayTurn();                               // only to let it look, as in drawNow(): the wait that is over and the time until the next swap can be a whole picture together
    }
    if (end.later && _end != nullptr) {
        _end->setTimeoutUS(microsecondsUntil(end.askAt));
    }
}

/// What the course asks for each swap. The gate stays closed
swapparts::Drawing BroadcomBCM2712Display::drawNow(const swapparts::Swap &swap)
{
    draw(receive(swap));
    if (_pace.isUsed() && _pace.goesAtOnce()) {
        return { swapparts::EndsBy::Nothing, refreshBegan() };
    }
    if (_followsPort && _refresh.isPossible()) {
        return { swapparts::EndsBy::Refresh };
    }
    // A port with pictures in turn sees that it has begun the next one by its row, if that is smaller than at the last look. Swaps end a whole picture of the mode apart: without a look in between the row could be the same each
    // time, and turn() would wait for a picture that has been free for long
    if (const swapparts::Ticks left = _beat.wait(_kernel.now(), _period); left > _period / 2 && _state.lit && _port->row() != Display::Refresh::kNoRow) {
        _kernel.sleep(left / 2);
        _port->mayTurn();                               // only to let it look
    }
    return { swapparts::EndsBy::Pace };
}

/// Until the port has begun a new picture since noteRefresh(), which may have been before this was called. Not `came` if there is nobody to follow: dark, no row, or it stands
swapparts::Refresh BroadcomBCM2712Display::awaitRefresh(swapparts::Ticks longest)
{
    for (const swapparts::Ticks from = _kernel.now();; IOSleep(_refresh.sleep() / 1000)) {
        const auto end = _refresh.look(now(), _port->row());
        if (end == Display::Refresh::End::begun) {
            const swapparts::Ticks began = refreshBegan();
            noteRefresh();                              // should this be asked once more, the one after is meant
            return { true, began };
        }
        if (end == Display::Refresh::End::stands || _kernel.now() - from >= longest) {
            return { };
        }
    }
}

/// For a timer, which may come sooner than that without harm
uint32_t BroadcomBCM2712Display::microsecondsUntil(swapparts::Ticks time) const
{
    const int64_t left = microsecondsTo(time);
    return left < 1 ? 1 : left < 1'000'000 ? static_cast<uint32_t>(left) + 1 : 1'000'000;
}

#pragma mark - Swaps that nobody waits for with the gate closed

/// With bcm2712-display-queue=3 only the work loop's thread begins swaps and copies, and opens the gate while it does. As long as _isCopying is set all that show() touches is that thread's alone: the pictures, what is
/// held, the pages and the port. Whoever is to change any of it, or the state that decides about it, calls this first, with the gate closed. After it no copy is under way, and none begins before the gate opens.
/// Whoever is on the copying thread itself never finds a copy under way. The display is not stopped meanwhile: letGo() lets all out first
void BroadcomBCM2712Display::waitForCopy()
{
    if (_isCopying) {
        const bool gaveUp = _givesUp;                   // whoever has the gate meanwhile may give up swaps, too, and leaves this as he found it, or not
        _waiting++;                                     // no other copy goes before this
        while (_isCopying) {
            gate()->commandSleep(&_isCopying, THREAD_UNINT);
        }
        _givesUp = gaveUp;
        if (--_waiting == 0) {
            gate()->commandWakeup(&_waiting);
        }
        wake();                                         // beginSwaps() has stopped for us
    }
}

/// The gate open for a part of show(), or closed again. Only on the work loop's thread, from swapHasCome(): there the gate is closed once, and nobody further out has a place in Apple's queue in his hands
void BroadcomBCM2712Display::openGate()
{
    _isCopying = true;
    Gate::open(_begin);
}

void BroadcomBCM2712Display::closeGate() { Gate::close(_begin); }

void BroadcomBCM2712Display::copyIsOver()
{
    _isCopying = false;
    if (_waiting != 0) {
        gate()->commandWakeup(&_isCopying);
    }
}

void BroadcomBCM2712Display::wake()
{
    if (_opens) {
        _begin->interruptOccurred(nullptr, nullptr, 0);
    } else {
        beginSwaps();
    }
}

/// While the next page is drawn, and just before: the swaps that the port was given earlier end as soon as it has begun a picture, and reads none that was replaced. WindowServer is told of them then and not after the copy.
/// The thread that copies does not touch the port meanwhile, nor what is shown straight
void BroadcomBCM2712Display::endGiven()
{
    if (_given == 0 || !_before.isPossible()) {
        return;
    }
    const auto end = _before.look(now(), _port->row());
    _hadBegun = _hadBegun || end == Display::Refresh::End::begun;
    if (_hadBegun && !sweepStraight()) {
        _isNext = true;
        const unsigned given = _given;
        _given = 0;
        endSwaps(1 + _joinedCount - given);
    } else if (end != Display::Refresh::End::stands) {
        _end->setTimeoutUS(_hadBegun ? 1'000 : _before.sleep());
    }
}

/// Just before the port is given something: whether what it was given before has been begun already, and may end. `opens`: endGiven() may have seen it, and from here on it cannot tell any more which picture the port begins
void BroadcomBCM2712Display::noteGiving(bool opens)
{
    _hadBegun = _hadBegun || (_before.isPossible() && _before.look(now(), _port->row()) == Display::Refresh::End::begun);
    _isNext = (opens && _isNext) || (_hadBegun && !sweepStraight());
    if (opens) {
        _before = Display::Refresh();
        _hadBegun = false;
    }
}

/// The page that was drawn in is the port's
void BroadcomBCM2712Display::give()
{
    _port->wrote();
    _straightAt = 0;
}

uint32_t BroadcomBCM2712Display::idOfCurrent()
{
    const swapparts::Request *const request = swapparts::currentOf(this);
    return request != nullptr ? swapparts::numberOf(request) : 0;
}

/// Whether Apple's class has ended or given up the swap that brought the picture, while the gate was open and before it was shown. Then nobody keeps WindowServer from drawing in its surface, and the GPU's drawing raises the
/// surface's seed only when it is done, so nothing tells whether what was read is whole
bool BroadcomBCM2712Display::isPictureLost()
{
    return _pictureSwap != 0 && idOfCurrent() != _pictureSwap && queued(_pictureSwap) == nullptr;
}

/// A picture was thrown away, or is shown from where it lies although its swap was given up, and no swap has come since: WindowServer rests, and nobody would ever show it, or take it off the screen. By now whoever drew in its
/// surface is done, and a swap would have come. It is copied, as somebody may draw in it again at any time
bool BroadcomBCM2712Display::showOwed()
{
    if (!_isOwed) {
        return false;
    }
    if (const uint64_t passed = now() - _owedSince; passed < kOwed) {
        _end->setTimeoutUS(static_cast<uint32_t>(kOwed - passed));
        return true;
    }
    _isOwed = false;
    leaveTheirs();
    _pictureSwap = 0;
    _before = Display::Refresh();
    _hadBegun = false;
    _given = 0;
    draw(kNewPicture | kNewPointer, _opens);
    return false;
}

/// Gives to the port what is queued, as far as that can be shown with the next refresh. Called whenever a swap comes and when some have ended
void BroadcomBCM2712Display::beginSwaps()
{
    if (!_queues || _isEnding) {                        // else whoever is ending them comes here afterwards
        return;
    }
    for (bool isPast = _isUnderWay && isOver();; ) {
        if (isPast) {
            endSwaps();
        }
        swapparts::Next next;
        while (!_isUnderWay && _waiting == 0 && (next = _next.next(_kernel)).request != nullptr) {
            if (!_state.lit || _port->mayTurn()) {
                _missed = 0;
            } else if (_missed < kMostMissed) {         // turn() would sleep. A port that stands is left to it all the same: it knows what to do then, and further swaps do not wait here again
                _missed++;
                _end->setTimeoutUS(1'000);
                return;
            }
            if (!makeCurrent(next.request)) {
                break;
            }
            _isUnderWay = true;
            _waited = swapparts::Waited::NotAtAll;
            _hasPicture = false;
            join(receive(swapparts::readSwap(next.request)), true);
        }
        if (_waiting != 0) {                            // they wake us
            return;
        }
        if (!_isUnderWay) {
            if (showOwed()) {                           // it has set the timer
                if (next.later && microsecondsUntil(next.askAt) < kOwed) {
                    _end->setTimeoutUS(microsecondsUntil(next.askAt));
                }
            } else if (next.later) {                    // the first one is too early, and nobody else comes for it
                _end->setTimeoutUS(microsecondsUntil(next.askAt));
            } else {
                _end->cancelTimeout();                  // it may have run for one that was given up since
            }
            return;
        }
        do {
            join(0, false);
        } while (_isNext && _isUnderWay && _waiting == 0);               // some have ended meanwhile: a picture that waited behind them can go now
        isPast = isOver();                              // drawing takes its time, and the row that the sleep goes by has to be that of now
        if (!isPast) {
            waitForEnd();
            return;
        }
    }
}

bool BroadcomBCM2712Display::isJoined(const swapparts::Request *request) const
{
    for (unsigned i = 0; i < _joinedCount; i++) {
        if (_joined[i] == swapparts::numberOf(request)) {
            return true;
        }
    }
    return false;
}

/// Wherever it is in Apple's queue: with most intents a new swap goes before all that wait there. Null if Apple's class has given it up
swapparts::Request *BroadcomBCM2712Display::queued(uint32_t swap)
{
    swapparts::Request *request = swapparts::firstOf(this);
    while (request != nullptr && swapparts::numberOf(request) != swap) {
        request = swapparts::nextOf(request);
    }
    return request;
}

/// Further swaps into the same refresh, so that a move of the pointer and a picture do not cost one each: one picture at most, as WindowServer counts on seeing each, and only if there is memory of the
/// port's that nobody shows. None is taken past another one. All of them are drawn at once, with what `news` says of the one before them; `isFirst`: that one has just been begun, and there is memory for it.
/// Drawing takes its time, and the port may begin its next picture before the page is given. Then what was given before is shown now and ends now; only what was drawn just now waits for the refresh after. If
/// all of it waited, a move of the pointer in the last millisecond of each refresh would cost two of three pictures
void BroadcomBCM2712Display::join(unsigned news, bool isFirst)
{
    const unsigned before = isFirst ? 0 : 1 + _joinedCount;
    const bool hadPicture = !isFirst && _hasPicture;
    bool isFree = isFirst;
    _before = isFirst ? Display::Refresh() : _refresh;
    _hadBegun = !isFirst && _hasBegun;
    _hasPicture = !isFirst ? false : _hasPicture;
    _isNext = false;
    const swapparts::Request *request = swapparts::firstOf(this);
    for (; request != nullptr && _joinedCount < kMostJoined; request = swapparts::nextOf(request)) {
        if (isJoined(request)) {                                    // not always the first ones: one that came since may stand before them
            continue;
        }
        const swapparts::Swap swap = swapparts::readSwap(request);
        isFree = isFree || !_state.lit || _port->mayTurn();
        if (!swapparts::mayBeShown(request) || (swap.changesPicture() && (hadPicture || _hasPicture)) || !isFree) {
            break;
        }
        _joined[_joinedCount++] = swap.number;
        news |= receive(swap);
    }
    _given = _opens ? before : 0;
    endGiven();
    draw(news, _opens);
    if (_opens && before != 0 && _given == 0) {
        return;                                                     // they have ended meanwhile
    }
    _given = 0;
    if (_isNext && before != 0) {
        endSwaps(1 + _joinedCount - before);
    } else {
        _hasPicture = _hasPicture || hadPicture;
    }
}

/// Whether the port has begun a new picture since the last swap was given to it; or, if nobody can say so, whether the mode's time for one has passed since the last end. A port that stands does not
/// hold anybody up for longer than three pictures' time. And whether it reads no picture of WindowServer's any more that has been replaced
bool BroadcomBCM2712Display::isOver()
{
    if (_opens && idOfCurrent() != _current && !sweepStraight()) {       // Apple's class has cleared it away meanwhile: nothing is waited for, but others may be behind it
        return true;
    }
    if (_refresh.isPossible()) {
        const auto end = _refresh.look(now(), _port->row());
        _hasBegun = _hasBegun || end == Display::Refresh::End::begun;
        const bool isRead = sweepStraight();            // with the swap's end WindowServer may draw in the picture before
        if (end == Display::Refresh::End::stands && isRead && _stillRead != nullptr) {
            _stillRead->addValue(1);                    // a port that goes on never comes here
        }
        return end == Display::Refresh::End::stands || (_hasBegun && !isRead);
    }
    return _beat.wait(_kernel.now(), _period) == 0 && (!sweepStraight() || now() - _lastEnd >= 3ull * _pictureTime / 1000);
}

/// Until about then, in two parts, the second one short. The port looks between them, too: it sees that a page is free by its line, which has gone back since it looked last, and from line 6 of one picture to line 8 of the
/// next it would see nothing
void BroadcomBCM2712Display::waitForEnd()
{
    uint32_t microseconds = 1'000;
    if (_refresh.isPossible()) {
        _port->mayTurn();                               // only to let it look
        microseconds = _hasBegun ? 1'000 : _refresh.sleep();    // begun, and still not over: the picture before is read by the other port, or once more by this one
        microseconds = microseconds > kLastTimer + 1'000 ? microseconds - kLastTimer : microseconds;
    } else if (const swapparts::Ticks left = _beat.wait(_kernel.now(), _period); left != 0) {
        uint64_t nanoseconds;
        absolutetime_to_nanoseconds(left, &nanoseconds);
        microseconds = static_cast<uint32_t>(nanoseconds / 1000) + 1;
        _waited = swapparts::Waited::ByPace;
    }
    _end->setTimeoutUS(microseconds);
}

void BroadcomBCM2712Display::refreshIsDue(OSObject *owner, IOTimerEventSource *)
{
    auto *that = static_cast<BroadcomBCM2712Display *>(owner);
    if (that->_isCopying) {
        that->endGiven();
    } else if (that->_queues) {
        that->wake();
    } else {
        that->showWaiting();
    }
}

void BroadcomBCM2712Display::swapHasCome(OSObject *owner, IOInterruptEventSource *, int)
{
    static_cast<BroadcomBCM2712Display *>(owner)->beginSwaps();
}

/// For the record: when each swap of the queue was seen first, as it may be taken later and by another thread
void BroadcomBCM2712Display::noteComing()
{
    for (const swapparts::Request *request = swapparts::firstOf(this); request != nullptr; request = swapparts::nextOf(request)) {
        const uint32_t swap = swapparts::numberOf(request);
        bool isKnown = false;
        for (const Coming &one : _coming) {
            isKnown = isKnown || (one.at != 0 && one.swap == swap);
        }
        if (!isKnown) {
            _coming[_comings++ % kComings] = { swap, now(), current_thread() };
        }
    }
}

/// All that are under way, in their order, but for the last `keeps`: they were given to the port after it had begun the picture with which the others end. What is only queued stays there. The surfaces that were shown before
/// them are read no more: they were copied, or isOver() has asked the port. Apple's class may come back to run() from inside: it finds nothing under way then
void BroadcomBCM2712Display::endSwaps(unsigned keeps)
{
    if (!_isUnderWay) {
        return;
    }
    _isUnderWay = false;
    _isEnding = true;
    if (_isStraight && !_isLoose && isPictureLost()) {               // the port reads a picture that WindowServer may draw in now. If the next one does not come soon, it gets a copy: showOwed()
        _isOwed = _isLoose = true;
        _owedSince = now();
    }
    settleStraight(keeps);
    _lastEnd = now();
    // From now on Apple's class keeps the picture's surface as that of what is shown; but only if its swap is still there. One that was cleared away or taken back meanwhile was never shown for the class, and whoever has the
    // surface may draw in it: isPictureLost() goes on saying so
    bool isShown = idOfCurrent() == _pictureSwap;
    for (unsigned i = 0; i < _joinedCount - keeps; i++) {
        isShown = isShown || (_joined[i] == _pictureSwap && queued(_joined[i]) != nullptr);
    }
    _pictureSwap = isShown ? 0 : _pictureSwap;
    tellBlank();
    _beat.ended(_kernel.now(), _period, _refresh.isPossible() ? swapparts::Waited::ForRefresh : _waited);
    _waited = swapparts::Waited::NotAtAll;
    if (_pace.isUsed()) {
        _pace.told(now(), microsecondsTo(places::LastBlankTime::read(this)));
        _pace.end(now(), keeps);
    }
    const unsigned ends = _joinedCount - keeps;                 // of the joined ones
    swap_complete_gated();
    for (unsigned i = 0; i < ends; i++) {
        if (swapparts::Request *request = queued(_joined[i]); request != nullptr && makeCurrent(request)) {            // else Apple's class has ended it
            swap_complete_gated();
        }
    }
    unsigned left = 0;
    for (unsigned i = ends; i < _joinedCount; i++) {
        if (swapparts::Request *request = _isUnderWay ? nullptr : queued(_joined[i]); request != nullptr && makeCurrent(request)) {
            _isUnderWay = true;                                 // the first of those that stay is Apple's current one now
        } else {
            _joined[left++] = _joined[i];
        }
    }
    _joinedCount = _isUnderWay ? left : 0;
    _isEnding = false;
}

void BroadcomBCM2712Display::draw(unsigned news, bool opens)
{
    if (_state.lit && news != 0) {                                   // else the layers are kept for the waking
        show((news & kNewPointer) != 0, opens);
    } else if (_fills && (news & kNewPicture) != 0) {
        followInTheDark();
    }
}

/// Whether a swap was begun before that one. Apple's class numbers them one after the other
static bool isOlder(uint32_t swap, uint32_t than) { return than != 0 && than - swap - 1 < 0x1000; }

/// What the swap brings is what is drawn from now on. Returns what is new. Two moves of the pointer that wait together stand the wrong way round in Apple's queue, as each goes before all others, and a picture may bring
/// a pointer from before the last move: where the pointer is a layer an older one does not take the place of a newer one
unsigned BroadcomBCM2712Display::receive(const swapparts::Swap &swap)
{
    using swapparts::kPictureBit, swapparts::kPointerBit;
    _server = _fills ? static_cast<uint32_t>(proc_selfpid()) : 0;       // with the firmware's picture and without a queue this is WindowServer's own call
    uint32_t updates = isStale(swap.number) ? 0 : swap.changes;         // one from before ends like any other, a picture in a refresh of its own, and brings nothing
    bool isNowEmpty = false;
    noteRefresh();
    if (_pace.isUsed()) {
        beginPace(swap.number, updates);
        if (swap.fromSender != 0) {
            _pace.theirs(microsecondsTo(swap.fromSender), now());
        }
        if (swap.wanted != 0) {
            _pace.wanted(microsecondsTo(swap.wanted), now());
        }
    }
    if (_state.dark) {
        count(kSwapsWhileDark);
    }
    for (unsigned i = 2; i < swapparts::kLayers; i++) {     // the bit without a surface only takes the layer away, as after a change of the mode
        if ((updates >> i & 1) != 0 && swap.surface[i] != nullptr) {
            IOSurface *const surface = apple(swap.surface[i]);
            if (_unknowns++ < 3) {
                Log("a picture for layer %u, of format %08x: it is not shown", i, surface->getPixelFormat());
            }
            if (_takesFilms && _films++ < 3) {
                describeFilm(surface);
            }
            count(kOtherLayers);
        }
    }
    const uint32_t width = places::Width::read(this), height = places::Height::read(this);
    if ((updates & kPictureBit) != 0) {
        IOSurface *const surface = apple(swap.surface[0]);
        if (surface != nullptr && width != 0 && (surface->getWidth() != width || surface->getHeight() != height)) {
            count(kSwapsOfAnotherSize);
        }
        if (surface != nullptr || !_state.lit) {
            _wanted.take(swap, kPictureBit);
            if (surface == nullptr && keepsUnknown()) {
                _wanted.noPicture(PictureKind::NoneYet);
            }
            _pictureSwap = swap.number;
            _isOwed = _isLoose = false;                         // this one is new and whole
            if (surface != nullptr) {
                _state.isAsked = _state.isLeftAlone = false;    // a WindowServer is there again
            }
            if (surface != nullptr && _state.isWaiting) {       // the port gets its mode once this swap is over
                _watch->setTimeoutUS(1'000);
            }
            if (surface != nullptr && _state.lit) {
                noteFirstPicture();
            }
        } else if (!_kind.isAsBefore) {                 // on the firmware's screen the picture stays as it is
            count(kEmptySwapsWhileLit);
            isNowEmpty = _wanted.picture().kind != PictureKind::TakenAway && !_painting.isTextThere();       // before the first picture the kernel's text stays
            if (isNowEmpty) {
                empty();
            } else {
                _wanted.noPicture(PictureKind::TakenAway);
            }
        } else {                                        // but as a copy, which is drawn before this swap ends: from then on WindowServer may draw in its surface
            leaveTheirs();
            _isLoose = true;
            if (wantedPicture() == nullptr && !keepsUnknown()) {
                _wanted.noPicture(PictureKind::TakenAway);
            }
        }
    }
    if (_ordersPointers && (updates & kPointerBit) != 0 && isOlder(swap.number, _cursorSwap)) {
        updates &= ~kPointerBit;
    }
    if ((updates & kPointerBit) != 0) {
        _cursorSwap = swap.number;
        _wanted.take(swap, kPointerBit);
        if (_pace.isUsed()) {
            const swapparts::Pointer &pointer = _wanted.pointer();
            _pace.pointer(pointer.surface, pointer.surface != nullptr ? _kernel.mark(pointer.surface).begun : 0, pointer.place.x, pointer.place.y);
        }
    }
    if (_firstSwaps.taken(swap, _state.lit, swapparts::KernelSide::factsOf(swap.changesPicture() ? swap.surface[0] : nullptr), width, height)) {
        if (_teller == nullptr) {
            writeFirstSwaps();
        } else {
            retain();                                   // until it has run
            if (thread_call_enter(_teller)) {
                release();                              // it waits already, and holds us
            }
        }
    }
    const uint64_t swaps = _firstSwaps.count();
    _numbers[kSwaps]->setValue(swaps);
    _numbers[kLate]->setValue(_port->late());
#ifdef COUNT_REFUSALS
    if (swaps % 1000 == 0 || (swaps & (swaps - 1)) == 0) {       // 1, 2, 4, 8, ..., so that a run with few swaps shows them too
        showRefusals();
    }
#endif
    _hasPicture = _hasPicture || swap.changesPicture();
    return ((updates & kPictureBit) != 0 ? kNewPicture : 0) | ((updates & kPointerBit) != 0 || isNowEmpty ? kNewPointer : 0);
}

/// The lines of the first swaps, on a thread of the kernel's and with the gate open: a line takes a serial port up to 10 ms, and nobody's swap waits for that
void BroadcomBCM2712Display::tellOfFirstSwaps(thread_call_param_t display, thread_call_param_t)
{
    auto *that = static_cast<BroadcomBCM2712Display *>(display);
    that->writeFirstSwaps();
    if (__c11_atomic_exchange(&that->_asksForGPU, false, __ATOMIC_ACQ_REL)) {
        that->sayWithoutGPU();
    }
    that->release();
}

void BroadcomBCM2712Display::writeFirstSwaps()
{
    const char name[] = { 'p', 'o', 'r', 't', static_cast<char>('0' + _kind.number), 0 };
    swapparts::KernelSide::writeLines(_firstSwaps, name);
}

/// From now to a time of Apple's class, whose clock it is
int64_t BroadcomBCM2712Display::microsecondsTo(uint64_t time) const
{
    const uint64_t current = get_current_absolute_time();
    uint64_t apart;
    absolutetime_to_nanoseconds(time > current ? time - current : current - time, &apart);
    return time > current ? static_cast<int64_t>(apart / 1000) : -static_cast<int64_t>(apart / 1000);
}

/// When the port began the picture that it is at, by the class's clock, if the port is followed. 0: nobody knows. By its row that is never quite the same twice, but for one refresh it has to be: else it would be noted as two
swapparts::Ticks BroadcomBCM2712Display::refreshBegan()
{
    const uint32_t row = _followsPort && _state.lit ? _port->row() : Display::Refresh::kNoRow;
    if (row == Display::Refresh::kNoRow) {
        return 0;
    }
    uint64_t ago;
    nanoseconds_to_absolutetime(1000ull * Display::Refresh::sinceBegin(row, _side.screen.height, _pictureTime / 1000), &ago);
    const swapparts::Ticks began = _kernel.now() - ago;
    if (began + _period / 4 < _lastBegan || began > _lastBegan + _period / 4) {
        _lastBegan = began;
    }
    return _lastBegan;
}

/// The refresh with which swaps end, noted with Apple's class: WindowServer is told its time. That is now; or, if the port is followed, when it has really begun the picture that it is at
void BroadcomBCM2712Display::tellBlank()
{
    const swapparts::Ticks began = refreshBegan();
    swapparts::noteRefresh(this, began != 0 ? began : _kernel.now(), _period);
}

void BroadcomBCM2712Display::noteRefresh()
{
    _hasBegun = false;
    if (_followsPort) {
        _refresh = Display::Refresh(now(), _state.lit ? _port->row() : Display::Refresh::kNoRow, _side.screen.height, _pictureTime / 1000);
    }
}

/// Draws what is new since the last time. `opens`: with the gate open, but for the page's begin and end
void BroadcomBCM2712Display::show(bool cursorIsNew, bool opens)
{
    const swapparts::Picture &wanted = _wanted.picture();
    if (wanted.kind == PictureKind::NoneYet && keepsUnknown()) {        // awake again, and only the pointer has come: the screen still has the picture from before the dark, but not we, so nothing can be drawn over it
        return;
    }
    const swapparts::Paint paint = _painting.ask(wanted.kind == PictureKind::There, screenIsBehind(), cursorIsNew, false);      // whoever calls for a screen that has lost its picture says that the pointer is new
    if (paint.firstPicture) {
        _port->endConsole();
    }
    if (!paint.draw) {
        return;
    }
    if (_isOwed && (opens || _isStraight)) {            // a move of the pointer after a lost picture: whoever draws in its surface may still do so, and nothing here holds a whole one. showOwed() brings both
        if (now() - _owedSince >= kOwed) {
            _pictureSwap = 0;                           // as there: or it would be lost anew with each move, and nothing be shown as long as the pointer moves
            leaveTheirs();
        } else if (!_isStraight || (opens && screenIsBehind())) {
            return;
        }
    }
    const Compositor::Image *const cursor = _port->hasPointer() ? pointer() : nullptr;       // else compose() asks for it
    if ((!screenIsBehind() && movePointer(cursor, opens)) || showStraight(cursor, opens)) {
        return;
    }
    leaveTheirs();
    turn();
    const bool isLayer = point(cursor);                 // asked anew: turn() may have given up what the port has of its own
    const bool isPaced = _pace.isUsed() && _pace.isOpen();
    if (isPaced) {
        _pace.surface(wantedPicture());
        _pace.turned(now());
    }
    const uint64_t pixels = _pixels;
    if (opens) {                                        // the pointer is small, and is read before: its swap may be given up meanwhile, and WindowServer draw in it
        _takenPointer = isLayer ? nullptr : pointer();
        _hasTakenPointer = true;
        openGate();
    }
    const uint32_t news = compose(!isLayer);
    if (opens) {
        closeGate();
        _hasTakenPointer = false;
    }
    if (isPaced) {
        _pace.copied(now(), _pixels - pixels, _port->row());
    }
    noteGiving(opens);
    const bool isLost = opens && _hasRead && isPictureLost();       // else the picture came from what is held, and nobody can spoil it. The page stays ours, and what is read next goes into it
    if (_hasRead && !isLost && (_holdsPicture || wantedPicture() == nullptr)) {
        _onScreen.succeeded();
    } else if (_hasRead) {                              // half of another picture is held, or this one cannot be mapped now, and WindowServer does not know that it should send it again
        _onScreen.failed();
    }
    if (isLost) {
        _toCheck.trust = nullptr;
        _isOwed = _isLoose = true;
        _owedSince = now();
        _isPainted = true;                              // no move of the pointer may give it
    } else {
        _isOwed = false;
        give();
        _isPainted = !isLayer && wantedPointer() != nullptr;
    }
    noteRefresh();
    if (isPaced) {
        _pace.looked(now(), news);
    }
    if (_toCheck.trust != nullptr) {
        if (opens) {
            openGate();
        }
        check(_toCheck.picture, _toCheck.rows, *_toCheck.trust, opens);
        _toCheck.trust = nullptr;
    }
    if (opens) {
        copyIsOver();
    }
}

/// Only the pointer is new: with a port that shows it by itself nothing is drawn, and the picture stays. False: not so, or it has to go out of the picture first, or into it
bool BroadcomBCM2712Display::movePointer(const Compositor::Image *cursor, bool opens)
{
    if (_isPainted || !_usesLayer || !_port->hasPointer()) {
        return false;
    }
    for (unsigned milliseconds = 0; !_port->mayTurn(); milliseconds++) {        // two pictures' time at 60 Hz, and only without a queue, with which somebody has asked before
        if (_queues || milliseconds == 34) {
            return false;                               // turn() knows what to do with a port that stands
        }
        IOSleep(1);
    }
    if (!point(cursor)) {
        return false;
    }
    noteGiving(opens);
    if (!_isStraight) {
        give();
    } else if (!_port->showOther(_straightPicture.address, _straightPicture.rowBytes)) {
        return false;
    }
    noteRefresh();
    count(kPointerMoves);
    return true;
}

/// The port shows this pointer by itself from the next wrote() on. False: it has to be drawn
bool BroadcomBCM2712Display::point(const Compositor::Image *cursor)
{
    BroadcomBCM2712DisplayPort::Pointer pointer = { };
    if (cursor != nullptr) {
        const bool isOurs = cursor->bytes == reinterpret_cast<const uint8_t *>(_pointerPixels);     // else it is as it is mapped, and has no number
        pointer = { reinterpret_cast<const uint32_t *>(cursor->bytes), cursor->width, cursor->height, cursor->rowBytes, _wanted.pointer().place.x, _wanted.pointer().place.y, isOurs ? _pointerShape : 0 };
    }
    const bool isTaken = _port->point(_usesLayer ? pointer : BroadcomBCM2712DisplayPort::Pointer { }) && _usesLayer;
    _isLayered = isTaken && cursor != nullptr;
    return isTaken;
}

/// Whether the screen has something else than what WindowServer wants on it
bool BroadcomBCM2712Display::screenIsBehind() const { return _onScreen.needs(_wanted.picture().surface); }

IOSurface *BroadcomBCM2712Display::wantedPicture() const { return apple(_wanted.picture().surface); }
IOSurface *BroadcomBCM2712Display::wantedPointer() const { return apple(_wanted.pointer().surface); }

#pragma mark - Pictures from where they lie

/// Pictures shown from where they lie, and the switches for that, before anything is shown. It needs swaps that end from the timer: with the gate closed nobody could wait for the picture before to be read no more
void BroadcomBCM2712Display::prepareStraight()
{
    _usesLayer = true;
    uint32_t sums = 0;
    const uint32_t way = _port->ways().straight;
    _ordersPointers = _port->ways().pointer;
    PE_parse_boot_argn("bcm2712-display-sums", &sums, sizeof(sums));
    _hasSwitches = _port->hasPointer();
    if (way != 1 && way != 2) {
        return;
    }
    if (!_queues || _kind.keepsPicture || !_port->hasPointer()) {
        Log("every picture is copied: bcm2712-display-straight needs %s", !_queues ? "a queue, and bcm2712-display-queue=0 or a missing timer has taken it away" : _kind.keepsPicture ? "a screen that goes black" : "the pointer's layer, and the port has none");
        return;
    }
    _straightWay = way;
    _showsStraight = way == 1;
    for (uint32_t i = 0; i < static_cast<uint32_t>(Display::Way::kWays); i++) {
        publishWay(_ways[i], Display::nameOf(static_cast<Display::Way>(i)));
    }
    publishWay(_stillRead, "Straight Pictures Still Read When the Next Swap Ended");
    _sums = sums == 1;
    if (_sums) {
        publishWay(_unfinished, "Straight Pictures Not Finished When They Came");
        publishWay(_drawnIn, "Straight Pictures Drawn In While Shown");
    }
    setProperty("Shows Pictures Straight", _showsStraight);
    Log("WindowServer's pictures are shown from where they lie, if they are one piece of memory%s%s", _showsStraight ? "" : ", once somebody switches it on", _sums ? "; with sums" : "");
}

#pragma mark - Films as layers of their own, for one question

/// bcm2712-display-films: 1 films are not declined, 2 only once somebody switches it on. To see whether macOS hands us one: "Swaps With Another Layer" counts it, and it stays black. publishLimits() has said it first.
/// Whether somebody who looked before looks again nobody has said: a new WindowServer does
void BroadcomBCM2712Display::takeFilms(bool isWanted)
{
    _takesFilms = isWanted;
    _films = 0;
    setProperty("IOMFBYUVSupportKey", isWanted);
    Log("films are %s", isWanted ? "not declined; one that comes stays black" : "declined");
}

/// How such a picture lies in memory: that decides whether the picture unit could read it there. No addresses
void BroadcomBCM2712Display::describeFilm(IOSurface *surface)
{
    const uint32_t planes = surface->getPlaneCount();
    Log("it has %llu x %llu and %u planes; its pixels begin at %llu", surface->getWidth(), surface->getHeight(), planes, surface->getBaseOffset());
    for (uint32_t i = 0; i < planes && i < 4; i++) {
        Log("plane %u: %u rows of %llu bytes, at %llu", i, static_cast<uint32_t>(surface->getPlaneHeight(i)), static_cast<uint64_t>(surface->getPlaneBytesPerRow(i)), surface->getPlaneOffset(i));
    }
    IOMemoryDescriptor *memory = surface->getMemoryDescriptor();
    if (memory == nullptr || memory->prepare() != kIOReturnSuccess) {
        Log("where its memory lies is not to be had");
        return;
    }
    const uint64_t size = memory->getLength();
    uint64_t longest = 0, shortest = size;
    uint32_t pieces = 0;
    IOByteCount length = 0;
    for (uint64_t at = 0; at < size; at += length, pieces++) {
        if (memory->getPhysicalSegment(at, &length, kIOMemoryMapperNone) == 0 || length == 0) {
            break;
        }
        length = length < size - at ? length : size - at;
        longest = length > longest ? length : longest;
        shortest = length < shortest ? length : shortest;
    }
    memory->complete();
    Log("%llu bytes in %u pieces, the shortest has %llu, the longest %llu", size, pieces, shortest, longest);
}

void BroadcomBCM2712Display::publishWay(OSNumber *&number, const char *name)
{
    number = OSNumber::withNumber(0ull, 64);
    if (number != nullptr) {
        setProperty(name, number);
    }
}

IOReturn BroadcomBCM2712Display::setProperties(OSObject *properties)
{
    auto *given = OSDynamicCast(OSDictionary, properties);
    if (given != nullptr && !_isStopped && given->getObject("Save Shown") != nullptr) {
        return IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) != kIOReturnSuccess ? kIOReturnNotPrivileged
                                                                                                                      : getWorkLoop()->runAction(&BroadcomBCM2712Display::saveShown, this, given);
    }
    if (OSObject *const asked = given != nullptr && !_isStopped ? given->getObject("Text Console") : nullptr; asked != nullptr) {
        return IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) != kIOReturnSuccess ? kIOReturnNotPrivileged : asked != kOSBooleanTrue ? kIOReturnBadArgument : askForText();
    }
    if (!(_hasSwitches || _filmWay != 0) || _isStopped || given == nullptr ||
        (given->getObject("Show Straight") == nullptr && given->getObject("Pointer Layer") == nullptr && given->getObject("Take Films") == nullptr)) {
        return super::setProperties(properties);
    }
    if (IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) != kIOReturnSuccess) {
        return kIOReturnNotPrivileged;
    }
    return getWorkLoop()->runAction(&BroadcomBCM2712Display::switchWays, this, given);
}

/// For whoever looks for a fault on the screen, with the gate closed: the picture that the port was given last, as it lies in memory, into the caller's own. {"Save Shown" = {"Address", "Length"}}, four bytes for each
/// pixel and no gaps. So neither WindowServer nor the GPU is asked, as they are for a capture. Without the pointer, if that is a layer. Takes some hundredths of a second, in which nothing else is shown
IOReturn BroadcomBCM2712Display::saveShown(OSObject *owner, void *properties, void *, void *, void *)
{
    auto *that = static_cast<BroadcomBCM2712Display *>(owner);
    auto *asked = OSDynamicCast(OSDictionary, static_cast<OSDictionary *>(properties)->getObject("Save Shown"));
    auto *address = asked != nullptr ? OSDynamicCast(OSNumber, asked->getObject("Address")) : nullptr, *length = asked != nullptr ? OSDynamicCast(OSNumber, asked->getObject("Length")) : nullptr;
    that->waitForCopy();
    if (address == nullptr || length == nullptr || that->_isStopped || !that->_state.lit) {
        return that->_state.lit ? kIOReturnBadArgument : kIOReturnOffline;
    }
    const uint8_t *from = reinterpret_cast<const uint8_t *>(that->_side.screen.pixels);
    uint32_t width = that->_side.screen.width, height = that->_side.screen.height, rowBytes = that->_side.screen.rowBytes;
    if (that->_straightAt != 0) {
        from = nullptr;
        for (const Straight &straight : that->_straight) {      // it is held there, even if _surfaces has let go of it since
            if (straight.surface == nullptr || straight.picture.address != that->_straightAt) {
                continue;
            }
            if (const uint8_t *const bytes = that->readable(straight.surface).bytes; bytes != nullptr) {
                from = bytes + straight.surface->getBaseOffset();
                rowBytes = straight.picture.rowBytes;
            }
        }
    }
    const uint32_t size = 4 * width;
    if (from == nullptr || size == 0 || length->unsigned64BitValue() != static_cast<uint64_t>(size) * height) {
        return kIOReturnBadArgument;
    }
    auto *row = static_cast<uint32_t *>(IOMallocData(size));
    IOMemoryDescriptor *to = IOMemoryDescriptor::withAddressRange(address->unsigned64BitValue(), length->unsigned64BitValue(), kIODirectionIn, current_task());
    IOReturn result = row != nullptr && to != nullptr ? to->prepare() : kIOReturnNoMemory;
    if (result == kIOReturnSuccess) {
        for (uint32_t y = 0; y < height && result == kIOReturnSuccess; y++) {
            for (uint32_t x = 0; x < width; x++) {
                row[x] = Compositor::load(reinterpret_cast<const uint32_t *>(from + static_cast<uint64_t>(y) * rowBytes) + x);
            }
            result = to->writeBytes(static_cast<uint64_t>(y) * size, row, size) == size ? kIOReturnSuccess : kIOReturnVMError;
        }
        to->complete();
    }
    OSSafeReleaseNULL(to);
    if (row != nullptr) {
        IOFreeData(row, size);
    }
    return result;
}

/// With the gate closed. Counts from the next picture or move of the pointer on
IOReturn BroadcomBCM2712Display::switchWays(OSObject *owner, void *properties, void *, void *, void *)
{
    return static_cast<BroadcomBCM2712Display *>(owner)->switchTo(static_cast<OSDictionary *>(properties));
}

IOReturn BroadcomBCM2712Display::switchTo(OSDictionary *given)
{
    waitForCopy();
    if (_isStopped) {
        return kIOReturnUnsupported;
    }
    auto *straight = OSDynamicCast(OSBoolean, given->getObject("Show Straight")), *layer = OSDynamicCast(OSBoolean, given->getObject("Pointer Layer")), *films = OSDynamicCast(OSBoolean, given->getObject("Take Films"));
    if ((straight == nullptr && layer == nullptr && films == nullptr) || (straight != nullptr && _straightWay == 0) || (layer != nullptr && !_hasSwitches) || (films != nullptr && _filmWay == 0)) {
        return kIOReturnUnsupported;
    }
    if (films != nullptr) {
        takeFilms(films == kOSBooleanTrue);
    }
    if (straight == nullptr && layer == nullptr) {
        return kIOReturnSuccess;
    }
    if (straight != nullptr) {
        _showsStraight = straight == kOSBooleanTrue;
        setProperty("Shows Pictures Straight", _showsStraight);
    }
    if (layer != nullptr) {
        _usesLayer = layer == kOSBooleanTrue;
        setProperty("Shows the Pointer as a Layer", _usesLayer);
    }
    Log("from now on: pictures %s, the pointer %s", _showsStraight ? "shown from where they lie" : "copied", _usesLayer ? "a layer" : "drawn into them");
    return kIOReturnSuccess;
}

/// WindowServer's picture itself in place of a copy. False: it has to be copied, and _ways says why. The port has a list free, or stands: whoever called has asked
bool BroadcomBCM2712Display::showStraight(const Compositor::Image *cursor, bool opens)
{
    using Display::Way;
    IOSurface *const layer = wantedPicture();
    const KeptSurfaces::Reading memory = _straightWay != 0 && layer != nullptr ? readable(layer) : KeptSurfaces::Reading();
    if (!memory) {
        return false;
    }
    _isLoose = _isLoose || isPictureLost();             // just now, and no swap has ended since
    const bool isPicture = screenIsBehind();                     // else it is the one from before, and the pointer can't be a layer any more
    _onScreen.begin(part(layer));
    const Extent extent(layer);
    const Display::StraightPicture picture = { memory.notes->place, extent.width, extent.height, extent.rowBytes, layer->getPixelFormat(), memory.notes->type };
    Way way = !_showsStraight ? Way::switchedOff : _isLoose ? Way::givenUp : picture.way(_side.screen.width, _side.screen.height);
    if (way == Way::straight && !point(cursor)) {
        way = _port->hasPointer() ? Way::pointer : Way::port;
    }
    if (way == Way::straight) {
        noteGiving(opens);                              // before it is kept, or it would be let go as one that is not read
        sweepStraight();
        Straight *straight = nullptr;
        for (Straight &each : _straight) {
            if (each.surface == layer || (each.surface == nullptr && straight == nullptr)) {
                straight = &each;
            }
        }
        const bool isHeld = straight != nullptr && straight->surface != nullptr;
        if (straight == nullptr || !keepStraight(*straight, layer, picture)) {
            way = Way::port;
        } else if (!_port->showOther(picture.address, picture.rowBytes)) {
            way = Way::port;
            if (!isHeld) {
                letGoStraight(*straight);
            }
        }
    }
    if (OSNumber *number = _ways[static_cast<uint32_t>(way)]; isPicture && number != nullptr) {
        number->addValue(1);
    }
    if (way != Way::straight) {
        _onScreen.abandoned();                          // the port shows what it did
        return false;
    }
    _onScreen.succeeded();
    _isStraight = true;
    _isOwed = false;
    _straightAt = picture.address;
    _straightPicture = picture;
    _straights++;
    _holdsPicture = _isPainted = false;                 // what is held is older, for the next one that has to be copied
    if (_pace.isUsed() && _pace.isOpen()) {
        _pace.surface(layer);
        _pace.straight(now(), _port->row());
    }
    noteRefresh();
    return true;
}

/// Before the port gets it: its pages stay where they are, and every program that asks is told that it is in use
bool BroadcomBCM2712Display::keepStraight(Straight &straight, IOSurface *surface, const Display::StraightPicture &picture)
{
    if (straight.surface == nullptr) {
        IOMemoryDescriptor *memory = surface->getMemoryDescriptor();
        if (memory->prepare() != kIOReturnSuccess) {
            return false;
        }
        if (placeOf(surface) != picture.address) {
            memory->complete();
            return false;
        }
        memory->retain();
        surface->retain();
        straight = { surface, memory, !surface->prohibitsUseCount(), _sums ? _surfaces.mapping(surface) : nullptr, { }, 0, 0, 0, false };
        if (straight.isCounted) {
            surface->increment_use_count();
        }
        if (straight.map != nullptr) {
            straight.map->retain();
        }
    } else {
        lookAt(straight);                               // the one that is shown comes again
    }
    straight.picture = picture;
    straight.turn = _straights;
    straight.swap = _pictureSwap;
    straight.sum = sumOf(straight);
    straight.isSettled = false;
    return true;
}

uint64_t BroadcomBCM2712Display::sumOf(const Straight &straight)
{
    return straight.map == nullptr ? 0 : straight.picture.sum(reinterpret_cast<const uint8_t *>(straight.map->getVirtualAddress()) + straight.surface->getBaseOffset(), straight.turn);
}

/// Is it as it was when its swap ended? For the test only
void BroadcomBCM2712Display::lookAt(const Straight &straight)
{
    if (straight.map == nullptr || !straight.isSettled || _drawnIn == nullptr || sumOf(straight) == straight.sum) {
        return;
    }
    if (_drawnIn->unsigned64BitValue() < 4) {
        Log("somebody has drawn in a picture while it was shown");
    }
    _drawnIn->addValue(1);
}

void BroadcomBCM2712Display::letGoStraight(Straight &straight)
{
    lookAt(straight);
    if (straight.isCounted) {
        straight.surface->decrement_use_count();
    }
    straight.memory->complete();
    OSSafeReleaseNULL(straight.map);
    OSSafeReleaseNULL(straight.memory);
    OSSafeReleaseNULL(straight.surface);
    straight = { };
}

/// Lets go of all that the port does not read any more. Returns whether it still reads one that has been replaced
bool BroadcomBCM2712Display::sweepStraight()
{
    bool isOldRead = false;
    for (Straight &straight : _straight) {
        if (straight.surface == nullptr) {
            continue;
        }
        if (_port == nullptr || _port->isRead(straight.picture.address)) {
            isOldRead = isOldRead || straight.picture.address != _straightAt;
        } else {
            letGoStraight(straight);
        }
    }
    return isOldRead;
}

/// Before the port goes off or gets another mode: black, and WindowServer has its picture for itself again, as soon as the port has begun that, after `most` milliseconds at the latest. If a page of ours has been given
/// already, the port may still read the picture before it: that is waited for all the same
void BroadcomBCM2712Display::leaveStraight(unsigned most)
{
    if (_straightAt != 0) {
        blacken();
        give();
    }
    endStraight(most, false);
}

/// Dark, or the end: WindowServer gets all of them back. At the end one that the port will not let go of stays as it is for good, rather than that somebody draws on the screen without knowing
void BroadcomBCM2712Display::endStraight(unsigned most, bool isLast)
{
    for (unsigned milliseconds = 0; sweepStraight(); milliseconds++) {
        if (milliseconds == most) {
            if (isLast) {
                Log("the port still reads a picture of WindowServer's: its memory stays as it is, for good");
                for (Straight &straight : _straight) {
                    straight = { };                     // free() would ask the port, which may have gone by then
                }
            }
            return;
        }
        IOSleep(1);
    }
}

/// The swaps end, but for the last `keeps`: from now on nobody may draw in their picture until the next one has ended. Whether somebody has drawn since it came, the GPU perhaps, which was not ready, is another question
void BroadcomBCM2712Display::settleStraight(unsigned keeps)
{
    for (Straight &straight : _straight) {
        bool isKept = false;
        for (unsigned i = _joinedCount - keeps; i < _joinedCount; i++) {
            isKept = isKept || (straight.swap != 0 && straight.swap == _joined[i]);
        }
        if (keeps == 0 && straight.isSettled && straight.picture.address != _straightAt) {
            OSSafeReleaseNULL(straight.map);            // the port stands, and still has the one before: whoever draws there from now on may do so, and is counted by isOver()
        }
        if (straight.surface == nullptr || straight.isSettled || isKept) {
            continue;
        }
        straight.isSettled = true;
        if (straight.swap != 0 && idOfCurrent() != straight.swap && queued(straight.swap) == nullptr) {
            OSSafeReleaseNULL(straight.map);            // it was given up, so whoever draws there may do so
            continue;
        }
        if (const uint64_t sum = sumOf(straight); sum != straight.sum) {
            straight.sum = sum;
            if (_unfinished != nullptr) {
                _unfinished->addValue(1);
            }
        }
    }
}

uint64_t BroadcomBCM2712Display::now()
{
    uint64_t time, nanoseconds;
    clock_get_uptime(&time);
    absolutetime_to_nanoseconds(time, &nanoseconds);
    return nanoseconds / 1000;
}

void BroadcomBCM2712Display::beginPace(uint32_t swap, uint32_t updates)
{
    Coming coming = { 0, now(), current_thread() };
    for (Coming &one : _coming) {
        if (one.at != 0 && one.swap == swap) {
            coming = one;
            one.at = 0;
        }
    }
    _pace.begin(coming.at, coming.thread, updates, _port->row(), now());
}

#pragma mark - Messages about ended swaps

/// A swap ends, shown or not. One that is given up needs its pictures prepared now, as this is the first thing that swap_complete_gated(bool) does, before it completes anything
uint64_t BroadcomBCM2712Display::notify_swap_done_gated(unsigned int swap, ::SwapInfoBlob *a, unsigned int *b, unsigned int c)
{
    IOMFBSwapIORequest *const request = apple(swapparts::currentOf(this));
    if (_givesUp && request != nullptr) {
        prepareForGivingUp(request);
    }
    return reportSwapDone_gated(swap, a, b, c);
}

/// Once, and only if something is offered: macOS asks at each start
void BroadcomBCM2712Display::swapReportAsked()
{
    if (_tellsTimes) {
        Log("macOS asks what it can be told of each swap: the time of its picture, too");
    }
}

/// After each way in which the class ends swaps, and not while it tells of one. A program that does not empty its port misses messages, and the kernel says nothing of that. No line in the log: it could be one for each swap
void BroadcomBCM2712Display::publishLostReports()
{
    if (_reportsGivenUp != nullptr) {
        _reportsGivenUp->setValue(swapReport.recordsGivenUp());
    }
    if (_reportsLost != nullptr) {
        _reportsLost->setValue(swapReport.messagesLost());
    }
}

#pragma mark - Colour filters

/// Not behind the gate: WindowServer's call comes straight here, with each picture as long as a filter is on. So the gate is taken only for another matrix than the last
uint64_t BroadcomBCM2712Display::swap_set_color_matrix(IOMFBColorFixedMatrix *given, IOMFBColorMatrixFunction function, unsigned int)
{
    auto *matrix = reinterpret_cast<const Compositor::ColorMatrix *>(given);
    const bool isFilter = static_cast<uint32_t>(function) == kFilterFunction;
    if (Compositor::changesNothing(matrix) && (!isFilter || !__atomic_load_n(&_hasFilter, __ATOMIC_ACQUIRE))) {
        return kIOReturnSuccess;
    }
    if (isFilter && matrix != nullptr && markOf(*matrix, proc_selfpid()) == __atomic_load_n(&_filterMark, __ATOMIC_ACQUIRE)) {
        return kIOReturnSuccess;
    }
    if (isFilter && !_isStopped && getWorkLoop()->runAction(&BroadcomBCM2712Display::takeFilter, this, given) == kIOReturnSuccess) {
        return kIOReturnSuccess;
    }
    const uint32_t bit = 1u << (static_cast<uint32_t>(function) & 31);
    if ((__atomic_fetch_or(&_refusedMatrices, bit, __ATOMIC_RELAXED) & bit) == 0) {
        Log("a colour matrix was refused (function %u): colour filters have no effect on this display", static_cast<uint32_t>(function));
    }
    return kIOReturnUnsupported;
}

/// Never 0. `sender`: the number of the WindowServer. The same filter from another one has to be taken anew, or its first picture would end it with the colours of the one before
uint64_t BroadcomBCM2712Display::markOf(const Compositor::ColorMatrix &matrix, int sender)
{
    uint64_t words[sizeof(matrix) / 8], mark = 0xcbf29ce484222325 ^ static_cast<uint32_t>(sender);
    static_assert(sizeof(words) == sizeof(matrix), "whole words");
    memcpy(words, &matrix, sizeof(words));
    for (const uint64_t word : words) {
        mark = (mark ^ word) * 0x100000001b3;
        mark ^= mark >> 32;
    }
    return mark | 1;
}

/// With the gate closed, on WindowServer's own thread: if it is another one than the one that set the colours, those are at an end. It sends a matrix of its own for Night Shift at its start, but says nothing
/// of a filter or a gamma that it does not have
void BroadcomBCM2712Display::forgetOldColours()
{
    const int caller = proc_selfpid();                          // 0: the kernel, which begins a swap itself when it lets a picture go. That is no other WindowServer
    if (caller != 0 && _coloursOf != 0 && _coloursOf != caller) {
        forgetColours();
    }
}

/// With the gate closed: WindowServer is gone, and its colours with it
void BroadcomBCM2712Display::forgetColours()
{
    if (putColours(nullptr, {}, {})) {
        _coloursOf = 0;
        _night = {};
        _gamma = {};
        __atomic_store_n(&_filterMark, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&_hasFilter, false, __ATOMIC_RELEASE);
    }
}

/// With the gate closed. What the port does not take changes nothing
bool BroadcomBCM2712Display::putColours(const Compositor::ColorMatrix *filter, const Display::PictureColours &night, const Display::PictureColours &gamma)
{
    Display::PictureColours colours;
    return Display::PictureColours::of(filter, colours) && colours.follow(night) && colours.follow(gamma) && _port->setColours(colours);
}

IOReturn BroadcomBCM2712Display::takeFilter(OSObject *owner, void *given, void *, void *, void *)
{
    auto *that = static_cast<BroadcomBCM2712Display *>(owner);
    const auto *matrix = static_cast<const Compositor::ColorMatrix *>(given);
    that->forgetOldColours();
    if (Compositor::changesNothing(matrix)) {
        matrix = nullptr;
    }
    if (that->_hasFilter == (matrix != nullptr) && (matrix == nullptr || memcmp(matrix, &that->_filter, sizeof(that->_filter)) == 0)) {
        return kIOReturnSuccess;
    }
    if (!that->putColours(matrix, that->_night, that->_gamma.colours())) {
        if (that->_hasFilter && that->putColours(nullptr, that->_night, that->_gamma.colours())) {          // the one before would be wrong
            __atomic_store_n(&that->_filterMark, 0, __ATOMIC_RELEASE);
            __atomic_store_n(&that->_hasFilter, false, __ATOMIC_RELEASE);
        }
        return kIOReturnUnsupported;
    }
    if (matrix != nullptr) {
        that->_coloursOf = proc_selfpid();
        that->_filter = *matrix;
    }
    __atomic_store_n(&that->_filterMark, matrix != nullptr ? markOf(*matrix, proc_selfpid()) : 0, __ATOMIC_RELEASE);
    __atomic_store_n(&that->_hasFilter, matrix != nullptr, __ATOMIC_RELEASE);
    return kIOReturnSuccess;
}

uint64_t BroadcomBCM2712Display::set_color_filter_scale_gated(int scale)
{
    if (_logsAll) {
        Log("the colour filter's scale is %08x", scale);
    }
    return Compositor::scaleChangesNothing(scale) ? kIOReturnSuccess : kIOReturnUnsupported;
}

#pragma mark - Night Shift, and the system's gamma

/// WindowServer's own thread, without the gate
uint64_t BroadcomBCM2712Display::set_matrix(unsigned int place, unsigned long long const (*matrix)[3][3])
{
    Display::PictureColours colours;
    if (place != Display::NightShift::kPlace || matrix == nullptr || _isStopped || !Display::NightShift::of(*matrix, colours)) {
        return IOMobileFramebufferLegacy::set_matrix(place, matrix);
    }
    return static_cast<uint64_t>(getWorkLoop()->runAction(&BroadcomBCM2712Display::takeNight, this, &colours));
}

IOReturn BroadcomBCM2712Display::takeNight(OSObject *owner, void *colours, void *, void *, void *)
{
    auto *that = static_cast<BroadcomBCM2712Display *>(owner);
    const auto &night = *static_cast<const Display::PictureColours *>(colours);
    that->forgetOldColours();
    if (!that->putColours(that->_hasFilter ? &that->_filter : nullptr, night, that->_gamma.colours())) {
        return kIOReturnUnsupported;
    }
    that->_night = night;
    that->_coloursOf = night.changesNothing() ? that->_coloursOf : proc_selfpid();
    return kIOReturnSuccess;
}

/// All that is no call of its own comes here, by its number and its length. A curve for colours has 656 bytes, and the number 51 in 26.5 and 52 in 27.3.1, where 51 is a matrix of 64. Only the system's
/// gamma is taken, and only if it is a plain factor for each colour; what belongs to a colour profile is refused as Apple's class does it
uint64_t BroadcomBCM2712Display::set_block(task_t task, unsigned int type, unsigned int second, unsigned long long const *numbers, unsigned int count, unsigned char const *bytes, unsigned long size)
{
    constexpr unsigned long kCurve = 656;
    if ((type != 51 && type != 52) || size != kCurve || bytes == nullptr || numbers == nullptr || count != 4 || numbers[1] != Display::SystemGamma::kPlace || _isStopped) {
        return IOMobileFramebufferLegacy::set_block(task, type, second, numbers, count, bytes, size);
    }
    uint32_t words[6] = {};                                 // the version, nothing, and the curve
    memcpy(words, bytes, sizeof(words));
    if (words[0] != 1) {
        return kIOReturnUnsupported;
    }
    const IOReturn result = getWorkLoop()->runAction(&BroadcomBCM2712Display::takeGamma, this, reinterpret_cast<void *>(numbers[0]), reinterpret_cast<void *>(numbers[2]), words + 2);
    if (result != kIOReturnSuccess && !__atomic_exchange_n(&_saysNoGamma, true, __ATOMIC_RELAXED)) {
        Log("a program wants other colours than this display can make: no plain factors, or the firmware's mode. Refused");
    }
    return static_cast<uint64_t>(result);
}

IOReturn BroadcomBCM2712Display::takeGamma(OSObject *owner, void *swap, void *mask, void *words, void *)
{
    using Says = Display::SystemGamma::Says;
    auto *that = static_cast<BroadcomBCM2712Display *>(owner);
    that->forgetOldColours();
    const auto before = that->_gamma;
    const auto colours = reinterpret_cast<uintptr_t>(mask);
    const Says says = that->_gamma.take(reinterpret_cast<uintptr_t>(swap), colours > 7 ? 0 : static_cast<uint32_t>(colours), *static_cast<const uint32_t (*)[4]>(words));
    if ((says == Says::complete || says == Says::refusedAll) && !that->putColours(that->_hasFilter ? &that->_filter : nullptr, that->_night, that->_gamma.colours())) {
        that->_gamma = before;
        return kIOReturnUnsupported;
    }
    that->_coloursOf = proc_selfpid();
    return says == Says::waits || says == Says::complete ? kIOReturnSuccess : kIOReturnUnsupported;
}

#pragma mark - Answers that never change

uint64_t BroadcomBCM2712Display::get_protection_options(unsigned long long *options)
{
    if (options == nullptr) {
        return static_cast<uint32_t>(kIOReturnBadArgument);
    }
    *options = 0;                                       // our outputs protect nothing, and nobody may think so
    return kIOReturnSuccess;
}

uint64_t BroadcomBCM2712Display::verify_swap(IOMFBSwapIORequest *) { return true; }
uint64_t BroadcomBCM2712Display::are_timings_enabled() const { return 0; }
uint64_t BroadcomBCM2712Display::factory_portal(void *, task_t) { return frame::kUnsupported; }
uint64_t BroadcomBCM2712Display::executeFactoryConfigurations_gated() { return frame::kUnsupported; }
uint64_t BroadcomBCM2712Display::notify_crc_ready_gated(unsigned int) { return 0; }
