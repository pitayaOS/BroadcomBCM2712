//
//  BroadcomBCM2712Sound.cpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include "BroadcomBCM2712Sound.hpp"
#include "SoundInterface.hpp"
#include "StereoStream.hpp"
#include "../BroadcomBCM2712Watchdog/GuardCalls.h"

#include <IOKit/audio/IOAudioDefines.h>
#include <IOKit/audio/IOAudioLevelControl.h>
#include <IOKit/audio/IOAudioToggleControl.h>
#include <IOKit/audio/IOAudioTypes.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <libkern/libkern.h>

#define Log(format, ...) IOLog("BroadcomBCM2712Sound: " format "\n", ##__VA_ARGS__)
#define PiError(format, ...) ((void)printf("BroadcomBCM2712Sound: " format "\n", ##__VA_ARGS__))        // as in PiLog/PiLog.h: always on the serial port, too

using Sound::Frames, Sound::Loudness, Sound::Ring, Sound::SoundDMA;

OSDefineMetaClassAndStructors(BroadcomBCM2712Sound, IOAudioDevice)
OSDefineMetaClassAndStructors(BroadcomBCM2712SoundEngine, IOAudioEngine)

bool BroadcomBCM2712Sound::initHardware(IOService *provider)
{
    if (!IOAudioDevice::initHardware(provider)) {
        return false;
    }
    setDeviceName("HDMI");
    setDeviceShortName("HDMI");
    setManufacturerName("");
    setDeviceTransportType(kIOAudioDeviceTransportTypeHdmi);
    BroadcomBCM2712SoundEngine *engine = BroadcomBCM2712SoundEngine::make(provider);
    if (OSNumber *number = OSDynamicCast(OSNumber, provider->getProperty(Sound::kPortNumber)); engine != nullptr && number != nullptr && number->unsigned32BitValue() != 0) {
        engine->setLocation("hdmi1");                       // it is a part of the name by which macOS remembers a device. Without it both ports' have the same, "BroadcomBCM2712SoundEngine:0", which stays that of port 0
        setDeviceName("HDMI 1");
        setDeviceShortName("HDMI 1");
    }
    const bool isActive = engine != nullptr && activateAudioEngine(engine) == kIOReturnSuccess;
    if (isActive) {
        engine->retain();
        _engine = engine;
    }
    OSSafeReleaseNULL(engine);
    return isActive;
}

void BroadcomBCM2712Sound::free()
{
    OSSafeReleaseNULL(_engine);
    IOAudioDevice::free();
}

/// IOAudioFamily comes with the gate. Between idle and active nothing is to be done
IOReturn BroadcomBCM2712Sound::performPowerStateChange(IOAudioDevicePowerState from, IOAudioDevicePowerState to, UInt32 *)
{
    if (_engine != nullptr && from != to) {
        if (to == kIOAudioDeviceSleep) {
            _engine->sleeps();
        } else if (from == kIOAudioDeviceSleep) {
            _engine->wakes();
        }
    }
    return kIOReturnSuccess;
}

#pragma mark - What it needs

BroadcomBCM2712SoundEngine *BroadcomBCM2712SoundEngine::make(IOService *port)
{
    auto *engine = OSTypeAlloc(BroadcomBCM2712SoundEngine);
    if (engine != nullptr && !engine->init(nullptr)) {
        OSSafeReleaseNULL(engine);
    }
    if (engine != nullptr) {
        port->retain();
        engine->_port = port;
        engine->_rate = 48'000;
        engine->_wanted = engine->_level = Loudness::kFull;     // as it was before there was a volume, until macOS says what it has kept for this device
        engine->_step = Loudness::kSteps;
        engine->_restMinutes = kRestMinutes;
    }
    return engine;
}

template <typename First> bool BroadcomBCM2712SoundEngine::guarded(First first)
{
    if (!SoundDMA::Node::isReal(_number, _entrance)) {
        first();
        return true;
    }
    constexpr uint64_t kComes = 10'000'000'000;
    constexpr uint32_t kLimit = 15'000, kTries = 1'500;                     // somebody else may have it for a while
    const OSSymbol *guard = OSSymbol::withCString(kGuardCall);
    OSDictionary *match = IOService::serviceMatching(kGuardService);
    IOService *dog = match != nullptr ? IOService::waitForMatchingService(match, kComes) : nullptr;
    const auto arm = [&](uint32_t milliseconds) { return dog->callPlatformFunction(guard, false, reinterpret_cast<void *>(static_cast<uintptr_t>(milliseconds)), this, nullptr, nullptr); };
    IOReturn why = guard != nullptr && dog != nullptr ? kIOReturnExclusiveAccess : kIOReturnNoDevice;
    for (uint32_t n = 0; why == kIOReturnExclusiveAccess && n < kTries; n++) {
        if ((why = arm(kLimit)) == kIOReturnExclusiveAccess) {
            IOSleep(1);
        }
    }
    if (why == kIOReturnSuccess) {
        first();
        asm volatile("dsb sy" : : : "memory");
        if (arm(0) != kIOReturnSuccess && arm(0) != kIOReturnSuccess) {
            PiError("port %u: THE WATCHDOG COULD NOT BE TAKEN BACK", _number);
        }
    } else {
        PiError("port %u: nobody guards what is touched for the first time (the watchdog: 0x%x): no sound", _number, why);
    }
    OSSafeReleaseNULL(dog);
    OSSafeReleaseNULL(match);
    OSSafeReleaseNULL(guard);
    return why == kIOReturnSuccess;
}

/// The node `sound` of the device tree: two channels of the DMA that nobody else uses, and each port's cell of `dmas`, from the Pi's own tree, as the chip's versions have other ones.
/// A wrong place would be written to all the same, in somebody else's memory or where nobody answers: so nothing is mapped before all of it is as it can be, and nothing written to a channel that is in use
bool BroadcomBCM2712SoundEngine::findChannel()
{
    OSNumber *number = OSDynamicCast(OSNumber, _port->getProperty(Sound::kPortNumber)), *entrance = OSDynamicCast(OSNumber, _port->getProperty(Sound::kPortEntrance));
    IORegistryEntry *node = IORegistryEntry::fromPath("/sound", gIODTPlane);
    OSData *channels = node != nullptr ? OSDynamicCast(OSData, node->getProperty("dma-channels")) : nullptr, *requests = node != nullptr ? OSDynamicCast(OSData, node->getProperty("dma-requests")) : nullptr;
    SoundDMA::Node said = { };
    bool isThere = false;
    if (number != nullptr && entrance != nullptr && number->unsigned32BitValue() < 2 && channels != nullptr && channels->getLength() == 2 * sizeof(uint64_t) && requests != nullptr &&
        requests->getLength() == 2 * sizeof(uint32_t)) {
        _number = number->unsigned32BitValue();
        _entrance = entrance->unsigned64BitValue();
        memcpy(said.places, channels->getBytesNoCopy(), sizeof(said.places));
        memcpy(said.wires, requests->getBytesNoCopy(), sizeof(said.wires));
        isThere = true;
    }
    OSSafeReleaseNULL(node);
    if (!isThere) {
        Log("the device tree names no channel for the port: no sound");
        return false;
    }
    if (const char *why = said.wrong(_number, _entrance); why != nullptr) {
        PiError("port %u: the device tree's node is wrong, %s: no sound", _number, why);
        return false;
    }
    _wire = said.wires[_number];
    IOMemoryDescriptor *memory = IOMemoryDescriptor::withAddressRange(said.places[_number], SoundDMA::Node::kChannel, kIODirectionInOut, nullptr);
    _channel = memory != nullptr ? memory->map(kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(memory);
    if (_channel == nullptr) {
        PiError("port %u: the channel does not map: no sound", _number);
        return false;
    }
    if (!guarded([this] { _found = word(SoundDMA::kCS); })) {
        OSSafeReleaseNULL(_channel);
        return false;
    }
    if ((_found & (SoundDMA::kActive | SoundDMA::kBusy)) != 0) {
        PiError("port %u: somebody else uses the channel, CS 0x%x: no sound", _number, _found);
        OSSafeReleaseNULL(_channel);
        return false;
    }
    return true;
}

bool BroadcomBCM2712SoundEngine::initHardware(IOService *provider)
{
    if (!IOAudioEngine::initHardware(provider) || !findChannel()) {
        return false;
    }
    _lock = IOSimpleLockAlloc();
    mach_timebase_info_data_t base;
    clock_timebase_info(&base);
    _ticks = static_cast<uint32_t>(1'000'000'000ull * base.denom / base.numer);
    constexpr IOOptionBits together = static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous);
    _ring = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, together, SoundDMA::kRingBytes, (1ull << 36) - 1);
    _blocks = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, together, page_size, (1ull << 36) - 1);
    _family = IOBufferMemoryDescriptor::withOptions(kIODirectionInOut, SoundDMA::kRingBytes, page_size);
    _timer = IOTimerEventSource::timerEventSource(this, [](OSObject *owner, IOTimerEventSource *) { static_cast<BroadcomBCM2712SoundEngine *>(owner)->tick(); });
    if (_lock == nullptr || _ring == nullptr || _blocks == nullptr || _family == nullptr || _timer == nullptr || getWorkLoop()->addEventSource(_timer) != kIOReturnSuccess) {
        Log("no memory: no sound");
        return false;
    }
    const IOAudioSampleRate rate = { _rate, 0 };
    setDescription("HDMI");
    setSampleRate(&rate);
    setNumSampleFramesPerBuffer(Ring::kFrames);
    setClockIsStable(true);
    setSampleOffset(96);                                    // two milliseconds: what the port may have read ahead, and our caches
    if (!Sound::addStereo(this, _family) || !addControls()) {
        return false;
    }
    tell();
    Log("port %u: 2 channels at 48000 and 44100 Hz, request %u", _number, _wire.request());
    _ended = mach_absolute_time();
    _timer->setTimeoutMS(kRestMilliseconds);                // rest() begins with the silence
    return true;
}

#pragma mark - Volume and mute

/// Both for all channels together, which is what macOS's slider and the keys go by. macOS keeps what was chosen, and sets it at the next start
bool BroadcomBCM2712SoundEngine::addControls()
{
    IOAudioControl *volume = IOAudioLevelControl::createVolumeControl(Loudness::kSteps, 0, Loudness::kSteps, static_cast<IOFixed>(Loudness::kQuietest * 65536), 0, kIOAudioControlChannelIDAll, kIOAudioControlChannelNameAll, 0, kIOAudioControlUsageOutput);
    IOAudioControl *mute = IOAudioToggleControl::createMuteControl(false, kIOAudioControlChannelIDAll, kIOAudioControlChannelNameAll, 0, kIOAudioControlUsageOutput);
    const bool isThere = volume != nullptr && mute != nullptr;
    if (isThere) {
        volume->setValueChangeHandler([](OSObject *owner, IOAudioControl *, SInt32, SInt32 is) -> IOReturn { auto *that = static_cast<BroadcomBCM2712SoundEngine *>(owner); that->take(is, that->_isMuted); return kIOReturnSuccess; }, this);
        mute->setValueChangeHandler([](OSObject *owner, IOAudioControl *, SInt32, SInt32 is) -> IOReturn { auto *that = static_cast<BroadcomBCM2712SoundEngine *>(owner); that->take(that->_step, is != 0); return kIOReturnSuccess; }, this);
    }
    const bool isAdded = isThere && addDefaultAudioControl(volume) == kIOReturnSuccess && addDefaultAudioControl(mute) == kIOReturnSuccess;
    OSSafeReleaseNULL(volume);
    OSSafeReleaseNULL(mute);
    return isAdded;
}

/// With the device's gate, as both handlers come. The channel and the clock go on in silence too
void BroadcomBCM2712SoundEngine::take(int32_t step, bool isMuted)
{
    _step = step;
    _isMuted = isMuted;
    IOSimpleLockLock(_lock);
    _wanted = isMuted ? 0 : Loudness::factor(step);
    IOSimpleLockUnlock(_lock);
}

/// The timer goes first: then no tick() is on its way any more and none comes, and channel and port are this thread's alone. Disabled, it cannot be set again by a last tick() either. It is let go of only in free():
/// nothing is gained by letting go of it here, where another thread may yet be in the engine
void BroadcomBCM2712SoundEngine::stop(IOService *provider)
{
    if (_timer != nullptr && getWorkLoop() != nullptr) {
        _timer->disable();
        getWorkLoop()->removeEventSource(_timer);
    }
    IOAudioEngine::stop(provider);
    if (_lock != nullptr) {                                 // if the port goes away while it plays, IOAudioDevice::willTerminate() sets it to "stopped" without a word to us
        IOSimpleLockLock(_lock);
        _runs = false;
        IOSimpleLockUnlock(_lock);
    }
    if (_channelIs != Channel::kStands) {
        end();
    }
}

/// The channel must not read memory while that sleeps, and nobody knows what the port is when it wakes: so it all ends here, and begins anew
void BroadcomBCM2712SoundEngine::sleeps()
{
    _timer->cancelTimeout();
    const bool isGoing = _channelIs != Channel::kStands;
    if (isGoing) {
        end();
    }
    Log("port %u: the machine sleeps, and the sound %s", _number, !isGoing ? "stood already" : _channelIs == Channel::kStands ? "has ended" : "cannot be ended");
}

void BroadcomBCM2712SoundEngine::wakes()
{
    Log("port %u: the machine is awake", _number);
    _turnsLeftOut = _inVain = 0;
    _timer->cancelTimeout();
    _timer->setTimeoutMS(kLookMilliseconds);
}

void BroadcomBCM2712SoundEngine::free()
{
    if (_channelIs == Channel::kRuns) {
        end();
    }
    if (_channelIs == Channel::kLost) {                     // a channel must never read memory that is somebody else's: it would take what lies there for control blocks, and write where they say
        _ring = _blocks = nullptr;
    }
    OSSafeReleaseNULL(_timer);
    OSSafeReleaseNULL(_channel);
    OSSafeReleaseNULL(_ring);
    OSSafeReleaseNULL(_blocks);
    OSSafeReleaseNULL(_family);
    OSSafeReleaseNULL(_port);
    if (_lock != nullptr) {
        IOSimpleLockFree(_lock);
        _lock = nullptr;
    }
    IOAudioEngine::free();
}

#pragma mark - The channel

/// The DMA reads the memory, not the caches
void BroadcomBCM2712SoundEngine::clean(const void *from, size_t bytes) const
{
    const uint64_t begin = reinterpret_cast<uint64_t>(from) & ~63ull, end = reinterpret_cast<uint64_t>(from) + bytes;
    for (uint64_t at = begin; at < end; at += 64) {
        asm volatile("dc cvac, %0" : : "r"(at) : "memory");
    }
    asm volatile("dsb sy" : : : "memory");
}

void BroadcomBCM2712SoundEngine::cleanFrames(uint32_t place, uint32_t count) const
{
    const uint32_t first = count < Ring::kFrames - place ? count : Ring::kFrames - place;
    clean(frames() + 2 * place, first * Frames::kBytes);
    if (count > first) {
        clean(frames(), (count - first) * Frames::kBytes);
    }
}

bool BroadcomBCM2712SoundEngine::play(uint32_t rate)
{
    IOReturn r = kIOReturnNotReady;
    const auto tell = [&] { r = _port->callPlatformFunction(Sound::kPlay, true, reinterpret_cast<void *>(static_cast<uintptr_t>(rate)), nullptr, nullptr, nullptr); };
    if (rate == 0 || _isProven) {
        tell();
    } else if (guarded(tell)) {
        _isProven = r == kIOReturnSuccess && isPortReady();                 // in the dark the port has only kept it
    }
    if (r != kIOReturnSuccess && _numbers[kRefused]++ < 3) {
        Log("port %u does not %s: 0x%x", _number, rate != 0 ? "begin" : "end", r);
    }
    return r == kIOReturnSuccess;
}

IOReturn BroadcomBCM2712SoundEngine::askPort() { return _port->callPlatformFunction(Sound::kReady, false, &_lightings, nullptr, nullptr, nullptr); }

void BroadcomBCM2712SoundEngine::set(Channel channel)
{
    IOSimpleLockLock(_lock);
    _channelIs = channel;
    IOSimpleLockUnlock(_lock);
}

/// The whole ring
void BroadcomBCM2712SoundEngine::silence()
{
    Frames(_rate, kBits).silence(frames(), 0, Ring::kFrames);
    clean(frames(), SoundDMA::kRingBytes);
}

/// Silence and the control blocks, while the channel stands
bool BroadcomBCM2712SoundEngine::fill()
{
    SoundDMA::ControlBlock blocks[SoundDMA::kBlocks];
    if (!SoundDMA::blocks(blocks, _ring->getPhysicalAddress(), _blocks->getPhysicalAddress(), _entrance, _wire)) {
        if (_numbers[kRefused]++ < 3) {
            Log("port %u: the channel does not reach the ring", _number);
        }
        return false;
    }
    silence();
    memcpy(_blocks->getBytesNoCopy(), blocks, sizeof(blocks));
    clean(_blocks->getBytesNoCopy(), sizeof(blocks));
    return true;
}

/// The port is told, and then the channel begins. If the port keeps it for its lighting, the channel waits: tick() asks whether it has been told, and mend() tells it again once a turn
bool BroadcomBCM2712SoundEngine::begin()
{
    if (!halt() || !fill() || !play(_rate)) {
        return false;
    }
    isPortReady() ? run() : set(Channel::kWaits);
    _toldIn = _lightings;
    _darkLooks = 0;
    return true;
}

void BroadcomBCM2712SoundEngine::run()
{
    word(SoundDMA::kDebug) = SoundDMA::kReset;
    word(SoundDMA::kBlock) = static_cast<uint32_t>(_blocks->getPhysicalAddress() >> 5);
    const uint32_t now = word(SoundDMA::kCS);
    if (_numbers[kBegins]++ == 0) {
        // Linux sets them; the data sheet has no name for them. What is there after the reset stays
        Log("port %u: the channel's bits 8 and 9 were %u before its first reset and are %u after it", _number, _found >> 8 & 3, now >> 8 & 3);
    }
    word(SoundDMA::kCS) = SoundDMA::control(now, _wire, SoundDMA::kActive);
    _begunIn = _lightings;
    set(Channel::kRuns);
}

/// Within a millisecond
bool BroadcomBCM2712SoundEngine::comesToRest(uint32_t bits)
{
    for (uint32_t waits = 0; waits < 1'000; waits++) {
        if ((word(SoundDMA::kCS) & bits) == 0) {
            return true;
        }
        IODelay(1);
    }
    return (word(SoundDMA::kCS) & bits) == 0;
}

/// By the data sheet: not active any more, what it has begun comes to its end, and then it forgets its block. False if it goes on whatever it is told: then it keeps its memory, and plays silence
bool BroadcomBCM2712SoundEngine::halt()
{
    if (_channelIs == Channel::kLost) {                     // once more: samples may have been on their way into the ring when it was lost
        silence();
        return false;
    }
    if (_channelIs == Channel::kRuns) {
        word(SoundDMA::kCS) = SoundDMA::control(word(SoundDMA::kCS), _wire, 0);
        if (!comesToRest(SoundDMA::kBusy)) {
            word(SoundDMA::kCS) = SoundDMA::control(word(SoundDMA::kCS), _wire, SoundDMA::kAbort);
            IODelay(10);
        }
        word(SoundDMA::kDebug) = SoundDMA::kReset;
        if (!comesToRest(SoundDMA::kBusy | SoundDMA::kActive)) {
            set(Channel::kLost);
            silence();
            PiError("port %u: the channel cannot be stopped, CS 0x%x: it keeps its memory for good, and there is no sound until the next start", _number, word(SoundDMA::kCS));
            return false;
        }
    }
    set(Channel::kStands);
    return true;
}

/// The channel stands first, then the port is told: while it does not, never
bool BroadcomBCM2712SoundEngine::end()
{
    if (!halt()) {
        return false;
    }
    play(0);
    return true;
}

#pragma mark - The clock

/// The frame that the channel reads next. A lost one may go as fast as another rate wants it: the time is right
uint32_t BroadcomBCM2712SoundEngine::place() const
{
    if (_channelIs != Channel::kRuns) {
        return Sound::SoundClock::kNowhere;
    }
    const uint32_t info = word(SoundDMA::kSourceInfo);
    return SoundDMA::frame(_ring->getPhysicalAddress(), word(SoundDMA::kSource), info);
}

/// With the lock
void BroadcomBCM2712SoundEngine::look()
{
    if (!_runs) {
        return;
    }
    const bool stood = _clock.stands();
    const uint64_t last = _clock.last();
    const uint64_t now = _clock.see([] { return mach_absolute_time(); }, [this] { return place(); });
    _numbers[kAgain] += _clock.tries() - 1;
    if (!stood && _clock.stands()) {
        _stands[_numbers[kStood]++ % kStands] = { last, 0 };
    } else if (stood && !_clock.stands()) {
        goesAgain(now);
    }
}

/// With the lock
void BroadcomBCM2712SoundEngine::goesAgain(uint64_t now)
{
    _stands[(_numbers[kStood] - 1) % kStands].to = now;
}

UInt32 BroadcomBCM2712SoundEngine::getCurrentSampleFrame()
{
    IOSimpleLockLock(_lock);
    look();
    const uint32_t frame = _clock.frame();
    IOSimpleLockUnlock(_lock);
    return frame;
}

bool BroadcomBCM2712SoundEngine::nextTurn(uint64_t &when)
{
    IOSimpleLockLock(_lock);
    const bool is = _clock.turn(when);
    IOSimpleLockUnlock(_lock);
    return is;
}

void BroadcomBCM2712SoundEngine::tick()
{
    IOSimpleLockLock(_lock);
    const bool runs = _runs;
    look();
    IOSimpleLockUnlock(_lock);
    if (!runs) {
        rest();
        return;
    }
    if (_channelIs == Channel::kWaits && isPortReady() && fill()) {             // anew: what macOS has written meanwhile was for another place in the ring
        run();
    }
    bool isTurn = false;
    for (uint64_t when; nextTurn(when);) {
        AbsoluteTime at = when;
        takeTimeStamp(true, &at);
        isTurn = true;
    }
    if (isTurn) {                                           // once a turn is enough
        mend();
    }
    _timer->setTimeoutMS(kLookMilliseconds);                // also if it was stopped meanwhile: the next tick() makes the ring silent
}

/// macOS plays nothing. What is left of its last sound goes out of the ring, before the channel comes round to it again; then silence goes to the port, from when it is lit until the machine sleeps or the driver goes.
/// Nobody erases the ring meanwhile, and nobody writes to it: clipOutputSamples() does not while the engine stands, and who was in it when that was stopped is waited for
void BroadcomBCM2712SoundEngine::rest()
{
    IOSimpleLockLock(_lock);
    const bool isBusy = _mustHush && _writers != 0, must = _mustHush && !isBusy;
    _mustHush = isBusy;
    const uint64_t ended = _ended;
    IOSimpleLockUnlock(_lock);
    if (isBusy) {
        _timer->setTimeoutMS(1);
        return;
    }
    if (must) {
        silence();
        tell();
    }
    if (_channelIs == Channel::kLost) {                     // it plays silence, and nothing can be done for it
        return;
    }
    if (_restMinutes != 0 && (mach_absolute_time() - ended) / _ticks >= _restMinutes * 60) {
        if (_channelIs != Channel::kStands) {
            end();                                          // until macOS plays again
        }
        return;
    }
    const uint64_t begins = _numbers[kBegins];
    renew();
    if (_channelIs == Channel::kWaits && isPortReady()) {     // ring and blocks are as begin() has left them
        run();
    } else if (_channelIs != Channel::kWaits || _lightings != _toldIn || ++_darkLooks >= kDarkLooks) {      // lit, and not ready: its begin has failed then
        mend();
    }
    if (_numbers[kBegins] != begins) {
        tell();
    }
    _timer->setTimeoutMS(kRestMilliseconds);
}

/// While nobody hears it. If the port was lit since the channel began, only its packets were sent again, and whether the rest of its sound is as it was nobody knows: so it is told the end, and mend() begins anew. A monitor
/// that was just lit has to find the sound anew in any case. And a port that is somebody else's by now gets no more words from us
void BroadcomBCM2712SoundEngine::renew()
{
    if (_channelIs != Channel::kRuns) {
        return;
    }
    const IOReturn is = askPort();                          // kIOReturnBusy: the next time
    if (is == kIOReturnNotReady || (is == kIOReturnSuccess && _lightings != _begunIn)) {
        end();
    }
}

/// After an error of the channel's: it stands, then the port is told the end, and then all begins anew. Also if the port did not take it the last time, and while the channel waits: the port's begin may have failed
/// at the lighting, of which nobody tells. A port in the dark only keeps the rate once more. The channel runs in none of these cases, so begin()'s order holds.
/// A port that is late costs 100 ms of a processor each time: after some tries in vain it is asked less and less often
void BroadcomBCM2712SoundEngine::mend()
{
    if (_channelIs == Channel::kRuns && (word(SoundDMA::kCS) & SoundDMA::kError) != 0) {
        _numbers[kErrors]++;
        if (!end()) {
            return;
        }
    }
    if (_channelIs != Channel::kStands && _channelIs != Channel::kWaits) {
        return;
    }
    IOSimpleLockLock(_lock);
    _clock.lost();
    IOSimpleLockUnlock(_lock);
    if (_inVain >= kQuickTries && ++_turnsLeftOut < 2u << (_inVain - kQuickTries)) {
        return;
    }
    _turnsLeftOut = 0;
    _inVain = begin() ? 0 : _inVain < kMostInVain ? _inVain + 1 : kMostInVain;
}

#pragma mark - What IOAudioFamily asks

/// Takes over the channel where it is in the ring, as a rule. It begins also if the port or the channel does not: then the time runs as in the dark, nothing is heard, and mend() tries again from time to time. macOS stays
/// with this device while it is there, so an error here would stop each program that wants to play, also after the port was left to somebody else for good
IOReturn BroadcomBCM2712SoundEngine::performAudioEngineStart()
{
    _timer->cancelTimeout();
    if (_channelIs == Channel::kRuns || _channelIs == Channel::kLost) {             // stopped a moment ago perhaps, and the timer has not come yet
        silence();
    }
    const uint64_t begins = _numbers[kBegins];
    _turnsLeftOut = _inVain = 0;
    renew();
    mend();
    const bool isNew = _numbers[kBegins] != begins;         // then its registers may have the place from before for a moment yet: it begins with the ring
    IOSimpleLockLock(_lock);
    const uint64_t now = _clock.beginAt([] { return mach_absolute_time(); }, [this, isNew] { return isNew ? 0 : place(); }, _rate, _ticks);
    _begun = now;
    _runs = true;
    _numbers[kStarts]++;
    IOSimpleLockUnlock(_lock);
    AbsoluteTime at = now;
    takeTimeStamp(false, &at);
    _timer->setTimeoutMS(kLookMilliseconds);
    return kIOReturnSuccess;
}

/// The ordinary end of a sound comes on IOAudioFamily's own work loop, the one for erasing, without the device's gate (IOAudioEngine::timerFired, performFlush). There tick() may be on its way, and somebody may be writing to
/// the ring yet. So here it is only noted, and tick() makes the ring silent within 40 ms, long before the channel comes round to what was played last, 320 ms. The timer is not touched here: each tick() that has found the
/// engine running sets it again, and two threads that set one timer can lose it (wakeAtTime() counts without a lock)
IOReturn BroadcomBCM2712SoundEngine::performAudioEngineStop()
{
    IOSimpleLockLock(_lock);
    const bool ran = _runs;
    _runs = false;
    _mustHush = _mustHush || ran;
    _ended = mach_absolute_time();
    if (ran && _clock.stands()) {
        goesAgain(mach_absolute_time());
    }
    IOSimpleLockUnlock(_lock);
    return kIOReturnSuccess;
}

/// The engine stands meanwhile, and the channel does not: it ends with the old rate, and tick() begins it with the new one
IOReturn BroadcomBCM2712SoundEngine::performFormatChange(IOAudioStream *, const IOAudioStreamFormat *, const IOAudioSampleRate *rate)
{
    if (rate != nullptr) {
        if (!Sound::isStereoRate(*rate)) {
            return kIOReturnUnsupported;
        }
        if (rate->whole != _rate) {
            _timer->cancelTimeout();
            if (_channelIs != Channel::kStands) {
                end();
            }
            _rate = rate->whole;
            _timer->setTimeoutMS(kLookMilliseconds);
        }
    }
    return kIOReturnSuccess;
}

uint32_t BroadcomBCM2712SoundEngine::placeOf(uint32_t frame) const
{
    IOSimpleLockLock(_lock);
    const uint32_t place = _clock.place(frame);
    IOSimpleLockUnlock(_lock);
    return place;
}

IOReturn BroadcomBCM2712SoundEngine::clipOutputSamples(const void *mix, void *, UInt32 first, UInt32 count, const IOAudioStreamFormat *format, IOAudioStream *)
{
    if (format->fNumChannels != 2 || first >= Ring::kFrames || count > Ring::kFrames - first) {
        return kIOReturnBadArgument;
    }
    IOSimpleLockLock(_lock);
    const bool isHeard = _runs && _channelIs != Channel::kLost;
    const uint32_t place = _clock.place(first), wanted = _wanted;
    uint32_t level = _level;
    _level = Loudness::after(level, wanted, count);
    _writers += isHeard;
    IOSimpleLockUnlock(_lock);
    if (!isHeard) {                                         // the channel would play this round and round
        return kIOReturnSuccess;
    }
    const auto *from = static_cast<const uint32_t *>(mix) + 2 * first;          // floats, looked at as words: a kext has no floating point of its own
    const Frames words(_rate, kBits);
    for (uint32_t i = 0, at = place; i < count; i++, at = at + 1 < Ring::kFrames ? at + 1 : 0) {
        frames()[2 * at] = words.word(at, 0, Sound::sample16(from[2 * i], level) * 256);
        frames()[2 * at + 1] = words.word(at, 1, Sound::sample16(from[2 * i + 1], level) * 256);
        level = Loudness::nearer(level, wanted);
    }
    cleanFrames(place, count);
    IOSimpleLockLock(_lock);
    _writers--;
    _numbers[kFrames] += count;
    _numbers[kLate] += (first + Ring::kFrames - _clock.frame()) % Ring::kFrames > Ring::kFrames / 2;
    IOSimpleLockUnlock(_lock);
    return kIOReturnSuccess;
}

/// What has been played is made silent, so that nothing old comes again if nobody writes in time
IOReturn BroadcomBCM2712SoundEngine::eraseOutputSamples(const void *mix, void *, UInt32 first, UInt32 count, const IOAudioStreamFormat *, IOAudioStream *)
{
    if (first >= Ring::kFrames || count > Ring::kFrames - first) {
        return kIOReturnBadArgument;
    }
    if (mix != nullptr) {
        bzero(const_cast<uint32_t *>(static_cast<const uint32_t *>(mix)) + 2 * first, count * Frames::kBytes);
    }
    const uint32_t place = placeOf(first);
    Frames(_rate, kBits).silence(frames(), place, count);
    cleanFrames(place, count);
    return kIOReturnSuccess;
}

/// Only when the channel begins while nobody plays, and when a sound ends: nothing of this is worth a write while it plays
void BroadcomBCM2712SoundEngine::tell()
{
    static constexpr const char *names[kNumbers] = { "Sound Starts", "Sound Frames", "Sound Written Late", "Channel Stood", "Channel Errors", "Port Refused", "Place Read Again", "Channel Begins" };
    uint64_t numbers[kNumbers];
    Stand stands[kStands];
    IOSimpleLockLock(_lock);
    memcpy(numbers, _numbers, sizeof(numbers));
    memcpy(stands, _stands, sizeof(stands));
    IOSimpleLockUnlock(_lock);
    for (uint32_t i = 0; i < kNumbers; i++) {
        setProperty(names[i], numbers[i], 64);
    }
    char text[kStands * 32] = "";                           // "when+how long", in milliseconds since the last start; only those of that time
    size_t length = 0;
    for (uint64_t i = numbers[kStood] > kStands ? numbers[kStood] - kStands : 0; i < numbers[kStood]; i++) {
        const auto &stand = stands[i % kStands];
        if (stand.from >= _begun && stand.to >= stand.from && length < sizeof(text)) {
            length += static_cast<size_t>(snprintf(text + length, sizeof(text) - length, "%s%llu+%llu", length != 0 ? " " : "", (stand.from - _begun) * 1000 / _ticks, (stand.to - stand.from) * 1000 / _ticks));
        }
    }
    setProperty("Channel Stands (ms)", text);
}
