// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Chapter 2.4: how long an end still has to wait at a port that does not say
// where it is.
#pragma once

#include "Basics.hpp"

namespace swapparts {

// The length of refreshes of which `count` last `time` seconds, rounded up, so
// that a rounding never makes the pace faster than the mode. 60000 in 1001 s is
// 59.94 Hz; a pixel clock and the pixels of a refresh do as well.
constexpr Ticks periodOf(uint64_t ticksPerSecond, uint64_t count, uint64_t time) {
    return count == 0 ? 0 : (ticksPerSecond * time + count - 1) / count;
}

// What an end had waited for.
enum class Waited : uint8_t {
    NotAtAll, // wait() had said 0 from the first
    ByPace,   // wait() had said more than 0 for this swap
    ForRefresh,
};

class Pace {
public:
    // How long the next end still has to wait; 0: not at all.
    Ticks wait(Ticks now, Ticks period);
    // For each end but those that need no wait (C7).
    void ended(Ticks now, Ticks period, Waited);
    // Whether a refresh that has just begun is too close to an end by the pace.
    bool isTooSoon(Ticks now, Ticks period) const;

private:
    Ticks distance(Ticks period) const;

    Ticks last_ = 0;
    Ticks late_ = 0; // of the last end, so far as it may be made good
    bool started_ = false;
    bool byPace_ = false; // the last end
};

} // namespace swapparts
