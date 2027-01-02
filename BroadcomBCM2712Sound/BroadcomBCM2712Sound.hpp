//
//  BroadcomBCM2712Sound.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  A sound device of macOS's for one HDMI port of the BCM2712, on IOAudioFamily. It lies on the display driver's port (SoundInterface.hpp) and has one channel of the DMA, which takes our ring of
//  frames to the port for ever. No interrupt: the channel's place is looked at some times a second, and macOS is told when the ring was at its begin (SoundClock.hpp).
//  While macOS plays nothing the ring is silent, and goes to the port all the same: a monitor or receiver to which sound begins anew may swallow the first second of it, and with it the whole of a short one.
//

#ifndef BroadcomBCM2712Sound_hpp
#define BroadcomBCM2712Sound_hpp

#include <IOKit/audio/IOAudioDevice.h>
#include <IOKit/audio/IOAudioEngine.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOTimerEventSource.h>
#include "Frames.hpp"
#include "Loudness.hpp"
#include "SoundClock.hpp"
#include "SoundDMA.hpp"
#include "StereoStream.hpp"

class BroadcomBCM2712SoundEngine;

class BroadcomBCM2712Sound : public IOAudioDevice
{
    OSDeclareDefaultStructors(BroadcomBCM2712Sound)

public:
    bool initHardware(IOService *provider) override;
    void free() override;
    IOReturn performPowerStateChange(IOAudioDevicePowerState from, IOAudioDevicePowerState to, UInt32 *microseconds) override;

private:
    BroadcomBCM2712SoundEngine *_engine;
};

class BroadcomBCM2712SoundEngine : public IOAudioEngine
{
    OSDeclareDefaultStructors(BroadcomBCM2712SoundEngine)

public:
    static BroadcomBCM2712SoundEngine *make(IOService *port);
    bool initHardware(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    /// Before the machine sleeps, and after it. IOAudioFamily has stopped the engine before the first one. Both with the device's gate
    void sleeps();
    void wakes();

    IOReturn performAudioEngineStart() override;
    IOReturn performAudioEngineStop() override;
    IOReturn performFormatChange(IOAudioStream *stream, const IOAudioStreamFormat *format, const IOAudioSampleRate *rate) override;
    UInt32 getCurrentSampleFrame() override;
    bool driverDesiresHiResSampleIntervals() override { return true; }
    IOReturn clipOutputSamples(const void *mix, void *samples, UInt32 first, UInt32 count, const IOAudioStreamFormat *format, IOAudioStream *stream) override;
    IOReturn eraseOutputSamples(const void *mix, void *samples, UInt32 first, UInt32 count, const IOAudioStreamFormat *format, IOAudioStream *stream) override;

private:
    static constexpr uint32_t kBits = Sound::kStereoBits;
    static constexpr uint32_t kLookMilliseconds = 40, kRestMilliseconds = 500;         ///< Between two looks at the channel: while macOS plays, and while it does not
    static constexpr uint32_t kDarkLooks = 20;              ///< While it waits for the light and macOS does not play: a dark port is told again to begin only each 20th time, 10 s. Asked is it each time
    static constexpr uint32_t kRestMinutes = 0;             ///< After so long without a sound the port is told the end. 0: never, as a monitor may be silent for the first second after that
    static constexpr uint32_t kNumbers = 8, kStands = 8;
    enum Number : uint32_t { kStarts, kFrames, kLate, kStood, kErrors, kRefused, kAgain, kBegins };
    enum class Channel : uint8_t {
        kStands,                                            ///< Also after an error, until the port takes the sound again
        kWaits,                                             ///< The port is in the dark, was not lit yet, or did not begin at its lighting: it has to be told to begin before the channel may
        kRuns,
        kLost,                                              ///< It could not be stopped: ring and control blocks are its own for good, and it never plays again. macOS's time runs on
    };

    IOService *_port;
    IOBufferMemoryDescriptor *_ring, *_blocks, *_family;    ///< The last one is what IOAudioFamily may fill with zeros: ours never has any
    IOMemoryMap *_channel;
    IOTimerEventSource *_timer;
    Sound::SoundDMA::Wire _wire;
    uint64_t _entrance;
    static constexpr uint32_t kQuickTries = 3, kMostInVain = 7;     ///< So many at each turn of the ring, then after 2, 4, 8, 16 and at last always 32 turns, about 10 s
    uint32_t _number, _rate, _ticks;
    uint32_t _lightings, _begunIn;                          ///< How often the port was lit, as isPortReady() has read it last, and as it was when the channel began
    uint32_t _toldIn, _darkLooks;                           ///< The lightings when the port was told to begin and was dark, and how often it was only asked since then
    uint32_t _inVain, _turnsLeftOut;                        ///< Tries of mend() one after the other that the port did not take; turns since the last one
    uint32_t _found;                                        ///< The channel's CS before we wrote anything to it

    /// For all below. IOAudioFamily asks where the sound is from a work loop of its own, for erasing, while our timer looks on the device's, and its clients write from their threads. Held for some reads only:
    /// never while IOAudioFamily, the port or the registry is called, as they may come back here or wait
    IOSimpleLock *_lock;
    uint32_t _wanted, _level;                               ///< The factor that macOS wants, by its volume and mute, and where the samples are on the way there
    int32_t _step;                                          ///< macOS's volume, also while it is muted
    bool _isMuted;
    Sound::SoundClock _clock;
    uint64_t _numbers[kNumbers], _begun;
    uint64_t _ended;                                        ///< When macOS's last sound was over
    uint32_t _writers;                                      ///< So many threads of macOS's are in clipOutputSamples()
    struct Stand { uint64_t from, to; } _stands[kStands];   ///< When the channel stood, the last ones: whoever plays or records the port can say whether it was he
    Channel _channelIs;                                     ///< Changed with the gate of the device's work loop alone, which so may read it without the lock; and at the end, when there is no timer any more
    bool _isProven;                                         ///< The port has begun once: its sound block answers
    bool _runs;                                             ///< The engine, whatever the channel does
    bool _mustHush;                                         ///< It has been stopped, and what is left of its sound may be in the ring yet: see performAudioEngineStop()
    uint32_t _restMinutes;                                  ///< kRestMinutes. Only a test has another one

    bool findChannel();
    /// Runs what touches a block for the first time with the watchdog armed (its guard, GuardCalls.h): if the bus never answers, the Pi starts anew by itself. False: nobody has a watchdog, or somebody else has it for
    /// too long, and nothing was touched
    template <typename First> bool guarded(First first);
    bool play(uint32_t rate);
    IOReturn askPort();
    bool isPortReady() { return askPort() == kIOReturnSuccess; }
    bool addControls();
    void take(int32_t step, bool isMuted);
    volatile uint32_t &word(Sound::SoundDMA::Register at) const { return *reinterpret_cast<volatile uint32_t *>(_channel->getVirtualAddress() + at); }
    uint32_t *frames() const { return static_cast<uint32_t *>(_ring->getBytesNoCopy()); }
    void clean(const void *from, size_t bytes) const;
    void cleanFrames(uint32_t place, uint32_t count) const;
    void set(Channel channel);
    void silence();
    bool fill();
    bool begin();
    void run();
    bool comesToRest(uint32_t bits);
    bool halt();
    bool end();
    uint32_t place() const;
    void look();
    void goesAgain(uint64_t now);
    bool nextTurn(uint64_t &when);
    uint32_t placeOf(uint32_t frame) const;
    void tick();
    void rest();
    void renew();
    void mend();
    void tell();
};

#endif /* BroadcomBCM2712Sound_hpp */
