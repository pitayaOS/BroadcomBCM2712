//
//  ClockTests.mm
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Clock.hpp against a firmware that answers as in the recordings and as a Raspberry Pi 5 did, and against one that refuses or lies at each of
//  its questions, in each way. The clock must never count as on when it is not, or at another rate than it has.
//

#import <XCTest/XCTest.h>
#include "../../BroadcomBCM2712IOMMU/Clock.hpp"

namespace {

enum Lie : uint32_t { none, refused, otherClock, off, noSuchClock, otherRate, zero, unchanged, kLies };

/// The numbers are written out here and not taken from the header, so that a wrong one there is noticed
struct Board final : BCM2712Clock::Firmware {
    bool on = false, set = false;
    bool switched = false;                                  ///< It was asked to switch the clock on
    bool never = false;                                     ///< The state stays 0
    bool stopped = false;                                   ///< The state says 1, and the clock does not tick
    uint32_t hertz = 123456789, asked = 0;
    uint32_t strange = 0;                                   ///< Questions in a form that is not known
    uint32_t lieAt = ~0u;                                   ///< The number of the question that is answered badly
    Lie lie = none;
    bool done = false;                                      ///< It does what it is asked for, and only its answer is bad

    bool ask(uint32_t tag, uint32_t *words, uint32_t count) override
    {
        const uint32_t given = words[1];
        const bool lies = asked++ == lieAt, works = !lies || done;
        // Only the five questions, in their form, and a rate only after "on"
        const bool known = words[0] == 11
            && ((tag == 0x38001 && count == 2 && given == 1)
                || (tag == 0x30001 && count == 2 && given == 0)
                || (tag == 0x38002 && count == 3 && (given == 500000000 || given == 910000000) && words[2] == 0 && switched)
                || (tag == 0x30047 && count == 2 && given == 0)
                || (tag == 0x30002 && count == 3 && given == 0 && words[2] == 0));
        strange += !known;
        switched |= tag == 0x38001;
        if (works && tag == 0x38001) on = true;
        if (works && tag == 0x38002) hertz = given, set = true;
        if (tag == 0x30001) words[1] = on && set && !never;             // as on a Raspberry Pi 5: 1 only once a rate was set
        if (tag == 0x30047) words[0] = 0, words[1] = stopped ? 0 : 910011776;       // and it says this rate also when another one was set
        if (tag == 0x30002) words[1] = hertz;
        if (!lies) return true;
        switch (lie) {
            case refused: return false;
            case otherClock: words[0] = 5; break;
            case off: words[1] = 0; break;
            case noSuchClock: words[1] |= 2; break;
            case otherRate: words[1] = 499999999; break;
            case zero: words[0] = words[1] = 0; break;
            case unchanged: words[1] = given; break;
            default: break;
        }
        return true;
    }
};

}

@interface ClockTests : XCTestCase
@end

@implementation ClockTests

/// A rate that holds already is not asked for again
- (void)testOnThenFastThenSlow
{
    Board board;
    BCM2712Clock::Clock clock(board);
    XCTAssertFalse(clock.rate(910000000), @"a rate before the clock is on");
    XCTAssertEqual(board.asked, 0u);
    XCTAssertTrue(clock.begin() && board.on);
    XCTAssertEqual(board.hertz, 500000000u);
    XCTAssertEqual(clock.rate(), 500000000u);
    XCTAssertEqual(board.asked, 5u);
    XCTAssertTrue(clock.rate(910000000));
    XCTAssertEqual(board.hertz, 910000000u);
    XCTAssertEqual(clock.rate(), 910000000u);
    XCTAssertEqual(board.asked, 7u);
    XCTAssertTrue(clock.rate(910000000));
    XCTAssertEqual(board.asked, 7u);
    XCTAssertFalse(clock.rate(600000000), @"a rate that no recording has");
    XCTAssertEqual(board.hertz, 910000000u);
    XCTAssertEqual(board.asked, 7u);
    XCTAssertTrue(clock.rate(500000000));
    XCTAssertEqual(board.hertz, 500000000u);
    XCTAssertEqual(board.strange, 0u);
}

/// A clock that has the slow rate already and is not on is switched on. One whose state stays 0, or that does not tick, does not count as on, and what
/// the firmware said last is there for the log
- (void)testAClockThatStands
{
    for (uint32_t kind = 0; kind < 3; kind++) {
        Board board;
        board.hertz = 500000000, board.never = kind == 1, board.stopped = kind == 2;
        BCM2712Clock::Clock clock(board);
        const bool began = clock.begin();
        XCTAssertEqual(began, kind == 0, @"kind %u", kind);
        XCTAssertEqual(clock.rate() != 0, began, @"kind %u", kind);
        XCTAssertEqual(clock.rate(910000000), began, @"kind %u", kind);
        XCTAssertEqual(board.strange, 0u, @"kind %u", kind);
        if (began) continue;
        clock.begin();                                      // the answers of the first time are forgotten
        const uint32_t last = kind == 1 ? 3 : 4;
        const BCM2712Clock::Said *said = clock.said(last);
        XCTAssertTrue(said && !clock.said(last + 1), @"kind %u", kind);
        if (!said) continue;
        XCTAssertEqual(said->tag, kind == 1 ? 0x30001u : 0x30047u);
        XCTAssertEqual(said->words[1], 0u);
        XCTAssertTrue(said->came);
    }
}

/// One question of seven goes wrong: five to switch the clock on, two for the fast rate. What the driver holds for true has to be true on the board
- (void)testOneBadAnswer
{
    for (uint32_t both = 0; both < 14; both++) {
        const uint32_t at = both / 2;
        for (uint32_t lie = refused; lie < kLies; lie++) {
            Board board;
            board.lieAt = at, board.lie = Lie(lie), board.done = both % 2 != 0;
            BCM2712Clock::Clock clock(board);
            const bool began = clock.begin(), fast = clock.rate(910000000);
            const BCM2712Clock::Said *said = clock.said(at < 5 ? at : at - 5);
            NSString *which = [NSString stringWithFormat:@"question %u, lie %u, %s", at, lie, board.done ? "done all the same" : "not done"];
            XCTAssertTrue(lie != refused || (said && !said->came), @"a refusal is not noted as one: %@", which);
            XCTAssertTrue(!fast || (began && board.on && board.hertz == 910000000), @"fast, and it is not true: %@", which);
            // "unchanged" gives back the question's own words, as a good answer to 0x38001 and 0x38002 does: where the firmware did what it was asked
            // for, nothing is wrong then. And two of the lies about the measured rate are only another rate: it ticks
            const bool harmless = (board.done && lie == unchanged && (at <= 1 || at == 5)) || (at == 4 && (lie == noSuchClock || lie == otherRate));
            XCTAssertTrue(!began || at >= 5 || harmless, @"on, though an answer was bad: %@", which);
            XCTAssertTrue(at < 5 || !fast || harmless, @"fast, though an answer was bad: %@", which);
            XCTAssertTrue(clock.rate() == 0 || board.on, @"a rate of a clock that is off: %@", which);
            XCTAssertTrue(fast || !began || !clock.rate(500000000), @"slow again, though nobody knows the rate: %@", which);
            XCTAssertEqual(board.strange, 0u, @"a question in another form: %@", which);
            board.lieAt = ~0u;                              // and it works again once the firmware does
            XCTAssertTrue(clock.begin() && clock.rate(910000000) && board.hertz == 910000000, @"not again after a fault: %@", which);
        }
    }
}

@end
