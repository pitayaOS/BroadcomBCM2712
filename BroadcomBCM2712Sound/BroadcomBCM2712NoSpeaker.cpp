//
//  BroadcomBCM2712NoSpeaker.cpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include "BroadcomBCM2712NoSpeaker.hpp"
#include "StereoStream.hpp"

#include <IOKit/audio/IOAudioDefines.h>
#include <IOKit/IOLib.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>

#define Log(format, ...) IOLog("BroadcomBCM2712Sound: " format "\n", ##__VA_ARGS__)
#define LogOnce(...) do { static bool isSaid; if (!__atomic_test_and_set(&isSaid, __ATOMIC_RELAXED)) { Log(__VA_ARGS__); } } while (false)

using Sound::Ring, Sound::SilentClock;

OSDefineMetaClassAndStructors(BroadcomBCM2712NoSpeaker, IOAudioDevice)
OSDefineMetaClassAndStructors(BroadcomBCM2712NoSpeakerEngine, IOAudioEngine)

static uint32_t ticksPerSecond()
{
    mach_timebase_info_data_t base;
    clock_timebase_info(&base);
    return static_cast<uint32_t>(1'000'000'000ull * base.denom / base.numer);
}

/// A device that macOS cannot start is worse than none: each program that wants to play waits some seconds for it, and then gives up all the same.
/// Whoever stays away is asked again with each resource that anybody publishes: so it says why only once
IOService *BroadcomBCM2712NoSpeaker::probe(IOService *provider, SInt32 *score)
{
    uint32_t isWanted = 1;
    PE_parse_boot_argn("bcm2712-silent-sound", &isWanted, sizeof(isWanted));
    if (isWanted == 0) {
        LogOnce("no silent sound device: bcm2712-silent-sound=0");
        return nullptr;
    }
    if (const uint32_t ticks = ticksPerSecond(); !SilentClock::isTaken(ticks)) {
        LogOnce("no silent sound device: the system counter runs at %u Hz, and above %u macOS starts no sound", ticks, SilentClock::kFastest);
        return nullptr;
    }
    return IOAudioDevice::probe(provider, score);
}

/// "Built in" and without a list of sources is the last one that macOS chooses by itself: HDMI, USB and Bluetooth come before it, AirPlay and virtual devices, which macOS does not choose if it has any other, behind it
bool BroadcomBCM2712NoSpeaker::initHardware(IOService *provider)
{
    if (!IOAudioDevice::initHardware(provider)) {
        return false;
    }
    setDeviceName("No Speaker");
    setDeviceShortName("No Speaker");
    setManufacturerName("");
    setDeviceTransportType(kIOAudioDeviceTransportTypeBuiltIn);
    auto *engine = OSTypeAlloc(BroadcomBCM2712NoSpeakerEngine);
    const bool isActive = engine != nullptr && engine->init(nullptr) && activateAudioEngine(engine) == kIOReturnSuccess;
    OSSafeReleaseNULL(engine);
    if (isActive) {
        Log("a silent device is there: macOS takes it if there is no other output");
    } else {
        Log("no silent sound device: no memory");
    }
    return isActive;
}

bool BroadcomBCM2712NoSpeakerEngine::initHardware(IOService *provider)
{
    if (!IOAudioEngine::initHardware(provider)) {
        return false;
    }
    _rate = 48'000;
    _ticks = ticksPerSecond();
    _lock = IOSimpleLockAlloc();
    _family = IOBufferMemoryDescriptor::withOptions(kIODirectionInOut, Ring::kFrames * Sound::kStereoBytes, page_size);
    _timer = IOTimerEventSource::timerEventSource(this, [](OSObject *owner, IOTimerEventSource *) { static_cast<BroadcomBCM2712NoSpeakerEngine *>(owner)->tick(); });
    if (_lock == nullptr || _family == nullptr || _timer == nullptr || getWorkLoop()->addEventSource(_timer) != kIOReturnSuccess) {
        return false;
    }
    const IOAudioSampleRate rate = { _rate, 0 };
    setDescription("No Speaker");
    setSampleRate(&rate);
    setNumSampleFramesPerBuffer(Ring::kFrames);
    setClockIsStable(true);
    setSampleOffset(96);                                    // as the HDMI ports' devices
    return Sound::addStereo(this, _family);
}

/// The timer goes first, as nobody may set it again once IOAudioFamily has stopped the engine
void BroadcomBCM2712NoSpeakerEngine::stop(IOService *provider)
{
    if (_timer != nullptr && getWorkLoop() != nullptr) {
        _timer->disable();
        getWorkLoop()->removeEventSource(_timer);
    }
    IOAudioEngine::stop(provider);
}

void BroadcomBCM2712NoSpeakerEngine::free()
{
    OSSafeReleaseNULL(_timer);
    OSSafeReleaseNULL(_family);
    if (_lock != nullptr) {
        IOSimpleLockFree(_lock);
        _lock = nullptr;
    }
    IOAudioEngine::free();
}

/// With the device's gate, as tick()
IOReturn BroadcomBCM2712NoSpeakerEngine::performAudioEngineStart()
{
    _timer->cancelTimeout();
    const uint64_t now = mach_absolute_time();
    IOSimpleLockLock(_lock);
    _clock.begin(now, _rate, _ticks);
    const uint32_t rest = _clock.rest(now);
    IOSimpleLockUnlock(_lock);
    AbsoluteTime at = now;
    takeTimeStamp(false, &at);
    _timer->setTimeoutMS(rest);
    return kIOReturnSuccess;
}

/// Perhaps without the device's gate. The timer is not touched here, as two threads that set one can lose it: it comes once more, and finds that nothing runs
IOReturn BroadcomBCM2712NoSpeakerEngine::performAudioEngineStop()
{
    IOSimpleLockLock(_lock);
    _clock.end();
    IOSimpleLockUnlock(_lock);
    return kIOReturnSuccess;
}

/// The ring has gone round, perhaps a while ago: macOS gets the time at which it did
void BroadcomBCM2712NoSpeakerEngine::tick()
{
    for (;;) {
        uint64_t when = 0;
        const uint64_t now = mach_absolute_time();
        IOSimpleLockLock(_lock);
        const bool runs = _clock.runs(), isTurn = _clock.turn(now, when);
        const uint32_t rest = runs ? _clock.rest(now) : 0;
        IOSimpleLockUnlock(_lock);
        if (!runs) {
            return;
        }
        if (!isTurn) {
            _timer->setTimeoutMS(rest);
            return;
        }
        AbsoluteTime at = when;
        takeTimeStamp(true, &at);
    }
}

/// The engine stands meanwhile
IOReturn BroadcomBCM2712NoSpeakerEngine::performFormatChange(IOAudioStream *, const IOAudioStreamFormat *, const IOAudioSampleRate *rate)
{
    if (rate != nullptr) {
        if (!Sound::isStereoRate(*rate)) {
            return kIOReturnUnsupported;
        }
        _rate = rate->whole;
    }
    return kIOReturnSuccess;
}

UInt32 BroadcomBCM2712NoSpeakerEngine::getCurrentSampleFrame()
{
    IOSimpleLockLock(_lock);
    const uint32_t frame = _clock.frame(mach_absolute_time());
    IOSimpleLockUnlock(_lock);
    return frame;
}

/// Nobody hears it, so nothing is calculated
IOReturn BroadcomBCM2712NoSpeakerEngine::clipOutputSamples(const void *, void *, UInt32, UInt32, const IOAudioStreamFormat *, IOAudioStream *)
{
    return kIOReturnSuccess;
}

/// The programs' sounds are added up in the family's buffer: what has been played has to go, or it would grow with each turn
IOReturn BroadcomBCM2712NoSpeakerEngine::eraseOutputSamples(const void *mix, void *, UInt32 first, UInt32 count, const IOAudioStreamFormat *, IOAudioStream *)
{
    if (first >= Ring::kFrames || count > Ring::kFrames - first) {
        return kIOReturnBadArgument;
    }
    if (mix != nullptr) {
        bzero(const_cast<uint8_t *>(static_cast<const uint8_t *>(mix)) + first * Sound::kStereoBytes, count * Sound::kStereoBytes);
    }
    return kIOReturnSuccess;
}
