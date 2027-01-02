//
//  PMWatchdogTests.mm
//  BroadcomBCM2712Watchdog
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs WatchdogHardware.h, WatchdogChoice.h and WatchdogSleep.h on the Mac against a model of the PM block, and of the kernel's calls in sleep. The model is strict where a mistake would reset the Pi or change
//  how it boots: a write without the password, or to any register but the watchdog's two, is a violation and fails the test.
//

#import <XCTest/XCTest.h>
#include <string>
#include <utility>
#include <vector>
#include "../../BroadcomBCM2712Watchdog/WatchdogChoice.h"
#include "../../BroadcomBCM2712Watchdog/WatchdogHardware.h"
#include "../../BroadcomBCM2712Watchdog/WatchdogSleep.h"

namespace {

using Writes = std::vector<std::pair<uint32_t, uint32_t>>;

/// The numbers are written out here and not taken from the header, so that a wrong one there is noticed.
struct PMBlock {
    mutable uint32_t rstc = 0x102, rsts = 0x1000, wdog = 0;
    mutable Writes writes;
    mutable std::vector<std::string> violations;
    bool wasReset = false;

    uint32_t read(uint32_t offset) const
    {
        switch (offset) {
        case 0x1c: return rstc;
        case 0x20: return rsts;
        case 0x24: return wdog;
        }
        violations.push_back("read of register " + std::to_string(offset));
        return 0;
    }
    void write(uint32_t offset, uint32_t value) const
    {
        writes.emplace_back(offset, value);
        if (value >> 24 != 0x5a) {
            violations.push_back("no password");
            return;                                 // the block ignores it
        }
        switch (offset) {
        case 0x1c: rstc = value & 0xffffff; return;
        case 0x24: wdog = value & 0xffffff; return;
        }
        violations.push_back("write to register " + std::to_string(offset));
    }
    bool counts() const { return (rstc & 0x30) == 0x20; }

    void pass(double seconds)
    {
        const auto ticks = static_cast<uint32_t>(seconds * 65536), left = wdog & 0xfffff;
        if (counts()) {
            wasReset |= ticks >= left;
            wdog -= ticks < left ? ticks : left;
        }
    }
};
using Hardware = WatchdogHardware<PMBlock>;
using Sleep = WatchdogSleep<Hardware>;
constexpr uint32_t kGuard = 15000;

/// A Pi with the watchdog's driver in it, and XNU's wake checks: 0 places is a kernel that does not know them
struct Machine {
    PMBlock pm;
    Sleep sleep {};
    int places = 8, others = 0, asked = 0;
    bool isOurs = false, isOn = true, isHeld = false;

    bool ask()
    {
        asked++;
        isOurs = isOurs || others < places;
        return isOurs;
    }
    void start()
    {
        if (isOn) {
            Hardware::run(pm, Hardware::kLongest);
            sleep.takePlace([this] { return ask(); });
        }
    }
    Sleep::Way down(bool writesImage = false) { return sleep.begin(pm, isOn, isHeld, writesImage, [this] { return ask(); }); }
    /// As arm64_prepare_for_sleep() does it: a call, then 30 ms of waiting
    void asleep(double seconds)
    {
        for (double t = 0; t < seconds; t += 0.03) {
            if (isOurs) {
                sleep.feed(pm);
            }
            pm.pass(0.03);
        }
    }
    void up() { sleep.end(pm, isOn, isHeld, kGuard); }
};

} // namespace

@interface PMWatchdogTests : XCTestCase
@end

@implementation PMWatchdogTests

- (void)testRunWritesTheTimeAndThenSwitchesOn
{
    PMBlock pm;
    Hardware::run(pm, Hardware::kLongest);
    XCTAssertEqual(Hardware::kLongest, 15999u);
    XCTAssertEqual(pm.writes.size(), 2u);
    XCTAssertEqual(pm.writes[0].first, 0x24u);
    XCTAssertGreaterThan(pm.writes[0].second, 0x5a0fff00u);
    XCTAssertLessThanOrEqual(pm.writes[0].second, 0x5a0fffffu);
    XCTAssert(pm.writes[1] == std::make_pair(0x1cu, 0x5a000122u));
    XCTAssertTrue(pm.violations.empty());
    XCTAssertTrue(pm.counts());
}

- (void)testEveryWriteHasThePasswordWhateverTheRegistersHold
{
    for (uint32_t held : { 0u, 0x102u, 0x122u, 0x00ffffffu, 0xffffffffu, 0xa5000000u }) {
        PMBlock pm;
        pm.rstc = pm.wdog = held;
        Hardware::run(pm, 16000);
        Hardware::run(pm, 10);
        Hardware::stop(pm);
        XCTAssertEqual(pm.writes.size(), 5u);
        for (const auto &write : pm.writes) {
            XCTAssertEqual(write.second >> 24, 0x5au, @"the registers held %08x", held);
        }
        XCTAssertTrue(pm.violations.empty());
    }
}

- (void)testOnlyTheWatchdogsOwnBitsChange
{
    for (uint32_t held : { 0u, 0x102u, 0x00ffffffu, 0x00abcd9fu }) {
        PMBlock pm;
        pm.rstc = pm.wdog = held;
        Hardware::run(pm, 16000);
        XCTAssertEqual(pm.rstc & ~0x30u, held & ~0x30u);
        XCTAssertEqual(pm.rstc & 0x30u, 0x20u);
        XCTAssertEqual(pm.wdog & ~0xfffffu, held & ~0xfffffu);
        Hardware::stop(pm);
        XCTAssertEqual(pm.rstc & ~0x30u, held & ~0x30u);
        XCTAssertEqual(pm.rstc & 0x30u, 0u);
    }
}

- (void)testNothingTouchesTheBootPartition
{
    PMBlock pm;
    pm.rsts = 0x1555;
    Hardware::run(pm, 16000);
    Hardware::left(pm);
    Hardware::stop(pm);
    XCTAssertEqual(Hardware::resetStatus(pm), 0x1555u);
    XCTAssertEqual(pm.rsts, 0x1555u);
    XCTAssertTrue(pm.violations.empty());
}

- (void)testATimeThatDoesNotFitIsTheLongest
{
    for (uint32_t milliseconds : { 15999u, 16000u, 0x10000u, 0x5a000000u, 0xffffffffu }) {
        PMBlock pm;
        Hardware::run(pm, milliseconds);
        XCTAssertEqual(Hardware::left(pm), 15999u);     // cut off, a time could be next to nothing: a reset at once
        XCTAssertTrue(pm.violations.empty());
    }
}

- (void)testPatsEveryFourSecondsKeepTheBoardUp
{
    PMBlock pm;
    for (int i = 0; i < 100; i++) {
        Hardware::run(pm, Hardware::kLongest);
        pm.pass(4);
    }
    XCTAssertFalse(pm.wasReset);
    pm.pass(11.9);                                  // 15.9 s after the last pat
    XCTAssertFalse(pm.wasReset);
    pm.pass(0.2);
    XCTAssertTrue(pm.wasReset);
}

- (void)testTheTimeLeft
{
    PMBlock pm;
    XCTAssertEqual(Hardware::left(pm), 0u);         // off
    Hardware::run(pm, Hardware::kLongest);
    XCTAssertEqual(Hardware::left(pm), 15999u);
    pm.pass(4);
    XCTAssertEqual(Hardware::left(pm), 11999u);
    pm.wdog |= 0xabc00000;                          // bits above the countdown do not count
    XCTAssertEqual(Hardware::left(pm), 11999u);
    pm.wdog = 0;
    XCTAssertEqual(Hardware::left(pm), 0u);
}

- (void)testLooksAtWhatWasLeftWithoutAWrite
{
    PMBlock pm;
    XCTAssertEqual(Hardware::resetStatus(pm), 0x1000u);
    XCTAssertFalse(Hardware::isOn(pm));
    XCTAssertEqual(Hardware::left(pm), 0u);

    pm.rstc = 0x122;                                // as a loader would leave it, with 2 s to go
    pm.wdog = 0x20000;
    XCTAssertTrue(Hardware::isOn(pm));
    XCTAssertEqual(Hardware::left(pm), 2000u);
    XCTAssertTrue(pm.writes.empty());
    XCTAssertTrue(pm.violations.empty());
}

- (void)testStopping
{
    PMBlock pm;
    Hardware::run(pm, 16000);
    pm.writes.clear();
    Hardware::stop(pm);
    XCTAssert(pm.writes == (Writes { { 0x1c, 0x5a000102 } }));
    XCTAssertFalse(Hardware::isOn(pm));
    XCTAssertEqual(Hardware::left(pm), 0u);
    pm.pass(100);
    XCTAssertFalse(pm.wasReset);

    Hardware::run(pm, 16000);                       // and it can be switched on again
    XCTAssertTrue(Hardware::isOn(pm));
    XCTAssertEqual(Hardware::left(pm), 15999u);
}

- (void)testWhoeverTypesNothingHasTheKernelWatchedOnly
{
    using WatchdogChoice::way, WatchdogChoice::Way;
    XCTAssert(way(false, 0, false) == Way::kernelOnly);
    XCTAssert(way(false, -1, false) == Way::kernelOnly);    // the number means nothing if there is none
    XCTAssert(way(true, -1, false) == Way::off);
    XCTAssert(way(true, -1, true) == Way::off);             // as loaders give them
    XCTAssert(way(false, 0, true) == Way::macOSToo);
    for (int64_t number : { INT64_C(0), INT64_C(1), INT64_C(0x208), INT64_C(0xffffffff) }) {
        XCTAssert(way(true, number, false) == Way::macOSToo);
        XCTAssert(way(true, number, true) == Way::macOSToo);
    }
}

- (void)testTheLogSaysMacOSIsWatchedOnlyIfItIs
{
    using WatchdogChoice::said, WatchdogChoice::way;
    const auto line = [](bool hasNumber, int64_t number, bool hasNoIOKit) { return std::string(said(way(hasNumber, number, hasNoIOKit), hasNumber, number)); };
    XCTAssert(line(false, 0, false) == "started for the kernel only, as no boot argument asks for more");
    XCTAssert(line(false, 0, true) == "started, watches macOS too (boot-arg -wdt-no-iokit)");
    XCTAssert(line(true, -1, true) == "not switched on (boot-arg wdt=-1)");
    for (bool hasNoIOKit : { false, true }) {
        for (int64_t number : { 0x8, 0x38, 0x308 }) {
            XCTAssert(line(true, number, hasNoIOKit) == "started, watches macOS too (boot-arg wdt)");
        }
        for (int64_t number : { 0, 1, 0x10, 0x300 }) {      // Apple's class looks at bit 3 only
            XCTAssert(line(true, number, hasNoIOKit) == "started for the kernel only, as boot-arg wdt has no 8 in it (wdt=-1 is off)");
        }
    }
}

- (void)testAWatchdogThatWasLeftOnDoesNotRestartTheBoard
{
    PMBlock pm;
    XCTAssertFalse(WatchdogChoice::stopWhatIsLeft<Hardware>(pm));
    XCTAssertTrue(pm.writes.empty());               // nothing to stop, nothing written
    pm.rstc = 0x122;
    pm.wdog = 0x80;                                 // 2 ms
    XCTAssertTrue(WatchdogChoice::stopWhatIsLeft<Hardware>(pm));
    pm.pass(100);
    XCTAssertFalse(pm.wasReset);

    Hardware::run(pm, Hardware::kLongest);          // ours, which begins after it, has its full time
    pm.pass(4);
    XCTAssertFalse(pm.wasReset);
    XCTAssertEqual(Hardware::left(pm), 11999u);
    XCTAssertTrue(pm.violations.empty());
}

// Sleep

- (void)testTheKernelSetsItBackThroughALongSleep
{
    Machine pi;
    pi.start();
    pi.pm.pass(4);                                  // a pat was just due
    XCTAssert(pi.down() == Sleep::Way::fed);
    XCTAssertEqual(Hardware::left(pi.pm), 15999u);
    pi.pm.pass(3);                                  // the cores go down
    pi.asleep(600);
    pi.pm.pass(2);                                  // and come back
    XCTAssertFalse(pi.pm.wasReset);
    pi.up();
    XCTAssertEqual(Hardware::left(pi.pm), 15999u);
    XCTAssertGreaterThan(pi.sleep.feeds(), 19000u);
    XCTAssertEqualWithAccuracy(pi.sleep.leastLeft(), 12999u, 50);       // the 3 s on the way down were the longest
    XCTAssertEqual(pi.asked, 1);                    // the place is kept
    pi.pm.pass(15.9);
    XCTAssertFalse(pi.pm.wasReset);
    pi.pm.pass(0.2);                                // the pats go on, or the board restarts
    XCTAssertTrue(pi.pm.wasReset);
    XCTAssertTrue(pi.pm.violations.empty());
}

- (void)testAMachineThatHangsInItsSleepRestarts
{
    for (double slept : { 0.0, 60.0 }) {            // on its last steps down; asleep or on its first steps back
        Machine pi;
        pi.start();
        pi.down();
        pi.asleep(slept);
        XCTAssertFalse(pi.pm.wasReset);
        pi.pm.pass(16.1);
        XCTAssertTrue(pi.pm.wasReset);
    }
}

- (void)testTheLastSecondsOfAWakingCountAsLeft
{
    Machine pi;
    pi.start();
    pi.down();
    pi.asleep(1);
    pi.pm.pass(10);
    pi.up();
    XCTAssertEqualWithAccuracy(pi.sleep.leastLeft(), 5999u, 50);
}

- (void)testWithAKernelThatCallsNobodyItIsOffInSleepAndOnAfterIt
{
    Machine pi;
    pi.places = 0;
    pi.start();
    XCTAssertTrue(pi.pm.counts());                  // awake nothing is different
    XCTAssert(pi.down() == Sleep::Way::alone);
    XCTAssertFalse(pi.pm.counts());
    pi.asleep(3600);
    XCTAssertFalse(pi.pm.wasReset);
    pi.up();
    XCTAssertTrue(pi.pm.counts());
    XCTAssertEqual(Hardware::left(pi.pm), 15999u);
    XCTAssertEqual(pi.sleep.feeds(), 0u);
    XCTAssertEqual(pi.sleep.leastLeft(), UINT32_MAX);
}

- (void)testItAsksAgainIfAllPlacesWereTaken
{
    Machine pi;
    pi.others = 8;
    pi.start();
    XCTAssert(pi.down() == Sleep::Way::alone);
    pi.asleep(100);
    XCTAssertFalse(pi.pm.wasReset);
    pi.up();
    pi.others = 7;                                  // somebody has gone
    XCTAssert(pi.down() == Sleep::Way::fed);
    pi.asleep(100);
    pi.up();
    XCTAssertFalse(pi.pm.wasReset);
    XCTAssertEqual(pi.asked, 3);
    pi.others = 8;                                  // ours is ours now
    XCTAssert(pi.down() == Sleep::Way::fed);
    XCTAssertEqual(pi.asked, 3);
}

- (void)testAWatchdogThatIsOffStaysOff
{
    Machine pi;
    pi.isOn = false;
    pi.start();
    XCTAssert(pi.down() == Sleep::Way::unwanted);
    pi.asleep(100);
    XCTAssertFalse(pi.pm.counts());
    pi.up();
    XCTAssertFalse(pi.pm.counts());
    XCTAssertEqual(pi.asked, 0);                    // and takes nobody's place
}

- (void)testAGuardHoldsThroughTheSleep
{
    for (bool isOn : { true, false }) {
        Machine pi;
        pi.isOn = isOn;
        pi.start();
        pi.isHeld = true;
        Hardware::run(pi.pm, 100);                  // shorter than what is still to come
        XCTAssert(pi.down() == Sleep::Way::fed);
        pi.asleep(100);
        XCTAssertFalse(pi.pm.wasReset);
        pi.up();
        XCTAssertEqual(Hardware::left(pi.pm), kGuard);
        pi.pm.pass(15.1);                           // its holder hangs
        XCTAssertTrue(pi.pm.wasReset);
    }
}

- (void)testAGuardThatIsTakenBackOnTheWayDownLeavesItAsItWas
{
    Machine pi;
    pi.isOn = false;
    pi.isHeld = true;
    pi.down();
    XCTAssert(Sleep::guard(true, pi.isHeld) == Sleep::Guard::takenBack);
    pi.isHeld = false;
    pi.asleep(100);
    XCTAssertFalse(pi.pm.wasReset);
    pi.up();
    XCTAssertFalse(pi.pm.counts());
    XCTAssert(Sleep::guard(true, false) == Sleep::Guard::notHeld);
    XCTAssert(Sleep::guard(false, false) == Sleep::Guard::tryAgain);
    XCTAssert(Sleep::guard(false, true) == Sleep::Guard::tryAgain);
}

- (void)testItIsOffWhileTheMemoryIsWrittenAndOnInTheSleepThatFollowsAFailure
{
    Machine pi;
    pi.start();
    XCTAssert(pi.down(true) == Sleep::Way::image);
    pi.pm.pass(300);                                // the kernel writes, and calls nobody
    XCTAssertFalse(pi.pm.wasReset);
    pi.asleep(100);                                 // it has given up and sleeps
    XCTAssertTrue(pi.pm.counts());
    XCTAssertFalse(pi.pm.wasReset);
    XCTAssertGreaterThan(pi.sleep.leastLeft(), 15900u);     // that it was off before is no near miss
    pi.up();
    XCTAssertEqual(Hardware::left(pi.pm), 15999u);

    pi.down(true);                                  // and once more, with a hang after the failure
    pi.asleep(1);
    pi.pm.pass(16.1);
    XCTAssertTrue(pi.pm.wasReset);
}

- (void)testTenSleepsCloseTogether
{
    Machine pi;
    pi.start();
    for (int i = 0; i < 10; i++) {
        XCTAssert(pi.down() == Sleep::Way::fed);
        XCTAssertTrue(pi.sleep.isAsleep());
        pi.asleep(0.1);
        XCTAssertLessThan(pi.sleep.feeds(), 5u);    // of this sleep only
        pi.up();
        XCTAssertFalse(pi.sleep.isAsleep());
    }
    XCTAssertEqual(pi.asked, 1);
    XCTAssertFalse(pi.pm.wasReset);
}

- (void)testAwakeNobodyElseTouchesIt
{
    Machine pi;
    pi.start();
    pi.pm.writes.clear();
    pi.sleep.feed(pi.pm);                           // a call that should not come
    pi.up();                                        // a waking without a sleep: a guard would get longer by it
    XCTAssertTrue(pi.pm.writes.empty());
    XCTAssertEqual(pi.sleep.feeds(), 0u);

    pi.down();
    pi.isOn = false;                                // switched off on the way down
    pi.asleep(20);
    pi.up();
    XCTAssertFalse(pi.pm.counts());
    XCTAssertFalse(pi.pm.wasReset);
}

@end
