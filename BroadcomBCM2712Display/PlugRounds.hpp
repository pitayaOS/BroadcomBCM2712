//
//  PlugRounds.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Both ports' plugs, round after round, for the driver: the lines of the always-on block tell that something moved, also at a port that may not be asked; the port's own bit tells what is so now, but only with
//  PlugGuard's conditions; PlugWatch decides. On a Pi the firmware's answers for the clocks take some 30 ms for each port that is asked, so without a reason the ports are asked every two seconds only, and the
//  lines, which cost nothing, four times a second.
//
//  After any line nobody asks a port for 300 ms: whether the firmware stops a clock when a cable is pulled is not known, and one clock serves both ports. That is shorter than the second after which a monitor
//  has gone, so nothing is decided later for it.
//
//  A line that still stands there right after its acknowledge, twenty times in a row, says nothing any more: from then on only the ports are asked. A contact that chatters under somebody's hand brings new lines, but
//  not each time within two milliseconds. An acknowledge does what the recordings of Linux show; if it ever does not, this goes on all the same. Nothing here depends on the kernel.
//

#ifndef PlugRounds_hpp
#define PlugRounds_hpp

#include <stdint.h>
#include "PlugGuard.hpp"
#include "PlugWatch.hpp"

namespace Display {

/// Board: as for PlugGuard, and void acknowledge(uint32_t lines); void tell(uint32_t port, PlugWatch::Event event, uint32_t lasted); void atOff(uint32_t port, bool hasCome, bool isGone): lines
/// have come at a port that cannot be asked, as it is off or held. hasCome: there was one for "plugged in"; isGone: the last look that found some found only the one for "pulled out"
template <typename Board>
class PlugRounds
{
public:
    using Guard = PlugGuard<Board>;
    using Seen = PlugWatch::Seen;
    using Event = PlugWatch::Event;
    static constexpr uint32_t kBusy = 50, kIdle = 250, kEvery = 2'000, kSettles = 300, kTakes = 2, kMostVain = 20, kPatience = 60;       ///< All but the last two in milliseconds
    /// What a round has found at a port. isFresh: it was asked in this round, else `said` is what it said before, or nothing if it is off. isThere: there is a monitor, and nothing is under way
    struct Look { Seen said; bool isFresh, isThere; };

    explicit PlugRounds(Board &board) : _board(board), _guard(board), _watches { PlugWatch(false), PlugWatch(false) } {}

    /// What stands there from before is no news. A port that the firmware has switched on has a monitor, and one that macOS `knows` of already (a bit for each port), also if its port is dark just now; if not, it
    /// has gone a second after somebody could ask; but none at the `empty` ones, which the firmware has on all the same. False: the firmware does not say that the clocks run, so no port will be asked
    bool begin(uint32_t knows = 0, uint32_t empty = 0)
    {
        const bool runs = _guard.begin();
        for (uint32_t n = 0; n < kPatience; n++) {
            const Armed<Board> armed(_board);
            if (armed.is) {
                if (const uint32_t lines = _board.read(PlugPlace::lines) & kPlugLines; lines != 0) {
                    _board.acknowledge(lines);
                }
                break;
            }
            _board.wait(kBusy);                                 // else the first round finds them, and takes them for news
        }
        auto state = _guard.look();
        for (uint32_t n = 1; runs && (state.clocks == Guard::Clocks::noAnswer || _guard.wasRefused()) && n < (_guard.wasRefused() ? kPatience : Guard::kTries); n++) {
            _board.wait(Guard::kPause);
            state = _guard.look();
        }
        for (uint32_t port = 0; port < 2; port++) {
            _watches[port] = PlugWatch((knows >> port & 1) != 0 || ((empty >> port & 1) == 0 && state.may(port) == Guard::May::yes));
        }
        return runs;
    }

    /// Between begin() and the first round: what a port says that is switched off next. Not before begin(): a line that comes after this word has to stand there still. nothing: it cannot be asked, or a cable
    /// is being moved. False: not now, as somebody else has the watchdog, or the firmware does not answer
    bool askLast(uint32_t port, Seen &said)
    {
        bool isIn = false;
        const auto may = _guard.ask(port, isIn, 0);
        said = may != Guard::May::yes ? Seen::nothing : isIn ? Seen::in : Seen::out;
        return !_guard.wasRefused() && may != Guard::May::noAnswer;
    }

    /// Gives how many milliseconds to wait until the next one. The time is in milliseconds. `isUrgent`: somebody waits for the ports' word
    uint32_t round(uint64_t now, bool isUrgent = false)
    {
        _wasRefused = false;
        const uint32_t lines = takeLines();
        if (lines != 0) {
            _settled = now + kSettles;
        }
        bool isBusy = lines != 0 || isUrgent;
        for (uint32_t port = 0; port < 2; port++) {
            const uint32_t its = lines & (plugCame(port) | plugWent(port));
            _last[port] = its != 0 ? its : _last[port];
            _hasCome[port] = _hasCome[port] || (its & plugCame(port)) != 0;
            _hasGone[port] = _hasGone[port] || (its & plugWent(port)) != 0;
            _isFresh[port] = false;
            isBusy = isBusy || _last[port] != 0 || (_said[port] != Seen::nothing && !_watches[port].isQuiet());     // at a port in the dark nothing is decided, however often it is asked
        }
        if (now >= _settled && (isBusy || now >= _due)) {
            _due = now + kEvery;
            for (uint32_t port = 0; port < 2; port++) {
                ask(port, now);
            }
        }
        return isBusy || _wasRefused ? kBusy : kIdle;
    }

    bool isIn(uint32_t port) const { return _watches[port].isIn(); }
    Look look(uint32_t port) const { return { _said[port], _isFresh[port], _isFresh[port] && _said[port] == Seen::in && _watches[port].isIn() && _watches[port].isQuiet() }; }
    /// The lines cannot be acknowledged
    bool isDeaf() const { return _vain >= kMostVain; }

private:
    Board &_board;
    Guard _guard;
    PlugWatch _watches[2];
    uint64_t _settled = 0, _due = 0;
    bool _wasRefused = false;                                   ///< In this round nothing was read somewhere, for want of the watchdog
    uint32_t _vain = 0, _last[2] = {};                          ///< The lines of the last look that found some, since the port was asked
    Seen _said[2] = {};
    bool _hasCome[2] = {}, _hasGone[2] = {}, _isFresh[2] = {};  ///< Which lines there were since then; whether it was asked in this round

    /// Those that have come since the last look, and they are dealt with
    uint32_t takeLines()
    {
        if (isDeaf()) {
            return 0;
        }
        const Armed<Board> armed(_board);
        if (!armed.is) {
            _wasRefused = true;
            return 0;
        }
        const uint32_t lines = _board.read(PlugPlace::lines) & kPlugLines;
        if (lines == 0) {
            _vain = 0;
            return 0;
        }
        _board.acknowledge(lines);
        _board.wait(kTakes);
        _vain = (_board.read(PlugPlace::lines) & lines) != 0 ? _vain + 1 : 0;
        return isDeaf() ? 0 : lines;
    }
    void ask(uint32_t port, uint64_t now)
    {
        bool isIn = false;
        const auto may = _guard.ask(port, isIn, isDeaf() ? kPlugLines : 0);
        if (_guard.wasRefused()) {                              // somebody else had the watchdog for a moment
            _wasRefused = true;
            _due = now;
            return;
        }
        if (may == Guard::May::moves || may == Guard::May::noAnswer) {
            return;                                             // the next round
        }
        if (may != Guard::May::yes) {                           // off, or held: the lines alone
            if (_last[port] != 0) {
                _board.atOff(port, _hasCome[port], (_last[port] & plugCame(port)) == 0);
            }
            _said[port] = Seen::nothing;
            (void)_watches[port].look(now, Seen::nothing, _hasGone[port]);
        } else {
            _said[port] = isIn ? Seen::in : Seen::out;
            _isFresh[port] = true;
            if (const Event event = _watches[port].look(now, _said[port], _hasGone[port]); event != Event::none) {
                _board.tell(port, event, _watches[port].lasted());
            }
        }
        _last[port] = 0;
        _hasCome[port] = _hasGone[port] = false;
    }
};

} // namespace Display

#endif /* PlugRounds_hpp */
