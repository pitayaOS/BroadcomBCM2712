// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
#include "NextSwap.hpp"

namespace swapparts {

// What dropObsoleteSwaps_gated() answers if the first one is too early:
// 0xe00002c2 (0x2a610) and 0x16 more (0x2a800).
static constexpr int32_t kTooEarly = static_cast<int32_t>(0xe00002d8);
// And how long before its time that is over: 0x7a1200 ns (0x2a658), and it is
// on time from exactly there on (checkTimestamp 0x2d7f8).
static constexpr uint64_t kLeadNs = 8000000;
// Rounds beyond one for each request that was there at first, for those that
// came meanwhile. More of them are looked at when the caller asks again.
static constexpr uint32_t kSpareRounds = 8;

Next NextSwap::next(ClassSide &side) {
    Next answer;
    const void *const display = side.object;
    if (isInside() || currentOf(display) != nullptr) return answer;
    enter();

    uint32_t rounds = kSpareRounds;
    for (const Request *r = firstOf(display); r != nullptr; r = nextOf(r)) ++rounds;

    // Each round is Apple's own cleaning, whole and in its order (VM 0xeff4 to
    // 0xf094). It is done again when it has taken away the first request, as VM
    // does after each that it gives up (0xf1cc): the one behind may be another
    // that changes nothing. After every call the queue is read anew.
    while (firstOf(display) != nullptr) {
        if (rounds-- == 0) {
            answer.later = true;
            answer.askAt = side.now();
            break;
        }
        const int32_t says = side.dropObsolete();
        const Request *const before = firstOf(display);
        if (before == nullptr) break;
        if (says != 0) {
            if (says == kTooEarly) {
                const Ticks wanted = wantedOf(before);
                const Ticks lead = side.ticksOf(kLeadNs);
                answer.later = true;
                answer.askAt = wanted > lead ? wanted - lead : 0;
            }
            break;
        }
        const uint32_t number = numberOf(before);
        const bool ended = side.dropNoOp();

        bool aborted = false;
        for (const Request *r = firstOf(display); r != nullptr && !aborted; r = nextOf(r)) aborted = isAborted(r);
        side.dropAborted();
        if (aborted) side.wakeSleepers(); // nobody else does

        side.dropDummy();
        Request *const first = firstOf(display);
        if (first == nullptr) break;
        // An address alone does not tell: a new request may have it.
        if (ended || first != before || numberOf(first) != number || isAborted(first)) continue;
        if (!mayBeShown(first)) {
            side.drop(first, false); // by the class, and while it is in the queue
            continue;
        }
        answer.request = first;
        break;
    }
    leave();
    return answer;
}

} // namespace swapparts
