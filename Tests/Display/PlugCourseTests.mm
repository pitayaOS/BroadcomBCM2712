//
//  PlugCourseTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  HotPlug.hpp and PlugRounds.hpp with the framebuffer's own PortState.hpp behind them, and with all that is not as one would like it: the framebuffer acts late, lighting fails for a while, a monitor lets its line fall
//  without a signal and raises it late, or drops it for a moment by itself, and a contact bounces while somebody looks. Every course has to end with the truth, and macOS must not be told more than has happened, as it
//  moves all windows each time.
//

#import <XCTest/XCTest.h>
#include <random>
#include "../../BroadcomBCM2712Display/HotPlug.hpp"
#include "../../BroadcomBCM2712Display/PlugRounds.hpp"
#include "../../BroadcomBCM2712Display/PortState.hpp"

using namespace Display;

namespace {

struct World;
using Hot = HotPlug<World>;
using Rounds = PlugRounds<World>;

/// What a monitor does with its line: it raises it when it is plugged in, and so many milliseconds after a signal has begun, also if that has ended by then; without a signal it lets it fall after so many, 0: never; and
/// 16 s after the signal's end it drops it for 600 ms
struct Monitor { uint32_t number, rises, falls; bool drops, isMute, hasModes = true; };

struct World {
    uint64_t now = 0;
    // The hand, the monitor and its line
    Monitor there = { 1, 0, 0, false, false };
    bool isIn = true, isLine = true, isUp = true, touches = false;
    uint32_t blinksAfter = 0, blinks = 0, switchings = 0, guesses = 0;          // after another mode the line falls so much later, for so long
    uint64_t blinksFrom = 0, raises = 0, signalEnd = 0, upSince = 0, plugged = 0, pulled = 0;      // raises: when, or 0
    uint32_t came = 0;
    // The port and the framebuffer. `acts`: when the work loop comes to it; 0: nothing to do
    bool isLit = true, isOut = false, wantsDark = false, isDarkSoon = false;
    uint32_t changes = 1, edid = 1, late = 0;
    uint64_t acts = 0, rests = 0, fails = 0, power = 0;         // fails: until then no lighting works
    PortState state;
    uint32_t shownCount = 0, pluggings = 1, modes = 1, retries = 0, givenUp = 0;
    bool shownIn = true;
    // What came of it
    uint32_t faults = 0, plugs = 0, unplugs = 0, readings = 0, read_ = 0, phantoms = 0, tellsIn = 0, tellsOut = 0, wrongOuts = 0;
    uint64_t switches = 0;                                      // when macOS switches the display on or off, as its monitor came or went
    bool isOffSoon = false;
    uint32_t limits = 0;                                        // how often nobody had switched it off in time
    Hot *hot = nullptr;

    World() { (void)state.look(1, 1); shownCount = 1; }

    bool wants()                                                // what the monitor's line is now
    {
        if (!isIn) { return false; }
        if (raises != 0 && now >= raises) { raises = 0, isUp = true, upSince = now; }
        if (!isLit && isUp && there.falls != 0 && now - (signalEnd > upSince ? signalEnd : upSince) >= there.falls) { isUp = false; }
        return isUp && !(blinks != 0 && blinksFrom != 0 && now >= blinksFrom && now < blinksFrom + blinks) && !(there.drops && !isLit && signalEnd > plugged && now - signalEnd >= 16'000 && now - signalEnd < 16'600);
    }
    void edge()
    {
        const bool is = touches || wants();
        if (is != isLine) { isLine = is; came |= is ? plugCame(0) : plugWent(0); }
    }
    void light(bool is)
    {
        switchings++;
        if (is && !isLit && isIn && !isUp) { raises = now + 1 + there.rises; } else if (!is && isLit) { signalEnd = now; }
        isLit = is;
    }
    void change() { if (isLit) { light(false), light(true), blinksFrom = now + 1 + blinksAfter; } }     // another mode, for the same monitor
    void pull() { if (isIn) { isIn = false; pulled = now; edge(); } }
    void plugIn(const Monitor &one) { if (!isIn) { isIn = isUp = true; there = one; plugged = upSince = now; raises = 0; edge(); } }
    void dark(bool is) { isDarkSoon = is; power = now + 1 + late; }
    void pass(uint64_t milliseconds)
    {
        for (; milliseconds > 0; milliseconds--) {
            now++;
            edge();
            if (power != 0 && now >= power) { power = 0; wantsDark = isDarkSoon; if (tellsIn >= tellsOut) { run(state.power(isDarkSoon)); } }
            if (acts != 0 && now >= acts) { acts = 0; look(); }
            if (switches != 0 && now >= switches) { switches = 0; run(state.power(isOffSoon || wantsDark)); }
            if (rests != 0 && now >= rests) { rests = state.restOver() ? 0 : now + 200; if (rests == 0) { limits += state.awaitsDark; state.awaitsDark = false; look(); } }
        }
    }
    void look()                                                 // as BroadcomBCM2712Display::look() and copyPlug()
    {
        const bool in = !isOut, isAnother = in && (!shownIn || changes != shownCount);
        shownIn = in, shownCount = changes;
        if (!in) { modes = 0; } else if (isAnother) { pluggings++, retries = 0, modes = !isKnownWithoutModes(); }
        run(state.look(pluggings, modes));
        if (in && modes == 0) { givenUp = shownCount; }
    }
    bool isKnownWithoutModes() const { return edid == 9; }      // the monitor with the number 9 has none that can be shown
    void run(const Steps &steps)
    {
        for (unsigned i = 0; i < steps.count; i++) {
            switch (steps.step[i]) {
            case Step::light:
                if (now < fails) {
                    modes = 0;
                    if (retries < 3) { retries++, modes = 1; } else { givenUp = shownCount; }
                    run(state.failed(tellsIn > tellsOut));
                    return;
                }
                light(false), light(true), retries = 0;
                break;
            case Step::darken: light(false); break;
            case Step::tellIn: tellsIn++; isOffSoon = false, switches = now + 100; phantoms += !isIn && now - pulled > 1'500; break;
            case Step::tellOut: tellsOut++; isOffSoon = true, switches = now + 300 + late; break;
            case Step::rest: rests = now + 1'000; break;
            default: break;
            }
        }
    }
    // For PlugRounds. HDMI 1 is off and empty
    bool clock(uint32_t, uint32_t &hertz) { pass(11); hertz = 648'000'000; return true; }
    uint32_t read(PlugPlace place)
    {
        switch (place) {
        case PlugPlace::lines: return came;
        case PlugPlace::hold: return (isLit ? 0 : 8) | 16;
        case PlugPlace::unit0: return isLit ? 1u << 31 : 0;
        case PlugPlace::plugged0: faults += !isLit; return isLine;
        case PlugPlace::plugged1: faults++; return 0;
        default: return 0;
        }
    }
    void wait(uint32_t milliseconds) { pass(milliseconds); }
    void acknowledge(uint32_t lines) { came &= ~lines; }
    void tell(uint32_t port, PlugWatch::Event event, uint32_t) { if (port == 0) { hot->event(now, event); } }
    void atOff(uint32_t port, bool hasCome, bool hasGone) { if (port == 0) { hot->line(now, hasCome, hasGone); } }
    // For HotPlug
    Hot::Reading readEDID()
    {
        const bool was = isIn;
        const uint32_t number = there.number;
        readings++, pass(90);
        if (!was || !isIn || there.isMute || there.number != number) { return Hot::Reading::nobody; }
        read_ = number;
        return read_ == edid ? Hot::Reading::same : Hot::Reading::other;
    }
    bool saysMore() { return false; }
    void unplug() { unplugs++; wrongOuts += isIn && now - plugged > 1'500; isOut = true; acts = now + 1 + late; }
    void plug(bool isAsRead) { plugs++; guesses += !isAsRead; edid = isAsRead ? read_ : edid; isOut = false; changes++; acts = now + 1 + late; }
};

struct Table {
    World world;
    Rounds rounds { world };
    Hot hot { world, true };
    uint32_t seen = 0;
    Table() { world.tellsIn = 1; world.hot = &hot; rounds.begin(1); }
    void go(uint64_t milliseconds)
    {
        for (const uint64_t end = world.now + milliseconds; world.now < end;) {
            if (seen != world.switchings) { seen = world.switchings, hot.switched(world.now); }
            const uint32_t wait = rounds.round(world.now, hot.isDoubted());
            hot.step(world.now, rounds.look(0), rounds.isDeaf(), world.givenUp == world.changes);
            world.pass(hot.isBusy() && wait > Rounds::kBusy ? Rounds::kBusy : wait);
        }
    }
    bool isTrue() const
    {
        const bool shows = world.isIn && world.there.number != 9;
        return world.state.plugged == shows && world.isLit == (shows && !world.wantsDark) && (!shows || world.there.isMute || world.edid == world.there.number) && world.faults == 0 && !rounds.isDeaf();
    }
};
constexpr Monitor kOne = { 1, 0, 0, false, false }, kTwo = { 2, 0, 0, false, false }, kNone = { 9, 0, 0, false, false };

} // namespace

@interface PlugCourseTests : XCTestCase
@end

@implementation PlugCourseTests

- (void)testAMonitorThatRaisesItsLineLateAfterTheDark
{
    for (uint32_t rises : { 200u, 1'250u, 2'000u, 3'000u, 6'000u, 9'000u }) {
        for (uint32_t phase = 0; phase < 2'200; phase += 110) {
            Table t;
            t.world.there.rises = rises, t.world.there.falls = 500;
            t.go(4'000 + phase), t.world.dark(true), t.go(20'000), t.world.dark(false), t.go(25'000);
            XCTAssertTrue(t.isTrue() && t.world.unplugs + t.world.plugs == 0, @"%u ms, %u", rises, phase);
        }
    }
}

- (void)testAMonitorThatIsSlowToConfirm
{
    for (uint32_t rises : { 2'000u, 5'000u, 9'000u }) {
        Table t;
        t.go(3'000), t.world.pull(), t.go(5'000), t.world.plugIn({ 2, rises, 400, false, false }), t.go(120'000);
        XCTAssertTrue(t.isTrue() && t.world.plugs <= 4, @"%u ms: %u times", rises, t.world.plugs);
        const uint32_t plugs = t.world.plugs;
        t.go(600'000);
        XCTAssertTrue(t.isTrue() && t.world.plugs == plugs);
    }
}

- (void)testAMonitorThatNobodyCanLight
{
    for (bool isPicky : { true, false }) {                      // none of its modes, or no clock for a while
        for (uint32_t late : { 0u, 700u }) {
            Table t;
            t.world.late = late;
            t.go(3'000), t.world.pull(), t.go(5'000);
            t.world.fails = isPicky ? 0 : t.world.now + 30'000;
            t.world.plugIn(isPicky ? kNone : kOne), t.go(40'000);
            XCTAssertTrue(!t.world.state.plugged && !t.world.isLit && t.world.faults == 0);
            const uint32_t plugs = t.world.plugs;
            t.go(300'000);
            XCTAssertTrue(t.world.plugs == plugs);              // it is not tried for ever
            t.world.pull(), t.go(2'000), t.world.plugIn(kTwo), t.go(8'000);
            XCTAssertTrue(t.isTrue(), @"picky %d, %u ms late", isPicky, late);
        }
    }
    for (uint32_t after = 0; after < 3'000; after += 70) {      // another one while the framebuffer has not given up yet
        Table t;
        t.world.late = 400;
        t.go(3'000), t.world.pull(), t.go(5'000), t.world.plugIn(kNone), t.go(after), t.world.pull(), t.go(200), t.world.plugIn(kTwo), t.go(15'000);
        XCTAssertTrue(t.isTrue(), @"%u", after);
    }
}

- (void)testATouchIsNoMonitor
{
    for (uint32_t touch : { 300u, 400u, 500u, 700u }) {
        for (uint32_t phase = 0; phase < 250; phase += 25) {
            Table t;
            t.go(3'000), t.world.pull(), t.go(5'000 + phase);
            t.world.touches = true, t.go(touch), t.world.touches = false, t.go(20'000);
            XCTAssertTrue(t.isTrue() && t.world.plugs == 0, @"%u ms", touch);
        }
    }
}

- (void)testAFramebufferThatIsLate
{
    for (uint32_t late = 0; late < 2'500; late += 90) {
        for (uint32_t back = 0; back < 2'600; back += 130) {
            Table t;
            t.world.late = late;
            t.go(3'000), t.world.pull(), t.go(1'000 + back), t.world.plugIn(kTwo), t.go(20'000);
            XCTAssertTrue(t.isTrue(), @"%u ms late, back after %u", late, back);
        }
    }
}

- (void)testAnAnswerFromBeforeDecidesNothing                    // the line rises when the patience is nearly at its end
{
    for (uint32_t rises = 2'400; rises < 3'050; rises += 10) {
        Table t;
        t.go(3'000), t.world.pull(), t.go(5'000), t.world.plugIn({ 2, rises, 300, false, false }), t.go(20'000);
        XCTAssertTrue(t.isTrue() && t.world.unplugs == t.world.plugs, @"%u: %u in, %u out", rises, t.world.plugs, t.world.unplugs);
    }
}

- (void)testAnotherModeIsNoPull
{
    for (uint32_t blinks : { 300u, 900u, 1'500u, 2'000u, 5'000u, 8'000u }) {
        for (uint32_t after : { 0u, 100u, 300u, 600u, 1'500u }) {
            for (uint32_t phase = 0; phase < 2'100; phase += 130) {
                Table t;
                t.world.blinks = blinks, t.world.blinksAfter = after;
                t.go(5'000), t.world.pass(phase), t.world.change(), t.go(20'000);
                XCTAssertTrue(t.isTrue() && t.world.plugs + t.world.unplugs == 0, @"%u ms, %u after it, phase %u: %u out", blinks, after, phase, t.world.unplugs);
            }
        }
    }
    for (uint32_t pulled = 0; pulled < 12'000; pulled += 370) {                 // a real pull after it is told, in the first ten seconds at their end
        Table t;
        t.go(5'000), t.world.change(), t.go(pulled), t.world.pull(), t.go(pulled < 10'000 ? 12'500 - pulled : 2'000);
        XCTAssertTrue(t.isTrue() && t.world.unplugs == 1, @"%u", pulled);
    }
    for (uint32_t pulled = 3'400; pulled < 9'000; pulled += 700) {              // one that has just come, and got no other mode: at once
        Table t;
        t.go(3'000), t.world.pull(), t.go(5'000), t.world.plugIn(kTwo), t.go(pulled), t.world.pull(), t.go(2'000);
        XCTAssertTrue(t.isTrue() && t.world.unplugs == 2, @"%u", pulled);
    }
    Table t;                                                    // macOS sets the remembered mode after each coming: that does not go round
    t.world.blinks = 2'000;
    for (uint32_t i = 0; i < 100; i++) { t.go(3'000), t.world.change(); }
    XCTAssertTrue(t.world.unplugs == 0);
}

- (void)testPullsInTheDarkCostNoPatience
{
    for (uint32_t nights : { 0u, 1u, 3u, 7u }) {
        Table t;
        t.go(3'000);
        for (uint32_t i = 0; i < nights; i++) {
            t.go(20'000), t.world.dark(true), t.go(20'000), t.world.pull(), t.go(5'000), t.world.dark(false), t.go(15'000);
            XCTAssertTrue(t.isTrue());
            t.world.plugIn(kOne), t.go(5'000);
            XCTAssertTrue(t.isTrue());
        }
        t.go(20'000), t.world.pull(), t.go(5'000), t.world.plugIn(kTwo), t.go(1'000), t.world.pull(), t.go(6'000);        // before it is confirmed
        XCTAssertTrue(t.isTrue(), @"%u nights", nights);
    }
}

- (void)testNobodyIsGuessedAfterAPull                           // lighting fails for a while, and somebody goes on with the cable
{
    for (uint32_t first = 100; first < 6'000; first += 290) {
        for (uint32_t second = 60; second < 2'000; second += 370) {
            Table t;
            t.go(3'000), t.world.pull(), t.go(5'000);
            t.world.fails = t.world.now + 7'000;
            t.world.plugIn(kOne), t.go(first), t.world.pull(), t.go(500), t.world.plugIn(kTwo), t.go(second), t.world.pull(), t.go(60'000);
            XCTAssertTrue(t.isTrue() && t.world.guesses == 0, @"%u, %u: %u guesses", first, second, t.world.guesses);
        }
    }
}

- (void)testDice
{
    std::mt19937 dice(2713);
    uint32_t tells = 0;
    for (uint32_t n = 0; n < 4'000; n++) {
        Table t;
        const bool isGood = n % 2 == 0;                         // good: a monitor is there for macOS as long as its cable is in
        const auto some = [&] {
            const bool isMute = !isGood && dice() % 8 == 0;     // one that says nothing on its wires and lets its line fall, too, nobody can find
            return Monitor { 1 + dice() % 3, dice() % 3 == 0 ? dice() % (isGood ? 2'500 : 9'000) : 0, dice() % 3 == 0 && !isMute ? 200 + dice() % 2'000 : 0, dice() % 2 == 0, isMute };
        };
        t.world.there = some(), t.world.there.number = 1, t.world.there.isMute = false;
        t.world.late = dice() % 3 == 0 ? dice() % 1'500 : dice() % 30;
        t.go(dice() % 3'000);
        uint32_t moves = 1;
        for (uint32_t i = 1 + dice() % 10; i > 0; i--) {
            switch (dice() % 7) {
            case 0: case 1: case 2:
                moves++;
                if (t.world.isIn) { t.world.pull(); } else { t.world.plugIn(some()); }
                break;
            case 3: {
                const Monitor one = t.world.isIn ? t.world.there : some();
                moves++;
                for (uint32_t k = 2 + dice() % 8; k > 0; k--) { t.world.isIn ? t.world.pull() : t.world.plugIn(one); dice() % 2 == 0 ? t.world.pass(dice() % 40) : t.go(dice() % 40); }
                break;
            }
            case 4: t.world.dark(!t.world.isDarkSoon), t.world.pass(2 + t.world.late); break;
            case 6: t.world.blinks = dice() % 3'000, t.world.blinksAfter = dice() % 2'000, t.world.pass(dice() % 300), t.world.change(); break;
            case 5: if (!isGood) { t.world.fails = t.world.now + dice() % 2'500; } break;
            }
            t.go(dice() % (dice() % 3 == 0 ? 25'000 : 900));
        }
        if (t.world.isDarkSoon) { t.world.dark(false); }
        t.go(isGood ? 30'000 : 180'000);
        XCTAssertTrue(t.isTrue(), @"%u: cable %d number %u, macOS %d number %u, lit %d, faults %u, deaf %d", n, t.world.isIn, t.world.there.number, t.world.state.plugged, t.world.edid, t.world.isLit, t.world.faults, t.rounds.isDeaf());
        if (isGood) {
            XCTAssertTrue(t.world.wrongOuts == 0, @"%u: told as gone, and it was there", n);
            XCTAssertTrue(t.world.plugs + t.world.unplugs <= 2 * moves + 2, @"%u: %u moves, %u in, %u out", n, moves, t.world.plugs, t.world.unplugs);
        }
        const uint32_t before = t.world.plugs + t.world.unplugs;
        t.go(100'000);
        XCTAssertTrue(t.world.plugs + t.world.unplugs == before, @"%u: it does not come to rest", n);
        tells += before;
    }
    XCTAssertGreaterThan(tells, 4'000u);
}

@end
