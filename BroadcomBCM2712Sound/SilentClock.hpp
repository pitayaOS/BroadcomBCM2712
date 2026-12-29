//
//  SilentClock.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The time of a sound that nobody hears: how far a ring has got that goes round at a rate, and when each turn is over. All is counted from the begin, so nothing adds up, however long it plays.
//  Times are ticks of mach_absolute_time().
//

#ifndef SilentClock_hpp
#define SilentClock_hpp

#include "HdmiSound.hpp"

namespace Sound {

class SilentClock
{
public:
    /// macOS's sound service asks for its real-time thread with 1200 ticks of work, and the kernel takes no less than 50 microseconds: with a faster system counter no sound starts
    static constexpr uint32_t kFastest = 24'000'000;
    static constexpr bool isTaken(uint32_t ticksPerSecond) { return ticksPerSecond != 0 && ticksPerSecond <= kFastest; }

    constexpr void begin(uint64_t now, uint32_t rate, uint32_t ticksPerSecond)
    {
        _begun = now;
        _told = 0;
        _rate = rate;
        _ticks = ticksPerSecond;
    }
    constexpr void end() { _rate = 0; }
    constexpr bool runs() const { return _rate != 0; }

    /// Where in the ring
    constexpr uint32_t frame(uint64_t now) const
    {
        if (!runs() || now <= _begun) {
            return 0;
        }
        const uint64_t ticks = now - _begun;
        return static_cast<uint32_t>((ticks / _ticks * _rate + ticks % _ticks * _rate / _ticks) % Ring::kFrames);
    }

    /// When the first turn is over that macOS has not been told of: the first tick at which frame() is at the ring's beginning again
    constexpr uint64_t next() const
    {
        const uint64_t frames = (_told + 1) * Ring::kFrames;
        return _begun + frames / _rate * _ticks + (frames % _rate * _ticks + _rate - 1) / _rate;
    }

    /// That turn, if it is over. False if there is none
    constexpr bool turn(uint64_t now, uint64_t &when)
    {
        if (!runs() || next() > now) {
            return false;
        }
        when = next();
        _told++;
        return true;
    }

    /// Milliseconds until the next turn is over, never too few, so that one look a turn is enough
    constexpr uint32_t rest(uint64_t now) const { return next() > now ? static_cast<uint32_t>((next() - now) * 1'000 / _ticks) + 1 : 1; }

private:
    uint64_t _begun = 0, _told = 0;
    uint32_t _rate = 0, _ticks = 0;                         ///< No rate: it does not run
};

} // namespace Sound

#endif /* SilentClock_hpp */
