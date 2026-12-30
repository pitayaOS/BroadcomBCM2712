//
//  LeftWordTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  LeftWord.hpp on the Mac: which words of a monitor are left from before a restart, and the waiting for its picture.
//

#import <XCTest/XCTest.h>
#include <initializer_list>
#include "../../BroadcomBCM2712Display/LeftWord.hpp"

using namespace Display;

namespace {

struct World {
    uint64_t now = 7'000'000, comes = ~0ull;                    // when the monitor has the signal
    uint32_t looks = 0, before = 0x601, overslept = 0;
    bool answers = true;
    uint32_t answersFrom = 0;                                   // from this look on

    bool askState(uint32_t &state)
    {
        looks++;
        now += 2'000;                                           // the wires are slow
        state = now >= comes ? 0xf : before;
        return answers && looks >= answersFrom;
    }
    void wait(uint32_t microseconds) { now += microseconds + overslept; }
    uint64_t microseconds() const { return now; }
};

} // namespace

@interface LeftWordTests : XCTestCase
@end

@implementation LeftWordTests

- (void)testWhichWordsAreLeft
{
    for (const bool isPlain : { false, true }) {
        XCTAssertFalse(LeftWord::isLeft(0xf, isPlain));         // every start but those two
        XCTAssertFalse(LeftWord::isLeft(0x0, isPlain));         // asleep: no reason to tell it anything
        XCTAssertFalse(LeftWord::isLeft(0x1, isPlain));
        XCTAssertTrue(LeftWord::isLeft(0x601, isPlain));        // as it was seen
        XCTAssertTrue(LeftWord::isLeft(0x201, isPlain));        // either half of the word alone
        XCTAssertTrue(LeftWord::isLeft(0x401, isPlain));
        XCTAssertEqual(LeftWord::isLeft(0x600, isPlain), isPlain);      // asleep: of a picture that may be scrambled it says nothing
    }
}

/// The firmware may have a scrambled signal of its own at a large picture, and then the word is right
- (void)testALargePictureThatIsThereIsLeftAlone
{
    XCTAssertFalse(LeftWord::isLeft(0x70f, false));
    XCTAssertFalse(LeftWord::isLeft(0x701, false));             // it sees the scrambling, and has not the channels yet
    XCTAssertFalse(LeftWord::isLeft(0x60f, false));             // one that does not say that it sees it
    XCTAssertTrue(LeftWord::isLeft(0x70f, true));               // no signal of that size is scrambled
}

/// Every size that is called plain stays below 340 MHz at 60 Hz, with the blanks of CTA-861 or a fifth more dots, whichever is more
- (void)testPlainSizes
{
    XCTAssertTrue(LeftWord::isPlain(640, 480));
    XCTAssertTrue(LeftWord::isPlain(1920, 1080));
    XCTAssertTrue(LeftWord::isPlain(2560, 1440));
    XCTAssertFalse(LeftWord::isPlain(3840, 2160));
    XCTAssertFalse(LeftWord::isPlain(4096, 2160));
    XCTAssertFalse(LeftWord::isPlain(3840, 1600));
    for (const TimingOfCodes &row : Tables::kShortCodes) {
        const Timing &t = row.timing;
        if (LeftWord::isPlain(t.h.active, t.v.active) && t.rate <= 60 << 16) {
            XCTAssertLessThanOrEqual(t.clock, kScrambleAbove, @"%u x %u", t.h.active, t.v.active);
        }
    }
}

- (void)testWaitsUntilItHasTheSignal
{
    World world;
    world.comes = world.now + 730'000;
    const uint64_t since = world.now;
    uint32_t state = 0;
    XCTAssertTrue(LeftWord::hasSignal(world, LeftWord::kForWord, state));
    XCTAssertEqual(state, 0xfu);
    XCTAssertLessThan(world.now - since, 730'000u + LeftWord::kRest + 10'000);
}

/// The slowest that is known needs 3.2 s: its signal is not begun anew for want of patience
- (void)testWaitsLongEnough
{
    World world;
    world.comes = world.now + 3'200'000;
    uint32_t state = 0;
    XCTAssertTrue(LeftWord::hasSignal(world, LeftWord::kForWord, state));
}

/// One missed answer is not the last word
- (void)testAsksAgainAtTheStart
{
    World world;
    world.answersFrom = 3;
    uint32_t state = 0;
    XCTAssertTrue(LeftWord::ask(world, state));
    XCTAssertEqual(state, 0x601u);
    XCTAssertEqual(world.looks, 3u);
    world.answers = false;
    const uint64_t since = world.now;
    XCTAssertFalse(LeftWord::ask(world, state));
    XCTAssertLessThan(world.now - since, 600'000u);
}

- (void)testSearchesUntilItSaysIt
{
    LeftWord::Search search;
    XCTAssertFalse(search.asks(0));
    search.begins(1000);
    uint64_t now = 1000;
    for (uint32_t i = 0; i < 20; i++, now += LeftWord::kAgain) {
        XCTAssertTrue(search.asks(now));
        XCTAssertFalse(search.finds(false, 0x601, true, now));  // no answer, whatever is in the state
        XCTAssertFalse(search.asks(now + LeftWord::kAgain - 1));
    }
    XCTAssertTrue(search.finds(true, 0x601, true, now));
    XCTAssertFalse(search.isOpen());
    search.begins(now);
    XCTAssertFalse(search.finds(true, 0x601, true, now));       // it does not take the word: not told for ever
    XCTAssertFalse(search.isOpen());
    search.renews();
    search.begins(now);
    XCTAssertTrue(search.finds(true, 0x601, true, now));        // another one does perhaps
    search.begins(now);
    XCTAssertFalse(search.finds(true, 0xf, true, now));
    XCTAssertFalse(search.isOpen());
    search.begins(now);
    XCTAssertTrue(search.finds(true, 0x600, true, now));        // it took the word that time, and has another one since
}

/// A picture that may be scrambled: a sleeper is asked until it wakes, and one look is not enough
- (void)testSearchesAtALargePicture
{
    LeftWord::Search search;
    search.begins(0);
    XCTAssertFalse(search.finds(true, 0x600, false, 0));
    XCTAssertTrue(search.isOpen() && !search.isInDoubt());
    XCTAssertFalse(search.finds(true, 0x601, false, 0));        // it has just woken
    XCTAssertTrue(search.isInDoubt());
    XCTAssertFalse(search.finds(true, 0x701, false, 0));
    XCTAssertFalse(search.isOpen());
    search.begins(0);
    XCTAssertFalse(search.finds(true, 0x601, false, 0));
    XCTAssertFalse(search.finds(false, 0, false, 0));
    XCTAssertFalse(search.finds(true, 0x601, false, 0));        // twice in a row
    XCTAssertTrue(search.finds(true, 0x601, false, 0));
}

- (void)testOneThatHasItCostsNoTime
{
    World world;
    world.comes = 0;
    uint32_t state = 0;
    XCTAssertTrue(LeftWord::hasSignal(world, LeftWord::kForWord, state));
    XCTAssertEqual(world.looks, 1u);
}

- (void)testGivesUpInTime
{
    for (const bool answers : { false, true }) {
        World world;
        world.answers = answers;
        const uint64_t since = world.now;
        uint32_t state = 0;
        XCTAssertFalse(LeftWord::hasSignal(world, LeftWord::kForWord, state));
        XCTAssertGreaterThanOrEqual(world.now - since, LeftWord::kForWord);
        XCTAssertLessThan(world.now - since, LeftWord::kForWord + 2 * LeftWord::kRest);
    }
}

/// Without an answer the state says nothing, whatever is in it
- (void)testNoAnswerIsNoSignal
{
    World world;
    world.answers = false;
    world.comes = 0;
    uint32_t state = 0;
    XCTAssertFalse(LeftWord::hasSignal(world, LeftWord::kForWord, state));
}

/// This thread did not run for long: it looks once more before it says no
- (void)testLooksOnceMoreAfterALongSleep
{
    World world;
    world.overslept = 5'000'000;
    world.comes = world.now + 4'000'000;
    uint32_t state = 0;
    XCTAssertTrue(LeftWord::hasSignal(world, LeftWord::kForWord, state));
}

@end
