//
//  PlugPullTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  PlugPull.hpp alone, and in front of PlugRounds.hpp with a board whose monitors are there all the time: what the driver is told has to be what a real pull tells it.
//

#import <XCTest/XCTest.h>
#include <algorithm>
#include <random>
#include <vector>
#include "../../BroadcomBCM2712Display/PlugPull.hpp"
#include "../../BroadcomBCM2712Display/PlugRounds.hpp"

using namespace Display;
using Event = PlugWatch::Event;

namespace {

struct Told { uint32_t port; Event event; bool operator==(const Told &) const = default; };

/// Both ports are lit, and nobody touches a cable; or, with `isReal`, somebody does what the pull plays
struct Board {
    PlugPull pull;
    uint64_t now = 0;
    uint32_t real = 0, wrote = 0;
    bool isReal = false, isIn[2] = { true, true }, isFed[2] = { true, true };
    std::vector<Told> told;
    std::vector<uint64_t> when;
    std::vector<uint32_t> offs;

    bool clock(uint32_t number, uint32_t &hertz) { hertz = number == 14 ? 297'000'000 : 648'000'000; return true; }
    uint32_t read(PlugPlace place)
    {
        switch (place) {
        case PlugPlace::lines: return pull.reads(place, real);
        case PlugPlace::unit0: return isFed[0] ? 1u << 31 : 0;
        case PlugPlace::unit1: return isFed[1] ? 1u << 31 : 0;
        case PlugPlace::plugged0: return pull.reads(place, isIn[0] ? 1 : 0);
        case PlugPlace::plugged1: return pull.reads(place, isIn[1] ? 1 : 0);
        default: return 0;
        }
    }
    void acknowledge(uint32_t lines) { const uint32_t its = pull.acknowledges(lines, real); wrote |= its; real &= ~its; }
    void wait(uint32_t milliseconds) { now += milliseconds; }
    void tell(uint32_t port, Event event, uint32_t) { told.push_back({ port, event }); when.push_back(now); }
    void atOff(uint32_t port, bool hasCome, bool) { offs.push_back(port << 1 | (hasCome ? 1 : 0)); }
};

/// With the watchdog, which somebody else has now and then: `share` of 100 times. Each access has to be in an armed stretch, and the firmware is never asked in one, as it takes its time
struct Guarded : Board {
    uint32_t share = 0, refused = 0, stretches = 0, faults = 0, longest = 0, questions = 0;
    uint64_t since = 0, hogs = 0, hogsUntil = 0;                 // somebody who gives it back only for moments has it from here to there
    bool isArmed = false;
    std::mt19937 dice { 7 };

    bool enter()
    {
        faults += isArmed ? 1 : 0;
        if (dice() % 100 < share || (now >= hogs && now < hogsUntil)) { refused++; return false; }
        isArmed = true;
        stretches++;
        since = now;
        return true;
    }
    void leave() { faults += isArmed ? 0 : 1; isArmed = false; longest = std::max(longest, static_cast<uint32_t>(now - since)); }
    bool clock(uint32_t number, uint32_t &hertz) { faults += isArmed ? 1 : 0; now += 11; questions++; return Board::clock(number, hertz); }
    uint32_t read(PlugPlace place) { faults += isArmed ? 0 : 1; return Board::read(place); }
    void acknowledge(uint32_t lines) { faults += isArmed ? 0 : 1; Board::acknowledge(lines); }
};

/// Out at 1 s for `time`; the port goes off when it is told, as the driver does it, and on again when a line says that something came
template <typename Kind = Board> Kind course(uint32_t port, uint32_t time, bool isReal, Kind board = {})
{
    PlugRounds<Kind> rounds(board);
    rounds.begin(3);
    bool isPulled = false, isBack = false;
    while (board.now < 1'000 + time + 10'000) {
        board.pull.passes(board.now);
        if (!isPulled && board.now >= 1'000) {
            isPulled = true;
            if (isReal) { board.isIn[port] = false; board.real |= plugWent(port); } else { board.pull.pull(port, time, board.now); }
        }
        if (isReal && isPulled && !isBack && board.now >= 1'000 + time) { isBack = true; board.isIn[port] = true; board.real |= plugCame(port); }
        const uint32_t wait = rounds.round(board.now);
        if (!board.told.empty() && board.told.back().event == Event::went) { board.isFed[port] = false; }
        if (!board.offs.empty() && (board.offs.back() & 1) != 0) { board.isFed[port] = true; }
        board.now += wait;
    }
    return board;
}

} // namespace

@interface PlugPullTests : XCTestCase
@end

@implementation PlugPullTests

- (void)testItIsAsARealPull
{
    for (uint32_t port : { 0u, 1u }) {
        for (uint32_t time : { 100u, 400u, 900u, 1'500u, 3'000u, 20'000u, 60'000u }) {
            const Board played = course(port, time, false), real = course(port, time, true);
            XCTAssertTrue(played.told == real.told, @"port %u, %u ms: %zu and %zu", port, time, played.told.size(), real.told.size());
            XCTAssertTrue(played.when == real.when && played.offs == real.offs, @"port %u, %u ms", port, time);
            XCTAssertEqual(played.wrote, 0u);
            XCTAssertEqual(real.wrote, plugWent(port) | plugCame(port));
            XCTAssertEqual(std::count(real.told.begin(), real.told.end(), Told { port, Event::went }), time >= 1'500 ? 1 : 0, @"%u ms", time);
        }
    }
}

- (void)testNothingIsReadWithoutTheWatchdog
{
    for (uint32_t share : { 0u, 10u, 40u, 80u }) {
        for (uint32_t port : { 0u, 1u }) {
            for (uint32_t time : { 400u, 3'000u, 20'000u }) {
                for (bool isReal : { false, true }) {
                    Guarded start;
                    start.share = share;
                    start.dice.seed(share + time + port);
                    const Guarded board = course<Guarded>(port, time, isReal, start);
                    const Board plain = course(port, time, isReal);
                    XCTAssertEqual(board.faults, 0u, @"%u %u %u", share, port, time);
                    XCTAssertFalse(board.isArmed);
                    XCTAssertLessThanOrEqual(board.longest, 2u);
                    XCTAssertGreaterThan(board.stretches, 20u);
                    XCTAssertEqual(board.refused > 0, share > 0);
                    XCTAssertTrue(board.told == plain.told, @"%u %u %u: %zu and %zu", share, port, time, board.told.size(), plain.told.size());
                    for (size_t i = 0; i < board.when.size() && i < plain.when.size(); i++) {           // later by some rounds at the most
                        XCTAssertLessThan(board.when[i], plain.when[i] + 1'500, @"%u %u %u", share, port, time);
                    }
                }
            }
        }
    }
}

/// Somebody has the watchdog all the time, for half a minute, and a monitor is pulled and comes back in it: nothing is read, nobody asks the firmware for nothing, and nothing wrong is told. Afterwards all is as it is
- (void)testAProgramThatNeverLetsGo
{
    for (uint32_t time : { 3'000u, 60'000u }) {
        Guarded start;
        start.hogs = 500;
        start.hogsUntil = 30'500;
        const Guarded board = course<Guarded>(0, time, true, start);
        const Guarded free = course<Guarded>(0, time, true, Guarded());
        XCTAssertEqual(board.faults, 0u);
        XCTAssertLessThanOrEqual(board.questions, free.questions + 12);
        if (time < 30'000) {
            XCTAssertTrue(board.told.empty() || (board.told.size() == 1 && board.told[0].event == Event::gap), @"%zu", board.told.size());
        } else {
            XCTAssertTrue(board.told == free.told, @"%zu and %zu", board.told.size(), free.told.size());
            XCTAssertGreaterThan(board.when.empty() ? 0ull : board.when[0], 30'500ull);
        }
    }
}

- (void)testWhatIsAskedFor
{
    PlugPull pull;
    XCTAssertFalse(pull.pull(2, 1'000, 5));
    XCTAssertFalse(pull.pull(0, 0, 5));
    XCTAssertFalse(pull.pull(0, PlugPull::kMost + 1, 5));
    XCTAssertEqual(pull.reads(PlugPlace::lines, 0x40), 0x40u);
    XCTAssertTrue(pull.pull(1, 1'000, 5));
    XCTAssertEqual(pull.reads(PlugPlace::lines, 0x40), 0x40u | plugWent(1));
    XCTAssertEqual(pull.reads(PlugPlace::plugged0, 0xf1), 0xf1u);
    XCTAssertEqual(pull.reads(PlugPlace::plugged1, 0xf1), 0xf0u);
    XCTAssertEqual(pull.reads(PlugPlace::unit1, 0xf1), 0xf1u);
    XCTAssertEqual(pull.acknowledges(plugWent(1) | plugCame(0), plugCame(0)), plugCame(0));
    XCTAssertEqual(pull.reads(PlugPlace::lines, 0), 0u);
    XCTAssertTrue(pull.pull(1, 2'000, 500));                    // longer: no second line, and one end
    XCTAssertTrue(pull.pull(1, 100, 600));                      // shorter: nothing
    XCTAssertEqual(pull.reads(PlugPlace::lines, 0), 0u);
    pull.passes(2'499);
    XCTAssertTrue(pull.isOut(1));
    pull.passes(2'500);
    XCTAssertFalse(pull.isOut(1));
    XCTAssertEqual(pull.reads(PlugPlace::lines, 0), plugCame(1));
}

@end
