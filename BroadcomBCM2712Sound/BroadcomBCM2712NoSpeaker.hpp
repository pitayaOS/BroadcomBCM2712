//
//  BroadcomBCM2712NoSpeaker.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  A sound device that is always there and plays nothing. Without any output macOS's programs do not go on in silence: a film with sound does not begin. A Mac always has a speaker, so nobody meets that there.
//  It touches no hardware and needs nothing of the device tree. macOS takes it only if there is no other output: Documents/BroadcomBCM2712Sound.md says how it chooses.
//

#ifndef BroadcomBCM2712NoSpeaker_hpp
#define BroadcomBCM2712NoSpeaker_hpp

#include <IOKit/audio/IOAudioDevice.h>
#include <IOKit/audio/IOAudioEngine.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOTimerEventSource.h>
#include "SilentClock.hpp"

class BroadcomBCM2712NoSpeaker : public IOAudioDevice
{
    OSDeclareDefaultStructors(BroadcomBCM2712NoSpeaker)

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool initHardware(IOService *provider) override;
};

/// macOS remembers a device by the name of this class: whoever renames it makes another device of it
class BroadcomBCM2712NoSpeakerEngine : public IOAudioEngine
{
    OSDeclareDefaultStructors(BroadcomBCM2712NoSpeakerEngine)

public:
    bool initHardware(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    IOReturn performAudioEngineStart() override;
    IOReturn performAudioEngineStop() override;
    IOReturn performFormatChange(IOAudioStream *stream, const IOAudioStreamFormat *format, const IOAudioSampleRate *rate) override;
    UInt32 getCurrentSampleFrame() override;
    bool driverDesiresHiResSampleIntervals() override { return true; }
    IOReturn clipOutputSamples(const void *mix, void *samples, UInt32 first, UInt32 count, const IOAudioStreamFormat *format, IOAudioStream *stream) override;
    IOReturn eraseOutputSamples(const void *mix, void *samples, UInt32 first, UInt32 count, const IOAudioStreamFormat *format, IOAudioStream *stream) override;

private:
    IOBufferMemoryDescriptor *_family;                      ///< IOAudioFamily wants a ring. Nobody reads it
    IOTimerEventSource *_timer;
    IOSimpleLock *_lock;                                    ///< For the clock: IOAudioFamily asks where the sound is, and ends it, from a work loop of its own
    Sound::SilentClock _clock;
    uint32_t _rate, _ticks;

    void tick();
};

#endif /* BroadcomBCM2712NoSpeaker_hpp */
