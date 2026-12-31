//
//  SlowTests.mm
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include "../../BroadcomBCM2712NVMe/Slow.hpp"
#include "../../BroadcomBCM2712NVMe/Rest.hpp"

using NVMe::Kind;
using NVMe::Slow;

static constexpr uint64_t kMs = 1000000;

@interface SlowTests : XCTestCase
@end

@implementation SlowTests

- (void)testWhatIsKept
{
    Slow slow = { };
    const auto a = slow.begin(Kind::read, 5 * kMs);
    XCTAssertFalse(slow.end(Kind::read, a, 15 * kMs - 1, 10 * kMs - 1, 4096, 7, 2));           // not slow yet
    const auto b = slow.begin(Kind::read, 20 * kMs);
    XCTAssertTrue(slow.end(Kind::read, b, 30 * kMs, 10 * kMs, 4096, 8, 2));
    const auto c = slow.begin(Kind::write, 30 * kMs), d = slow.begin(Kind::noData, 30 * kMs);
    XCTAssertFalse(slow.end(Kind::write, c, 900 * kMs, 870 * kMs, 4096, 9, 2));                // only reads
    XCTAssertFalse(slow.end(Kind::noData, d, 900 * kMs, 870 * kMs, 0, 0, 2));
    XCTAssertEqual(slow.count(), 1ull);
    XCTAssertEqual(slow.kept(), 1u);
    XCTAssertTrue(slow[0].kind == Kind::read && slow[0].command == 2);
    XCTAssertEqual(slow[0].block, 8ull);
    XCTAssertEqual(slow[0].bytes, 4096ull);
    XCTAssertEqual(slow[0].took, 10 * kMs);
    XCTAssertEqual(slow[0].at, 30 * kMs);
}

- (void)testTheAdministratorsAreKeptToo
{
    Slow slow = { };
    const auto log = slow.begin(Kind::admin, 5 * kMs);
    const auto read = slow.begin(Kind::read, 6 * kMs);
    XCTAssertTrue(slow.end(Kind::read, read, 20 * kMs, 14 * kMs, 4096, 7, 2));
    XCTAssertTrue(slow.end(Kind::admin, log, 1005 * kMs, 1000 * kMs, 512, 0x7f0002, 6));
    XCTAssertEqual(slow[0].around.open[static_cast<int>(Kind::admin)], 1u);
    XCTAssertTrue(slow[1].kind == Kind::admin && slow[1].command == 6 && slow[1].passed == 1);
}

- (void)testAloneAfterARest
{
    Slow slow = { };
    const auto first = slow.begin(Kind::read, 100 * kMs);
    XCTAssertEqual(first.idle, 0ull);                                                       // nothing has ended yet: not known
    slow.end(Kind::read, first, 101 * kMs, kMs, 512, 0, 2);
    const auto second = slow.begin(Kind::read, 351 * kMs);
    XCTAssertEqual(second.idle, 250 * kMs);
    slow.end(Kind::read, second, 1350 * kMs, 999 * kMs, 512, 1, 2);
    XCTAssertEqual(slow[0].around.idle, 250 * kMs);
    XCTAssertEqual(slow[0].passed, 0ull);
    XCTAssertEqual(slow[0].around.open[0] + slow[0].around.open[1] + slow[0].around.open[2], 0u);
}

- (void)testBehindOthersAndOvertaken
{
    Slow slow = { };
    const auto write = slow.begin(Kind::write, 1 * kMs), flush = slow.begin(Kind::noData, 1 * kMs), one = slow.begin(Kind::read, 1 * kMs), late = slow.begin(Kind::read, 2 * kMs);
    XCTAssertEqual(late.idle, 0ull);                                                        // the drive was at work
    slow.end(Kind::read, one, 3 * kMs, 2 * kMs, 512, 0, 2);
    slow.end(Kind::write, write, 4 * kMs, 3 * kMs, 512, 0, 2);
    const auto beside = slow.begin(Kind::write, 40 * kMs);
    XCTAssertEqual(beside.idle, 0ull);                                                      // some have ended, and two are still open
    XCTAssertTrue(slow.end(Kind::read, late, 50 * kMs, 48 * kMs, 512, 5, 2));
    XCTAssertEqual(slow[0].passed, 2ull);
    XCTAssertEqual(slow[0].around.open[static_cast<int>(Kind::read)], 1u);
    XCTAssertEqual(slow[0].around.open[static_cast<int>(Kind::write)], 1u);
    XCTAssertEqual(slow[0].around.open[static_cast<int>(Kind::noData)], 1u);
    slow.end(Kind::noData, flush, 51 * kMs, 50 * kMs, 0, 0, 2);
    slow.end(Kind::write, beside, 51 * kMs, 11 * kMs, 0, 0, 2);
    XCTAssertEqual(slow.begin(Kind::read, 60 * kMs).idle, 9 * kMs);                         // all are counted out again
}

- (void)testAClockThatIsBehind
{
    Slow slow = { };
    slow.end(Kind::read, slow.begin(Kind::read, 5 * kMs), 7 * kMs, 2 * kMs, 512, 0, 2);
    XCTAssertEqual(slow.begin(Kind::read, 7 * kMs - 1).idle, 0ull);                         // read on another core, or before the lock
}

- (void)testTheLastSixteen
{
    Slow slow = { };
    for (uint64_t i = 0; i < 40; i++) {
        slow.end(Kind::read, slow.begin(Kind::read, 100 * i * kMs), (100 * i + 50) * kMs, 50 * kMs, 512, i, 2);
        XCTAssertEqual(slow.kept(), i < 16 ? i + 1 : 16);
        XCTAssertEqual(slow[slow.kept() - 1].block, i);
        XCTAssertEqual(slow[0].block, i < 16 ? 0 : i - 15);
    }
    XCTAssertEqual(slow.count(), 40ull);
}

- (void)testAnEndWithoutABeginning
{
    Slow slow = { };
    slow.end(Kind::write, { }, kMs, kMs, 0, 0, 2);
    XCTAssertEqual(slow.begin(Kind::read, 2 * kMs).open[static_cast<int>(Kind::write)], 0u);
}

- (void)testTheRestThatTheTableGives
{
    uint64_t table[NVMe::kPowerStates] = { };
    table[0] = 100 << 8 | 3 << 3;
    table[3] = 2000 << 8 | 4 << 3;
    XCTAssertEqual(NVMe::restsIn(table, 5, 99 * kMs), 0u);
    XCTAssertEqual(NVMe::restsIn(table, 5, 100 * kMs), 3u);
    XCTAssertEqual(NVMe::restsIn(table, 5, 2099 * kMs), 3u);
    XCTAssertEqual(NVMe::restsIn(table, 5, 2100 * kMs), 4u);
    table[4] = 0 << 8 | 3 << 3;                                                             // a table that leads round and round must not hold anybody
    XCTAssertEqual(NVMe::restsIn(table, 6, 20100 * kMs), 4u);                               // six steps; with more of them the time runs out in state 3
    XCTAssertLessThan(NVMe::restsIn(table, 5, ~0ull), 5u);
    table[31] = 0 << 8 | 1 << 3;
    table[0] = 0 << 8 | 31 << 3;                                                            // a state that is not there
    XCTAssertEqual(NVMe::restsIn(table, 5, kMs), 31u);
}

@end
