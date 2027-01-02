//
//  PowerChangeTests.mm
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  When the loss of the drive around a sleep of the computer ends in a restart, and when not. The word `restarts` stands for the driver's SetFatalState().
//

#import <XCTest/XCTest.h>
#include "../../BroadcomBCM2712NVMe/PowerChange.hpp"

namespace {

using NVMe::PowerChange;
using NVMe::Way;

struct Computer {
    PowerChange change;
    bool runsMacOS = true, isLost = false;

    void sleep() { change.begin(false, runsMacOS, isLost); }
    void wake() { change.begin(true, false, isLost); }                  // the driver does not ask there what macOS runs from
    void admin() { change.ended(true, true); }
    void reads() { change.ended(false, true); }
    void failsToRead() { change.ended(false, false); }
    bool restarts() const { return change.lostOnTheWay() != Way::none; }
};

} // namespace

@interface PowerChangeTests : XCTestCase
@end

@implementation PowerChangeTests

- (void)testWhoNeverSleeps
{
    Computer c;
    XCTAssertFalse(c.change.isUnderWay());
    for (int i = 0; i < 3; i++) {
        c.admin();
        c.reads();
        c.failsToRead();
        XCTAssertFalse(c.change.isUnderWay());
        XCTAssertFalse(c.restarts());
    }
}

- (void)testLostOnTheWayDown
{
    Computer c;
    c.sleep();
    XCTAssertTrue(c.change.isUnderWay());
    XCTAssertTrue(c.change.lostOnTheWay() == Way::down);
    c.reads();                                                          // those that were under way come to their ends
    c.admin();
    XCTAssertTrue(c.change.lostOnTheWay() == Way::down);
}

- (void)testLostOnTheWayUp
{
    Computer c;
    c.sleep();
    c.wake();
    XCTAssertTrue(c.change.lostOnTheWay() == Way::up);
    c.admin();                                                          // it says what it is, and then does not take the other queues
    XCTAssertTrue(c.change.lostOnTheWay() == Way::up);
    c.failsToRead();
    XCTAssertTrue(c.change.lostOnTheWay() == Way::up);
}

- (void)testLostAfterTheFirstGoodCommandIsAsBefore
{
    Computer c;
    c.sleep();
    c.wake();
    c.reads();
    XCTAssertFalse(c.change.isUnderWay());
    XCTAssertFalse(c.restarts());
}

- (void)testAnotherDriveNeverRestartsTheComputer
{
    Computer c;
    c.runsMacOS = false;
    c.sleep();
    XCTAssertTrue(c.change.isUnderWay());                               // but what it takes long for does not count against its rest
    XCTAssertFalse(c.restarts());
    c.wake();
    XCTAssertTrue(c.change.isUnderWay());
    XCTAssertFalse(c.restarts());
    c.sleep();
    c.wake();
    XCTAssertFalse(c.restarts());
}

- (void)testLostWhileAwakeStaysAsBefore
{
    Computer c;
    c.isLost = true;
    c.sleep();
    XCTAssertFalse(c.restarts());
    c.wake();
    XCTAssertFalse(c.restarts());
}

/// On the way up nothing is decided: what the registry and the list of mounts say just then does not count
- (void)testTheWayUpDecidesNothing
{
    Computer c;
    c.runsMacOS = false;
    c.sleep();
    c.change.begin(true, true, false);
    XCTAssertFalse(c.restarts());
    Computer awake;
    awake.change.begin(true, true, false);
    XCTAssertFalse(awake.restarts());
}

- (void)testTenSleepsInARow
{
    Computer c;
    for (int i = 0; i < 10; i++) {
        c.sleep();
        XCTAssertTrue(c.change.lostOnTheWay() == Way::down);
        c.wake();
        XCTAssertTrue(c.change.lostOnTheWay() == Way::up);
        c.admin();
        c.reads();
        XCTAssertFalse(c.restarts());
        XCTAssertFalse(c.change.isUnderWay());
    }
}

/// A wake with a dark screen in which nothing is read, and back to sleep. In it the drive may be lost already, and Apple's driver be about to give it up, which it does 4 s later
- (void)testASecondSleepBeforeTheFirstGoodCommand
{
    Computer c;
    c.sleep();
    c.wake();
    c.admin();
    c.isLost = true;
    c.sleep();
    XCTAssertTrue(c.change.lostOnTheWay() == Way::down);
    c.wake();
    XCTAssertTrue(c.change.lostOnTheWay() == Way::up);
}

/// The next sleep asks anew what macOS runs from: what was so at the last one is over
- (void)testEachSleepIsAskedAnew
{
    Computer c;
    c.sleep();
    c.wake();
    c.reads();
    c.runsMacOS = false;
    c.sleep();
    XCTAssertFalse(c.restarts());
    c.wake();
    c.reads();
    c.runsMacOS = true;
    c.sleep();
    XCTAssertTrue(c.restarts());
}

- (void)testWhatIsMountedAtTheRoot
{
    XCTAssertTrue(NVMe::isMountedFrom("/dev/disk3s1s1", "disk3s1s1"));
    XCTAssertTrue(NVMe::isMountedFrom("/dev/disk0", "disk0"));
    XCTAssertFalse(NVMe::isMountedFrom("/dev/disk3s1s1", "disk3s1"));           // the volume of the snapshot; the snapshot is a disk of its own below it
    XCTAssertFalse(NVMe::isMountedFrom("/dev/disk3s1", "disk3s1s1"));
    XCTAssertFalse(NVMe::isMountedFrom("/dev/disk3s1", "disk3s2"));
    XCTAssertFalse(NVMe::isMountedFrom("/dev/disk13", "disk3"));
    XCTAssertFalse(NVMe::isMountedFrom("disk3s1s1", "disk3s1s1"));
    XCTAssertFalse(NVMe::isMountedFrom("/tmp/disk3s1s1", "disk3s1s1"));
    XCTAssertFalse(NVMe::isMountedFrom("root_device", "disk3"));
    XCTAssertFalse(NVMe::isMountedFrom("/dev/md0", "disk0"));
    XCTAssertFalse(NVMe::isMountedFrom("/dev/", ""));
    XCTAssertFalse(NVMe::isMountedFrom("", ""));
    XCTAssertFalse(NVMe::isMountedFrom("", "disk0"));
}

@end
