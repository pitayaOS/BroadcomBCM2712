//
//  OrderTests.mm
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Whose turn it is among the jobs of the decoder's thread (Order.hpp), in made-up time: two films that are decoded as fast as it goes, starts that somebody waits for, and programs that send
//  starts without an end, with sessions that they give up at once or keep. And the same with rules that lack one part each: the test has to see that.
//

#import <XCTest/XCTest.h>
#include <algorithm>
#include <random>
#include <vector>
#include "../../BroadcomBCM2712HEVC/Order.hpp"

namespace {

using BroadcomBCM2712HEVC::Order;

enum : int { kAnybody = -1, kWaitedFor = -2 };          // the film of a start: somebody's of many, or the one whose wait is measured
struct Job {
    bool start, dead;                                   // dead: a start that nobody waits for any more
    int film;
    double since;
    long number;
};

/// Starts always go first
struct NoTurn {
    template <class IsStart, class Can> uint32_t next(uint32_t count, IsStart isStart, Can can)
    {
        for (uint32_t i = 0; i < count; i++) if (isStart(i) && can(i)) return i;
        for (uint32_t i = 0; i < count; i++) if (can(i)) return i;
        return count;
    }
    void dropped() {}
};
/// A start that nobody waits for takes a turn as well
struct NothingBack : Order {
    void dropped() {}
};
/// It takes none, however many there are
struct NoBound {
    uint32_t starts = 0;
    template <class IsStart, class Can> uint32_t next(uint32_t count, IsStart isStart, Can can)
    {
        uint32_t place = count;
        for (uint32_t i = 0; i < count; i++) {
            if (!can(i)) continue;
            if (place == count) place = i;
            if (isStart(i) == (starts < Order::kStarts)) { place = i; break; }
        }
        if (place < count) starts = isStart(place) ? starts + 1 : 0;
        return place;
    }
    void dropped() { if (starts) starts--; }
};

struct Result {
    double frame = 0, start = 0;                        // the longest waits, in ms
    long frames = 0, refused = 0;
    bool order = true, idle = false;                    // idle: there was work, and nothing was done

    bool filmsGoOn() const { return order && !idle && frame < 400 && frames > 300; }
    bool good() const { return filmsGoOn() && start < 850 && refused == 0; }
    NSString *text() const
    {
        return [NSString stringWithFormat:@"a frame waited %.0f ms at most, a start %.0f, %ld frames, %ld refused%s%s", frame, start, frames, refused, order ? "" : ", out of order",
                                          idle ? ", idle with work" : ""];
    }
};

/// ms from one start to the next of each kind, 0: there are none
struct Flood { double dead, live, waitedFor; };

/// All times in ms. Our numbers for this test: a frame takes 24.4, a start 2, one that nobody waits for 0.02
template <class Rule> Result run(Flood each, unsigned seed)
{
    const double until = 20000;
    Rule rule;
    std::vector<Job> jobs;
    std::minstd_rand random(seed);
    Result r;
    Flood next = each;
    double now = 0, comes[2] = {};
    long number = 0, lastStart = -1, lastFrame[2] = { -1, -1 };
    bool awaiting[2] = {};                              // the film's next picture has no surface yet
    for (int film = 0; film < 2; film++) for (int k = 0; k < 3; k++) jobs.push_back({ false, false, film, 0, number++ });
    auto put = [&](Job job) { if (jobs.size() < 512) jobs.push_back(job); else if (!job.start || job.film == kWaitedFor) r.refused++; };
    while (now < until) {
        for (; each.dead > 0 && next.dead <= now; next.dead += each.dead) put({ true, true, kAnybody, next.dead, number++ });
        for (; each.live > 0 && next.live <= now; next.live += each.live) put({ true, false, kAnybody, next.live, number++ });
        for (; each.waitedFor > 0 && next.waitedFor <= now; next.waitedFor += each.waitedFor) put({ true, false, kWaitedFor, next.waitedFor, number++ });
        for (int film = 0; film < 2; film++) if (awaiting[film] && comes[film] <= now) awaiting[film] = false;
        auto can = [&](uint32_t i) { return jobs[i].start || !awaiting[jobs[i].film]; };
        const uint32_t count = uint32_t(jobs.size()), at = rule.next(count, [&](uint32_t i) { return jobs[i].start; }, can);
        if (at >= count) {
            for (uint32_t i = 0; i < count; i++) r.idle |= can(i);
            now += 0.05;
            continue;
        }
        const Job job = jobs[at];
        jobs.erase(jobs.begin() + at);
        if (job.start) {
            r.order &= job.number > lastStart;
            lastStart = job.number;
            if (job.dead) {
                rule.dropped();
                now += 0.02;
                continue;
            }
            now += 2;
            if (job.film == kWaitedFor) r.start = std::max(r.start, now - job.since);
        } else {
            r.order &= job.number > lastFrame[job.film] && !awaiting[job.film];
            lastFrame[job.film] = job.number;
            r.frame = std::max(r.frame, now - job.since);
            r.frames++;
            now += 24.4;
            awaiting[job.film] = true;
            comes[job.film] = now + random() % 6;       // its surface comes a little later
            put({ false, false, job.film, now, number++ });
        }
    }
    for (const Job &job : jobs) {                       // those that still wait have waited, too
        if (job.film == kWaitedFor) r.start = std::max(r.start, now - job.since);
        if (!job.start && !awaiting[job.film]) r.frame = std::max(r.frame, now - job.since);
    }
    return r;
}

} // namespace

@interface OrderTests : XCTestCase
@end

@implementation OrderTests

- (void)testFilmsGoOnAndStartsAreInTime
{
    const struct { const char *name; Flood each; } floods[] = {
        { "nobody else", { 0, 0, 0 } }, { "a start now and then", { 0, 0, 700 } }, { "starts given up, 100 a second", { 10, 0, 700 } }, { "2000 a second", { 0.5, 0, 700 } },
        { "10000 a second", { 0.1, 0, 700 } }, { "one every 30 ms that is waited for", { 0, 30, 700 } }, { "both", { 0.5, 30, 700 } }
    };
    for (const auto &flood : floods) {
        for (unsigned seed = 1; seed < 6; seed++) {
            const Result r = run<Order>(flood.each, seed);
            XCTAssertTrue(r.good(), @"%s: %@", flood.name, r.text());
        }
    }
}

/// Starts may have to wait then, but no film stands still
- (void)testMoreThanTheThreadCanDo
{
    for (Flood each : { Flood { 0, 1.9, 0 }, Flood { 0, 1.0, 0 }, Flood { 0.015, 0, 0 } }) {
        const Result r = run<Order>(each, 1);
        XCTAssertTrue(r.filmsGoOn(), @"a start every %g ms, one given up every %g: %@", each.live, each.dead, r.text());
    }
}

- (void)testARuleThatLacksAPartIsSeen
{
    const Result noTurn = run<NoTurn>({ 0, 1.9, 0 }, 1), nothingBack = run<NothingBack>({ 0.5, 0, 700 }, 1), noBound = run<NoBound>({ 0.015, 0, 0 }, 1);
    XCTAssertFalse(noTurn.filmsGoOn(), @"without a turn for frames: %@", noTurn.text());
    XCTAssertFalse(nothingBack.good(), @"a turn for each that is given up: %@", nothingBack.text());
    XCTAssertFalse(noBound.filmsGoOn(), @"given back without a bound: %@", noBound.text());
}

@end
