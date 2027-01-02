//
//  HotPlugTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs HotPlug.hpp and PlugRounds.hpp together on the Mac, with a cable, monitors, a port and a macOS that exist only here. The port goes off when macOS hears that the monitor has gone or wants the dark, and on
//  when one comes; a port that is off cannot be asked. What counts in the end is one thing: when nobody has touched anything for a while, macOS knows what is so.
//

#import <XCTest/XCTest.h>
#include <random>
#include "../../BroadcomBCM2712Display/HotPlug.hpp"
#include "../../BroadcomBCM2712Display/PlugRounds.hpp"

using namespace Display;
using Event = PlugWatch::Event;
using Seen = PlugWatch::Seen;

namespace {

struct World;
using Hot = HotPlug<World>;
using Rounds = PlugRounds<World>;

struct World {
    uint64_t now = 0;                                           // milliseconds
    uint32_t came = 0, cable = 1, monitor = 1, known = 1, read_ = 0, faults = 0;       // cable: a monitor's number, or 0; monitor: what macOS is told of, or 0; known: whose EDID the port has; read_: read last
    uint32_t unplugs = 0, plugs = 0, others = 0, readings = 0, guesses = 0, mute = 0;  // the last: so many readings without an answer from now on
    uint32_t busy = 0;                                          // and so many that cannot be made, as somebody else has the watchdog
    bool isLit = true, wantsDark = false, isDeaf = false, liesOut = false, isMuteForEver = false, says = false;
    uint64_t lights = 0;                                        // when the port is to be lit, 0: not
    Hot *hot = nullptr;

    void pull() { if (cable != 0) { cable = 0; came |= isDeaf ? 0 : plugWent(0); } }
    void plugIn(uint32_t which) { if (cable == 0) { cable = which; came |= isDeaf ? 0 : plugCame(0); } }
    void dark(bool is) { wantsDark = is; if (is) { isLit = false; lights = 0; } else if (monitor != 0) { lights = now + 40; } }
    void tick() { if (lights != 0 && now >= lights) { lights = 0; isLit = monitor != 0 && !wantsDark; } }

    // For PlugRounds. HDMI 1 is off and empty
    bool clock(uint32_t, uint32_t &hertz) { now += 11; tick(); hertz = 648'000'000; return true; }
    uint32_t read(PlugPlace place)
    {
        switch (place) {
        case PlugPlace::lines: return came | (isDeaf ? kPlugLines : 0);
        case PlugPlace::linesOff: return 0;
        case PlugPlace::hold: return (isLit ? 0 : 8) | 16;
        case PlugPlace::unit0: return isLit ? 1u << 31 : 0;
        case PlugPlace::unit1: return 0;
        case PlugPlace::plugged0: faults += !isLit; return cable != 0 && !liesOut;
        case PlugPlace::plugged1: faults++; return 0;
        }
        return 0;
    }
    void wait(uint32_t milliseconds) { now += milliseconds; tick(); }
    void acknowledge(uint32_t lines) { came &= ~lines; }
    void tell(uint32_t port, Event event, uint32_t) { if (port == 0) { hot->event(now, event); } }
    void atOff(uint32_t port, bool hasCome, bool hasGone) { if (port == 0) { hot->line(now, hasCome, hasGone); } }

    // For HotPlug
    Hot::Reading readEDID()
    {
        readings++, now += 90, tick();
        if (busy != 0 && busy-- != 0) { return Hot::Reading::unclear; }
        if (cable == 0 || isMuteForEver || (mute != 0 && mute-- != 0)) { return Hot::Reading::nobody; }
        read_ = cable;
        return read_ == known ? Hot::Reading::same : Hot::Reading::other;
    }
    void unplug() { faults += monitor == 0; monitor = 0; unplugs++; isLit = false; lights = 0; }
    bool saysMore() { return says; }
    void plug(bool isAsRead)
    {
        if (isAsRead) { faults += read_ == 0; others += read_ != known; known = read_; } else { guesses++; }
        plugs++, monitor = known != 0 ? known : 9;               // 9: nobody knows who, and the port shows the firmware's mode
        if (!wantsDark) { isLit = false; lights = now + 1'100; }
    }
};

struct Table {
    World world;
    Rounds rounds { world };
    Hot hot { world, true };
    bool isMute = false;                                        // macOS wants a picture, and the monitor takes no word of the fast mode: the port stays dark
    Table() { world.hot = &hot; rounds.begin(1); }
    struct Empty { uint32_t cable, lines; Seen said; };         // whoever came after the firmware had looked, what stands in the lines, and the port's last word
    explicit Table(Empty with)
    {
        world.hot = &hot, world.cable = with.cable, world.came = with.lines, world.monitor = world.known = 0, world.isLit = false;
        rounds.begin(0), hot.beginsOut(world.now, with.said);
    }
    void go(uint64_t milliseconds)
    {
        for (const uint64_t end = world.now + milliseconds; world.now < end;) {
            const uint32_t wait = rounds.round(world.now, hot.isDoubted());
            hot.step(world.now, rounds.look(0), rounds.isDeaf(), false, true, isMute && !world.isLit);
            world.wait(hot.isBusy() && wait > Rounds::kBusy ? Rounds::kBusy : wait);
        }
    }
    bool isTrue() const { return world.monitor == world.cable && hot.isIn() == (world.cable != 0) && world.faults == 0 && (world.monitor == 0 || world.isLit != world.wantsDark); }
};

} // namespace

@interface HotPlugTests : XCTestCase
@end

@implementation HotPlugTests

- (void)testOutAndInAgain
{
    Table t;
    for (uint32_t i = 0; i < 5; i++) {
        t.world.pull();
        t.go(900);
        XCTAssertEqual(t.world.unplugs, i);                     // not yet
        t.go(1'600);
        XCTAssertTrue(t.isTrue() && t.world.unplugs == i + 1 && !t.world.isLit);
        t.go(20'000);
        const uint32_t readings = t.world.readings;
        t.world.plugIn(1);
        t.go(2'500);
        XCTAssertTrue(t.isTrue() && t.world.plugs == i + 1 && t.world.others == 0);
        t.go(20'000);
        XCTAssertTrue(t.isTrue() && t.world.plugs == i + 1 && t.world.readings == readings + 2);     // once more when it is confirmed
    }
}

/// After a dark the port waits for a monitor that says nothing of the fast mode, and is off
- (void)testAMuteMonitorIsAskedWhoItIs
{
    const auto darkAndMute = [](Table &t) { t.go(10'000), t.world.dark(true), t.go(3'000); };
    const auto wakes = [](Table &t) { t.world.wantsDark = false, t.isMute = true; };      // and is not lit
    {
        Table t; darkAndMute(t); t.world.pull(); t.go(2'000); XCTAssertEqual(t.world.unplugs, 0u, @"in the dark nothing is decided"); wakes(t);     // pulled
        t.go(4'000); XCTAssertEqual(t.world.unplugs, 0u); t.go(3'000);
        XCTAssertTrue(t.world.unplugs == 1 && t.world.monitor == 0 && !t.hot.isIn() && t.world.faults == 0); const uint32_t readings = t.world.readings;
        t.go(600'000); XCTAssertEqual(t.world.readings, readings, @"nobody is there, and is asked"); t.isMute = false, t.world.plugIn(2), t.go(2'500); XCTAssertTrue(t.isTrue() && t.world.plugs == 1);
    }
    {
        Table t; darkAndMute(t); t.world.pull(); t.go(1'000); t.world.plugIn(2); t.go(1'000); wakes(t); t.go(1'500);       // changed
        XCTAssertTrue(t.world.plugs == 1 && t.world.monitor == 2 && t.world.unplugs == 0 && t.world.faults == 0);
    }
    {
        Table t; darkAndMute(t); wakes(t); t.go(300'000); t.world.pull(); t.go(1'500); t.world.plugIn(2); t.go(2'000);      // changed while it is waited for, after minutes: its line has it asked anew
        XCTAssertTrue(t.world.plugs == 1 && t.world.monitor == 2 && t.world.faults == 0);
    }
    for (const bool answers : { true, false }) {                // in standby: its EDID answers, or nothing does, and there was no line
        Table t; darkAndMute(t); t.world.isMuteForEver = !answers; const uint32_t before = t.world.readings; wakes(t); t.go(5'500); const uint32_t first = t.world.readings - before; t.go(600'000); const uint32_t all = t.world.readings - before;
        XCTAssertTrue(t.world.plugs == 0 && t.world.unplugs == 0 && t.hot.isIn() && t.world.faults == 0);
        XCTAssertTrue(first >= 5 && first <= 6 && all <= first + 5 + 600 / 64, @"%u, %u", first, all);
        t.world.isMuteForEver = false, t.isMute = false, t.world.lights = t.world.now, t.go(20'000); XCTAssertTrue(t.isTrue() && t.world.plugs == 0);       // it has woken
    }
    {
        Table t; darkAndMute(t); t.world.pull(); t.go(600); t.world.plugIn(1); t.world.isMuteForEver = true; wakes(t); t.go(120'000);      // its line has dropped for a moment, by itself
        XCTAssertTrue(t.world.plugs == 0 && t.world.unplugs == 0 && t.hot.isIn());
    }
    {
        Table t; darkAndMute(t); t.world.pull(); t.go(1'000); t.world.dark(false); t.world.cable = 1; t.go(1'000); t.world.came = 0; t.go(20'000); XCTAssertTrue(t.isTrue());      // "pulled out" is from before, and it was there since
        t.world.dark(true), t.go(3'000), t.world.isMuteForEver = true, wakes(t), t.go(120'000);
        XCTAssertTrue(t.world.unplugs == 0 && t.hot.isIn(), @"an old line counts");
    }
}

/// A few readings far apart are no proof, and one that could not be made is none at all
- (void)testAMuteMonitorIsNotGoneTooSoon
{
    {
        Table t; t.go(10'000), t.world.dark(true), t.go(3'000); t.world.pull(); t.go(600); t.world.cable = 1; t.go(400); t.world.wantsDark = false, t.isMute = true;      // in standby: its line stays down, and its EDID answers
        t.go(40'000); XCTAssertEqual(t.world.unplugs, 0u); const uint32_t before = t.world.readings;
        t.world.isMuteForEver = true; while (t.world.readings < before + 5) { t.go(1'000); XCTAssertEqual(t.world.unplugs, 0u, @"gone after %u readings", t.world.readings - before); }
        t.world.isMuteForEver = false; while (t.world.readings < before + 6) { t.go(1'000); }
        t.go(300'000); XCTAssertTrue(t.world.unplugs == 0 && t.hot.isIn() && t.world.faults == 0, @"it says who it is, and the silence of before counts");
        t.world.isMuteForEver = true, t.go(600'000); XCTAssertTrue(t.world.unplugs == 1 && t.world.monitor == 0);      // now it is
    }
    for (uint32_t busy = 1; busy < 12; busy++) {
        Table t; t.go(10'000), t.world.dark(true), t.go(3'000); t.world.pull(); t.go(1'000); t.world.wantsDark = false, t.isMute = true; t.world.busy = busy; const uint32_t before = t.world.readings;
        while (t.world.unplugs == 0 && t.world.now < 1'000'000) { t.go(250); }
        XCTAssertTrue(t.world.unplugs == 1 && t.world.readings == before + busy + 6, @"%u that could not be made, and %u readings", busy, t.world.readings - before);
    }
    {
        Table t; t.go(20'000); t.world.pull(); t.go(2'500); t.world.plugIn(2); t.world.busy = 4; t.go(6'000);      // where nobody is known yet such a reading is none either, as before
        XCTAssertTrue(t.isTrue() && t.world.plugs == 1 && t.world.guesses == 0);
    }
}

/// The port had no monitor when the Pi started, and the driver has switched it off
- (void)testAPortThatWasEmptyAtTheStart
{
    for (const Seen said : { Seen::nothing, Seen::out }) for (const uint32_t lines : { 0u, plugWent(0), plugWent(0) | plugCame(0) }) {       // what stands there from before is no news
        Table t({ 0, lines, said });
        t.go(10'000);
        const uint32_t readings = t.world.readings;
        XCTAssertTrue(t.isTrue() && !t.hot.isIn() && !t.rounds.isIn(0) && t.world.plugs == 0 && t.world.unplugs == 0);
        XCTAssertTrue(said == Seen::out ? readings == 0 : readings > 1 && readings < 15, @"%u", readings);
        t.go(300'000);
        XCTAssertTrue(t.isTrue() && t.world.plugs == 0 && t.world.readings == readings, @"nobody asks for ever");
        for (uint32_t i = 1; i < 4; i++) {
            t.world.plugIn(2), t.go(2'500);
            XCTAssertTrue(t.isTrue() && t.world.plugs == i && t.world.guesses == 0 && t.world.isLit);
            t.go(20'000), t.world.pull(), t.go(2'500);
            XCTAssertTrue(t.isTrue() && t.world.unplugs == i && !t.world.isLit);
            t.go(20'000);
        }
    }
}

/// Somebody has come between the firmware's look and ours, and his line was taken for an old one, or he does not answer yet
- (void)testAMonitorThatCameBeforeAnybodyLooked
{
    for (const Seen said : { Seen::nothing, Seen::in }) for (const uint32_t lines : { 0u, plugCame(0) }) for (uint32_t mute = 0; mute < 8; mute++) {
        Table t({ 2, lines, said });
        t.world.mute = mute, t.go(9'000);
        XCTAssertTrue(t.isTrue() && t.world.monitor == 2 && t.world.plugs == 1 && t.world.guesses == 0, @"%u %u", lines, mute);
    }
    Table t({ 2, plugCame(0), Seen::nothing });                 // one that never answers is not guessed, if nobody has seen him
    t.world.isMuteForEver = true, t.go(60'000);
    XCTAssertTrue(t.world.plugs == 0 && t.world.faults == 0);
    t.world.pull(), t.go(1'000), t.world.plugIn(2), t.go(9'000); // but once his line comes he is: better the firmware's mode than none
    XCTAssertTrue(t.world.plugs == 1 && t.world.guesses == 1 && t.world.isLit);
    Table seen({ 2, plugCame(0), Seen::in });                   // and at once if the port has said that he is there
    seen.world.isMuteForEver = true, seen.go(9'000);
    XCTAssertTrue(seen.world.plugs == 1 && seen.world.guesses == 1 && seen.world.isLit && seen.world.faults == 0);
    Table gone({ 2, plugCame(0), Seen::in });                   // but not if he has gone since
    gone.world.pull(), gone.go(60'000);
    XCTAssertTrue(gone.isTrue() && gone.world.plugs == 0);
}

/// A monitor in standby may answer on its wires with its line low. It is not to be woken at each start, only to be taken away again: it is there once its line says so
- (void)testAMonitorThatSleepsAtTheStart
{
    Table t({ 2, 0, Seen::out });
    t.go(60'000);
    XCTAssertTrue(t.world.plugs == 0 && t.world.readings == 0 && !t.hot.isIn() && t.world.faults == 0);
    t.world.came = plugCame(0), t.go(2'500);
    XCTAssertTrue(t.isTrue() && t.world.plugs == 1 && t.world.guesses == 0 && t.world.isLit);
}

/// At any moment of the first seconds, and in quick turns
- (void)testAnEmptyPortAndAHandInAHurry
{
    std::mt19937 dice(4);
    for (uint32_t seed = 0; seed < 400; seed++) {
        const bool isThere = dice() % 3 == 0;
        Table t({ isThere, dice() % 2 != 0 ? plugCame(0) : 0, dice() % 2 != 0 ? Seen::nothing : isThere ? Seen::in : Seen::out });
        for (uint32_t i = 0; i < 1 + dice() % 6; i++) {
            t.go(1 + dice() % 7'000);
            t.world.cable != 0 ? t.world.pull() : t.world.plugIn(1 + dice() % 2);
        }
        t.go(60'000);
        XCTAssertTrue(t.isTrue(), @"%u: cable %u, macOS knows of %u, %u faults", seed, t.world.cable, t.world.monitor, t.world.faults);
        XCTAssertTrue(t.world.plugs <= 8 && t.world.unplugs <= t.world.plugs);
    }
}

- (void)testAMonitorThatSaysLateWhoItIs                         // in time or not at all for the guess, then after a while
{
    for (const uint32_t which : { 1u, 2u }) for (const bool says : { false, true }) for (uint32_t mute = 1; mute < 28; mute++) {
        Table t;
        t.world.says = says;
        t.world.pull(), t.go(10'000), t.world.mute = mute, t.world.plugIn(which), t.go(400'000);
        const uint32_t guesses = t.world.guesses, more = guesses == 0 ? 0 : which != 1 || says;
        XCTAssertTrue(t.isTrue() && t.world.mute == 0 && t.world.known == which && t.world.guesses <= 1 && t.world.plugs == 1 + more, @"%u %d %u: %u guesses, %u plugs", which, says, mute, guesses, t.world.plugs);
        const uint32_t readings = t.world.readings;
        t.go(200'000);
        XCTAssertEqual(t.world.readings, readings);             // nobody asks any more
    }
    Table t;                                                    // never: a question a minute, and none in the dark
    t.world.pull(), t.go(10'000), t.world.isMuteForEver = true, t.world.plugIn(1), t.go(600'000);
    uint32_t readings = t.world.readings;
    t.go(640'000);
    XCTAssertTrue(t.world.readings - readings >= 8 && t.world.readings - readings <= 11 && t.world.plugs == 1);
    t.world.dark(true), t.go(5'000), readings = t.world.readings, t.go(600'000);
    XCTAssertEqual(t.world.readings, readings);
}

- (void)testAnotherMonitor
{
    Table t;
    t.world.pull(), t.go(10'000), t.world.plugIn(2), t.go(5'000);
    XCTAssertTrue(t.isTrue() && t.world.unplugs == 1 && t.world.plugs == 1 && t.world.others == 1);
    t.world.pull(), t.go(300), t.world.plugIn(3), t.go(5'000);                  // quicker than macOS hears of it
    XCTAssertTrue(t.isTrue() && t.world.unplugs == 1 && t.world.plugs == 2 && t.world.others == 2);
}

- (void)testAGapOfTheSameMonitorIsNoNews
{
    Table t;
    for (uint32_t gap : { 1u, 60u, 300u, 600u }) {
        const uint32_t readings = t.world.readings;
        t.world.pull(), t.go(gap), t.world.plugIn(1), t.go(5'000);
        XCTAssertTrue(t.isTrue() && t.world.unplugs + t.world.plugs == 0 && t.world.readings == readings + 1, @"%u", gap);
    }
}

- (void)testAMonitorThatIsSlowToAnswer
{
    for (uint32_t mute : { 1u, 3u, 7u }) {
        Table t;
        t.world.pull(), t.go(5'000);
        t.world.mute = mute, t.world.plugIn(2), t.go(8'000);
        XCTAssertTrue(t.isTrue() && t.world.guesses == 0 && t.world.plugs == 1, @"%u", mute);
        t.world.mute = mute, t.world.pull(), t.go(300), t.world.plugIn(3), t.go(8'000);         // after a gap, too
        XCTAssertTrue(t.isTrue() && t.world.unplugs == 1, @"%u", mute);
    }
}

- (void)testAMonitorThatNeverAnswers
{
    Table t;
    t.world.pull(), t.go(5'000);
    t.world.isMuteForEver = true, t.world.plugIn(1), t.go(4'500);
    XCTAssertTrue(t.world.plugs == 0 && !t.hot.isIn());
    t.go(4'000);
    XCTAssertTrue(t.isTrue() && t.world.guesses == 1 && t.world.plugs == 1);
    t.go(10'000);
    const uint32_t readings = t.world.readings;
    t.go(60'000);
    XCTAssertTrue(t.isTrue() && t.world.readings > readings && t.world.readings <= readings + 5);      // more and more seldom
    t.world.pull(), t.go(200), t.world.plugIn(1), t.go(60'000);                 // after a gap: not for ever, and the monitor stays
    XCTAssertTrue(t.isTrue() && t.world.unplugs == 1);
    XCTAssertLessThanOrEqual(t.world.readings, readings + 5 + 12);
}

- (void)testPulledAgainAtOnce
{
    for (uint32_t after = 0; after < 4'000; after += 50) {      // at each point of the way back
        Table t;
        t.world.pull(), t.go(5'000), t.world.plugIn(2), t.go(after), t.world.pull(), t.go(12'000);
        XCTAssertTrue(t.isTrue(), @"%u", after);
        t.world.plugIn(1), t.go(8'000);
        XCTAssertTrue(t.isTrue(), @"%u", after);
    }
}

- (void)testInTheDark
{
    Table t;
    t.world.dark(true), t.go(16'000);
    t.world.pull(), t.go(600), t.world.plugIn(1), t.go(30'000);                 // as the monitors do by themselves
    XCTAssertTrue(t.isTrue() && t.world.unplugs + t.world.plugs + t.world.readings == 0);
    t.world.dark(false), t.go(5'000);
    XCTAssertTrue(t.isTrue() && t.world.unplugs + t.world.plugs == 0);
    t.world.dark(true), t.go(3'000), t.world.pull(), t.go(30'000);
    XCTAssertTrue(t.world.unplugs == 0);                        // only noted
    t.world.dark(false), t.go(9'000);
    XCTAssertTrue(t.world.unplugs == 0);                        // a monitor may be slow to wake
    t.go(4'000);
    XCTAssertTrue(t.isTrue() && t.world.unplugs == 1);
    t.world.dark(true), t.go(3'000), t.world.plugIn(2), t.go(5'000);
    XCTAssertTrue(t.world.monitor == 2 && !t.world.isLit);
    t.world.dark(false), t.go(5'000);
    XCTAssertTrue(t.isTrue());
    t.world.dark(true), t.go(3'000), t.world.pull(), t.go(3'000), t.world.plugIn(3), t.go(3'000), t.world.dark(false), t.go(5'000);
    XCTAssertTrue(t.isTrue());                                  // another one while it was dark
}

- (void)testALineThatPromisesAMonitorThatIsNotThere
{
    Table t;
    t.world.pull(), t.go(5'000);
    t.world.cable = 1, t.world.liesOut = true, t.world.came |= plugCame(0), t.go(20'000);      // it answers on its wires, and its plug says no
    XCTAssertTrue(t.world.plugs == 1 && t.world.unplugs == 2 && !t.hot.isIn() && !t.world.isLit);
    t.go(120'000);
    XCTAssertTrue(t.world.plugs == 1);
    t.world.liesOut = false, t.world.came |= plugCame(0), t.go(5'000);
    XCTAssertTrue(t.isTrue());
}

- (void)testWithoutTheLines
{
    Table t;
    t.world.isDeaf = true, t.go(3'000);
    for (uint32_t which = 1; which < 4; which++) {
        t.world.pull(), t.go(6'000);
        XCTAssertTrue(t.isTrue(), @"%u", which);
        t.world.plugIn(which), t.go(6'000);
        XCTAssertTrue(t.isTrue(), @"%u", which);
    }
    XCTAssertTrue(t.world.unplugs == 3 && t.world.plugs == 3);
    t.world.liesOut = true, t.go(600'000);                      // it answers, and its plug says no: it is asked ever more rarely
    XCTAssertLessThanOrEqual(t.world.plugs, 16u);
    XCTAssertGreaterThanOrEqual(t.world.plugs, 8u);
    t.world.liesOut = false, t.go(70'000);
    XCTAssertTrue(t.isTrue());
    const uint32_t plugs = t.world.plugs;
    t.world.pull(), t.go(5'000), t.world.plugIn(1), t.go(6'000);                // and as soon as before once one was confirmed
    XCTAssertTrue(t.isTrue() && t.world.plugs == plugs + 1);
}

/// The class alone, with what PlugRounds would hardly bring in this order
- (void)testStepByStep
{
    World w;
    Hot hot(w, true);
    w.hot = &hot;
    const auto at = [&](uint64_t now, Seen said, bool isDeaf = false, bool isFresh = true) { w.now = now; hot.step(now, Rounds::Look { said, isFresh && said != Seen::nothing, isFresh && said == Seen::in && w.liesOut == false }, isDeaf, false); };
    at(0, Seen::in);
    XCTAssertFalse(hot.isBusy());
    // it reads after a gap, and the monitor goes meanwhile: nothing more is read, and nobody is busy
    w.mute = 100, hot.event(1'000, Event::gap), at(1'000, Seen::in);
    XCTAssertTrue(hot.isBusy() && w.readings == 1);
    hot.event(1'100, Event::went), at(1'600, Seen::nothing);
    XCTAssertTrue(!hot.isBusy() && !hot.isIn() && w.readings == 1 && w.unplugs == 1);
    hot.event(1'700, Event::went);                              // a second time: no news
    XCTAssertTrue(w.unplugs == 1);
    // the lines: 300 ms of rest after each, then the wires; patience does not begin anew with each of them
    w.cable = 1, hot.line(10'000, true, false), at(10'299, Seen::nothing);
    XCTAssertTrue(hot.isBusy() && w.readings == 1);
    at(10'300, Seen::nothing);
    XCTAssertTrue(w.readings == 2);
    hot.line(10'400, false, true), at(14'500, Seen::nothing);   // out was the last word: nobody answers, so nobody is there
    XCTAssertTrue(hot.isBusy() && w.readings == 3);
    at(15'300, Seen::nothing);
    XCTAssertTrue(!hot.isBusy() && !hot.isIn() && w.plugs == 0 && w.readings == 4);
    hot.line(16'000, false, true), at(16'500, Seen::nothing);
    XCTAssertTrue(!hot.isBusy() && w.readings == 4);            // out where nobody was
    for (uint64_t now = 20'000; now <= 26'000; now += 400) { hot.line(now, true, false), at(now + 350, Seen::nothing); }
    XCTAssertTrue(hot.isIn() && w.guesses == 1 && w.plugs == 1);
    // a doubt: three seconds without a break, by fresh words only
    at(30'000, Seen::out);
    XCTAssertTrue(hot.isIn() && hot.isBusy() && hot.isDoubted());
    hot.event(31'000, Event::went), at(32'900, Seen::out);      // PlugWatch's second does not count before it was confirmed
    XCTAssertTrue(hot.isIn());
    w.liesOut = true, at(32'950, Seen::in), w.liesOut = false;  // in, but not for long enough yet
    XCTAssertFalse(hot.isDoubted());
    at(33'100, Seen::out), at(36'000, Seen::out), at(36'200, Seen::out, false, false);
    XCTAssertTrue(hot.isIn());
    at(36'300, Seen::out);
    XCTAssertTrue(!hot.isIn() && w.unplugs == 2);
    // the next one gets six
    w.mute = 0, hot.line(37'000, true, false), at(37'300, Seen::nothing);
    XCTAssertTrue(hot.isIn() && w.plugs == 2);
    at(40'000, Seen::out), at(45'900, Seen::out);
    XCTAssertTrue(hot.isIn());
    at(46'000, Seen::out);
    XCTAssertTrue(!hot.isIn() && w.unplugs == 3);
    // without the lines, four times two seconds later, as two were not confirmed
    const uint32_t readings = w.readings;
    at(53'900, Seen::nothing, true);
    XCTAssertTrue(w.readings == readings);
    at(54'000, Seen::nothing, true);
    XCTAssertTrue(w.readings == readings + 1 && hot.isIn());
    // confirmed: then PlugWatch's word counts at once, and the EDID is read once more
    at(56'000, Seen::in);
    XCTAssertTrue(hot.isIn() && !hot.isBusy() && w.readings == readings + 2);
    hot.event(57'000, Event::went);
    XCTAssertTrue(!hot.isIn() && w.unplugs == 4);
    // seen while the port was still lit, which went off before anybody could decide
    at(57'100, Seen::out), at(57'200, Seen::in), at(57'300, Seen::nothing);
    XCTAssertTrue(hot.isBusy());
    at(57'600, Seen::nothing);
    XCTAssertTrue(hot.isIn());
    // off again after it was confirmed: ten seconds from the first word, also over a break in the words
    at(58'000, Seen::in), at(59'000, Seen::nothing), at(60'000, Seen::out), at(69'900, Seen::out);
    XCTAssertTrue(hot.isIn());
    at(70'000, Seen::out);
    XCTAssertFalse(hot.isIn());
}

- (void)testWhatOnlyOneRuleDecides
{
    struct Alone {
        World w;
        Hot hot { w, true };
        uint64_t now = 0;
        bool isDeaf = false, isGivenUp = false;
        Alone() { w.hot = &hot; }
        void at(uint64_t when, Seen said, bool isThere = false) { now = w.now = when; hot.step(now, Rounds::Look { said, said != Seen::nothing, isThere }, isDeaf, isGivenUp); }
        void leaves(uint64_t when) { at(when, Seen::in, true), hot.event(when + 1'000, Event::went), at(when + 1'000, Seen::out); }
    };
    Alone lit;                                                  // it is back before the framebuffer has switched the port off, and says nothing: a guess, also if the port never goes off
    lit.leaves(100), lit.w.mute = 1'000, lit.hot.event(2'000, Event::came);
    for (uint64_t now = 2'000; now < 9'000; now += 100) { lit.at(now, Seen::in, true); }
    XCTAssertTrue(lit.hot.isIn() && lit.w.guesses == 1);

    Alone bounce;                                               // seen for a moment before the port went off, and nobody answers: no guess
    bounce.leaves(100), bounce.w.mute = 1'000, bounce.at(1'200, Seen::in);
    for (uint64_t now = 1'300; now < 20'000; now += 100) { bounce.at(now, Seen::nothing); }
    XCTAssertTrue(!bounce.hot.isIn() && !bounce.hot.isBusy() && bounce.w.guesses == 0 && bounce.w.readings > 5);

    Alone poor;                                                 // without the lines, and nothing can be shown at this monitor: tried ever more rarely
    poor.isDeaf = true;
    for (uint64_t now = 100; now < 600'000; now += 100) { poor.isGivenUp = poor.hot.isIn(), poor.at(now, Seen::nothing); }
    XCTAssertTrue(poor.w.plugs >= 8 && poor.w.plugs <= 16, @"%u", poor.w.plugs);

    for (bool isProven : { true, false }) {                     // one that was slow twice, and then stayed: only after a minute the next one gets three seconds again, not twelve
        Alone slow;
        uint64_t now = 0;
        slow.leaves(100);
        for (uint32_t i = 0; i < 2; i++) {
            now += 20'000, slow.hot.line(now, true, false), slow.at(now + 300, Seen::nothing);
            XCTAssertTrue(slow.hot.isIn());
            slow.at(now + 1'000, Seen::out), slow.at(now + 7'000, Seen::out);
            XCTAssertFalse(slow.hot.isIn());
        }
        now += 20'000, slow.hot.line(now, true, false), slow.at(now + 300, Seen::nothing), slow.at(now + 1'000, Seen::in, true);
        now += isProven ? 61'100 : 30'000, slow.hot.event(now, Event::went);
        now += 5'000, slow.hot.line(now, true, false), slow.at(now + 300, Seen::nothing), slow.at(now + 1'000, Seen::out), slow.at(now + 4'000, Seen::out);
        XCTAssertTrue(slow.hot.isIn() == !isProven);
    }

    for (bool isPulledLast : { true, false }) {                 // the next monitor comes while the framebuffer still tries the one before
        Alone tried;
        tried.at(100, Seen::nothing), tried.hot.line(200, true, false);
        if (isPulledLast) { tried.hot.line(900, false, true), tried.w.mute = 1'000; }
        tried.isGivenUp = true, tried.at(5'000, Seen::nothing), tried.isGivenUp = false;
        XCTAssertTrue(tried.hot.isBusy() && !tried.hot.isIn());
        for (uint64_t now = 5'100; now < 15'000; now += 100) { tried.at(now, Seen::nothing); }
        XCTAssertTrue(tried.hot.isIn() == !isPulledLast && tried.w.guesses == 0 && tried.w.readings > 0);
    }

    Alone mode;                                                 // a doubt from before another mode does not go on after it
    mode.leaves(100), mode.hot.line(2'000, true, false), mode.at(2'300, Seen::nothing), mode.hot.switched(2'400), mode.at(2'500, Seen::out), mode.hot.switched(5'000), mode.at(5'600, Seen::out);
    XCTAssertTrue(mode.hot.isIn());
    mode.at(8'600, Seen::out);
    XCTAssertFalse(mode.hot.isIn());

    Alone dark;                                                 // the time in the dark is no part of a doubt
    dark.at(100, Seen::in, true), dark.at(200, Seen::nothing), dark.at(1'000, Seen::out), dark.at(2'000, Seen::nothing), dark.at(30'000, Seen::out);
    XCTAssertTrue(dark.hot.isIn());
    dark.at(39'900, Seen::out);
    XCTAssertTrue(dark.hot.isIn());
    dark.at(40'000, Seen::out);
    XCTAssertFalse(dark.hot.isIn());
}

- (void)testDice
{
    std::mt19937 dice(2712);
    uint32_t hard = 0;
    for (uint32_t n = 0; n < 3'000; n++) {
        Table t;
        t.world.isDeaf = dice() % 5 == 0;
        t.go(dice() % 3'000);
        const uint32_t moves = 1 + dice() % 12;
        uint32_t was = 1;
        for (uint32_t i = 0; i < moves; i++) {
            switch (dice() % 5) {
            case 0: case 1:
                if (t.world.cable != 0) { t.world.pull(), was = t.world.cable != 0 ? t.world.cable : was; if (t.world.isDeaf) { t.go(5'000); } } else { t.world.plugIn(1 + dice() % 3), was = t.world.cable; }
                break;
            case 2: for (uint32_t k = 2 + dice() % 6; k > 0; k--) { t.world.cable != 0 ? t.world.pull() : t.world.plugIn(was); t.world.wait(dice() % 30); } if (t.world.isDeaf && t.world.cable == 0) { t.go(5'000); } break;      // a contact that bounces
            case 3: t.world.dark(!t.world.wantsDark); break;
            case 4: t.world.mute = dice() % 6; break;
            }
            t.go(dice() % (dice() % 3 == 0 ? 8'000 : 700));
        }
        t.world.mute = 0;
        if (t.world.wantsDark) { t.world.dark(false); }
        t.go(t.world.isDeaf ? 80'000 : 30'000);
        XCTAssertTrue(t.isTrue(), @"%u: macOS knows of %u, there is %u, lit %d, faults %u, deaf %d", n, t.world.monitor, t.world.cable, t.world.isLit, t.world.faults, t.world.isDeaf);
        hard += t.world.plugs > 1;
        const uint32_t plugs = t.world.plugs, unplugs = t.world.unplugs;
        t.go(30'000);
        XCTAssertTrue(t.world.plugs == plugs && t.world.unplugs == unplugs, @"%u: it does not come to rest", n);
    }
    XCTAssertGreaterThan(hard, 250u);
}

@end
