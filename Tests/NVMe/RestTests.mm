//
//  RestTests.mm
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  How deeply the drive may rest. Offsets and bits here are the standard's, written out (NVMe Base Specification, Identify Controller and Autonomous Power State Transition).
//

#import <XCTest/XCTest.h>
#include <string.h>
#include <vector>
#include "../../BroadcomBCM2712NVMe/Rest.hpp"

namespace {

/// Five states as a drive for a desktop has them: three that work, 3 with a short way back, 4 with a long one
std::vector<uint8_t> drive(bool feature = true)
{
    std::vector<uint8_t> d(4096);
    d[263] = 4;
    d[265] = feature;
    const uint32_t ways[5][3] = { { 0, 0, 0 }, { 0, 200, 0 }, { 0, 200, 0 }, { 500, 1200, 1 }, { 1000, 80000, 1 } };
    for (int i = 0; i < 5; i++) {
        memcpy(&d[2048 + 32 * i + 4], &ways[i][0], 4);
        memcpy(&d[2048 + 32 * i + 8], &ways[i][1], 4);
        d[2048 + 32 * i + 3] = static_cast<uint8_t>(ways[i][2] << 1);
    }
    return d;
}

uint64_t entry(uint32_t to, uint32_t ms) { return uint64_t(ms) << 8 | to << 3; }

struct Table {
    uint64_t made[32];
    uint32_t entries;
    Table(const NVMe::PowerStates &states, uint32_t limit = NVMe::kUsualRest)
    {
        memset(made, 0xa5, sizeof(made));
        entries = NVMe::restTable(states, limit, made);
    }
    bool is(std::vector<uint64_t> want) const
    {
        want.resize(32);
        return memcmp(made, want.data(), sizeof(made)) == 0;
    }
};

} // namespace

@interface RestTests : XCTestCase
@end

@implementation RestTests

- (void)testReadsThePowerStates
{
    const NVMe::PowerStates s = NVMe::powerStates(drive().data());
    XCTAssertEqual(s.count, 5u);
    XCTAssertTrue(s.goesByItself);
    XCTAssertEqual(s.state[1].back, 200u);
    XCTAssertFalse(s.state[2].rests);
    XCTAssertEqual(s.state[3].in, 500u);
    XCTAssertTrue(s.state[3].rests);
    XCTAssertEqual(s.state[4].back, 80000u);
    XCTAssertFalse(NVMe::powerStates(drive(false).data()).goesByItself);
}

- (void)testMoreStatesThanTheTableHas
{
    std::vector<uint8_t> d = drive();
    d[263] = 255;
    XCTAssertEqual(NVMe::powerStates(d.data()).count, 32u);
    d[263] = 31;
    XCTAssertEqual(NVMe::powerStates(d.data()).count, 32u);
    d[263] = 0;
    XCTAssertEqual(NVMe::powerStates(d.data()).count, 1u);
}

/// Sandisk Optimus GX 7100M, as nvme-cli shows its states. Linux gives it "to 3 after 100 ms", too
- (void)testADriveWithoutATable
{
    const NVMe::PowerStates s = { { { 0, 0, false }, { 0, 0, false }, { 0, 0, false }, { 2000, 3000, true }, { 4000, 12000, true }, { 176000, 25000, true } }, 6, true };
    const Table t(s);
    XCTAssertTrue(t.is({ entry(3, 100), entry(3, 100), entry(3, 100) }));
    XCTAssertEqual(t.entries, 3u);
}

- (void)testFromEachStateToTheNextDeeper
{
    const Table t(NVMe::powerStates(drive().data()), 80000);
    XCTAssertTrue(t.is({ entry(3, 100), entry(3, 100), entry(3, 100), entry(4, 1620) }));               // 20 times 81 ms
    XCTAssertEqual(t.entries, 4u);
}

- (void)testAStateThatTakesTooLongIsPassedOver
{
    NVMe::PowerStates s = { { { 0, 0, false }, { 100, 9000, true }, { 100, 4000, true }, { 9000, 100, true }, { 100, 4900, true } }, 5, true };
    XCTAssertTrue(Table(s).is({ entry(2, 100), entry(2, 100), entry(4, 100), entry(4, 100) }));
}

- (void)testTheLimitIsForEachWay
{
    NVMe::PowerStates s = { { { 0, 0, false }, { 5000, 5000, true } }, 2, true };
    XCTAssertTrue(Table(s, 5000).is({ entry(1, 200) }));
    XCTAssertEqual(Table(s, 4999).entries, 0u);
    s.state[1] = { 5001, 1, true };
    XCTAssertEqual(Table(s, 5000).entries, 0u);
    s.state[1] = { 1, 5001, true };
    XCTAssertEqual(Table(s, 5000).entries, 0u);
}

- (void)testWhenARestBegins
{
    NVMe::PowerStates s = { { { 0, 0, false }, { 2000, 3000, true } }, 2, true };
    XCTAssertTrue(Table(s, 5000).is({ entry(1, 100) }));
    s.state[1].back = 3001;                                                                             // 100.02 ms: not a moment before
    XCTAssertTrue(Table(s, 5000).is({ entry(1, 101) }));
    s.state[1] = { 1, 0, true };
    XCTAssertTrue(Table(s, 5000).is({ entry(1, 100) }));
}

- (void)testTimesThatDoNotFit
{
    NVMe::PowerStates s = { { { 0, 0, false }, { 0xffffffff, 0xffffffff, true } }, 2, true };
    XCTAssertTrue(Table(s, 0xffffffff).is({ entry(1, 0xffffff) }));                                     // 24 bits of milliseconds
}

- (void)testNoStateIsGoodEnough
{
    const Table t(NVMe::powerStates(drive().data()), 1000);
    XCTAssertTrue(t.is({}));
    XCTAssertEqual(t.entries, 0u);
}

- (void)testStatesThatWorkOrSayNothingAreNoRest
{
    std::vector<uint8_t> d = drive();
    NVMe::PowerStates s = NVMe::powerStates(d.data());
    s.state[3].rests = false;
    XCTAssertEqual(Table(s).entries, 0u);
    memset(&d[2048 + 32 * 3 + 4], 0, 8);
    XCTAssertEqual(Table(NVMe::powerStates(d.data())).entries, 0u);
}

- (void)testStatesBehindTheLast
{
    NVMe::PowerStates s = NVMe::powerStates(drive().data());
    s.state[6] = s.state[31] = { 1, 1, true };                          // whatever is there does not count
    XCTAssertTrue(Table(s).is({ entry(3, 100), entry(3, 100), entry(3, 100) }));
    s.count = 32;
    XCTAssertEqual(NVMe::restState(Table(s).made[30]), 31u);
    XCTAssertEqual(Table(s).made[31], 0u);
    s.count = 0;
    XCTAssertEqual(Table(s).entries, 0u);
}

- (void)testDoubtOnceAndOnlyWhenTheyHaveEnded
{
    NVMe::RestDoubt d = { };
    XCTAssertFalse(d.look(true, false, false));
    XCTAssertFalse(d.look(true, true, false));
    XCTAssertFalse(d.look(true, true, false));
    XCTAssertTrue(d.look(true, false, false));
    XCTAssertFalse(d.look(true, false, false));
}

- (void)testNoDoubtForAStandstillOrTheMakersTable
{
    NVMe::RestDoubt d = { };
    XCTAssertFalse(d.look(true, true, true));
    XCTAssertFalse(d.look(true, false, false));
    XCTAssertFalse(d.look(false, true, false));
    XCTAssertFalse(d.look(false, false, false));
    XCTAssertFalse(d.look(true, false, false));
}

- (void)testAResetInBetweenDoesNotEndTheDoubt
{
    NVMe::RestDoubt d = { };
    XCTAssertFalse(d.look(true, true, false));
    XCTAssertFalse(d.look(false, false, false));
    XCTAssertTrue(d.look(true, false, false));
}

- (void)testAStandstillAfterSlowCommandsDoesNotClearThem
{
    NVMe::RestDoubt d = { };
    XCTAssertFalse(d.look(true, true, false));
    XCTAssertFalse(d.look(true, true, true));
    XCTAssertTrue(d.look(true, false, false));
}

/// To be made ready anew may take a drive seconds, and that says nothing about its rest. But what was seen before the sleep is not forgotten, and nothing is sent to the drive in it
- (void)testASleepOfTheComputerIsNoDoubt
{
    NVMe::RestDoubt d = { };
    XCTAssertFalse(d.look(true, true, false, true));
    XCTAssertFalse(d.look(true, false, false, true));
    XCTAssertFalse(d.look(true, false, false));
    XCTAssertFalse(d.look(true, true, false));
    XCTAssertFalse(d.look(true, false, false, true));
    XCTAssertTrue(d.look(true, false, false));
}

/// The driver's steps, with a drive that forgets its table in a sleep as the standard has it, and with one that keeps it
- (void)testTheMakersTableOverManySleeps
{
    for (const bool keeps : { false, true }) {
        constexpr uint64_t kMakers = 7, kOurs = 9;
        uint64_t inDrive = kMakers, makers = 0;
        bool knows = false, isOurs = false, wantsOurs = true;
        unsigned asked = 0, sent = 0;
        const auto set = [&](bool isReset) {
            if (NVMe::asksForMakers(isReset, knows)) {
                makers = inDrive;
                knows = true;
                isOurs = false;
                asked++;
            }
            if (NVMe::writesTable(wantsOurs, isOurs)) {
                inDrive = wantsOurs ? kOurs : makers;
                sent++;
            }
            isOurs = wantsOurs;
        };
        const auto sleep = [&] { inDrive = keeps ? inDrive : kMakers; };
        set(true);
        for (int i = 0; i < 10; i++) {
            sleep();
            set(true);
            XCTAssertEqual(makers, kMakers, @"%d", keeps);
            XCTAssertEqual(inDrive, kOurs, @"%d", keeps);
        }
        XCTAssertEqual(asked, 1u);
        wantsOurs = false;                                              // while it sleeps, or just before
        sleep();
        set(true);
        XCTAssertEqual(inDrive, kMakers, @"%d", keeps);
        const unsigned before = sent;
        set(false);
        sleep();
        set(true);
        XCTAssertEqual(sent, before);                                   // it is there already
        XCTAssertEqual(inDrive, kMakers, @"%d", keeps);
    }
}

@end
