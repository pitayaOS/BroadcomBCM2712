//
//  AgesTests.mm
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include "../../BroadcomBCM2712NVMe/Ages.hpp"

namespace {

using NVMe::Ages;
using NVMe::Held;
using NVMe::Kind;

struct Drive {
    uint32_t id = 0xa808144d, masked = 0;
    uint16_t state = 0x0010;
    int reads = 0, rests = 0, endsAfter = 1000, changesAfter = 1000;      ///< After so many rests the command ends, or the drive shows what is in `later`
    struct { uint32_t id, masked; uint16_t state; } later = { 0xa808144d, 0, 0x0010 };
    void rest()
    {
        if (++rests == changesAfter) {
            id = later.id;
            masked = later.masked;
            state = later.state;
        }
    }
    bool stillOpen() { return rests < endsAfter; }
    uint32_t identity() { reads++; return id; }
    uint16_t status() { reads++; return state; }
    uint32_t mask() { reads++; return masked; }
};

} // namespace

@interface AgesTests : XCTestCase
@end

@implementation AgesTests

- (void)testEachAgeHasItsBin
{
    const struct { uint64_t ns; uint32_t bin; } cases[] = {
        { 0, 0 }, { 999'999, 0 }, { 1'000'000, 1 }, { 9'999'999, 1 }, { 10'000'000, 2 }, { 49'999'999, 2 }, { 50'000'000, 3 }, { 99'999'999, 3 }, { 100'000'000, 4 },
        { 299'999'999, 4 }, { 300'000'000, 5 }, { 599'999'999, 5 }, { 600'000'000, 6 }, { 899'999'999, 6 }, { 900'000'000, 7 }, { 1'099'999'999, 7 }, { 1'100'000'000, 8 },
        { ~0ull, 8 },
    };
    XCTAssertEqual(Ages::kBins, 9u);
    XCTAssertEqual(Ages::kKinds, 4u);
    XCTAssertTrue(NVMe::kindOf(0, 512, true) == Kind::admin && NVMe::kindOf(0, 512, false) == Kind::admin && NVMe::kindOf(0, 0, false) == Kind::admin);
    XCTAssertTrue(NVMe::kindOf(1, 512, true) == Kind::read && NVMe::kindOf(3, 512, false) == Kind::write && NVMe::kindOf(1, 0, false) == Kind::noData && NVMe::kindOf(1, 0, true) == Kind::noData);
    for (uint32_t kind = 0; kind < 3; kind++) {
        Ages all = {};
        for (const auto &c : cases) {
            Ages one = {};
            one.add(static_cast<Kind>(kind), c.ns);
            all.add(static_cast<Kind>(kind), c.ns);
            for (uint32_t k = 0; k < 3; k++) {
                XCTAssertEqual(one.longest[k], k == kind ? c.ns : 0);
                for (uint32_t bin = 0; bin < 9; bin++) {
                    XCTAssertEqual(one.ended[k][bin], k == kind && bin == c.bin ? 1u : 0u, @"%llu ns, bin %u", c.ns, bin);
                }
            }
        }
        for (uint32_t bin = 0; bin < 9; bin++) {
            XCTAssertEqual(all.ended[kind][bin], 2u);
        }
        all.add(static_cast<Kind>(kind), 5);
        XCTAssertEqual(all.longest[kind], ~0ull);
    }
}

- (void)testWhyACommandIsHeld
{
    Drive working, delivered, taken, both, gone, lost;
    XCTAssertEqual(NVMe::whyHeld(working), Held::notAnswered);
    delivered.state = 0x0018;
    XCTAssertEqual(NVMe::whyHeld(delivered), Held::notDelivered);
    taken.masked = 1;
    XCTAssertEqual(NVMe::whyHeld(taken), Held::notTaken);
    both.masked = 1;                                            // some drives go on showing that they want an interrupt while they are masked
    both.state = 0x0018;
    XCTAssertEqual(NVMe::whyHeld(both), Held::notTaken);
    gone.id = 0xffffffff;
    gone.masked = 0xffffffff;
    gone.state = 0xffff;
    XCTAssertEqual(NVMe::whyHeld(gone), Held::driveSilent);
    XCTAssertEqual(gone.reads, 1);
    lost.masked = 0xffffffff;                                   // it fell silent just then
    lost.state = 0xffff;
    XCTAssertEqual(NVMe::whyHeld(lost), Held::driveSilent);
    XCTAssertEqual(lost.reads, 2);
    XCTAssertEqual(working.rests + gone.rests + lost.rests, 0);  // these are sure at the first look
    XCTAssertEqual(delivered.rests, 19);
    XCTAssertEqual(taken.rests, 19);
}

/// One command that the drive does not answer, while the answers to others are being taken: found in QEMU, where a single look blamed the mask
- (void)testOnlyWhatLastsHoldsACommandUp
{
    const int times[] = { 1, 8, 19 };
    for (int changesAfter : times) {                            // 8: 40 ms, longer than Apple's handler was seen to take
        Drive masked, asking, silent;
        masked.masked = 1;
        asking.state = 0x0018;
        silent.masked = 1;
        silent.later = { 0xffffffff, 0xffffffff, 0xffff };
        masked.changesAfter = asking.changesAfter = silent.changesAfter = changesAfter;
        XCTAssertEqual(NVMe::whyHeld(masked), Held::notAnswered);
        XCTAssertEqual(NVMe::whyHeld(asking), Held::notAnswered);
        XCTAssertEqual(NVMe::whyHeld(silent), Held::driveSilent);
        XCTAssertEqual(masked.rests, changesAfter);

        Drive turns;                                            // from asking to masked: the filter has run in between
        turns.state = 0x0018;
        turns.later = { 0xa808144d, 1, 0x0018 };
        turns.changesAfter = changesAfter;
        XCTAssertEqual(NVMe::whyHeld(turns), Held::notAnswered);

        Drive ended;                                            // nothing is said of a command that is no longer there
        ended.masked = 1;
        ended.endsAfter = changesAfter;
        XCTAssertEqual(NVMe::whyHeld(ended), Held::count);
        XCTAssertEqual(ended.rests, changesAfter);
    }
}

@end
