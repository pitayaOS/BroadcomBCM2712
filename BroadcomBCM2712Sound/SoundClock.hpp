//
//  SoundClock.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Where the sound is, out of the frame that the DMA reads. macOS gets a position that never stops while it plays: in the dark, or while the mode changes, the port may ask for nothing, and the channel
//  stands. Then the clock goes on by the time, and when the channel moves again it is somewhere else in the ring than macOS thinks: place() says where a frame of macOS's lies in the ring.
//  Times are ticks of mach_absolute_time().
//

#ifndef SoundClock_hpp
#define SoundClock_hpp

#include "HdmiSound.hpp"

namespace Sound {

class SoundClock
{
public:
    static constexpr uint32_t kNowhere = ~0u;
    static constexpr uint32_t kPatience = 20;               ///< Milliseconds that the channel may stand before the time takes over. Its own steps are far below one
    static constexpr uint32_t kTogether = 20'000, kTries = 4;       ///< The time and the place belong together if they were read within a 20,000th of a second

    /// macOS's first frame is now. `frame`: where in the ring the channel is or will begin, or kNowhere if it does not. There lies macOS's first frame then
    constexpr void begin(uint64_t now, uint32_t frame, uint32_t rate, uint32_t ticksPerSecond)
    {
        *this = SoundClock();
        _last = _after = now;
        _frame = frame;
        _ahead = frame == kNowhere ? 0 : (Ring::kFrames - frame % Ring::kFrames) % Ring::kFrames;
        _rate = rate;
        _ticks = ticksPerSecond;
    }

    /// The same with a channel that is going already. Returns the time
    template <typename Now, typename Where>
    constexpr uint64_t beginAt(Now &&now, Where &&where, uint32_t rate, uint32_t ticksPerSecond)
    {
        const Reading r = read(now, where, ticksPerSecond);
        begin(r.before, r.frame, rate, ticksPerSecond);
        return r.before;
    }

    /// Looks at the channel. `frame`: what it reads next, or kNowhere. At least four times a turn, better more often. `now` was read before the frame, `after` behind it
    constexpr void look(uint64_t now, uint32_t frame) { look(now, frame, now); }
    constexpr void look(uint64_t now, uint32_t frame, uint64_t after)
    {
        if (_rate == 0 || now <= _last) {
            return;
        }
        const uint64_t part = partIn(now - _last), due = (now - _last) / _ticks * _rate + part / _ticks;
        uint64_t begun = 0;                                 // what the time has of the next frame: only where the time counts, else the channel says it
        const uint32_t moved = frame == kNowhere || _frame == kNowhere ? 0 : Ring::since(_frame, frame);
        if (moved == 0) {
            // From behind the last reading to before this one: so long it has been in one place for certain, whoever was held up in between
            if (now < _after || now - _after < static_cast<uint64_t>(_ticks) * kPatience / 1000) {
                return;                                     // a moment later it will have moved, or will be found standing
            }
            _played += due;
            begun = part % _ticks;
            _stood++;
        } else if (_stood != 0) {                           // it goes again: since when in this while nobody knows, so the time says how much was played
            _played += due;
            begun = part % _ticks;
            _stood = 0;
        } else {
            // Whole turns that nobody has seen, if this was not asked for a long time
            const uint64_t turns = due > moved ? (due - moved + Ring::kFrames / 2) / Ring::kFrames : 0;
            _played += moved + turns * Ring::kFrames;
        }
        _last = now - begun / _rate;                        // when the last whole frame was over
        _rest = static_cast<uint32_t>(begun % _rate);
        _after = after;
        if (frame != kNowhere) {
            _frame = frame;
            _ahead = (static_cast<uint32_t>(_played % Ring::kFrames) + Ring::kFrames - frame) % Ring::kFrames;
        }
    }

    /// Reads the time and the place, and looks. The time first: whoever is held up between the two would find a channel that runs in the same place as before, a while later, and take it for standing.
    /// And again if they lie apart, as the time stamps for macOS are made of them. Returns the time
    template <typename Now, typename Where>
    constexpr uint64_t see(Now &&now, Where &&where)
    {
        const Reading r = read(now, where, _ticks);
        _tries = r.tries;
        look(r.before, r.frame, r.after);
        return r.before;
    }

    /// How often it had to be read the last time, 1 if nobody was held up
    constexpr uint32_t tries() const { return _tries; }

    /// The channel has begun anew, somewhere else in the ring: until it is seen moving again the time counts
    constexpr void lost() { _frame = kNowhere; }

    constexpr uint64_t played() const { return _played; }
    constexpr uint32_t frame() const { return static_cast<uint32_t>(_played % Ring::kFrames); }         ///< As macOS counts
    constexpr bool stands() const { return _stood != 0; }
    constexpr uint64_t last() const { return _last; }           ///< When it was seen moving last, or the time has taken over
    /// Where in the ring a frame of macOS's lies
    constexpr uint32_t place(uint32_t frame) const { return (frame % Ring::kFrames + Ring::kFrames - _ahead) % Ring::kFrames; }

    /// The next turn that macOS has not been told of, and when it was. False if there is none
    constexpr bool turn(uint64_t &when)
    {
        if (_played / Ring::kFrames <= _told) {
            return false;
        }
        _told++;
        when = _last - static_cast<uint64_t>(_played - _told * Ring::kFrames) * _ticks / _rate;
        return true;
    }

private:
    struct Reading { uint64_t before = 0, after = 0; uint32_t frame = kNowhere, tries = 0; };
    template <typename Now, typename Where>
    static constexpr Reading read(Now &&now, Where &&where, uint32_t ticks)
    {
        Reading r;
        while (r.tries < kTries) {
            r.tries++;
            r.before = now();
            r.frame = where();
            r.after = now();
            if (r.after - r.before <= ticks / kTogether) {
                break;
            }
        }
        return r;
    }

    uint64_t _played = 0, _told = 0, _last = 0, _after = 0;
    uint32_t _frame = 0, _ahead = 0, _stood = 0, _rate = 0, _ticks = 0, _tries = 0;
    uint32_t _rest = 0;                                     ///< Behind _last, in parts of a tick: _rate of them are one

    /// What is left behind the whole seconds: _ticks of these are a frame
    constexpr uint64_t partIn(uint64_t ticks) const { return ticks % _ticks * _rate + _rest; }
};

} // namespace Sound

#endif /* SoundClock_hpp */
