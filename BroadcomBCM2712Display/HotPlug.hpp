//
//  HotPlug.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What becomes of a port of ours when its monitor goes and comes: when macOS is told, and with which EDID. It gets what PlugRounds.hpp has seen.
//
//  | State | |
//  |---|---|
//  | in | macOS knows of the monitor. The port is lit, or dark because macOS wants it dark |
//  | out | Nobody is there for macOS, and the port is off. An off port cannot be asked for its plug, so only the lines tell of the next monitor |
//  | returning | A line says that something was plugged in. The EDID is read over the monitor's own wires, which need none of the port's clocks. With it the monitor is in |
//
//  **Confirmed** is a monitor whose port says that it is there. That word counts at once: a second without a monitor (PlugWatch.hpp), and it is out. It has to be confirmed anew each time that the port was off,
//  as a monitor may drop its line for want of a signal and raise it late: ten seconds after the dark or another mode, also if it drops the line only some time after that, so a real pull in these ten seconds is told at
//  their end; three if it came by its line alone, and each time in vain twice as long, up to 48, so that a slow one is
//  caught in the end and macOS does not move its windows back and forth all the time; one that then stayed for a minute ends that. Only what the port says in this very round counts for it.
//  If nobody answers on the wires for five seconds, the monitor is taken for the one from before: better a picture in a mode that it may not have than none. While its port says that it is there it is asked again, after two
//  seconds, and each time in vain twice as late, up to a minute, until it has said who it is.
//  If the framebuffer has given up on a monitor (no mode, or none that could be lit), the port is off though macOS wants a picture, and a line at it is for the next monitor as in `out`.
//  If the lines cannot be used (PlugRounds::isDeaf()), an off port is asked over the wires every two seconds, and each time in vain twice as late, up to a minute.
//
//  The EDID is read again after a gap, as a monitor with a switch says so that it offers something else now, and with each confirmation, as it may have been changed for another one meanwhile. The same one: macOS hears nothing.
//  Which one is the same EDIDJudge.hpp says; the one that is known at the start may come from the firmware, which leaves something out.
//  **A mute monitor.** If macOS wants a picture, and the monitor takes no word of the fast mode and says nothing at the address for that, the port stays dark and waits for it (isMute), as it may be asleep. But it may have been pulled in
//  the dark, or changed for one that has nothing at that address, and an off port cannot be asked. So the wires are, at once, every second for five seconds, and then each time twice as late, from two seconds to a minute; and so anew
//  after each line. Another EDID: it is another monitor. Nobody for five seconds and in six readings, and the last line was one for "pulled out": it is out. A reading that could not be
//  made counts for nothing. The same one, or nobody without such a line: it is waited for, as a monitor in standby may not
//  answer here either, or may answer here alone.
//
//  While macOS wants the dark nothing is decided here, and after waking the gap or the pull is seen.
//
//  A port that sends for a moment and fails then, again and again, with a monitor that drops its line after each signal, is tried anew each time, some times a minute. macOS hears nothing of it.
//
//  What this cannot do: a touch of the contacts of less than a quarter of a second, with nobody at the wires, looks like a mute monitor, and macOS hears of one for some seconds. A monitor that raises its line later than ten seconds
//  after waking stays black until it is plugged in again. Each time that the port is lit anew for want of a signal (ModeJudge.hpp) these ten seconds begin once more, as the line may drop for that, too: of a monitor that is
//  switched off in the dark, and whose wires still answer, macOS hears up to half a minute after the waking, in place of twelve seconds. Without the lines a change that takes less than two seconds is not seen.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef HotPlug_hpp
#define HotPlug_hpp

#include <stdint.h>
#include "PlugWatch.hpp"

namespace Display {

/// An EDID that was just read. same, other: whole and right, and read twice if it is not the one that macOS knows. nobody: no answer. unclear: something answered, and it was never right or only a part; or nobody could be asked
enum class Judged : uint32_t { same, other, nobody, unclear };
constexpr bool isKnown(Judged judged) { return judged == Judged::same || judged == Judged::other; }

/// Board: Judged readEDID(), which keeps what it has read; void unplug(); void plug(bool isAsRead), with what was read last, or with the EDID from before; bool saysMore(): it was only guessed who the
/// monitor is, the guess was right, and it can say more about itself now than it could then
template <typename Board>
class HotPlug
{
public:
    using Reading = Judged;
    using Event = PlugWatch::Event;
    using Seen = PlugWatch::Seen;
    static constexpr uint32_t kSettles = 300, kAgain = 500, kPatience = 5'000, kWakes = 10'000, kConfirms = 3'000, kMostConfirms = 48'000, kProves = 60'000, kAsks = 2'000, kMostAsks = 64'000, kAsksMute = 1'000;        ///< Milliseconds
    static constexpr uint32_t kSilences = 1 + kPatience / kAsksMute;            ///< Readings without an answer until a mute monitor is out: as many as the first five seconds have

    explicit HotPlug(Board &board, bool isIn) : _board(board), _state(isIn ? State::in : State::out), _isConfirmed(true) {}

    /// Before all else, if nobody was there when the firmware looked. `said`: what the port said before it was switched off. Somebody may have come since, and his line may be gone: with `in` he is there, whether he
    /// says who he is or not. With `out` only a line tells of the next one: a monitor that sleeps may answer on the wires, and is not to be woken at each start. With `nothing` the wires are asked for some seconds,
    /// and nobody is guessed
    void beginsOut(uint64_t now, Seen said)
    {
        if (said == Seen::out) {
            _state = State::out;
            settle(now);
            return;
        }
        expect(now);
        _mayGuess = said == Seen::in;
    }
    /// The port could be asked, and PlugWatch has decided
    void event(uint64_t now, Event event)
    {
        if (event == Event::went && _state == State::in && _isConfirmed && now < _grace) {
            _isConfirmed = false;                               // it had no signal just before
            _isDoubted = true;
            _doubted = now;
            _waits = static_cast<uint32_t>(_grace - now);
        } else if (event == Event::went && _state == State::in && _isConfirmed) {
            _confirms = now - _since >= kProves ? kConfirms : _confirms;
            _state = State::out;
            settle(now);
            _board.unplug();
        } else if (event == Event::gap && _state == State::in) {
            readAgain(now);
        } else if (event == Event::came && _state == State::out) {              // the port is still lit, or lit by somebody else
            expect(now);
        }
    }
    /// The port was off or got another mode since the last round, perhaps for so short a time that no round has seen it. Before that round's step() and event()
    void switched(uint64_t now)
    {
        if (_state == State::in) {
            _isDoubted = false;
            _grace = _isNew ? 0 : now + kWakes;                 // the first time it is lit is no change: a pull soon after it counts at once
            _isNew = false;
        }
    }
    /// Lines came at a port that could not be asked: PlugRounds' atOff(). After "plugged in" and then "pulled out" somebody has touched the socket, or a monitor is there that lets its line fall for want of a signal:
    /// the wires decide, and if nobody answers there nobody is there
    void line(uint64_t now, bool hasCome, bool isGone)
    {
        if (_state == State::in) {                              // dark, because macOS wants it so; or given up, and nobody has said so yet
            _isAwaited = _isAwaited || hasCome;
            _isLastGone = isGone;
            _isAsking = false;                                  // it is asked anew, once the contacts are still
            _askAt = now + kSettles;
            return;
        }
        if (hasCome) {
            expect(now);
        }
        _mayGuess = !isGone;
    }
    /// After each round. `look`: PlugRounds::look(). `isGivenUp`: the framebuffer shows nothing at this monitor, and will not. `mayRead`: else an EDID is read in the next round, but what the port says counts. `isMute`: see above
    template <typename Look>
    void step(uint64_t now, const Look &look, bool isDeaf, bool isGivenUp, bool mayRead = true, bool isMute = false)
    {
        _isAsking = _isAsking && isMute;
        if (_state == State::in && isGivenUp) {
            _state = State::out;                                // macOS knows already
            settle(now);
            _asks = twice(_asks, kMostAsks);
            if (_isAwaited) {
                expect(now);
                _mayGuess = !_isLastGone;
            }
        }
        if (_state == State::in) {
            confirm(now, look);
        } else if (_state == State::out && look.isFresh) {
            _sawOne = look.said == Seen::in;
        } else if (_state == State::out && look.said == Seen::nothing && _sawOne) {
            expect(now);                                        // it came while the port was still lit, and that is off before anybody could decide
            _mayGuess = false;                                  // or a contact bounced
        }
        if (!mayRead) {
            return;
        }
        if (_state == State::out && isDeaf && now - _left >= _asks) {
            _left = now;
            if (isKnown(_board.readEDID())) {
                enter(true);
            }
        } else if (_state == State::returning && now >= _next) {
            if (isKnown(_board.readEDID())) {
                enter(true);
            } else if (now >= _until && _mayGuess) {
                enter(false);
            } else if (now >= _until) {
                _state = State::out;
                _left = now;
            } else {
                _next = now + kAgain;
            }
        } else if (_state == State::in && isMute) {
            askMute(now);
        } else if (_state == State::in && (_reads || (_isGuess && look.isThere)) && now >= _next) {
            const Reading reading = _board.readEDID();
            if (reading == Reading::other || (reading == Reading::same && _isGuess && _board.saysMore())) {
                _board.plug(true);
            }
            _isGuess = _isGuess && !isKnown(reading);
            _reads = _reads && !isKnown(reading) && now < _until;
            _next = now + (_reads ? kAgain : _guesses);
            _guesses = _reads ? _guesses : twice(_guesses, kMostAsks);
        }
    }

    bool isIn() const { return _state == State::in; }
    /// Whoever calls step() should come back soon
    bool isBusy() const { return _state == State::returning || _reads || _isDoubted; }
    /// It waits for the port's next word: for PlugRounds::round()
    bool isDoubted() const { return _isDoubted; }

private:
    enum class State : uint32_t { in, out, returning };
    Board &_board;
    State _state;
    bool _isConfirmed, _reads = false, _isDoubted = false, _hasSaid = false, _isDark = false;       ///< The last two: the port has said something since the start; it was off since it said something
    bool _mayGuess = true;                                      ///< In the state `returning`: the last line was one for "plugged in"
    bool _isAwaited = false, _isLastGone = false, _sawOne = false;              ///< A line for the next monitor has come in the state `in`, and whether "pulled out" came last; in the state `out` the port said that one is there
    bool _isAsking = false;                                     ///< A mute one is asked who it is
    bool _isNew = false;                                        ///< It came, and the port has not been lit for it yet
    bool _isGuess = false;                                      ///< Nobody answered on the wires when it came: it is taken for the one from before
    bool _wasConfirmed = true;                                  ///< Once since it came
    uint64_t _next = 0, _until = 0, _left = 0, _doubted = 0, _since = 0, _grace = 0;         ///< The next reading; when patience ends; out since, or asked last; since when the port says that nobody is there; since when it is confirmed; until when it need not say so
    uint64_t _askAt = 0, _askedSince = 0, _nobodySince = 0;     ///< That one: when it is asked next; since when; and since when nobody answers
    uint32_t _silences = 0;                                     ///< How often in a row
    uint32_t _askEvery = kAsks;                                 ///< And the next wait after the first five seconds
    uint32_t _guesses = kAsks;                                  ///< Until the next question who it is, with _isGuess
    uint32_t _asks = kAsks, _confirms = kConfirms, _waits = kConfirms;      ///< The last: how long this confirmation may take

    static constexpr uint32_t twice(uint32_t time, uint32_t most) { return 2 * time < most ? 2 * time : most; }
    void readAgain(uint64_t now)
    {
        _reads = true;
        _next = now;
        _until = now + kPatience;
    }
    void expect(uint64_t now)
    {
        if (_state != State::returning) {
            _until = now + kSettles + kPatience;
        }
        _state = State::returning;
        _next = now + kSettles;
        _mayGuess = true;
        _isAwaited = _sawOne = false;
    }
    void enter(bool isAsRead)
    {
        _state = State::in;
        _isConfirmed = _isDoubted = _reads = _isDark = _isAwaited = _isLastGone = _isAsking = _sawOne = _wasConfirmed = false;
        _grace = 0;
        _isNew = true;
        _isGuess = !isAsRead;
        _guesses = kAsks;
        _waits = _confirms;
        _board.plug(isAsRead);
    }
    void askMute(uint64_t now)
    {
        if (!_isAsking) {
            _isAsking = true;
            _askAt = _askAt > now ? _askAt : now;
            _askedSince = _askAt;
            _nobodySince = 0;
            _silences = 0;
            _askEvery = kAsks;
        }
        if (now < _askAt) {
            return;
        }
        const Reading reading = _board.readEDID();
        if (reading == Reading::other) {
            enter(true);
            return;
        }
        if (reading != Reading::unclear) {
            _silences = reading == Reading::same ? 0 : _silences + 1;
            _nobodySince = _silences == 1 ? now : _nobodySince;
        }
        if (_silences >= kSilences && _isLastGone && now - _nobodySince >= kPatience) {
            _state = State::out;
            settle(now);
            _board.unplug();
            return;
        }
        if (now - _askedSince < kPatience) {
            _askAt = now + kAsksMute;
        } else {
            _askAt = now + _askEvery;
            _askEvery = twice(_askEvery, kMostAsks);
        }
    }
    /// Nothing is under way any more
    void settle(uint64_t now)
    {
        _reads = _isDoubted = _isDark = _sawOne = false;
        _left = now;
    }
    template <typename Look>
    void confirm(uint64_t now, const Look &look)
    {
        if (look.said == Seen::nothing) {
            _isDark = _hasSaid;                                 // not at the start: there the firmware has just read the EDID
            _isDoubted = false;
            return;
        }
        if (!look.isFresh) {
            return;
        }
        _hasSaid = true;
        if (_isDark) {
            _isDark = false;
            _waits = _isConfirmed ? kWakes : _waits;
            _isConfirmed = false;
        }
        if (_isConfirmed) {
            return;
        }
        if (look.isThere) {
            _isConfirmed = _wasConfirmed = true;
            _isDoubted = _isAwaited = _isLastGone = false;
            _asks = kAsks;
            _since = now;
            readAgain(now);
        } else if (look.said == Seen::in) {
            _isDoubted = false;
        } else if (!_isDoubted) {
            _isDoubted = true;
            _doubted = now;
        } else if (now - _doubted >= _waits) {
            _asks = twice(_asks, kMostAsks);
            _confirms = _wasConfirmed ? _confirms : twice(_confirms, kMostConfirms);
            _state = State::out;
            settle(now);
            _board.unplug();
        }
    }
};

} // namespace Display

#endif /* HotPlug_hpp */
