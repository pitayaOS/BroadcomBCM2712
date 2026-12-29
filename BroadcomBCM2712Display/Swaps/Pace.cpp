// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
#include "Pace.hpp"

namespace swapparts {

// A timer that came late is made good at the next wait, but never by more than
// this share, so that two ends are never closer than three quarters of a period.
static constexpr Ticks kMostMadeGood = 4;

Ticks Pace::distance(Ticks period) const {
    const Ticks most = period / kMostMadeGood;
    return period - (late_ < most ? late_ : most);
}

Ticks Pace::wait(Ticks now, Ticks period) {
    if (!started_) return 0;
    if (now < last_) { // the clock has gone back: how long ago it was is not known
        last_ = now;
        late_ = 0;
    }
    const Ticks passed = now - last_;
    const Ticks needed = distance(period);
    return passed >= needed ? 0 : needed - passed;
}

void Pace::ended(Ticks now, Ticks period, Waited waited) {
    Ticks late = 0;
    // Only what a wait came late is made good. An end that had nothing to wait
    // for came after a pause, and a pause gives no right to catch up.
    if (waited == Waited::ByPace && started_ && now >= last_) {
        const Ticks passed = now - last_;
        const Ticks needed = distance(period);
        if (passed > needed) late = passed - needed;
        if (late > period / kMostMadeGood) late = period / kMostMadeGood;
    }
    last_ = now;
    late_ = late;
    started_ = true;
    byPace_ = waited != Waited::ForRefresh;
}

// Refreshes are a period apart. If one begins just after an end by the pace,
// the two have drifted against each other, and a port that can say where it is
// at every other swap only would go on giving two ends for each refresh.
bool Pace::isTooSoon(Ticks now, Ticks period) const { return byPace_ && now >= last_ && now - last_ < period / 2; }

} // namespace swapparts
