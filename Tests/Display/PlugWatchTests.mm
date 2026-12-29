//
//  PlugWatchTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs PlugWatch.hpp on the Mac: the courses that were recorded or are to be expected, and random ones against a second, slow way to say the same from the whole list of looks.
//

#import <XCTest/XCTest.h>
#include <random>
#include <vector>
#include "../../BroadcomBCM2712Display/PlugWatch.hpp"

using namespace Display;
using Seen = PlugWatch::Seen;
using Event = PlugWatch::Event;

namespace {

struct Look { uint64_t at; Seen seen; bool hasGone; };

/// A port that is looked at every 50 ms
struct Port {
    PlugWatch watch;
    uint64_t now = 0;
    std::vector<std::pair<uint64_t, Event>> events;
    explicit Port(bool isIn) : watch(isIn) {}
    void look(Seen seen, bool hasGone = false)
    {
        if (const Event event = watch.look(now, seen, hasGone); event != Event::none) { events.push_back({ now, event }); }
        now += 50;
    }
    void stays(Seen seen, uint64_t milliseconds) { for (uint64_t end = now + milliseconds; now < end;) { look(seen); } }
};

} // namespace

@interface PlugWatchTests : XCTestCase
@end

@implementation PlugWatchTests

- (void)testNothingHappensWhileNobodyPulls
{
    for (bool isIn : { false, true }) {
        Port port(isIn);
        port.stays(isIn ? Seen::in : Seen::out, 60'000);
        XCTAssertTrue(port.events.empty() && port.watch.isIn() == isIn && port.watch.isQuiet());
    }
}

- (void)testOutAfterASecondAndInAfterAFifth
{
    Port port(true);
    port.stays(Seen::in, 500);
    port.look(Seen::out, true);
    XCTAssertFalse(port.watch.isQuiet());
    port.stays(Seen::out, 900);
    XCTAssertTrue(port.events.empty() && port.watch.isIn());
    port.stays(Seen::out, 5'000);
    XCTAssertTrue(port.events.size() == 1 && port.events[0] == std::make_pair(uint64_t { 1'500 }, Event::went) && !port.watch.isIn() && port.watch.isQuiet());
    const uint64_t in = port.now;
    port.look(Seen::in);
    XCTAssertFalse(port.watch.isQuiet());
    port.stays(Seen::in, 3'000);
    XCTAssertTrue(port.events.size() == 2 && port.events[1] == std::make_pair(in + 200, Event::came) && port.watch.isIn() && port.watch.isQuiet());
}

- (void)testAMonitorThatDropsItsLineBySelfIsAGap
{
    Port port(true);
    port.stays(Seen::in, 500);
    port.look(Seen::out, true);
    port.stays(Seen::out, 550);
    port.stays(Seen::in, 3'000);
    XCTAssertTrue(port.events.size() == 1 && port.events[0] == std::make_pair(uint64_t { 1'300 }, Event::gap) && port.watch.lasted() == 600 && port.watch.isIn() && port.watch.isQuiet());
}

- (void)testAPullBetweenTwoLooksIsToldByItsLineAlone
{
    Port port(true);
    port.stays(Seen::in, 500);
    port.look(Seen::in, true);
    XCTAssertFalse(port.watch.isQuiet());
    port.stays(Seen::in, 3'000);
    XCTAssertTrue(port.events.size() == 1 && port.events[0] == std::make_pair(uint64_t { 700 }, Event::gap) && port.watch.lasted() == 0);
    port.look(Seen::in, true);                                  // twice in 200 ms: one gap, 200 ms after the last
    port.look(Seen::in);
    const uint64_t second = port.now;
    port.look(Seen::in, true);
    port.stays(Seen::in, 3'000);
    XCTAssertTrue(port.events.size() == 2 && port.events[1] == std::make_pair(second + 200, Event::gap));
}

- (void)testAPullWithoutItsLine
{
    for (uint64_t out : { 600, 1'500 }) {                       // the line may have been taken away by somebody else
        Port port(true);
        port.stays(Seen::in, 500);
        port.stays(Seen::out, out);
        port.stays(Seen::in, 1'000);
        XCTAssertTrue(port.events[0].second == (out < 1'000 ? Event::gap : Event::went) && port.events.size() == (out < 1'000 ? 1 : 2) && port.watch.isIn());
    }
}

- (void)testAContactThatBounces
{
    Port port(true);
    port.stays(Seen::in, 500);
    const uint64_t out = port.now;
    for (int i = 0; i < 8; i++) { port.look(Seen::out, true); port.look(Seen::in); port.look(Seen::in); }           // never 200 ms in, for 1.2 s: it goes at the first look after a second that says so
    XCTAssertTrue(port.events.size() == 1 && port.events[0].second == Event::went && port.events[0].first >= out + 1'000 && port.events[0].first <= out + 1'150);
    port.stays(Seen::out, 500);
    for (int i = 0; i < 5; i++) { port.look(Seen::in); port.look(Seen::out, true); }
    XCTAssertTrue(port.events.size() == 1);
    const uint64_t in = port.now;
    port.stays(Seen::in, 1'000);
    XCTAssertTrue(port.events.size() == 2 && port.events[1] == std::make_pair(in + 200, Event::came));
}

- (void)testAPortThatCannotBeAskedSaysNothing
{
    for (uint64_t blind : { 500, 900 }) {                       // for a short time: the time runs on, and the next look that can tell decides
        Port port(true);
        port.look(Seen::out, true);
        port.stays(Seen::nothing, blind);
        XCTAssertTrue(port.events.empty() && port.watch.isIn());
        port.stays(Seen::out, 1'000);
        XCTAssertTrue(port.events.size() == 1 && port.events[0] == std::make_pair(uint64_t { 1'000 }, Event::went));
    }
    {                                                           // for long: out has to be seen for a second again
        Port port(true);
        port.look(Seen::out, true);
        port.stays(Seen::nothing, 5'000);
        const uint64_t again = port.now;
        port.stays(Seen::out, 3'000);
        XCTAssertTrue(port.events.size() == 1 && port.events[0] == std::make_pair(again + 1'000, Event::went));
    }
    {                                                           // and in for a fifth; that it was out before is not forgotten
        Port port(true);
        port.look(Seen::out, true);
        port.stays(Seen::nothing, 5'000);
        const uint64_t again = port.now;
        port.stays(Seen::in, 3'000);
        XCTAssertTrue(port.events.size() == 1 && port.events[0] == std::make_pair(again + 200, Event::gap));
    }
    {                                                           // a line that comes meanwhile is kept
        Port port(true);
        port.look(Seen::in);
        port.look(Seen::nothing, true);
        port.look(Seen::nothing);
        port.stays(Seen::in, 1'000);
        XCTAssertTrue(port.events.size() == 1 && port.events[0] == std::make_pair(uint64_t { 350 }, Event::gap));
    }
    Port port(false);                                           // nobody has asked it for a minute, and it was empty: no gap
    port.look(Seen::out);
    port.stays(Seen::nothing, 60'000);
    port.stays(Seen::out, 3'000);
    XCTAssertTrue(port.events.empty() && port.watch.isQuiet());
}

- (void)testAnEmptyPortHearsNothingOfLines
{
    Port port(false);
    port.look(Seen::out, true);
    port.stays(Seen::out, 5'000);
    XCTAssertTrue(port.events.empty() && port.watch.isQuiet());
    port.stays(Seen::in, 100);                                  // too short
    port.stays(Seen::out, 5'000);
    XCTAssertTrue(port.events.empty() && port.watch.isQuiet() && !port.watch.isIn());
}

/// What must hold for any course, told from the list of looks alone
- (void)testRandomCourses
{
    std::mt19937 dice(20261226);
    uint32_t went = 0, came = 0, gaps = 0;
    for (int course = 0; course < 20'000; course++) {
        const bool begins = dice() % 2;
        PlugWatch watch(begins);
        std::vector<Look> looks;
        uint64_t now = dice() % 1'000;
        Seen seen = begins ? Seen::in : Seen::out;
        bool isIn = begins, isTold = true;                      // whether each pull of a monitor that macOS knows has been answered for
        for (int i = 0; i < 200; i++) {
            const bool wasOut = seen == Seen::out;
            if (dice() % 6 == 0) { seen = static_cast<Seen>(dice() % 3); }
            const bool hasGone = seen == Seen::out && !wasOut ? true : dice() % 40 == 0;
            looks.push_back({ now, seen, hasGone });
            const Event event = watch.look(now, seen, hasGone);
            isTold = isTold && !(isIn && (hasGone || seen == Seen::out));
            // since when all looks that told something have said the same, without a pause of more than a second between two of them, and without a line in between
            uint64_t since = now, last = now;
            bool sawOut = false;
            for (size_t n = looks.size(); n-- > 0 && now - looks[n].at <= PlugWatch::kGone + PlugWatch::kBlind;) {
                if (looks[n].seen == Seen::nothing) { continue; }
                if (last - looks[n].at > PlugWatch::kBlind) { break; }
                if (looks[n].seen != seen) { break; }
                since = last = looks[n].at;
                if (seen == Seen::in && looks[n].hasGone) { break; }
            }
            for (const Look &one : looks) { sawOut = sawOut || one.seen == Seen::out || one.hasGone; }
            switch (event) {
            case Event::none:
                XCTAssertFalse(seen == Seen::out && isIn && now - since >= PlugWatch::kGone);                      // a second without one, and nobody was told
                break;
            case Event::went:
                XCTAssertTrue(seen == Seen::out && isIn);
                isIn = false, isTold = true, went++;
                break;
            case Event::came:
                XCTAssertTrue(seen == Seen::in && !isIn && now - since >= PlugWatch::kThere);
                isIn = true, isTold = true, came++;
                break;
            case Event::gap:
                XCTAssertTrue(seen == Seen::in && isIn && now - since >= PlugWatch::kThere && sawOut && !isTold && watch.lasted() <= now);
                isTold = true, gaps++;
                break;
            }
            XCTAssertTrue(watch.isIn() == isIn);
            if (watch.isQuiet() && seen != Seen::nothing) { XCTAssertTrue(isTold && (seen == Seen::in) == isIn); }
            now += dice() % 50 == 0 ? dice() % 3'000 : 20 + dice() % 130;
        }
    }
    XCTAssertTrue(went > 5'000 && came > 5'000 && gaps > 5'000);
}

@end
