//
//  PlugRoundsTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs PlugRounds.hpp on the Mac against a board that exists only here. It keeps the lines as the Pi's block does, takes its time for each question to the firmware, and a read that a Pi would not survive is a
//  fault: a port without its clock, one that is off or held, and any port less than 300 ms after a line.
//

#import <XCTest/XCTest.h>
#include <random>
#include <vector>
#include "../../BroadcomBCM2712Display/PlugRounds.hpp"

using namespace Display;
using Event = PlugWatch::Event;

namespace {

struct Told { uint32_t port; Event event; bool operator==(const Told &) const = default; };

struct World {
    uint64_t now = 0, lastLine = 0;                             // milliseconds
    uint32_t came = 0, stuck = 0, perClock = 11, unanswered = 0, unanswersFrom = 0;       // from that question on the next ones that are left without an answer
    bool isIn[2] = { true, true }, isFed[2] = { true, true }, isHeld[2] = {}, runs = true, hasLine = false;
    uint32_t faults = 0, portReads[2] = {}, questions = 0, acknowledges = 0, foreign = 0, maybe[2] = {};
    bool gone = false;
    bool takesTime = false;                                     // an acknowledge does what it should a moment later
    uint32_t late = 0, chatters = 0, offs = 0;                            // an edge every so many milliseconds; how often lines at an off port were told
    uint32_t looks = 0, pullsAtClock = 0;                       // the second: a cable is pulled while the firmware is asked, so many questions from now
    std::vector<Told> told;
    std::vector<uint32_t> lasted;

    void line(uint32_t bit) { came |= bit; lastLine = now; hasLine = true; }
    void pull(uint32_t port) { isIn[port] = false; line(plugWent(port)); }
    void plug(uint32_t port) { isIn[port] = true; line(plugCame(port)); }

    void passes(uint32_t milliseconds)
    {
        for (uint32_t i = 0; i < milliseconds; i++) { now++; if (chatters != 0 && now % chatters == 0) { line((now / chatters) % 2 != 0 ? plugCame(0) : plugWent(0)); } }
    }
    bool clock(uint32_t, uint32_t &hertz)
    {
        passes(perClock), questions++;
        if (pullsAtClock != 0 && --pullsAtClock == 0) { pull(0); }
        if (unanswered != 0 && questions >= unanswersFrom) { unanswered--; return false; }
        hertz = runs ? 648'000'000 : 0;
        return true;
    }
    uint32_t read(PlugPlace place)
    {
        switch (place) {
        case PlugPlace::lines: looks++; return came | 1;                 // another's line stands there all the time
        case PlugPlace::linesOff: return 0;
        case PlugPlace::hold: faults += !runs; return (isHeld[0] ? 8 : 0) | (isHeld[1] ? 16 : 0) | 7;
        case PlugPlace::unit0: case PlugPlace::unit1: faults += !runs; return isFed[place == PlugPlace::unit1] ? 0x877f0437 : 0x077f0437;
        case PlugPlace::plugged0: case PlugPlace::plugged1: break;
        }
        const uint32_t port = place == PlugPlace::plugged1;
        portReads[port]++;
        faults += !runs || !isFed[port] || isHeld[port] || (hasLine && stuck == 0 && (now - lastLine < 200 || (came & kPlugLines) != 0));      // 300 from the round that saw it
        return isIn[port] ? 0xffffff01 : 0xffffff00;
    }
    void wait(uint32_t milliseconds) { passes(milliseconds); came &= ~(milliseconds != 0 ? late : 0), late = milliseconds != 0 ? 0 : late; }
    void acknowledge(uint32_t lines) { acknowledges++; foreign |= lines & ~kPlugLines; if (takesTime) { late = lines; } else { came &= ~lines | stuck; } }
    void tell(uint32_t port, Event event, uint32_t gap) { told.push_back({ port, event }); lasted.push_back(gap); }
    void atOff(uint32_t port, bool hasCome, bool isGone) { maybe[port] += hasCome, offs++, gone = isGone; }
};
using Rounds = PlugRounds<World>;

void go(World &world, Rounds &rounds, uint64_t milliseconds)
{
    for (const uint64_t end = world.now + milliseconds; world.now < end;) { world.passes(rounds.round(world.now)); }
}

} // namespace

@interface PlugRoundsTests : XCTestCase
@end

@implementation PlugRoundsTests

- (void)testQuietPortsCostLittle
{
    World world;
    Rounds rounds(world);
    XCTAssertTrue(rounds.begin());
    const uint32_t questions = world.questions;
    go(world, rounds, 60'000);
    XCTAssertTrue(world.told.empty() && world.faults == 0 && world.acknowledges == 0 && rounds.isIn(0) && rounds.isIn(1));
    XCTAssertLessThanOrEqual(world.questions - questions, 31u * 6);
    XCTAssertGreaterThanOrEqual(world.questions - questions, 25u * 6);
    XCTAssertLessThanOrEqual(world.looks, 400u);
}

/// A port that the firmware has on without a monitor: asked once, and then switched off
- (void)testAPortsLastWord
{
    using Seen = PlugWatch::Seen;
    enum Case { kIn, kOut, kOff, kHeld, kNoClock, kMoves, kNoAnswer, kCases };
    for (uint32_t which = 0; which < kCases; which++) for (uint32_t port = 0; port < 2; port++) {
        World world;
        world.isIn[port] = which != kOut, world.isFed[port] = which != kOff, world.isHeld[port] = which == kHeld, world.runs = which != kNoClock, world.came = plugCame(port);
        Rounds rounds(world);
        XCTAssertEqual(rounds.begin(1u << (1 - port), 1u << port), which != kNoClock);
        XCTAssertTrue(!rounds.isIn(port) && rounds.isIn(1 - port) && world.portReads[port] == 0, @"%u", which);
        if (which == kMoves) { world.line(plugWent(port)); }
        world.unanswered = which == kNoAnswer ? 1 : 0;
        Seen said = Seen::in;
        XCTAssertEqual(rounds.askLast(port, said), which != kNoAnswer);
        XCTAssertTrue(said == (which == kIn ? Seen::in : which == kOut ? Seen::out : Seen::nothing), @"%u: %u", which, static_cast<uint32_t>(said));
        XCTAssertTrue(world.portReads[port] == (which == kIn || which == kOut) && world.portReads[1 - port] == 0 && world.faults == 0, @"%u", which);
    }
}

/// Whenever somebody comes: either the port's last word says so, or his line is told
- (void)testAMonitorThatComesAroundTheLastWord
{
    for (uint32_t when = 0; when < 5; when++) {
        World world;
        world.perClock = 1, world.isIn[1] = false;
        const auto comes = [&](uint32_t now) { if (now == when) { world.plug(1); } };
        Rounds rounds(world);
        comes(0), rounds.begin(1, 2), comes(1);
        PlugWatch::Seen said = PlugWatch::Seen::nothing;
        XCTAssertTrue(rounds.askLast(1, said));
        comes(2), world.isFed[1] = false, comes(3);
        go(world, rounds, 5'000);
        XCTAssertEqual(said == PlugWatch::Seen::in, when == 0, @"%u", when);
        XCTAssertEqual(world.maybe[1], when > 0 && when < 4 ? 1u : 0u, @"%u", when);
    }
}

- (void)testACableThatMovesWhileTheFirmwareIsAsked
{
    for (uint32_t question = 1; question <= 6; question++) {
        World world;
        world.perClock = 1;
        Rounds rounds(world);
        rounds.begin();
        world.pullsAtClock = question;
        go(world, rounds, 5'000);
        XCTAssertTrue(world.faults == 0 && world.told == (std::vector<Told> { { 0, Event::went } }), @"%u: %u", question, world.faults);
    }
}

- (void)testALineThatComesAgainAtOnceNowAndThen
{
    World world;
    Rounds rounds(world);
    rounds.begin();
    for (int i = 0; i < 10; i++) {
        world.pull(1), go(world, rounds, 40);
        world.pull(1), go(world, rounds, 40);
        world.plug(1), go(world, rounds, 5'000);
    }
    XCTAssertTrue(!rounds.isDeaf() && world.told.size() == 10 && world.faults == 0);
}

- (void)testOutAndInAtEachPort
{
    for (uint32_t port : { 0u, 1u }) {
        World world;
        Rounds rounds(world);
        rounds.begin();
        go(world, rounds, 5'000);
        const uint64_t pulled = world.now;
        world.pull(port);
        while (world.told.empty() && world.now < pulled + 5'000) { go(world, rounds, 1); }
        XCTAssertTrue(world.told == (std::vector<Told> { { port, Event::went } }) && world.now - pulled >= 1'000 && world.now - pulled < 1'900, @"after %llu ms", world.now - pulled);
        go(world, rounds, 10'000);
        const uint64_t plugged = world.now;
        world.plug(port);
        while (world.told.size() == 1 && world.now < plugged + 5'000) { go(world, rounds, 1); }
        XCTAssertTrue(world.told.back() == (Told { port, Event::came }) && world.now - plugged >= 200 && world.now - plugged < 1'000, @"after %llu ms", world.now - plugged);
        go(world, rounds, 10'000);
        XCTAssertTrue(world.told.size() == 2 && world.faults == 0 && world.foreign == 0 && rounds.isIn(0) && rounds.isIn(1) && !rounds.isDeaf());
    }
}

- (void)testAGapIsTold
{
    World world;
    Rounds rounds(world);
    rounds.begin();
    go(world, rounds, 5'000);
    world.pull(1);
    go(world, rounds, 600);
    world.plug(1);
    go(world, rounds, 10'000);
    XCTAssertTrue(world.told == (std::vector<Told> { { 1, Event::gap } }) && world.faults == 0);
    world.pull(0), world.plug(0);                               // both between two looks
    go(world, rounds, 10'000);
    XCTAssertTrue(world.told.size() == 2 && world.told.back() == (Told { 0, Event::gap }) && world.faults == 0);
}

- (void)testWithoutLinesTheTwoSecondsFindIt
{
    World world;
    Rounds rounds(world);
    rounds.begin();
    go(world, rounds, 5'000);
    world.isIn[0] = false;
    go(world, rounds, 3'700);
    XCTAssertTrue(world.told == (std::vector<Told> { { 0, Event::went } }));
    world.isIn[0] = true;
    go(world, rounds, 2'800);
    XCTAssertTrue(world.told.size() == 2 && world.told.back() == (Told { 0, Event::came }) && world.faults == 0);
}

- (void)testLinesThatStayAreLeftAlone
{
    World world;
    world.stuck = kPlugLines;
    Rounds rounds(world);
    rounds.begin();
    go(world, rounds, 5'000);
    world.pull(0);
    go(world, rounds, 5'000);
    XCTAssertTrue(rounds.isDeaf() && world.told == (std::vector<Told> { { 0, Event::went } }) && world.acknowledges == Rounds::kMostVain, @"%u", world.acknowledges);
    world.plug(0);
    go(world, rounds, 5'000);
    XCTAssertTrue(world.told.size() == 2 && world.told.back() == (Told { 0, Event::came }) && world.acknowledges == Rounds::kMostVain && world.faults == 0);
}

- (void)testAContactThatChattersIsNoLineThatStays
{
    for (uint32_t every : { 5u, 10u, 20u, 30u, 45u }) {
        for (uint32_t phase = 0; phase < every; phase += 3) {
            World world;
            Rounds rounds(world);
            rounds.begin(), go(world, rounds, 3'000 + phase);
            world.chatters = every, go(world, rounds, 3'000), world.chatters = 0;
            world.isIn[0] = false, world.line(plugWent(0)), go(world, rounds, 5'000);
            XCTAssertTrue(!rounds.isDeaf() && world.told.back() == (Told { 0, Event::went }), @"every %u ms", every);
        }
    }
}

- (void)testAnAcknowledgeMayTakeAMoment
{
    World world;
    world.takesTime = true;
    Rounds rounds(world);
    rounds.begin(), world.wait(1), go(world, rounds, 3'000);
    for (uint32_t i = 0; i < 3 * Rounds::kMostVain; i++) { world.line(plugWent(0)), rounds.round(world.now += 10); }
    XCTAssertFalse(rounds.isDeaf());
}

- (void)testWhoeverWaitsForAWordGetsItSoon
{
    World world;
    Rounds rounds(world);
    rounds.begin(), go(world, rounds, 5'000);
    uint32_t fresh = 0;
    for (uint32_t i = 0; i < 20; i++) {
        XCTAssertTrue(rounds.round(world.now, true) == Rounds::kBusy);
        fresh += rounds.look(0).isFresh, world.passes(Rounds::kBusy);
    }
    XCTAssertEqual(fresh, 20u);
}

- (void)testTheLastOfTwoLinesCountsAtAPortThatIsOff
{
    for (bool isTouch : { true, false }) {
        World world;
        world.isFed[0] = false, world.isIn[0] = !isTouch;
        Rounds rounds(world);
        rounds.begin(), go(world, rounds, 3'000);
        world.line(isTouch ? plugCame(0) : plugWent(0)), go(world, rounds, 260), world.line(isTouch ? plugWent(0) : plugCame(0)), go(world, rounds, 3'000);
        XCTAssertTrue(world.maybe[0] == 1 && world.offs == 1 && world.gone == isTouch);
    }
    World world;                                                // both in one look: nobody knows
    world.isFed[0] = false;
    Rounds rounds(world);
    rounds.begin(), go(world, rounds, 3'000), world.line(plugCame(0)), world.line(plugWent(0)), go(world, rounds, 3'000);
    XCTAssertTrue(world.maybe[0] == 1 && world.offs == 1 && !world.gone);
    go(world, rounds, 3'000), world.line(plugWent(0)), go(world, rounds, 3'000);
    XCTAssertTrue(world.maybe[0] == 1 && world.offs == 2 && world.gone);
}

- (void)testAPortThatIsDarkAtTheBeginning
{
    for (uint32_t pulled : { 0u, 100u, 300u, 1'000u }) {
        World world;
        world.isFed[0] = false, world.isIn[0] = pulled != 0;
        Rounds rounds(world);
        rounds.begin(1), go(world, rounds, 400), world.isFed[0] = true, go(world, rounds, pulled);
        if (pulled != 0) { world.pull(0); }
        go(world, rounds, 5'000);
        XCTAssertTrue(world.told == (std::vector<Told> { { 0, Event::went } }), @"%u", pulled);
    }
    World world;                                                // nobody knows of port 1
    world.isFed[1] = false, world.isIn[1] = false;
    Rounds rounds(world);
    rounds.begin(1), world.isFed[1] = true, go(world, rounds, 5'000);
    XCTAssertTrue(world.told.empty() && !rounds.isIn(1));
}

- (void)testInTheDarkNobodyIsAskedAllTheTime
{
    for (uint32_t after : { 0u, 100u, 500u, 700u, 900u, 3'000u }) {
        World world;
        Rounds rounds(world);
        rounds.begin(), go(world, rounds, 3'000), world.pull(0), go(world, rounds, after);
        world.isFed[0] = false, go(world, rounds, 1'000);
        const uint32_t questions = world.questions;
        go(world, rounds, 60'000);
        XCTAssertLessThanOrEqual(world.questions - questions, 200u, @"%u", after);
        world.isFed[0] = true, go(world, rounds, 5'000);
        XCTAssertTrue(world.told == (std::vector<Told> { { 0, Event::went } }), @"%u", after);
    }
}

- (void)testALineFromBeforeIsNoNews
{
    World world;
    world.came = kPlugLines;
    Rounds rounds(world);
    rounds.begin();
    XCTAssertTrue(world.came == 0 && world.acknowledges == 1);
    go(world, rounds, 10'000);
    XCTAssertTrue(world.told.empty() && world.faults == 0 && !rounds.isDeaf());
}

- (void)testWhatAPortSaid
{
    World world;
    Rounds rounds(world);
    rounds.begin(), go(world, rounds, 3'000);
    XCTAssertTrue(rounds.look(0).said == PlugWatch::Seen::in && !rounds.look(0).isFresh && !rounds.look(0).isThere);        // some rounds ago
    world.isHeld[0] = true, go(world, rounds, 3'000);
    XCTAssertTrue(rounds.look(0).said == PlugWatch::Seen::nothing && rounds.look(1).said == PlugWatch::Seen::in);
    world.isHeld[0] = false, world.isIn[0] = false, go(world, rounds, 3'000);
    XCTAssertTrue(rounds.look(0).said == PlugWatch::Seen::out);
    world.isIn[0] = true;
    uint32_t fresh = 0, there = 0;
    for (int i = 0; i < 200; i++) { world.now += rounds.round(world.now); fresh += rounds.look(0).isFresh; there += rounds.look(0).isThere; }
    XCTAssertTrue(fresh >= 5 && there >= 3 && there <= fresh - 1, @"%u %u", fresh, there);      // the first one is not enough
}

- (void)testAtTheBeginning
{
    for (uint32_t lost = 0; lost < 5; lost++) {                 // a port that is on has a monitor, also if the firmware leaves some questions without an answer
        World world;
        Rounds rounds(world);
        world.isFed[1] = false;
        world.unanswersFrom = 4, world.unanswered = lost, world.perClock = 0;
        XCTAssertTrue(rounds.begin() && rounds.isIn(0) && !rounds.isIn(1) && world.now == 20 * lost, @"%u: %llu ms", lost, world.now);
        world.perClock = 11;
        go(world, rounds, 5'000);
        XCTAssertTrue(world.told.empty() && world.faults == 0);
    }
    World world;                                                // on, and nothing there: it goes
    world.isIn[0] = false;
    Rounds rounds(world);
    rounds.begin();
    go(world, rounds, 3'500);
    XCTAssertTrue(world.told == (std::vector<Told> { { 0, Event::went } }) && !rounds.isIn(0) && rounds.isIn(1));
}

- (void)testAPortThatIsOffIsNotAsked
{
    for (bool isHeld : { false, true }) {
        World world;
        world.isIn[1] = false;
        (isHeld ? world.isHeld : world.isFed)[1] = isHeld;
        Rounds rounds(world);
        rounds.begin();
        go(world, rounds, 10'000);
        XCTAssertTrue(world.portReads[1] == 0 && world.portReads[0] != 0 && world.maybe[1] == 0);
        world.plug(1);
        go(world, rounds, 10'000);
        XCTAssertTrue(world.portReads[1] == 0 && world.maybe[1] == 1 && world.maybe[0] == 0 && world.told.empty() && !rounds.isIn(1) && world.faults == 0);
        world.isFed[1] = true, world.isHeld[1] = false;         // woken
        go(world, rounds, 3'000);
        XCTAssertTrue(world.told == (std::vector<Told> { { 1, Event::came } }) && rounds.isIn(1) && world.faults == 0);
    }
}

- (void)testWithoutClocksNothingIsAsked
{
    World world;
    world.runs = false;
    Rounds rounds(world);
    XCTAssertFalse(rounds.begin());
    world.pull(0);
    go(world, rounds, 10'000);
    XCTAssertTrue(world.faults == 0 && world.portReads[0] == 0 && world.told.empty() && world.acknowledges == 1);
}

- (void)testAnswersThatAreLostOnlyCostTime
{
    World world;
    Rounds rounds(world);
    rounds.begin();
    go(world, rounds, 5'000);
    world.pull(0);
    for (int i = 0; i < 4; i++) { world.unanswered = 1; go(world, rounds, 100); }
    go(world, rounds, 3'000);
    XCTAssertTrue(world.told == (std::vector<Told> { { 0, Event::went } }) && world.faults == 0);
    world.plug(0);
    for (int i = 0; i < 8; i++) { world.unanswered = 1; go(world, rounds, 60); }
    go(world, rounds, 3'000);
    XCTAssertTrue(world.told.size() == 2 && world.maybe[0] == 0 && world.faults == 0, @"a port that is on is no port that cannot be asked");
}

- (void)testRandomCourses
{
    std::mt19937 dice(712);
    uint64_t events = 0;
    for (int course = 0; course < 3'000; course++) {
        World world;
        world.isIn[0] = dice() % 4 != 0, world.isIn[1] = dice() % 4 != 0;
        world.perClock = dice() % 3 == 0 ? 0 : 11;
        Rounds rounds(world);
        rounds.begin();
        for (int i = 0; i < 60; i++) {
            const uint32_t port = dice() % 2, what = dice() % 12;
            if (what < 8) {
                if (world.isIn[port]) { world.pull(port); } else { world.plug(port); }
            } else if (what == 8) {
                world.isFed[port] = !world.isFed[port];
            } else if (what == 9) {
                world.isHeld[port] = !world.isHeld[port];
            } else if (what == 10) {
                world.unanswered = dice() % 4;
            } else {
                world.pullsAtClock = 1 + dice() % 6;
            }
            go(world, rounds, dice() % 3 == 0 ? dice() % 4'000 : dice() % 400);
        }
        world.isFed[0] = world.isFed[1] = true, world.isHeld[0] = world.isHeld[1] = false, world.unanswered = 0;
        go(world, rounds, 6'000);
        XCTAssertTrue(world.faults == 0 && world.foreign == 0 && !rounds.isDeaf(), @"course %d", course);
        XCTAssertTrue(rounds.isIn(0) == world.isIn[0] && rounds.isIn(1) == world.isIn[1], @"course %d: in the end each is known as it is", course);
        for (uint32_t port : { 0u, 1u }) {                      // gone and come in turn; a gap only between the two
            bool isKnown = false, isIn = false;
            for (const Told &one : world.told) {
                if (one.port != port) { continue; }
                const bool wasIn = one.event != Event::came;
                XCTAssertTrue(!isKnown || isIn == wasIn);
                isKnown = true, isIn = one.event != Event::went;
            }
        }
        events += world.told.size();
    }
    XCTAssertTrue(events > 20'000, @"%llu", events);
}

@end
