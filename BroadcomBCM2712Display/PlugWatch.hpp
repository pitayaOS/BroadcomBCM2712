//
//  PlugWatch.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Whether a monitor has gone or come, from many looks at one port's plug. A contact bounces while somebody pulls or plugs, and a monitor drops its line for 600 ms by itself, some 16 s after its signal went
//  off (recorded at HDMI 1). macOS moves all windows when a monitor goes, so it hears of it only after a second without one, and that one has come once it has been there for 200 ms.
//  Whatever was shorter is a gap: the monitor may be another one, or say other things of itself now, so its EDID is to be read again; macOS hears nothing if it is the same.
//
//  A port that may not be asked says nothing, neither in nor out: the time runs on, but it is never decided by such a look, and after a second of them all that was not decided begins anew.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef PlugWatch_hpp
#define PlugWatch_hpp

#include <stdint.h>

namespace Display {

class PlugWatch
{
public:
    static constexpr uint64_t kGone = 1'000, kThere = 200, kBlind = 1'000;      ///< Milliseconds

    enum class Seen : uint32_t { nothing, out, in };
    enum class Event : uint32_t { none, went, came, gap };

    /// `isIn`: what macOS knows at the beginning
    explicit constexpr PlugWatch(bool isIn) : _isIn(isIn) {}

    /// One look at the port. `hasGone`: since the last look a line for "pulled out" has come, which also tells of a pull that was over before anybody looked.
    /// The time is in milliseconds and never goes back
    constexpr Event look(uint64_t now, Seen seen, bool hasGone)
    {
        if (seen == Seen::nothing) {
            _hasGone = _hasGone || hasGone;                     // for the next look that can tell
            return Event::none;
        }
        hasGone = hasGone || _hasGone;
        _hasGone = false;
        if (now - _last > kBlind) {
            _isRunning = false;
            hasGone = hasGone || _isDoubtful;                   // it was out when it was last seen, and nobody knows for how long
            _isDoubtful = false;
        }
        _last = now;
        if (!_isRunning || (seen == Seen::in) != _runsIn || hasGone) {
            _isRunning = true;
            _runsIn = seen == Seen::in;
            _since = now;
        }
        if (_isIn && !_isDoubtful && (seen == Seen::out || hasGone)) {
            _isDoubtful = true;
            _gone = now;
        }
        if (_runsIn && now - _since >= kThere && (!_isIn || _isDoubtful)) {
            const Event event = _isIn ? Event::gap : Event::came;
            _lasted = _isIn ? static_cast<uint32_t>(_since - _gone) : 0;
            _isIn = true;
            _isDoubtful = false;
            return event;
        }
        if (!_runsIn && _isDoubtful && now - _gone >= kGone) {
            _isIn = _isDoubtful = false;
            return Event::went;
        }
        return Event::none;
    }

    bool isIn() const { return _isIn; }
    /// Nothing is under way: whoever looks may take his time
    bool isQuiet() const { return !_isDoubtful && (!_isRunning || _runsIn == _isIn); }
    /// How long the last gap was, in milliseconds; 0 if only the line has told of it
    uint32_t lasted() const { return _lasted; }

private:
    uint64_t _last = 0, _since = 0, _gone = 0;                  ///< The last look that told something; since when it says the same; when the monitor was first seen gone
    uint32_t _lasted = 0;
    bool _isIn, _isDoubtful = false, _isRunning = false, _runsIn = false, _hasGone = false;
};

} // namespace Display

#endif /* PlugWatch_hpp */
