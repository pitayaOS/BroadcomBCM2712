//
//  PlugGuard.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Whether something is plugged in at a port, and before that: whether the port may be asked. A block whose clock is off does not answer, and the read hangs the bus or ends in a panic. So a port is read only if
//  the firmware says, right before, that the clocks run; the picture unit feeds the port; and the port is not held. A test's kext that only watches has the same function as the driver.
//
//  | Place | What | From |
//  |---|---|---|
//  | 0x107d510600 +0x0, +0xc | Of the always-on block's interrupt lines: which have come, which are off. Line 7: something was plugged in at HDMI 0, 8: pulled out; 14 and 15 for HDMI 1 | Lines: the device tree. Offsets: recorded on a Pi with a D0 chip; the same kind of unit is at 0x107c502000 |
//  | +0x8 | Written: these lines are dealt with | As above |
//  | 0x107c700008 | Bit 3 holds HDMI 0's port, bit 4 HDMI 1's | Recorded |
//  | 0x107c580000 +0x100, +0x140 | Bit 31: the picture unit feeds port 0, port 1 | Recorded |
//  | 0x107c7015c8, 0x107c7065c8 | Bit 0: something is plugged in now | Recorded: 1 with a monitor, and 0 right after a line for "pulled out", this at HDMI 1 only |
//
//  Not known: whether the firmware stops a clock when a cable is pulled. Between its answer and the read it could still do so. So the HDMI blocks' clock is asked last: only four reads of registers
//  lie between its answer and the read of a port. An answer that does not come is not a clock that stands: nothing is read then either, but it says nothing about the port. Nothing here depends on the kernel.
//

#ifndef PlugGuard_hpp
#define PlugGuard_hpp

#include <stdint.h>

namespace Display {

enum class PlugPlace : uint32_t { lines, linesOff, hold, unit0, unit1, plugged0, plugged1 };
constexpr uint64_t kPlugAddresses[] = { 0x107d510600, 0x107d51060c, 0x107c700008, 0x107c580100, 0x107c580140, 0x107c7015c8, 0x107c7065c8 };
constexpr uint64_t kPlugAcknowledge = 0x107d510608;

constexpr uint32_t plugCame(uint32_t port) { return 1u << (port == 0 ? 7 : 14); }
constexpr uint32_t plugWent(uint32_t port) { return 1u << (port == 0 ? 8 : 15); }
constexpr uint32_t kPlugLines = plugCame(0) | plugWent(0) | plugCame(1) | plugWent(1);      ///< No other line of that block is ours

/// Around reads that could hang the machine: the Pi's watchdog is armed, and taken back at the end. Board: bool enter(), at once, false if somebody else has it; void leave(). A board without the
/// two has none (the unit tests, and the kext that only watches). If it is not `is`, nothing is read: in the next round, then
template <typename Board>
class Armed
{
public:
    explicit Armed(Board &board) : is(enter(board)), _board(board) {}
    ~Armed()
    {
        if constexpr (requires { _board.leave(); }) {
            if (is) {
                _board.leave();
            }
        }
    }
    Armed(const Armed &) = delete;
    Armed &operator=(const Armed &) = delete;
    const bool is;
    static constexpr uint32_t kTries = 6;       ///< A millisecond apart: next to the firmware's answers, which take 30, that is nothing

private:
    Board &_board;
    static bool enter(Board &board)
    {
        if constexpr (requires { board.enter(); }) {
            for (uint32_t n = 1; !board.enter(); n++) {         // another driver may have it for some milliseconds at a time
                if (n == kTries) {
                    return false;
                }
                board.wait(1);
            }
        }
        return true;
    }
};

/// Board: bool clock(uint32_t number, uint32_t &hertz), the firmware's own measurement, false without an answer; uint32_t read(PlugPlace); void wait(uint32_t milliseconds)
template <typename Board>
class PlugGuard
{
public:
    static constexpr uint32_t kClocks[] = { 14, 16, 13 };       ///< The firmware's numbers, in the order in which it is asked: the pixels', the picture unit's, the HDMI blocks'
    static constexpr uint32_t kNeeded = 1u << 1 | 1u << 2;      ///< Of these: without the last two nothing is read
    static constexpr uint32_t kSlowest = 25'000'000, kTries = 5, kPause = 20;

    enum class Clocks : uint32_t { stand, run, noAnswer, moves };           ///< moves: they run, and nothing else was looked at, as a cable is being moved
    enum class May : uint32_t { yes, clocksOff, notFed, held, noAnswer, moves };
    static constexpr const char *text(May may)
    {
        switch (may) {
        case May::yes: return "may be read";
        case May::clocksOff: return "the firmware does not say that the clocks run";
        case May::notFed: return "the port is off";
        case May::held: return "the port is held";
        case May::noAnswer: return "the firmware does not answer for a clock";
        case May::moves: return "a line has just come: a cable is being moved";
        }
        return "?";
    }
    /// All that is looked at without touching a port. If the clocks do not run nothing but them has been asked, and the rest is 0
    struct State {
        Clocks clocks;
        bool isFed[2], isHeld[2];
        bool operator==(const State &) const = default;
        constexpr May may(uint32_t port) const
        {
            return clocks == Clocks::noAnswer ? May::noAnswer : clocks == Clocks::moves ? May::moves : clocks == Clocks::stand ? May::clocksOff : !isFed[port] ? May::notFed : isHeld[port] ? May::held : May::yes;
        }
    };

    explicit PlugGuard(Board &board) : _board(board) {}

    /// Once, while the picture is as the firmware left it. Each clock is asked for some times, as one answer that is lost must not cost the whole start. The pixels' clock may be one that the firmware does not
    /// measure: then it says nothing later either. The other two have to run, else nothing is ever read
    bool begin()
    {
        _counted = _answered = 0;
        for (uint32_t i = 0; i < 3; i++) {
            for (uint32_t n = 0; n < kTries && (_counted >> i & 1) == 0; n++) {
                if (n != 0) {
                    _board.wait(kPause);
                }
                if (measure(i)) {
                    _answered |= 1u << i;
                    _counted |= _hertz[i] >= kSlowest ? 1u << i : 0;
                }
            }
        }
        return (_counted & kNeeded) == kNeeded;
    }
    bool hasAnswered(uint32_t i) const { return (_answered >> i & 1) != 0; }        ///< At the beginning
    uint32_t hertz(uint32_t i) const { return _hertz[i]; }                          ///< What was measured last
    uint32_t unanswered() const { return _unanswered; }                             ///< The number of the clock for which no answer came last

    /// The answers for the clocks take some 30 ms on a Pi, and the first of them is that old at the first read. So the lines are read after them: one of ours that is not in `known` means that a cable moves right
    /// now, and then nothing is read that needs a clock. `isClocksOnly`: that is known already
    State look(uint32_t known = kPlugLines, bool isClocksOnly = false)
    {
        State state = {};
        state.clocks = clocks();
        _wasRefused = false;
        if (state.clocks == Clocks::run) {                      // the firmware's answers take their time: only now
            const Armed<Board> armed(_board);
            state = see(known, isClocksOnly, armed.is);
        }
        return state;
    }
    /// The last time nothing was read because somebody else had the watchdog
    bool wasRefused() const { return _wasRefused; }
    /// One of the two blocks alone, for the first read there
    void lookAtHold() { touch(PlugPlace::hold); }
    void lookAtUnit() { touch(PlugPlace::unit0); }
    /// The only way to that place. `isIn` counts only with May::yes
    May ask(uint32_t port, bool &isIn, uint32_t known = kPlugLines)
    {
        isIn = false;
        State state = {};
        if (_wasRefused = !Armed<Board>(_board).is; _wasRefused) {          // before the firmware is asked for nothing: somebody else may have the watchdog
            state.clocks = Clocks::moves;
            return state.may(port);
        }
        state.clocks = clocks();
        if (state.clocks != Clocks::run) {
            _wasRefused = false;
            return state.may(port);
        }
        const Armed<Board> armed(_board);
        const May may = see(known, false, armed.is).may(port);
        if (may == May::yes) {
            isIn = (_board.read(port == 0 ? PlugPlace::plugged0 : PlugPlace::plugged1) & 1) != 0;
        }
        return may;
    }

private:
    static constexpr uint32_t kOn = 1u << 31, kHold0 = 1u << 3, kHold1 = 1u << 4;
    Board &_board;
    uint32_t _counted = 0, _answered = 0, _unanswered = 0, _hertz[3] = {};
    bool _wasRefused = false;

    /// The clocks run, as was just measured
    State see(uint32_t known, bool isClocksOnly, bool isArmed)
    {
        State state = {};
        state.clocks = Clocks::run;
        _wasRefused = !isArmed;
        if (!isArmed || (isClocksOnly || (_board.read(PlugPlace::lines) & kPlugLines & ~known) != 0)) {
            state.clocks = Clocks::moves;
        }
        if (state.clocks == Clocks::run) {
            const uint32_t hold = _board.read(PlugPlace::hold);
            state.isFed[0] = (_board.read(PlugPlace::unit0) & kOn) != 0;
            state.isFed[1] = (_board.read(PlugPlace::unit1) & kOn) != 0;
            state.isHeld[0] = (hold & kHold0) != 0;
            state.isHeld[1] = (hold & kHold1) != 0;
        }
        return state;
    }

    bool measure(uint32_t i)
    {
        uint32_t hertz = 0;
        if (!_board.clock(kClocks[i], hertz)) {
            _unanswered = kClocks[i];
            return false;
        }
        _hertz[i] = hertz;
        return true;
    }
    /// One that stands counts for more than one without an answer, as it was measured
    Clocks clocks()
    {
        if ((_counted & kNeeded) != kNeeded) {
            return Clocks::stand;
        }
        bool stands = false;
        for (uint32_t i = 0; i < 3; i++) {
            if ((_counted >> i & 1) == 0) {
                continue;
            }
            if (!measure(i)) {
                return stands ? Clocks::stand : Clocks::noAnswer;
            }
            stands = stands || _hertz[i] < kSlowest;
        }
        return stands ? Clocks::stand : Clocks::run;
    }
    void touch(PlugPlace place)
    {
        if (clocks() == Clocks::run) {
            const Armed<Board> armed(_board);
            if (armed.is) {
                (void)_board.read(place);
            }
        }
    }
};

} // namespace Display

#endif /* PlugGuard_hpp */
