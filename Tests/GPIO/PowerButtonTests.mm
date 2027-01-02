//
//  PowerButtonTests.mm
//  BroadcomBCM2712GPIO
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The button as the kernel's looks in the sleep see it: one every 30 ms, which can fall on any moment of a press.
//

#import <XCTest/XCTest.h>

#include <initializer_list>

#include "../../BroadcomBCM2712GPIO/PowerButton.hpp"

using namespace PowerButton;

namespace {

// The data register, read on a C1 and on a D0 with nobody at the button. With it pressed only bit 20 is another.
constexpr uint32_t kRest[] = { 0x0010c002, 0x00500002 };
constexpr uint32_t kButton = 0x00100000;
constexpr uint32_t data(uint32_t rest, bool pressed) { return pressed ? rest & ~kButton : rest; }

constexpr int kEvery = 30;                                    // ms between two looks
constexpr int kNever = -1;

struct Press {
    int from, to;                                             // ms in the sleep
};

// The contact: closed in a press, and for `bounce` ms after each change it goes on and off every ms.
bool isClosed(int ms, std::initializer_list<Press> presses, int bounce) {
    for (const Press &p : presses) {
        if (ms >= p.from && ms < p.to) return ms >= p.from + bounce || (ms - p.from) % 2 == 0;
        if (ms >= p.to && ms < p.to + bounce) return (ms - p.to) % 2 == 1;
    }
    return false;
}

// One sleep of `length` ms with its first look at `phase`: when it ends by the button, or kNever.
int sleep(Wake &wake, uint32_t rest, int phase, int length, std::initializer_list<Press> presses, int bounce = 0) {
    wake.sleepBegins();
    for (int ms = phase; ms < length; ms += kEvery) {
        if (wake.look(data(rest, isClosed(ms, presses, bounce)))) return ms;
    }
    return kNever;
}

} // namespace

@interface PowerButtonTests : XCTestCase
@end

@implementation PowerButtonTests

- (void)testTheLine {
    for (const uint32_t rest : kRest) {
        XCTAssertFalse(isPressed(rest));
        XCTAssertTrue(isPressed(data(rest, true)));
    }
    XCTAssertTrue(isPressed(~kButton));                       // the other lines do not count
    XCTAssertFalse(isPressed(kButton));
}

// Down since before the sleep: it ends with the next press, not with this one.
- (void)testHeldFromBefore {
    for (const uint32_t rest : kRest) for (int phase = 0; phase < kEvery; phase++) {
        Wake wake;
        XCTAssertEqual(sleep(wake, rest, phase, 2000, { { -500, 700 } }), kNever);
        const int woken = sleep(wake, rest, phase, 2000, { { -500, 700 }, { 1000, 1100 } });
        XCTAssertTrue(woken >= 1000 && woken < 1000 + kEvery, "%d", woken);
    }
}

- (void)testTap {
    for (const uint32_t rest : kRest) for (int phase = 0; phase < kEvery; phase++) {
        Wake wake;
        const int woken = sleep(wake, rest, phase, 2000, { { 1000, 1000 + kEvery } });      // the shortest that no look can miss
        XCTAssertTrue(woken >= 1000 && woken < 1000 + kEvery, "%d", woken);
    }
}

// The contact bounces for less than the time between two looks: letting go is not taken for a press, and a press is seen all the same.
- (void)testBounce {
    for (const uint32_t rest : kRest) for (int bounce = 1; bounce < kEvery; bounce++) for (int phase = 0; phase < kEvery; phase++) {
        Wake wake;
        XCTAssertEqual(sleep(wake, rest, phase, 2000, { { -500, 700 } }, bounce), kNever, "bounce %d, phase %d", bounce, phase);
        const int woken = sleep(wake, rest, phase, 2000, { { 1000, 1100 } }, bounce);
        XCTAssertTrue(woken >= 1000 && woken < 1000 + bounce + kEvery, "bounce %d, phase %d: %d", bounce, phase, woken);
    }
}

// What the first sleep saw does not count in the second: the press that ended the first, or one between the two, is still held in it.
- (void)testTwoSleepsInARow {
    for (const uint32_t rest : kRest) for (int phase = 0; phase < kEvery; phase++) {
        Wake wake;
        XCTAssertNotEqual(sleep(wake, rest, phase, 2000, { { 1000, 1100 } }), kNever);
        XCTAssertEqual(sleep(wake, rest, phase, 2000, { { -100, 300 } }), kNever);
        XCTAssertEqual(sleep(wake, rest, phase, 2000, {}), kNever);                          // one that an alarm ends, say
        XCTAssertEqual(sleep(wake, rest, phase, 2000, { { -100, 300 } }), kNever);
        XCTAssertNotEqual(sleep(wake, rest, phase, 2000, { { 1000, 1100 } }), kNever);
    }
}

- (void)testNeverLetGo {
    for (const uint32_t rest : kRest) {
        Wake wake;
        XCTAssertEqual(sleep(wake, rest, 0, 3600 * 1000, { { -1, 3600 * 1000 } }), kNever);
    }
}

- (void)testNeverPressed {
    for (const uint32_t rest : kRest) {
        Wake wake;
        XCTAssertEqual(sleep(wake, rest, 0, 3600 * 1000, {}), kNever);
    }
}

@end
