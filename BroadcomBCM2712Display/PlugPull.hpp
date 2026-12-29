//
//  PlugPull.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  A monitor that is pulled out and plugged in again without a hand: for so long its port's own bit and the wires say that nobody is there, and each end has the line that a cable has. All that
//  follows is the driver's usual way. For tests on a Pi, with the boot argument bcm2712-display-pull=1 and for the administrator only; nothing is written to a register for it.
//  What it cannot play: a contact that bounces, a monitor that is asleep, and another monitor.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac. One thread at a time.
//

#ifndef PlugPull_hpp
#define PlugPull_hpp

#include <stdint.h>
#include "PlugGuard.hpp"

namespace Display {

class PlugPull
{
public:
    static constexpr uint32_t kMost = 120'000;                  ///< Milliseconds

    /// One that is out already stays out for the longer time
    bool pull(uint32_t port, uint32_t milliseconds, uint64_t now)
    {
        if (port > 1 || milliseconds == 0 || milliseconds > kMost) {
            return false;
        }
        const uint64_t until = now + milliseconds;
        if (_until[port] == 0) {
            _lines |= plugWent(port);
            _until[port] = until;
        } else {
            _until[port] = until > _until[port] ? until : _until[port];
        }
        return true;
    }

    /// Before each round
    void passes(uint64_t now)
    {
        for (uint32_t port = 0; port < 2; port++) {
            if (_until[port] != 0 && now >= _until[port]) {
                _until[port] = 0;
                _lines |= plugCame(port);
            }
        }
    }

    bool isOut(uint32_t port) const { return _until[port & 1] != 0; }

    /// What is read there, as if the cable were out
    uint32_t reads(PlugPlace place, uint32_t value) const
    {
        if (place == PlugPlace::lines) {
            return value | _lines;
        }
        return (place == PlugPlace::plugged0 && isOut(0)) || (place == PlugPlace::plugged1 && isOut(1)) ? value & ~1u : value;
    }

    /// Those of the lines that are real and have to be acknowledged at the block
    uint32_t acknowledges(uint32_t lines, uint32_t real)
    {
        _lines &= ~lines;
        return lines & real;
    }

private:
    uint64_t _until[2] = {};                                    ///< 0: as it is
    uint32_t _lines = 0;                                        ///< Not acknowledged yet
};

} // namespace Display

#endif /* PlugPull_hpp */
