// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
#include "SimpleCourse.hpp"

namespace swapparts {

// A healthy port begins a refresh within one period; one more for a mode whose
// rate is not quite the port's. After that the port counts as standing.
static constexpr Ticks kPatience = 2;

CourseEnd SimpleCourse::run(Ticks period) {
    CourseEnd end;
    // From inside an ending: the loop below looks again after it.
    if (running_ || next_->isInside()) return end;
    running_ = true;
    for (;;) {
        const Next next = next_->next(*side_);
        end.later = next.later;
        end.askAt = next.askAt;
        if (next.request == nullptr) break;
        const Taking taking = makeCurrent(*side_, next.request);
        if (taking != Taking::Taken) {
            end.damaged = taking == Taking::Damaged;
            break;
        }
        show(next.request, period);
        ++end.ended;
    }
    running_ = false;
    return end;
}

// The gate stays closed from here to the end of the swap, so nobody else can
// take it away.
void SimpleCourse::show(Request *request, Ticks period) {
    const Drawing drawing = painter_->draw(readSwap(request));
    Ticks began = drawing.endsBy == EndsBy::Nothing ? drawing.refreshBegan : 0;
    Refresh refresh;
    if (drawing.endsBy == EndsBy::Refresh) {
        refresh = painter_->awaitRefresh(kPatience * period);
        if (refresh.came && pace_->isTooSoon(side_->now(), period)) refresh = painter_->awaitRefresh(kPatience * period);
        if (refresh.came) began = refresh.began;
    }

    Waited waited = refresh.came ? Waited::ForRefresh : Waited::NotAtAll;
    if (drawing.endsBy != EndsBy::Nothing && !refresh.came) {
        const Ticks length = pace_->wait(side_->now(), period);
        if (length != 0) {
            side_->sleep(length);
            waited = Waited::ByPace;
        }
    }

    const Ticks now = side_->now();
    if (began == 0 || began > now) began = now;
    noteRefresh(side_->object, began, period);
    if (drawing.endsBy != EndsBy::Nothing) pace_->ended(now, period, waited);
    next_->enter();
    side_->completeShown();
    next_->leave();
}

} // namespace swapparts
