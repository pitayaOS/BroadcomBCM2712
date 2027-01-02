//
//  PauseTests.mm
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include <atomic>
#include <thread>
#include "../../BroadcomBCM2712PCIe/Pause.hpp"

using PCIe::News;
using PCIe::Pause;

@interface PauseTests : XCTestCase
@end

@implementation PauseTests

- (void)testWhatTheKernelTells
{
    for (int i = 0; i < 16; i++) {
        const bool will = i & 1, did = i & 2, from = i & 4, to = i & 8;
        const News news = PCIe::newsOf(will, did, from, to);
        XCTAssertEqual(news == News::sleeps, will && from && !to, @"%d", i);
        XCTAssertEqual(news == News::isAwake, did && !from && to, @"%d", i);
    }
}

- (void)testWhoNeverSleeps
{
    Pause p;
    for (int i = 0; i < 3; i++) {
        XCTAssertTrue(p.enter());
        XCTAssertFalse(p.isOver());
        p.leave();
    }
}

- (void)testNobodyLooksInTheSleep
{
    Pause p;
    p.begin();
    XCTAssertFalse(p.isBusy());
    XCTAssertFalse(p.enter());
    XCTAssertFalse(p.isBusy());                                         // who was turned away is not waited for
    XCTAssertFalse(p.enter());
    p.end();
    XCTAssertTrue(p.enter());
}

- (void)testWhoIsLookingIsWaitedFor
{
    Pause p;
    XCTAssertTrue(p.enter());
    p.begin();
    XCTAssertTrue(p.isBusy());
    p.leave();
    XCTAssertFalse(p.isBusy());
}

- (void)testItBeginsAnewOnceAfterEachSleep
{
    Pause p;
    for (int i = 0; i < 10; i++) {
        p.begin();
        p.begin();                                                      // the kernel may say it twice
        XCTAssertFalse(p.enter());
        p.end();
        XCTAssertTrue(p.enter());
        XCTAssertTrue(p.isOver());
        XCTAssertFalse(p.isOver());
        p.leave();
    }
}

- (void)testASleepWithoutALookInBetween
{
    Pause p;
    p.begin();
    p.end();                                                            // awake for less than a second
    p.begin();
    XCTAssertFalse(p.enter());
    p.end();
    XCTAssertTrue(p.enter());
    XCTAssertTrue(p.isOver());
}

/// Both threads at once: once begin() and the wait are over, nobody is inside
- (void)testBothAtOnce
{
    Pause p;
    std::atomic<bool> inside = false, ends = false;
    std::atomic<unsigned> looks = 0;
    std::thread looker([&] {
        while (!ends) {
            if (p.enter()) {
                inside = true;
                looks++;
                inside = false;
                p.leave();
            }
        }
    });
    while (looks == 0) {                                                // on a busy Mac the thread may begin late
        std::this_thread::yield();
    }
    unsigned met = 0;
    for (int i = 0; i < 200000; i++) {
        p.begin();
        while (p.isBusy()) {
        }
        for (int k = 0; k < 20; k++) {
            met += inside;
        }
        p.end();
    }
    ends = true;
    looker.join();
    XCTAssertEqual(met, 0u);
}

@end
