//
//  LeftWord.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  A monitor is told over its data line that the signal is scrambled (DataLine.hpp), and may keep that while the Pi restarts. The firmware's signal is a plain one, and the firmware does not say so: the monitor has a clock then,
//  understands none of the three channels, and is black until macOS sets a mode. Seen on a Pi with a D0 chip: state 0x601.
//
//  So at the start whoever still has such a word is told that the signal is plain. If that is not enough, a port of the driver's own begins its signal anew. Nobody else is told anything. A monitor that sleeps may say nothing
//  just then, and would be black when it wakes: so it is asked until it has said for certain what it was told, and the same at each plain mode of the driver's own, as nothing else tells a monitor there.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef LeftWord_hpp
#define LeftWord_hpp

#include "ModeJudge.hpp"

namespace Display {

struct LeftWord {
    /// Microseconds: how long a monitor may take after the word, and after a signal that has begun anew. One needs 1.8 to 3.2 s for a new mode, by the driver's own log
    static constexpr uint32_t kForWord = 4'000'000, kForSignal = 4'000'000, kRest = 100'000;
    static constexpr uint32_t kDark = 100'000;                  ///< And between the two signals, so that it sees that one has ended
    static constexpr uint32_t kAgain = 2'000'000;               ///< From one question to the next, as long as it has not said it

    /// Told of scrambling, or of the slow clock that goes with it. `state`: DataLine::look()'s
    static constexpr bool isTold(uint32_t state) { return (state >> 9 & 3) != 0; }
    /// And wrongly. The port is not asked, as its registers may have no clock: of a picture that may be scrambled the monitor's own word counts, and one that has it, or sees that it is scrambled, is left alone.
    /// So is one without a clock: it sleeps, and says nothing of the signal
    static constexpr bool isLeft(uint32_t state, bool isPlain) { return isTold(state) && (isPlain || ((state & 1) != 0 && !ModeJudge::isLocked(state) && (state >> 8 & 1) == 0)); }
    /// A picture of this size needs no scrambling at 60 Hz, whatever its blanks, and the firmware has no faster ones
    static constexpr bool isPlain(uint32_t width, uint32_t height) { return width * height <= 3440 * 1440; }

    /// When a monitor is asked, and whether it is to be told
    class Search
    {
    public:
        /// There is a plain signal from now on, or one that may be scrambled
        void begins(uint64_t now)
        {
            _isOpen = true;
            _isSeen = false;
            _next = now;
        }
        void ends() { _isOpen = false; }
        /// Perhaps another monitor. One that has not taken the word is not told again before that, as each time costs a dark. `wasTold`: this one has been told just now
        void renews(bool wasTold = false) { _isTold = wasTold; }
        bool isOpen() const { return _isOpen; }
        bool asks(uint64_t now) const { return _isOpen && now >= _next; }
        /// Of a picture that may be scrambled one look is not enough: a monitor that has just woken has a clock before it sees the scrambling
        bool isInDoubt() const { return _isOpen && _isSeen; }
        /// True: it is to be told now that the signal is plain. That is all then
        bool finds(bool isAnswered, uint32_t state, bool isPlain, uint64_t now)
        {
            _next = now + kAgain;
            const bool is = isAnswered && isLeft(state, isPlain), wasSeen = _isSeen;
            _isSeen = is;
            if (!isAnswered || (is ? !isPlain && !wasSeen : !isPlain && isTold(state) && (state & 1) == 0)) {
                return false;
            }
            const bool wasTold = _isTold;
            _isOpen = false;
            _isTold = is;
            return is && !wasTold;
        }

    private:
        uint64_t _next = 0;
        bool _isOpen = false, _isSeen = false, _isTold = false;
    };

    /// At the start: one that has just lost its signal may not answer at once
    template <typename World>
    static bool ask(World &world, uint32_t &state)
    {
        for (uint32_t attempt = 0; attempt < 5; attempt++) {
            if (attempt != 0) {
                world.wait(kRest);
            }
            if (world.askState(state)) {
                return true;
            }
        }
        return false;
    }

    /// Asks until the monitor understands all three channels, and once more when the time is over. World: bool askState(uint32_t &state), void wait(uint32_t microseconds), uint64_t microseconds()
    template <typename World>
    static bool hasSignal(World &world, uint32_t most, uint32_t &state)
    {
        const uint64_t since = world.microseconds();
        for (;;) {
            const bool isOver = world.microseconds() - since >= most;
            if (world.askState(state) && ModeJudge::isLocked(state)) {
                return true;
            }
            if (isOver) {
                return false;
            }
            world.wait(kRest);
        }
    }
};

} // namespace Display

#endif /* LeftWord_hpp */
