//
//  PowerTests.mm
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Power.hpp on a clock that only this test moves, with pretended kernel headers (kernel/). The driver holds the watchdog's guard around the work of
//  each picture, and other drivers need the guard, too. So once in a second it has to be free for 3 ms, also while a program decodes without a pause, and
//  that must not cost a film anything.
//
//  The target needs the folder kernel/ among its header search paths.
//

#import <XCTest/XCTest.h>
#include <algorithm>
#include "../../BroadcomBCM2712IOMMU/Power.hpp"

namespace {

constexpr uint64_t kMs = 1000000;                           // nanoseconds
uint64_t gNow = 1000 * kMs;
uint64_t gSlept = 0;                                        // milliseconds, since the last reset()

/// The one watchdog of the board, with its rule: one holder. It keeps account of how long nobody else could have had it for 3 ms at a stretch
struct Watchdog {
    const void *holder = nullptr;
    uint64_t back = 0, since = 0, longest = 0;

    IOReturn set(uint32_t milliseconds, const void *who)
    {
        if (holder && holder != who) return kIOReturnExclusiveAccess;
        if (milliseconds) {
            if (back == 0 || gNow - back >= 3 * kMs) since = gNow;
            holder = who;
        } else {
            holder = nullptr, back = gNow;
            longest = std::max(longest, gNow - since);
        }
        return kIOReturnSuccess;
    }
};
Watchdog gWatchdog;

struct Guard final : BCM2712Guard {
    IOReturn refuses = kIOReturnSuccess;                    ///< What it answers instead
    IOReturn set(uint32_t milliseconds) override { return refuses ? refuses : gWatchdog.set(milliseconds, this); }
};

/// A firmware with which the clock works. ClockTests.mm has the ones with which it does not
struct Firmware final : BCM2712Clock::Firmware {
    bool on = false;
    uint32_t hertz = 0;
    bool ask(uint32_t tag, uint32_t *words, uint32_t) override
    {
        if (tag == 0x38001) on = true;
        if (tag == 0x38002) hertz = words[1];
        if (tag == 0x30001) words[1] = on && hertz;
        if (tag == 0x30047) words[0] = 0, words[1] = 910011776;
        if (tag == 0x30002) words[1] = hertz;
        return true;
    }
};

/// Another driver: from `begins` on it tries for the guard once in a millisecond, for 1.1 s. If it gets it it holds it for 2 ms. It comes again 5 s later
struct Other {
    bool there = false;
    uint64_t begins = 0, next = 0, until = 0;
    uint32_t rounds = 0, got = 0;

    void look()
    {
        if (!there) return;
        if (until && gNow >= until) gWatchdog.set(0, this), until = 0, begins += 5000 * kMs, next = begins;
        if (until || gNow < next || gNow < begins) return;
        if (next == begins) rounds++;
        if (gWatchdog.set(15000, this) == kIOReturnSuccess) got++, until = gNow + 2 * kMs;
        else if (next + kMs > begins + 1100 * kMs) begins += 5000 * kMs, next = begins;
        else next += kMs;
    }
};
Other gOther;

/// In steps of 0.1 ms, and the other driver looks after each
void pass(uint64_t nanoseconds)
{
    const uint64_t end = gNow + nanoseconds;
    while (gNow < end) gNow += std::min<uint64_t>(end - gNow, kMs / 10), gOther.look();
}

void reset() { gWatchdog = Watchdog(), gOther = Other(), gSlept = 0; }

/// `pictures` of `work` each. The next one begins `every` after the last one began, or as soon as it can, 20 us behind the last.
/// How many of them did not get the guard, or did not give it back
uint32_t play(BCM2712Power &power, uint32_t pictures, uint64_t work, uint64_t every)
{
    uint32_t wrong = 0;
    for (uint32_t k = 0; k < pictures; k++) {
        const uint64_t began = gNow;
        if (!power.enter()) {
            wrong++;
            continue;
        }
        pass(work);
        wrong += !power.leave();
        pass(gNow - began < every ? every - (gNow - began) : 20000);
    }
    return wrong;
}

}

uint64_t pretendedTime() { return gNow; }
void pretendedSleep(uint32_t milliseconds) { gSlept += milliseconds, pass(milliseconds * kMs); }

@interface PowerTests : XCTestCase
@end

@implementation PowerTests

- (void)testTheGuardIsFreeOnceInASecond
{
    const struct { const char *name; uint32_t pictures; uint64_t work, every; bool gaps; } kinds[] = {
        { "without a pause, 4 ms a picture", 15000, 4 * kMs, 0, true },
        { "without a pause, 24 ms a picture", 2500, 24 * kMs, 0, true },
        { "without a pause, 0.5 ms a picture", 100000, kMs / 2, 0, true },
        { "24 pictures a second, 24 ms each", 1440, 24 * kMs, 1000 * kMs / 24, false },
        { "30 pictures a second, 24 ms each", 1800, 24 * kMs, 1000 * kMs / 30, false },
        { "60 pictures a second, 4 ms each", 3600, 4 * kMs, 1000 * kMs / 60, false },
        { "60 pictures a second, 15 ms each: 1.7 ms are left between two", 3600, 15 * kMs, 1000 * kMs / 60, true },
    };
    for (const auto &kind : kinds) {
        Firmware firmware;
        Guard guard;
        BCM2712Power power(firmware, guard);
        XCTAssertTrue(power.begin());
        reset();
        const uint64_t from = gNow;
        XCTAssertEqual(play(power, kind.pictures, kind.work, kind.every), 0u, @"%s: pictures without the guard", kind.name);
        if (kind.gaps) {
            XCTAssertGreaterThan(gSlept, 0u, @"%s", kind.name);
            XCTAssertLessThanOrEqual(gWatchdog.longest, 1001 * kMs + kind.work, @"%s", kind.name);
        } else {
            XCTAssertEqual(gSlept, 0u, @"%s: it is free by itself, so no gap is needed", kind.name);
        }
        XCTAssertLessThanOrEqual(double(gSlept * kMs), double(gNow - from) * 0.0031, @"%s: the gaps cost more than 0.3 percent", kind.name);
    }
}

- (void)testAnotherDriverGetsTheGuard
{
    for (uint64_t work : { kMs / 2, 4 * kMs, 24 * kMs }) {
        Firmware firmware;
        Guard guard;
        BCM2712Power power(firmware, guard);
        XCTAssertTrue(power.begin());
        reset();
        gOther.there = true, gOther.begins = gOther.next = gNow + 700 * kMs;
        XCTAssertEqual(play(power, uint32_t(120000 * kMs / work), work, 0), 0u);
        XCTAssertGreaterThan(gOther.rounds, 20u);
        XCTAssertGreaterThanOrEqual(gOther.got + 1, gOther.rounds, @"%llu us a picture", work / 1000);      // the last round may still go on
        reset();
    }
}

- (void)testAnotherHolderIsWaitedFor
{
    Firmware firmware;
    Guard guard, other;
    BCM2712Power power(firmware, guard);
    reset();
    XCTAssertFalse(power.enter(), @"no guard before the clock is known to be on");
    XCTAssertTrue(power.begin());
    gWatchdog.set(15000, &other);
    const uint64_t from = gNow;
    XCTAssertFalse(power.enter());
    XCTAssertGreaterThanOrEqual(gNow - from, 3000 * kMs);
    XCTAssertLessThan(gNow - from, 3100 * kMs);
    XCTAssertTrue(gWatchdog.holder == &other, @"the other one keeps it");
    gWatchdog.set(0, &other);
    XCTAssertTrue(power.enter());
    XCTAssertFalse(power.enter(), @"in twice");
    XCTAssertTrue(power.leave());
    XCTAssertTrue(gWatchdog.holder == nullptr);
    XCTAssertTrue(power.leave(), @"out twice is no fault");
}

/// A watchdog that is there and does not know the guard, and every other refusal: nothing may be touched then, and nothing is waited for
- (void)testAGuardThatRefuses
{
    Firmware firmware;
    Guard guard;
    BCM2712Power power(firmware, guard);
    reset();
    XCTAssertTrue(power.begin());
    for (IOReturn answer : { kIOReturnUnsupported, kIOReturnBadArgument, kIOReturnDeviceError, kIOReturnNotOpen, kIOReturnNotResponding }) {
        guard.refuses = answer;
        const uint64_t before = gNow;
        XCTAssertFalse(power.enter(), @"0x%x", answer);
        XCTAssertLessThan(gNow - before, 10 * kMs, @"0x%x", answer);
    }
}

@end
