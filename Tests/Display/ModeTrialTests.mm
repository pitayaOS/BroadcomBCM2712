//
//  ModeTrialTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include <initializer_list>
#include "../../BroadcomBCM2712Display/ModeTrial.hpp"

using namespace Display;

namespace {
constexpr Timing k4K60 = makeTiming(Tables::plus(3840, 176, 88, 296), Tables::plus(2160, 8, 10, 72), 594'000'000);
constexpr Timing k4K5994 = makeTiming(Tables::plus(3840, 176, 88, 296), Tables::plus(2160, 8, 10, 72), 593'406'593);
constexpr Timing k4K30 = makeTiming(Tables::plus(3840, 176, 88, 296), Tables::plus(2160, 8, 10, 72), 297'000'000);
constexpr Timing k1080p60 = makeTiming(Tables::plus(1920, 88, 44, 148), Tables::plus(1080, 4, 5, 36), 148'500'000);
constexpr Timing k1080p50 = makeTiming(Tables::plus(1920, 528, 44, 148), Tables::plus(1080, 4, 5, 36), 148'500'000);
constexpr uint64_t kSecond = 1'000'000, kNow = 77 * kSecond;
}

@interface ModeTrialTests : XCTestCase
@end

@implementation ModeTrialTests

- (void)testOnlyTheFirmwaresModeAtFirst
{
    ModeTrial trial;
    XCTAssert(trial.allows(k1080p60, true) && !trial.allows(k1080p60, false) && !trial.allows(k4K60, false));
    XCTAssert(!trial.isOnTrial() && !trial.wasAsked() && !trial.isTry() && !trial.keep(kNow) && !trial.isOver(~0ull));
}

- (void)testAnUnansweredTrialEndsOnce
{
    ModeTrial trial;
    XCTAssert(trial.ask("3840x2160@60", 20, true, kNow));
    XCTAssert(trial.allows(k4K60, false) && !trial.allows(k1080p60, true) && !trial.allows(k4K5994, false) && !trial.allows(k4K30, false));
    XCTAssert(trial.isOnTrial() && trial.wasAsked() && trial.isTry());
    XCTAssert(!trial.isOver(kNow) && !trial.isOver(kNow + 20 * kSecond - 1) && trial.allows(k4K60, false));
    XCTAssert(trial.isOver(kNow + 20 * kSecond));
    XCTAssert(!trial.isOver(kNow + 20 * kSecond) && !trial.isOver(~0ull));
    XCTAssert(!trial.isOnTrial() && !trial.isTry() && trial.wasAsked());
    ModeTrial ended;                                     // somebody else was at the port: whatever was asked for, and also if nothing was
    ended.end();
    XCTAssert(!ended.isOnTrial() && ended.wasAsked() && ended.allows(k1080p60, true) && !ended.allows(k4K60, false));
    XCTAssert(ended.ask("3840x2160@60", 20, true, kNow));
    ended.end();
    XCTAssert(!ended.isOnTrial() && !ended.isTry() && !ended.isOver(~0ull) && !ended.keep(kNow) && ended.allows(k1080p60, true) && !ended.allows(k4K60, false));
    XCTAssert(trial.allows(k1080p60, true) && !trial.allows(k4K60, false));
    XCTAssert(!trial.keep(kNow + 21 * kSecond) && !trial.allows(k4K60, false));     // too late
}

- (void)testAKeptModeStays
{
    ModeTrial trial;
    XCTAssert(trial.ask("1920x1080@50", 5, false, kNow) && !trial.isTry());
    XCTAssert(trial.keep(kNow + 5 * kSecond - 1));
    XCTAssert(!trial.isOnTrial() && !trial.isOver(~0ull) && !trial.keep(kNow));
    XCTAssert(trial.allows(k1080p50, false) && !trial.allows(k1080p60, true));
    XCTAssert(trial.ask("3840x2160@30", 600, false, kNow + 100 * kSecond));         // the next one is on trial again
    XCTAssert(trial.isOnTrial() && trial.allows(k4K30, false) && !trial.allows(k1080p50, false));
    XCTAssert(!trial.isOver(kNow + 699 * kSecond) && trial.isOver(kNow + 700 * kSecond) && trial.allows(k1080p60, true));
}

- (void)testAnAnswerInTheLastMomentAndTooLate
{
    ModeTrial trial;
    XCTAssert(trial.ask("1920x1080@60", 20, false, 0));
    XCTAssert(!trial.keep(20 * kSecond) && trial.isOnTrial());                      // too late, and the way back is still to be gone
    XCTAssert(trial.isOver(20 * kSecond));
    XCTAssert(trial.ask("1920x1080@60", 20, false, 0) && trial.ask("1920x1080@60", 20, false, 15 * kSecond));
    XCTAssert(!trial.isOver(34 * kSecond) && trial.keep(34 * kSecond));             // asked anew, so the time began anew
}

- (void)testWhatIsAskedForIsReadStrictly
{
    for (const char *good : { "1920x1080@60", "1920x1080@60.0", "1920x1080@60.000", "01920x01080@060" }) {
        ModeTrial trial;
        XCTAssert(trial.ask(good, 20, false, 0) && trial.allows(k1080p60, true) && !trial.allows(k1080p50, true), "%s", good);
    }
    for (const char *good : { "3840x2160@59.94", "3840x2160@59.940", "3840x2160@59.945" }) {
        ModeTrial trial;
        XCTAssert(trial.ask(good, 20, false, 0) && trial.allows(k4K5994, false) && !trial.allows(k4K60, false), "%s", good);
    }
    for (const char *bad : { "", "1920", "1920x", "1920x1080", "1920x1080@", "1920x1080@60.", "1920x1080@60.0000", "1920x1080@60 ", " 1920x1080@60", "1920X1080@60", "0x1080@60", "1920x0@60", "1920x1080@0",
             "1920x1080@0.5", "1920x1080@1000", "-1920x1080@60", "192000x1080@60", "1920x1080@60Hz", "x@", "1920x1080x60", "1920x1080@.5" }) {
        ModeTrial trial;
        XCTAssert(trial.ask("1920x1080@50", 20, true, kNow));
        XCTAssertFalse(trial.ask(bad, 30, false, kNow + kSecond), "%s", bad);
        XCTAssert(trial.allows(k1080p50, false) && trial.isTry() && !trial.isOver(kNow + 20 * kSecond - 1) && trial.isOver(kNow + 20 * kSecond));      // as before
    }
    ModeTrial trial;
    XCTAssert(!trial.ask("1920x1080@60", 4, false, 0) && !trial.ask("1920x1080@60", 601, false, 0) && !trial.ask("1920x1080@60", 0, false, 0) && !trial.wasAsked());
}

@end
