//
//  ModeJudgeTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include <algorithm>
#include <array>
#include <functional>
#include <initializer_list>
#include <random>
#include <vector>
#include "../../BroadcomBCM2712Display/ModeJudge.hpp"

using namespace Display;
using Verdict = ModeJudge::Verdict;

namespace {

constexpr Timing mode(uint16_t width, uint32_t clock) { return { { width, 88, 44, 148, true }, { 1080, 4, 5, 36, true }, clock, 60 << 16 }; }
constexpr uint32_t kFirmwares = 148'500'000, kLocked = 0xf;
constexpr Timing kOwn = mode(1920, kFirmwares), kFast = mode(2560, 200'000'000), kSlow = mode(1280, 74'250'000);

/// Asks as often as the judge wants, up to so many microseconds; `says`: what the monitor says after so long, or -1: nothing
template <typename Says>
Verdict run(ModeJudge &judge, uint64_t &now, uint64_t time, Says says, uint32_t *questions = nullptr)
{
    const uint64_t begin = now;
    for (; now - begin < time; now += 250'000) {
        if (!judge.asks(now)) { continue; }
        if (questions != nullptr) { ++*questions; }
        const int64_t state = says(now - begin);
        if (const Verdict v = judge.word(state >= 0, state >= 0 ? static_cast<uint32_t>(state) : 0, now); v != Verdict::waits) { return v; }
    }
    return Verdict::waits;
}

constexpr Timing k4K = mode(3840, 594'000'000), k4K30 = mode(3840, 297'000'000);
constexpr int64_t kAll = 0x70f, kNothing = -1;
using Why = ModeJudge::Why;

/// A port at which the judge's word is done, as the framebuffer does it. `says`: what the monitor says, by the lightings since the plugging, from 1 on, and the time since the last one; `takes`: how long a lighting anew takes
struct Port {
    ModeJudge judge;
    uint64_t now = 1'000'000, light = 0, wanted = 0, refused = 0;                              // the last: when, or 0
    uint32_t lights = 0;
    Verdict last = Verdict::waits;
    std::vector<uint64_t> anew;                                                                 // when, after macOS wanted the mode
    explicit Port(bool answers = true) { judge.begin(answers); }
    void lit(const Timing &timing, bool isLast = false) { lights++, light = now, judge.lit(timing, isLast, kFirmwares, isScrambled(timing), now); }
    void wants(const Timing &timing, bool isLast = false) { judge.ends(now), wanted = now, refused = 0, anew.clear(), shows = timing, isOnly = isLast, last = Verdict::waits, lit(timing, isLast); }
    static bool isScrambled(const Timing &timing) { return timing.clock > 340'000'000; }
    void dark(uint64_t time) { judge.ends(now), now += time; }
    template <typename Says> Verdict go(uint64_t time, Says says)
    {
        for (const uint64_t end = now + time; now < end && refused == 0; now += 250'000) {
            if (!judge.asks(now)) { continue; }
            const int64_t state = says(lights, now - light);
            const Verdict v = judge.word(state >= 0, state >= 0 ? static_cast<uint32_t>(state) : 0, now);
            if (v == Verdict::lost) { anew.push_back(now - wanted), judge.ends(now), now += 150'000, lit(shows, isOnly); }
            if (v == Verdict::refused) { refused = now - wanted, judge.ends(now); }
            if (v != Verdict::waits) { last = v; }
        }
        return last;
    }
    Verdict says(uint64_t time, int64_t state) { return go(time, [=](uint32_t, uint64_t) { return state; }); }
    bool allows(const Timing &timing) const { return judge.allows(timing, kFirmwares); }
    bool shown(const Timing &timing) { wants(timing); return says(30'000'000, isScrambled(timing) ? kAll : 0xf) == Verdict::good; }
private:
    Timing shows = {};
    bool isOnly = false;
};

/// macOS and a port, and a monitor with four modes: the first one that the judge allows is lit, unless `wanted` is, as after a hot plug. `says`: what the monitor says of a mode that has been lit for so long, or -1
struct Desk {
    ModeJudge judge;
    std::array<Timing, 4> modes { k4K, k4K30, ::mode(2560, 241'500'000), kOwn };
    std::function<int64_t(const Timing &, uint64_t)> says;
    uint64_t now = 1'000'000, light = 0, black = 0, longest = 0;                                // black: since when awake without a picture; longest: how long that was at most
    uint32_t mode = 0, hears = 0, lights = 0;                                                   // hears: how often macOS was told of another list
    bool isDark = false;
    std::vector<uint32_t> path;                                                                 // the modes in turn
    Desk() { judge.begin(true); }
    bool isGood() const { return !isDark && says(modes[mode], now - light) == (mode == 0 ? kAll : 0xf); }
    void lit()
    {
        lights++, light = now;
        judge.lit(modes[mode], mode == 3, kFirmwares, mode == 0, now);
        if (path.empty() || path.back() != mode) { path.push_back(mode); }
    }
    void lists() { hears++, judge.ends(now), now += 1'000'000; for (mode = 0; mode < 3 && !judge.allows(modes[mode], kFirmwares); mode++) { } if (!isDark) { lit(); } }
    void wakes() { isDark = false, black = now, lit(); }
    void sleeps(uint64_t time) { isDark = true, judge.ends(now), judge.rests(); for (const uint64_t end = now + time; now < end; now += 250'000) { if (judge.pardons(now)) { lists(); } } }
    void chooses(uint32_t which) { judge.ends(now), mode = which, lit(); }
    void drops() { judge.doubts(now); }
    void passes(uint64_t time)
    {
        for (const uint64_t end = now + time; now < end; now += 250'000) {
            black = isGood() ? now : black, longest = std::max(longest, now - black);
            if (!judge.asks(now)) { if (judge.offers(now) && judge.pardons(now)) { lists(); } continue; }
            const int64_t state = says(modes[mode], now - light);
            const Verdict v = judge.word(state >= 0, state >= 0 ? static_cast<uint32_t>(state) : 0, now);
            if (v == Verdict::lost) { judge.ends(now), now += 150'000, lit(); }
            if (v == Verdict::refused || (v == Verdict::good && judge.pardons(now))) { lists(); }
        }
    }
    static int64_t right(const Timing &timing) { return timing.clock > 340'000'000 ? kAll : 0xf; }
    /// Without a signal in the fast mode, and with one in all others
    static auto bad(int64_t state) { return [=](const Timing &timing, uint64_t after) { return timing.clock > 340'000'000 ? state : after < 1'500'000 ? 0 : 0xf; }; }
    static int64_t good(const Timing &timing, uint64_t after) { return after < 1'500'000 ? (timing.clock > 340'000'000 ? 0x600 : 0) : right(timing); }
    void starts() { says = good, wakes(), passes(10'000'000); }
};

} // namespace

@interface ModeJudgeTests : XCTestCase
@end

@implementation ModeJudgeTests

- (void)testAGoodModeIsAskedForTwice
{
    ModeJudge judge;
    uint64_t now = 5'000'000;
    uint32_t questions = 0;
    judge.begin(ModeJudge::isLocked(kLocked | 1u << 9));        // what it was told does not matter
    XCTAssertTrue(judge.allows(kFast, kFirmwares) && judge.answers());
    judge.lit(kFast, false, kFirmwares, false, now);
    XCTAssertFalse(judge.asks(now) || judge.asks(now + ModeJudge::kFirst - 1));
    XCTAssertTrue(run(judge, now, 20'000'000, [](uint64_t) { return kLocked; }, &questions) == Verdict::good && questions == 2);
    XCTAssertFalse(judge.asks(now + 60'000'000));
    judge.ends(now), judge.lit(kFast, false, kFirmwares, false, now += 30'000'000);   // after the dark: not again
    XCTAssertFalse(judge.asks(now + 60'000'000));
    judge.lit(kSlow, false, kFirmwares, false, now);                               // but another mode, and then this one after all: known is only the last
    XCTAssertTrue(judge.asks(now + ModeJudge::kFirst));
}

- (void)testAModeThatDoesNotCome
{
    for (const int64_t says : { int64_t(-1), int64_t(0), int64_t(0x1), int64_t(0x7), int64_t(0xe), int64_t(0x70d) }) {
        ModeJudge judge;
        uint64_t now = 1'000'000;
        const uint64_t begin = now;
        uint32_t questions = 0;
        judge.begin(true), judge.lit(kFast, false, kFirmwares, false, now);
        XCTAssertTrue(run(judge, now, 30'000'000, [&](uint64_t) { return says; }, &questions) == Verdict::refused);
        XCTAssertTrue(now - begin >= (says < 0 ? ModeJudge::kSilence : ModeJudge::kPatience) && now - begin < (says < 0 ? ModeJudge::kSilence : ModeJudge::kPatience) + 1'500'000 && questions <= 17, @"%llu, %u", now - begin, questions);
        XCTAssertTrue(!judge.allows(kFast, kFirmwares) && judge.allows(kSlow, kFirmwares) && judge.allows(kOwn, kFirmwares) && !judge.asks(now + 60'000'000));
        judge.begin(true);                             // another monitor
        XCTAssertTrue(judge.allows(kFast, kFirmwares));
    }
}

- (void)testASlowMonitorAndOneThatFlickers
{
    for (uint64_t comes = 0; comes <= 7'000'000; comes += 500'000) {
        ModeJudge judge;
        uint64_t now = 0;
        judge.begin(true), judge.lit(kFast, false, kFirmwares, false, now);
        XCTAssertTrue(run(judge, now, 30'000'000, [&](uint64_t time) { return time >= comes ? kLocked : 0; }) == Verdict::good, @"%llu", comes);
    }
    {
        ModeJudge judge;                                        // its line drops while it is still at it: its time begins anew
        uint64_t now = 0;
        judge.begin(true), judge.lit(kFast, false, kFirmwares, false, now);
        XCTAssertTrue(run(judge, now, 7'000'000, [](uint64_t) { return 0; }) == Verdict::waits);
        judge.doubts(now);
        XCTAssertTrue(run(judge, now, 30'000'000, [](uint64_t time) { return time >= 6'000'000 ? kLocked : 0; }) == Verdict::good);
    }
    ModeJudge judge;                                            // now yes, now no: never two in a row
    uint64_t now = 0;
    uint32_t n = 0;
    judge.begin(true), judge.lit(kFast, false, kFirmwares, false, now);
    XCTAssertTrue(run(judge, now, 30'000'000, [&](uint64_t) { return n++ % 2 == 0 ? kLocked : 0; }) == Verdict::refused);
}

- (void)testAMonitorThatHasNothingToSay
{
    for (const uint32_t state : { 0u, 0x7u, 0x70du }) {         // no answer; or one that is wrong, as the firmware's picture is there
        ModeJudge judge;
        judge.begin(ModeJudge::isLocked(state));
        XCTAssertTrue(!judge.answers() && judge.allows(kOwn, kFirmwares) && judge.allows(kSlow, kFirmwares) && !judge.allows(kFast, kFirmwares) && judge.allows(kOwn, kFirmwares - 1));
        judge.lit(kSlow, false, kFirmwares, false, 0);
        XCTAssertFalse(judge.asks(60'000'000));
    }
}

- (void)testASlowModeOfAMonitorThatNeverSaidYes
{
    ModeJudge judge;                                            // it answers, but perhaps it never sets these bits at slow rates
    uint64_t now = 0;
    judge.begin(true), judge.lit(kSlow, false, kFirmwares, false, now);
    XCTAssertTrue(run(judge, now, 120'000'000, [](uint64_t) { return 0; }) == Verdict::waits && judge.allows(kSlow, kFirmwares));
    judge.lit(kFast, false, kFirmwares, false, now);                   // a fast one needs a yes
    XCTAssertTrue(run(judge, now, 30'000'000, [](uint64_t) { return 0; }) == Verdict::refused);
}

- (void)testAllThatIsAsFastGoesWithIt
{
    ModeJudge judge;
    uint64_t now = 0;
    judge.begin(true), judge.lit(mode(3840, 594'000'000), false, kFirmwares, false, now);
    XCTAssertTrue(run(judge, now, 30'000'000, [](uint64_t) { return 0; }) == Verdict::refused);
    XCTAssertTrue(!judge.allows(mode(4096, 594'000'000), kFirmwares) && !judge.allows(mode(4096, 600'000'000), kFirmwares) && !judge.allows(mode(3840, 593'406'593), kFirmwares) && judge.allows(mode(3840, 297'000'000), kFirmwares) && judge.allows(kOwn, kFirmwares));
    judge.beginAgain(true);                                     // plugged in anew, perhaps with another cable
    XCTAssertTrue(judge.allows(mode(3840, 594'000'000), kFirmwares));
}

- (void)testAGoodModeIsNotDoubtedUntilItIsPluggedInAnew
{
    const auto yes = [](uint64_t) { return kLocked; };
    for (const int64_t says : { int64_t(-1), int64_t(0), int64_t(0x1), int64_t(0x7) }) {       // switched off, asleep, or at another input, after a gap
        ModeJudge judge;
        uint64_t now = 0;
        uint32_t questions = 0;
        judge.begin(true), judge.lit(kFast, false, kFirmwares, false, now);
        XCTAssertTrue(run(judge, now, 30'000'000, yes) == Verdict::good);
        for (uint32_t gap = 0; gap < 20; gap++) {
            judge.doubts(now);
            XCTAssertTrue(judge.asks(now) && run(judge, now, 60'000'000, [&](uint64_t) { return says; }, &questions) == Verdict::waits);
            judge.ends(now), judge.lit(kFast, false, kFirmwares, false, now += 1'000'000);      // the dark, and a waking
        }
        XCTAssertTrue(judge.allows(kFast, kFirmwares) && questions <= 20 * 17);
        judge.beginAgain(true), judge.lit(kFast, false, kFirmwares, false, now);
        XCTAssertTrue(run(judge, now, 40'000'000, [&](uint64_t) { return says; }) == Verdict::refused);
        judge.ends(now), judge.doubts(now);                     // in the dark there is nothing to doubt
        XCTAssertFalse(judge.asks(now + 60'000'000));
    }
}

/// It knows the word, and has neither a clock nor a channel; or it has clock, channels and the word, and does not see the scrambling
- (void)testAMonitorThatHasTheSignalAfterSomeLightings
{
    for (const int64_t says : { 0x600, 0x601, 0x607, 0x60e, 0x60f, 0x70e }) for (uint32_t fails = 1; fails <= 6; fails++) for (const bool isKnown : { false, true }) {
        Port port;
        if (isKnown) { XCTAssertTrue(port.shown(k4K)); port.judge.pulledOut(port.now += 5'000'000), port.judge.beginAgain(true); }
        port.lights = 0, port.wants(k4K);
        const Verdict end = port.go(60'000'000, [&](uint32_t light, uint64_t) { return light <= fails ? says : kAll; });
        const uint32_t most = isKnown ? ModeJudge::kMostAnewOfKnown : ModeJudge::kMostAnew;
        XCTAssertTrue(end == (fails <= most ? Verdict::good : Verdict::refused) && port.anew.size() == (fails <= most ? fails : most), @"%llx, %u, %d: %zu", says, fails, isKnown, port.anew.size());
        XCTAssertTrue(port.allows(k4K) == (fails <= most) && port.judge.why() == Why::hasNoSignal);
        uint64_t due = 0;                                       // the waits grow
        for (uint32_t i = 0; i < port.anew.size(); i++) {
            const uint64_t least = due + ModeJudge::kWaits[i < 2 ? i : 2];
            XCTAssertTrue(port.anew[i] >= least && port.anew[i] < least + 400'000, @"%u: %llu", i, port.anew[i]);
            due = port.anew[i];
        }
        if (fails > most) { XCTAssertTrue(port.refused >= (isKnown ? 25'000'000 : 13'000'000) && port.refused <= (isKnown ? 28'000'000 : 14'600'000), @"%llu", port.refused); }
    }
}

/// How long at worst, whatever the monitor says and its line does: then macOS has another mode
- (void)testNoTrialLastsForEver
{
    std::mt19937 dice(581);
    uint64_t worst[2] = {}, silent[2] = {};
    for (uint32_t n = 0; n < 20'000; n++) {
        Port port;
        const bool isKnown = n % 2 != 0, mayBeSilent = n % 4 > 1;
        if (isKnown) { XCTAssertTrue(port.shown(k4K)); port.judge.pulledOut(port.now), port.judge.beginAgain(true); }
        port.wants(k4K);
        const uint32_t often = 1 + dice() % 40;
        while (port.refused == 0 && port.now - port.wanted < 200'000'000) {
            port.go(250'000, [&](uint32_t, uint64_t) -> int64_t { const uint32_t one = dice() % 8; return one == 0 && mayBeSilent ? kNothing : std::array<int64_t, 7> { 0x600, 0x000, 0x60f, 0x601, 0x10e, 0x600, 0x600 }[one % 7]; });
            if (dice() % often == 0) { port.judge.doubts(port.now); }
        }
        uint64_t &most = (mayBeSilent ? silent : worst)[isKnown];
        most = std::max(most, port.refused);
        XCTAssertTrue(port.refused != 0 && port.anew.size() <= (isKnown ? 11 : 7), @"%u", n);
    }
    XCTAssertTrue(worst[0] > 14'000'000 && worst[0] <= 20'800'000 && worst[1] > 28'000'000 && worst[1] <= 34'800'000, @"%llu %llu", worst[0], worst[1]);
    for (const bool isKnown : { false, true }) {                // none answers at all
        Port port;
        if (isKnown) { XCTAssertTrue(port.shown(k4K)); port.judge.beginAgain(true); }
        port.wants(k4K);
        XCTAssertTrue(port.says(100'000'000, kNothing) == Verdict::refused && port.anew.empty() && port.refused >= (isKnown ? 2 : 1) * ModeJudge::kSilence && port.refused <= (isKnown ? 2 : 1) * ModeJudge::kSilence + 1'500'000);
    }
}

/// 0x10f: a picture perhaps, but the word is gone: that must not be called good at the first look
- (void)testAWordThatIsForgottenAtTheFirstLook
{
    Port once;
    once.wants(k4K);
    XCTAssertTrue(once.go(30'000'000, [](uint32_t light, uint64_t) { return light == 1 ? 0x10f : kAll; }) == Verdict::good && once.anew.size() == 1 && once.anew[0] < 1'100'000 && once.judge.why() == Why::hasForgotten);
    Port both;                                                  // no signal, and then all but the word: lit anew for each
    both.wants(k4K);
    XCTAssertTrue(both.go(30'000'000, [](uint32_t light, uint64_t) { return light == 1 ? 0x600 : light == 2 ? 0x10f : kAll; }) == Verdict::good && both.anew.size() == 2);
    Port never;                                                 // it does not keep the word, and has all else: once more, and then it is good
    never.wants(k4K);
    XCTAssertTrue(never.says(30'000'000, 0x10f) == Verdict::good && never.anew.size() == 1);
    never.judge.doubts(never.now += 5'000'000);                 // after each gap the same
    never.anew.clear();
    XCTAssertTrue(never.says(30'000'000, 0x10f) == Verdict::good && never.anew.size() == 1 && never.allows(k4K));
    Port knows;                                                 // the picture is there, and then the word is gone after a gap: the second wake of 569
    XCTAssertTrue(knows.shown(k4K));
    knows.judge.doubts(knows.now += 60'000'000), knows.lights = 0;
    XCTAssertTrue(knows.go(30'000'000, [](uint32_t light, uint64_t) { return light == 0 ? 0x10f : kAll; }) == Verdict::good && knows.anew.size() == 1);
}

- (void)testAGoodModeIsAskedAboutAfterEachWakingIfItIsScrambled
{
    Port port;
    XCTAssertTrue(port.shown(k4K));
    for (uint32_t wake = 0; wake < 30; wake++) {
        port.dark(8'000'000), port.wants(k4K);
        XCTAssertTrue(port.judge.asks(port.now + ModeJudge::kFirst) && port.says(5'000'000, kAll) == Verdict::good && port.anew.empty() && !port.judge.asks(port.now + 3'600'000'000) && !port.judge.isLeftAlone());
        port.judge.doubts(port.now), port.lights = 0;           // its line drops, it forgets, as after each long sleep of 582
        XCTAssertTrue(port.go(5'000'000, [](uint32_t light, uint64_t) { return light == 0 ? int64_t(0) : kAll; }) == Verdict::good && port.anew.size() == 1 && port.judge.why() == Why::hasForgotten && port.judge.anew() == 1);
        port.dark(8'000'000), port.wants(k4K);                  // without a clock, twice, and without the line: as 581, but the mode is known
        port.lights = 1;
        XCTAssertTrue(port.go(20'000'000, [](uint32_t light, uint64_t) { return light < 3 ? 0x600 : kAll; }) == Verdict::good && port.anew.size() == 2);
    }
    XCTAssertTrue(port.shown(kFast));                           // up to 340 MHz not
    port.dark(8'000'000), port.wants(kFast);
    XCTAssertFalse(port.judge.asks(port.now + 60'000'000));
}

/// Off, in standby or at another input, and there is no other mode: this one stays, the port is not lit anew for ever, also if the line drops all the time, and a monitor that wakes has it at once
- (void)testAMonitorThatSleepsAndHasNoOtherMode
{
    for (const int64_t says : { kNothing, int64_t(0), int64_t(0x600), int64_t(0x60f), int64_t(0x400) }) {
        Port port;
        port.wants(k4K, true);
        XCTAssertTrue(port.says(3'600'000'000, says) == (says == kNothing ? Verdict::waits : Verdict::lost) && port.refused == 0 && port.allows(k4K) && port.judge.isLeftAlone());
        XCTAssertEqual(port.anew.size(), says == kNothing ? 0 : ModeJudge::kMostAnewOfKnown);
        XCTAssertTrue(port.anew.empty() || port.anew.back() < 21'000'000);
        port.anew.clear(), port.judge.doubts(port.now);         // it wakes, much later, and has forgotten: at once
        port.lights = 0;
        XCTAssertTrue(port.go(10'000'000, [](uint32_t light, uint64_t) { return light == 0 ? int64_t(0x000) : kAll; }) == Verdict::good && port.anew.size() == 1);

        port.dark(60'000'000), port.wants(k4K, true);           // its line drops every seven seconds, the whole night: 42,000 s
        for (uint32_t i = 0; i < 6'000; i++) { port.says(7'000'000, says), port.judge.doubts(port.now); }
        XCTAssertTrue(port.refused == 0 && port.allows(k4K) && port.anew.size() <= 4 + 42'000 / 60 + 1, @"%zu", port.anew.size());
        XCTAssertEqual(port.anew.size() > 500, says != kNothing);
        const size_t lights = port.anew.size();                 // it wakes with a clock, or a channel, and its line did not say so: at the next question
        port.lights = 0;
        XCTAssertTrue(port.go(ModeJudge::kSeldom + 3'000'000, [&](uint32_t light, uint64_t) { return light == 0 ? (says == 0x60f ? int64_t(0x10f) : int64_t(0x00f)) : kAll; }) == Verdict::good && port.anew.size() == lights + 1, @"%llx", says);
        port.dark(60'000'000), port.wants(k4K, true), port.says(600'000'000, says);
        const uint64_t since = port.now;                        // and with all of it
        XCTAssertTrue(port.go(ModeJudge::kSeldom + 2'000'000, [](uint32_t, uint64_t) { return kAll; }) == Verdict::good, @"%llx, %llu", says, port.now - since);
    }
    Port wild;                                                  // one that says something else each time costs no more than a lighting for each new bit
    wild.wants(k4K, true);
    std::mt19937 dice(7);
    wild.go(36'000'000'000, [&](uint32_t, uint64_t) { return int64_t(dice() & 0x70e); });
    XCTAssertTrue(wild.anew.size() <= 4 + 5, @"%zu", wild.anew.size());
}

/// Without a new plugging: the fast mode was right, and after a dark no lighting helps. There is a picture in another mode in time, whatever the monitor says and its line does
- (void)testAGoodModeThatDoesNotComeBackHasAnEnd
{
    for (const int64_t says : { 0x600, 0x601, 0x60f, 0x000, 0x10e }) for (uint32_t drops = 0; drops < 5; drops++) {
        Desk desk;
        desk.starts();
        XCTAssertTrue(desk.isGood() && desk.mode == 0 && desk.hears == 0);
        desk.sleeps(45'000'000), desk.says = Desk::bad(says), desk.longest = 0, desk.wakes();
        uint64_t first = 0;                                     // how long it was black before the first refusal; `longest` has the one try after it, too
        const uint64_t every[] = { 0, 1'750'000, 2'500'000, 5'000'000, 14'000'000 };         // the first: never. Then once, or again and again
        for (uint32_t i = 0; i < 200'000'000 / (every[drops] ? every[drops] : 250'000); i++) { desk.passes(every[drops] ? every[drops] : 250'000); first = desk.hears == 0 ? desk.longest : first; if ((drops != 1 || i == 0) && drops != 0 && desk.mode == 0) { desk.drops(); } }
        const uint64_t most = drops == 0 && (says & 1) == 0 ? 49'000'000 : drops == 0 || drops == 1 ? 30'000'000 : 62'000'000;
        XCTAssertTrue(desk.isGood() && desk.mode == 1 && desk.hears == 3 && first <= most && desk.longest <= 62'000'000, @"%llx, %u: mode %u, %u, %llu %llu", says, drops, desk.mode, desk.hears, first, desk.longest);
        desk.passes(600'000'000);                               // once it was tried again, and not a second time while the user works
        XCTAssertTrue(desk.hears == 3 && desk.isGood());
        desk.says = Desk::good, desk.sleeps(20'000'000), desk.wakes(), desk.passes(5'000'000);
        XCTAssertTrue(desk.isGood() && desk.mode == 0, @"%llx: the next waking brings it back", says);
    }
    Desk never;                                                 // and if it never comes right: each waking costs one trial, and ever more seldom
    never.starts(), never.says = Desk::bad(0x600), never.lights = 0;
    for (uint32_t i = 0; i < 200; i++) { never.sleeps(20'000'000), never.wakes(), never.passes(300'000'000); XCTAssertTrue(never.isGood()); }
    XCTAssertTrue(never.hears <= 2 * 6 && never.longest <= 49'000'000, @"%u %llu", never.hears, never.longest);      // 64,000 s: after 1, 8, 64, 512 and 512 minutes
    for (const uint64_t lasts : { 20'000'000ull, 100'000'000ull }) {           // right for a while each time, and then not: a short time of it does not end the pauses
        Desk brief;
        brief.starts(), brief.hears = 0;
        for (uint32_t i = 0; i < 200; i++) {
            brief.sleeps(20'000'000), brief.says = Desk::good, brief.wakes(), brief.passes(lasts);
            brief.says = Desk::bad(0x601);
            if (brief.mode == 0) { brief.drops(); }
            brief.passes(200'000'000);
            XCTAssertTrue(brief.isGood());
        }
        XCTAssertTrue(brief.hears <= 2 * 7, @"%llu: %u", lasts, brief.hears);
    }
}

/// Off while macOS is awake, for so long. Then it has a picture at once, and its fast mode by itself some seconds later
- (void)testASleeperGetsItsModeBack
{
    for (const int64_t says : { int64_t(0x600), int64_t(0), kNothing }) for (const uint64_t time : { 10'000'000ull, 30'000'000ull, 60'000'000ull, 130'000'000ull, 300'000'000ull, 700'000'000ull, 1'500'000'000ull, 30'000'000'000ull }) for (const bool drops : { false, true }) for (const bool isNight : { false, true }) {
        Desk desk;
        desk.starts();
        desk.passes(300'000'000);
        for (uint32_t night = 0; night < 3; night++) {
            const uint32_t hears = desk.hears;
            desk.path = { 0 };
            uint32_t word = 0x600;
            desk.says = [&](const Timing &timing, uint64_t) { return says <= 0 || timing.clock <= 340'000'000 ? (says < 0 ? says : 0) : int64_t(word); }, desk.drops();
            for (uint64_t passed = 0; passed < time; passed += 5'000'000) { desk.passes(5'000'000); if (isNight && passed % 20'000'000 == 0) { desk.drops(); } }
            XCTAssertTrue(desk.hears - hears <= 2, @"macOS hears of no more than two changes: %u, %llx, %llu s, %d %d, night %u", desk.hears - hears, says, time / 1'000'000, drops, isNight, night);
            if (says == kNothing) { XCTAssertTrue(desk.mode == 0 && desk.hears == hears); }
            desk.says = Desk::good;
            if (drops) { desk.drops(); }
            desk.passes(drops ? 9'000'000 : 14'000'000);        // without a word of its line it is asked every ten seconds
            XCTAssertTrue(desk.isGood() && (desk.mode == 0 || (time < 130'000'000 && says != kNothing)), @"%llx, %llu s, %d %d, night %u: mode %u", says, time / 1'000'000, drops, isNight, night, desk.mode);
            if (desk.mode != 0) { desk.sleeps(70'000'000), desk.wakes(), desk.passes(5'000'000), XCTAssertTrue(desk.isGood() && desk.mode == 0); }      // it woke just when it had got another mode: that says nothing
            XCTAssertTrue(desk.hears - hears <= 3);
            desk.passes(200'000'000);                           // looked at for some minutes
            XCTAssertTrue(desk.isGood() && desk.hears - hears <= 3 && desk.path.size() <= 4);
        }
    }
    Desk quick;                                                 // a monitor that is awake, and has the slower mode at once: one other try after ten seconds, and the next one only in the dark
    quick.starts(), quick.sleeps(10'000'000), quick.says = Desk::bad(0x60f), quick.wakes(), quick.passes(100'000'000), quick.says = Desk::good, quick.drops(), quick.passes(3'600'000'000);
    XCTAssertTrue(quick.mode == 1 && quick.hears == 3);
    Desk mute;                                                  // it answers now and then, always without a signal: an end, too
    mute.starts(), mute.sleeps(10'000'000), mute.longest = 0, mute.wakes();
    mute.says = [&](const Timing &timing, uint64_t after) -> int64_t { return timing.clock <= 340'000'000 ? Desk::good(timing, after) : mute.now / 20'000'000 % 2 ? 0x600 : kNothing; };
    mute.passes(200'000'000);
    XCTAssertTrue(mute.mode == 1 && mute.isGood() && mute.longest < 130'000'000, @"%llu", mute.longest);
    for (const uint64_t off : { 20'000'000ull, 600'000'000ull }) for (uint32_t fails = 1; fails <= 4; fails++) {        // off when macOS wakes, and right only after some lightings: it has all of them from its first answer on
        Desk late;
        late.starts(), late.sleeps(10'000'000);
        late.says = [](const Timing &, uint64_t) { return kNothing; };
        late.wakes(), late.passes(off);
        XCTAssertTrue(late.mode == 0 && late.hears == 0);
        const uint32_t lights = late.lights;
        late.says = [&](const Timing &timing, uint64_t after) { return late.lights < lights + fails ? int64_t(0x600) : Desk::good(timing, after); }, late.passes(40'000'000);
        XCTAssertTrue(late.isGood() && late.mode == 0 && late.hears == 0 && late.lights == lights + fails, @"%llu, %u: %u lightings, mode %u", off, fails, late.lights - lights, late.mode);
    }
    Port off;                                                   // and one that is off is not asked each second all night
    uint32_t questions = 0;
    XCTAssertTrue(off.shown(k4K)), off.wants(k4K);
    off.go(3'600'000'000, [&](uint32_t, uint64_t) { questions++; return kNothing; });
    XCTAssertTrue(questions >= 300 && questions <= 400, @"%u", questions);
    Desk seldom;                                                // it needs long for each mode, and does not take the fast one: not to and fro for ever
    seldom.starts(), seldom.sleeps(10'000'000), seldom.wakes();
    seldom.says = [](const Timing &timing, uint64_t after) -> int64_t { return timing.clock <= 340'000'000 ? (after < 14'000'000 ? 0 : 0xf) : 0x600; };
    seldom.passes(36'000'000'000);
    XCTAssertTrue(seldom.hears <= 12 && seldom.isGood(), @"%u", seldom.hears);
}

/// A bad contact: the cable was out for a moment in a sleep, and then channel 1 is missing in each mode, until it comes right in the firmware's
- (void)testAChannelThatIsMissingForAWhile
{
    for (const bool comesRight : { true, false }) for (const int64_t slow : { 0xb, 0x0 }) {      // the second: the slower ones are refused as if they never had a clock
        Desk desk;
        desk.starts(), desk.sleeps(5'000'000), desk.path.clear(), desk.longest = 0;
        uint64_t right = ~0ull;                                 // when the contact is right again: 8.3 s after the light of the firmware's mode
        const uint32_t lights = desk.lights;
        desk.says = [&](const Timing &timing, uint64_t after) -> int64_t {
            if (timing.isSameAs(kOwn) && right == ~0ull) { right = desk.now + 8'300'000; }
            const bool is = desk.now >= right && (comesRight || timing.clock <= 340'000'000);
            return is ? Desk::good(timing, after) : timing.clock <= 340'000'000 ? slow : desk.lights == lights + 1 ? 0xb : 0x70b;
        };
        desk.wakes();
        uint64_t lit = desk.now;
        desk.passes(1'000'000);
        XCTAssertTrue(desk.lights == lights + 2, @"the word is forgotten: lit anew at once");
        desk.passes(18'000'000);
        XCTAssertTrue(desk.hears == 0 && desk.lights == lights + 5, @"numbers 2, 3 and 4: %u", desk.lights - lights);
        while (right == ~0ull && desk.now - lit < 120'000'000) { desk.passes(250'000); }
        XCTAssertTrue(desk.path == (slow != 0 ? std::vector<uint32_t> { 0, 1, 2, 3 } : std::vector<uint32_t> { 0, 1, 3 }) && !desk.judge.allows(k4K, kFirmwares));
        const uint32_t hears = desk.hears;
        lit = desk.light;
        while (desk.mode == 3 && desk.now - lit < 120'000'000) { desk.passes(250'000); }
        XCTAssertTrue(desk.mode == 0 && desk.now - lit > 8'300'000 && desk.now - lit < 12'000'000 && desk.hears == hears + 1, @"offered again as soon as the slower one is right: %llu", desk.now - lit);
        XCTAssertTrue(!desk.judge.allows(k4K30, kFirmwares) && !desk.judge.allows(mode(2560, 241'500'000), kFirmwares), @"the monitor has never shown them");
        desk.passes(3'600'000'000);
        XCTAssertTrue(desk.isGood() && desk.mode == (comesRight ? 0 : 3) && desk.hears == hears + (comesRight ? 1 : 2), @"%d: one try, never two: mode %u, %u", comesRight, desk.mode, desk.hears - hears);
        comesRight ? void() : (desk.says = Desk::good, desk.sleeps(20'000'000), desk.wakes(), desk.passes(5'000'000));
        XCTAssertTrue(desk.isGood() && desk.mode == 0, @"in the dark as ever");
    }
}

- (void)testAModeThatWasShownIsTriedOnceMoreWhileThePortIsLit
{
    for (const bool isLate : { false, true }) for (const Timing &slower : { k4K30, mode(4096, 500'000'000) }) for (const bool hasShown : { true, false }) for (const int64_t says : { 0x600, 0x60f }) {
        Port port;
        if (hasShown) { XCTAssertTrue(port.shown(k4K)); }
        const bool isScrambled = Port::isScrambled(slower);
        const auto takes = [&](uint32_t, uint64_t) -> int64_t { return port.now - port.wanted < (isLate ? 6'000'000 : 1'500'000) ? (isScrambled ? 0x600 : 0) : isScrambled ? kAll : 0xf; };
        const auto isRight = [&] { port.wants(slower); while (port.last != Verdict::good && port.now - port.wanted < 30'000'000) { port.go(250'000, takes); } return port.last == Verdict::good; };
        port.wants(k4K);
        XCTAssertTrue(port.says(100'000'000, says) == Verdict::refused && isRight());
        const bool isAtOnce = isLate && !isScrambled;
        if (!hasShown) {                                        // a weak cable: no black screen more
            for (uint32_t i = 0; i < 3'600; i++, port.now += 1'000'000) { XCTAssertFalse(port.judge.offers(port.now) || port.judge.pardons(port.now)); }
            XCTAssertFalse(port.allows(k4K));
            continue;
        }
        XCTAssertEqual(port.judge.offers(port.now), isAtOnce);
        if (!isAtOnce) {
            port.now += 9'000'000, port.judge.doubts(port.now); // its line drops: the ten seconds begin anew
            XCTAssertFalse(port.judge.offers(port.now + 20'000'000));
            port.last = Verdict::waits, port.says(2'000'000, isScrambled ? kAll : 0xf);
            XCTAssertTrue(port.last == Verdict::good && !port.judge.offers(port.now + 7'000'000) && !port.judge.pardons(port.now + 7'000'000) && !port.allows(k4K));
            port.now += ModeJudge::kSteady;
        }
        XCTAssertTrue(port.judge.offers(port.now) && !port.judge.asks(port.now) && port.judge.pardons(port.now) && port.allows(k4K) && !port.judge.offers(port.now) && !port.judge.pardons(port.now));
        port.wants(k4K);                                        // refused again: not a second time
        XCTAssertTrue(port.says(100'000'000, says) == Verdict::refused && isRight());
        for (uint32_t i = 0; i < 3'600; i++, port.now += 1'000'000) { XCTAssertFalse(port.judge.offers(port.now) || port.judge.pardons(port.now)); }
        port.dark(ModeJudge::kDark);
        XCTAssertTrue(port.judge.pardons(port.now) && port.allows(k4K));
    }
    Port all;                                                   // a slower one without a clock takes all with it that is faster than the firmware's. What was shown is not held by it, all else is
    const Timing shown = mode(2560, 241'500'000), never = mode(1920, 200'000'000);
    XCTAssertTrue(all.shown(shown) && all.shown(k4K));
    all.wants(k4K), all.says(100'000'000, 0x600), all.wants(k4K30), all.says(60'000'000, int64_t(0));
    XCTAssertTrue(!all.allows(shown) && !all.allows(never));
    all.wants(kOwn, true);
    XCTAssertTrue(all.says(5'000'000, 0xf) == Verdict::good && !all.allows(shown));
    all.now += ModeJudge::kSteady;
    XCTAssertTrue(all.judge.pardons(all.now) && all.allows(k4K) && all.allows(shown) && !all.allows(k4K30) && !all.allows(never));
}

- (void)testWhatTheLogSaysOfAMissingChannel
{
    using Says = MissingChannels::Says;
    struct Line { uint32_t channel; Says says; uint64_t seconds; bool operator==(const Line &) const = default; };
    // -1: the port is lit anew. An answer each second
    const auto lines = [](std::initializer_list<int> answers) {
        MissingChannels channels;
        std::vector<Line> lines;
        uint64_t now = 1'000'000;
        for (const int state : answers) {
            if (state < 0) { channels.lit(); continue; }
            for (uint32_t i = 0; i < MissingChannels::kCount; i++) {
                if (const Says says = channels.word(i, static_cast<uint32_t>(state), now); says != Says::nothing) { lines.push_back({ i, says, says == Says::back ? channels.lasted(i) / 1'000'000 : 0 }); }
            }
            now += 1'000'000;
        }
        return lines;
    };
    const std::vector<Line> once { { 1, Says::missing, 0 }, { 1, Says::back, 9 } };
    XCTAssertTrue(lines({ 0xf, 0xf, -1, 0xb, -1, 0x70b, 0x70b, 0x70b, -1, 0x70b, 0x70b, -1, 0xb, 0xb, 0xb, 0xf, 0xf, 0xf }) == once, @"four lightings and a slower mode: one line, and one when it is back");
    XCTAssertTrue(lines({ -1, 0xd, 0xf, 0xf, -1, 0xd, -1, 0xd, 0xf, 0xf, 0xd, 0xf, 0xd, 0xf }).empty(), @"one answer is none");
    XCTAssertTrue(lines({ 0x0, 0x0, 0x1, 0x1, 0xa, 0xa, 0x600, 0x600, 0x701, 0x701 }).empty(), @"no clock, or no channel at all: that is no channel that is missing");
    XCTAssertTrue(lines({ 0xb, 0xb, 0xf, 0xb, 0x0, 0x1, 0xb, 0xf, 0x0, 0xf }) == (std::vector<Line> { { 1, Says::missing, 0 } }), @"once there is not yet back");
    XCTAssertTrue(lines({ 0x3, 0x3, 0x7, 0x7, 0xf, 0xf }) == (std::vector<Line> { { 1, Says::missing, 0 }, { 2, Says::missing, 0 }, { 1, Says::back, 2 }, { 2, Says::back, 4 } }));
    XCTAssertTrue(lines({ 0xd, 0xd, 0xf, 0xf, 0xd, 0xd }) == (std::vector<Line> { { 0, Says::missing, 0 }, { 0, Says::back, 2 }, { 0, Says::missing, 0 } }), @"and each time anew");
}

/// One mode is refused, then a slower one, and both are pardoned when both are due
- (void)testWhatIsRefusedDoesNotBarWhatWasShown
{
    Desk desk;                                                  // 4K60 is good, somebody chooses 4K30, and that has a clock and no channels
    desk.starts(), desk.says = [](const Timing &timing, uint64_t after) { return timing.clock == k4K30.clock ? int64_t(1) : Desk::good(timing, after); };
    desk.chooses(1), desk.passes(12'000'000);
    XCTAssertTrue(!desk.judge.allows(k4K30, kFirmwares) && desk.judge.allows(k4K, kFirmwares) && !desk.judge.allows(mode(1920, 297'000'000), kFirmwares) && desk.mode == 0 && desk.isGood());
    for (const int64_t slow : { 0x0, 0x1 }) for (uint64_t rest = 40'000'000; rest <= 80'000'000; rest += 5'000'000) for (const bool hasShown : { true, false }) {
        Port port;                                              // both are refused, one after the other
        if (hasShown) { XCTAssertTrue(port.shown(k4K)); port.judge.beginAgain(true); }
        port.wants(k4K), port.says(60'000'000, 0x600), port.wants(k4K30), port.says(60'000'000, slow), port.wants(kOwn, true);
        XCTAssertTrue(!port.allows(k4K) && !port.allows(k4K30) && port.says(5'000'000, 0xf) == Verdict::good);
        port.dark(rest);
        for (uint32_t i = 0; i < 400; i++, port.now += 1'000'000) {
            const bool was = port.allows(k4K) || port.allows(k4K30), is = port.judge.pardons(port.now);
            XCTAssertEqual(is, !was && (port.allows(k4K) || port.allows(k4K30)), @"whoever is told of another list finds one");
        }
        XCTAssertTrue(port.allows(k4K) == (hasShown || slow == 0) && port.allows(k4K30) == (slow == 0), @"%llx %llu %d", slow, rest, hasShown);
    }
    Port sleeper;                                               // neither the fast one nor the next: all goes that is faster than the firmware's, also what was shown, and comes back
    XCTAssertTrue(sleeper.shown(mode(2560, 241'500'000)) && sleeper.shown(k4K));
    sleeper.wants(k4K), sleeper.says(100'000'000, 0x600), sleeper.wants(k4K30), sleeper.says(60'000'000, int64_t(0));
    XCTAssertTrue(!sleeper.allows(k4K) && !sleeper.allows(k4K30) && !sleeper.allows(mode(2560, 241'500'000)) && sleeper.allows(kOwn) && sleeper.allows(kSlow));
    sleeper.wants(kOwn, true);
    XCTAssertTrue(sleeper.go(3'600'000'000, [](uint32_t, uint64_t after) { return after < 1'000'000'000 ? int64_t(0) : 0xf; }) == Verdict::good && sleeper.judge.pardons(sleeper.now) && sleeper.allows(k4K) && sleeper.allows(k4K30) && sleeper.allows(mode(2560, 241'500'000)));
}

/// Shown since the plugging, and another one after it: it counts as good all the same. And a lighting anew that macOS's dark comes before is forgotten
- (void)testAModeThatWasGoodAndAnotherAfterIt
{
    Port port;
    XCTAssertTrue(port.shown(k4K) && port.shown(k4K30));
    port.wants(k4K);
    XCTAssertTrue(port.says(100'000'000, 0x600) == Verdict::refused && port.refused >= ModeJudge::kBlack);
    Port plugged;
    XCTAssertTrue(plugged.shown(k4K) && plugged.shown(k4K30));
    plugged.judge.beginAgain(true), plugged.wants(k4K);
    XCTAssertTrue(plugged.says(100'000'000, 0x600) == Verdict::refused && plugged.refused < ModeJudge::kBlack);
    for (const uint64_t later : { 1'000'000ull, 20'000'000ull, 3'600'000'000ull }) for (const bool isDark : { false, true }) {
        ModeJudge judge;                                        // the port could not be lit, as the word was not taken
        judge.begin(true), judge.lit(k4K, false, kFirmwares, true, 0);
        XCTAssertTrue(judge.word(true, 0x600, 3'000'000) == Verdict::lost && judge.anew() == 1);
        judge.ends(3'000'000);
        if (isDark) { judge.rests(); }
        judge.lit(k4K, false, kFirmwares, true, 3'000'000 + later);
        XCTAssertEqual(judge.anew(), isDark || later > ModeJudge::kStale ? 0u : 1u, @"%llu %d", later, isDark);
    }
}

- (void)testAPictureThatComesAndGoes                            // the monitor is awake and has it each time, for some seconds
{
    // From one to the next, and when it has to be over at the latest, in seconds: 0, never
    for (const auto &[every, most] : std::initializer_list<std::pair<uint64_t, uint64_t>> { { 5, 90 }, { 8, 130 }, { 9, 130 }, { 10, 140 }, { 12, 170 }, { 15, 210 }, { 30, 420 }, { 60, 960 }, { 120, 2'600 }, { 301, 0 }, { 600, 0 } }) {
        Desk desk;
        desk.starts(), desk.passes(200'000'000);
        bool isForgotten = false;
        desk.says = [&](const Timing &timing, uint64_t after) { return isForgotten && timing.clock > 340'000'000 ? int64_t(0x10f) : Desk::good(timing, after); };
        const uint64_t since = desk.now;
        uint64_t end = 0;
        while (desk.now - since < 36'000'000'000 && end == 0) {
            isForgotten = true, desk.drops();
            const uint32_t lights = desk.lights;
            for (uint32_t i = 0; i < 8 && desk.lights == lights; i++) { desk.passes(250'000); }
            isForgotten = false, desk.passes(every * 1'000'000 - 1'000'000);
            end = desk.mode != 0 ? (desk.now - since) / 1'000'000 : 0;
        }
        XCTAssertTrue(most == 0 ? end == 0 : end != 0 && end <= most && desk.isGood(), @"every %llu s: %llu", every, end);
    }
    Port only;                                                  // the last mode of the list stays
    only.wants(k4K, true);
    for (uint32_t n = 0; n < 40; n++) { only.judge.doubts(only.now), only.lights = 0, only.go(5'000'000, [](uint32_t light, uint64_t) { return light == 0 ? int64_t(0x10f) : kAll; }); }
    XCTAssertTrue(only.refused == 0 && only.allows(k4K));
    Port slow;                                                  // many lightings in vain before it is right, waking after waking: that is none, either
    XCTAssertTrue(slow.shown(k4K));
    for (uint32_t n = 0; n < 40; n++) { slow.dark(5'000'000), slow.wants(k4K), slow.lights = 0; XCTAssertTrue(slow.go(30'000'000, [](uint32_t light, uint64_t) { return light < 4 ? int64_t(0x600) : kAll; }) == Verdict::good, @"%u", n); }
    Desk wakes;                                                 // a drop after each waking, minutes apart, is none of it: 582, for ever
    wakes.starts();
    for (uint32_t n = 0; n < 500; n++) {
        bool isForgotten = false;
        wakes.sleeps(8'000'000), wakes.says = [&](const Timing &, uint64_t after) { return isForgotten ? int64_t(0) : after < 1'000'000 ? 0x600 : kAll; };
        wakes.wakes(), wakes.passes(2'000'000), isForgotten = true, wakes.drops(), wakes.passes(250'000), isForgotten = false, wakes.passes(5'000'000);
        XCTAssertTrue(wakes.hears == 0 && wakes.isGood());
    }
}

/// A new mode, and the line drops: its time begins anew, but not for ever; a word forgotten costs none of the lightings that are for the signal
- (void)testDropsDuringATrial
{
    Port port;
    port.wants(k4K);
    port.says(2'500'000, 0x600), port.judge.doubts(port.now);
    XCTAssertTrue(port.says(2'500'000, 0x600) == Verdict::waits && port.anew.empty());
    XCTAssertTrue(port.says(1'000'000, 0x600) == Verdict::lost && port.anew.size() == 1);
    Port forgets;
    forgets.wants(k4K);
    XCTAssertTrue(forgets.go(40'000'000, [&](uint32_t light, uint64_t) -> int64_t { return light < 4 ? 0x000 : light < 6 ? 0x600 : kAll; }) == Verdict::good && forgets.anew.size() == 5, @"%zu", forgets.anew.size());
    Port restless;                                              // a word forgotten each time: at once, and then ever later
    restless.wants(k4K);
    XCTAssertTrue(restless.says(60'000'000, 0x001) == Verdict::refused && restless.anew.size() == 5 && restless.refused > ModeJudge::kTrial && restless.refused < 18'000'000, @"%zu %llu", restless.anew.size(), restless.refused);
    XCTAssertTrue(restless.anew[0] < 1'000'000 && restless.anew[4] - restless.anew[3] > 4'000'000);
}

/// Up to 340 MHz a drop gives a mode its time anew, also one that comes late. But not for ever
- (void)testDropsInASlowMode
{
    for (const Timing &timing : { k4K30, kFast }) for (const uint64_t drop : { 12'000'000ull, 14'500'000ull, 25'000'000ull }) for (const bool isSilent : { false, true }) {
        Port port;                                              // it says nothing until the drop, and has the signal some seconds after it
        port.wants(timing), port.says(drop, kNothing);
        if (port.refused != 0) { XCTAssertTrue(drop > ModeJudge::kSilence); continue; }
        port.judge.doubts(port.now);
        XCTAssertTrue(port.says(3'000'000, isSilent ? kNothing : 0) == Verdict::waits && port.says(5'000'000, 0xf) == Verdict::good, @"%llu %d", drop, isSilent);
    }
    Port port;
    port.wants(k4K30);
    for (uint32_t i = 0; i < 100 && port.refused == 0; i++) { port.says(5'000'000, int64_t(0)), port.judge.doubts(port.now); }
    XCTAssertTrue(port.refused >= ModeJudge::kSlowTrial && port.refused < ModeJudge::kSlowTrial + 2 * ModeJudge::kPatience, @"%llu", port.refused);
}

/// Up to 340 MHz nothing is lit anew, and a mode that the monitor has shown before has twice the time after a new plugging
- (void)testAModeThatWasShownBeforeThePlugging
{
    Port port;
    XCTAssertTrue(port.shown(kFast));
    port.judge.beginAgain(true), port.wants(kFast);
    XCTAssertTrue(port.says(60'000'000, int64_t(0)) == Verdict::refused && port.anew.empty() && port.refused >= 2 * ModeJudge::kPatience && port.refused < 2 * ModeJudge::kPatience + 1'500'000);
    Port other;                                                 // another monitor has shown nothing
    XCTAssertTrue(other.shown(kFast));
    other.judge.begin(true), other.wants(kFast);
    XCTAssertTrue(other.says(60'000'000, int64_t(0)) == Verdict::refused && other.refused < ModeJudge::kPatience + 1'500'000);
    Port many;                                                  // it remembers some, the last ones
    for (uint32_t i = 0; i < 10; i++) { XCTAssertTrue(many.shown(mode(static_cast<uint16_t>(1000 + i), 200'000'000 + 1'000'000 * i))); }
    many.judge.beginAgain(true), many.wants(mode(1009, 209'000'000)), many.says(60'000'000, int64_t(0));
    XCTAssertTrue(many.refused >= 2 * ModeJudge::kPatience);
    many.judge.beginAgain(true), many.wants(mode(1000, 200'000'000)), many.says(60'000'000, int64_t(0));
    XCTAssertTrue(many.refused < 2 * ModeJudge::kPatience);
    Port often;                                                 // and one that is shown again and again does not push the others out
    XCTAssertTrue(often.shown(kFast));
    for (uint32_t i = 0; i < 20; i++) { XCTAssertTrue(often.shown(k4K)); }
    often.judge.beginAgain(true), often.wants(kFast), often.says(60'000'000, int64_t(0));
    XCTAssertTrue(often.refused >= 2 * ModeJudge::kPatience);
    Port slow;                                                  // a slow mode that is refused takes no other with it
    XCTAssertTrue(slow.shown(kFast));
    slow.wants(kSlow);
    XCTAssertTrue(slow.says(60'000'000, int64_t(0)) == Verdict::refused && !slow.allows(kSlow) && slow.allows(kFast) && slow.allows(kOwn));
}

- (void)testARefusalThatIsOnlyForNow
{
    Port port;                                                  // shown before, then refused after a new plugging: offered again in the dark, later each time
    XCTAssertTrue(port.shown(k4K));
    port.judge.beginAgain(true);
    uint64_t pause = ModeJudge::kPardon;
    for (uint32_t n = 0; n < 6; n++, pause = std::min(8 * pause, 512 * ModeJudge::kPardon)) {
        port.wants(k4K);
        XCTAssertTrue(port.says(60'000'000, 0x600) == Verdict::refused && !port.allows(k4K));
        const uint64_t refused = port.now;
        port.wants(k4K30), port.says(ModeJudge::kSteady / 2, 0xf);
        XCTAssertFalse(port.judge.offers(port.now) || port.judge.pardons(port.now));
        port.now += ModeJudge::kPardon + 1'000'000 - ModeJudge::kSteady / 2;
        XCTAssertEqual(port.judge.offers(port.now), n == 0);    // the one try while the port is lit is in testAModeThatWasShownIsTriedOnceMoreWhileThePortIsLit
        if (n != 0) XCTAssertFalse(port.judge.pardons(port.now) || port.judge.pardons(port.now + 100 * pause), @"while a picture is there nobody changes the list");
        port.judge.ends(port.now);
        XCTAssertFalse(port.judge.pardons(port.now + ModeJudge::kDark - 1));
        if (n != 0) { XCTAssertFalse(port.judge.pardons(refused + pause - 1'000'000)); }
        port.now = std::max(port.now + ModeJudge::kDark, refused + pause);
        XCTAssertTrue(port.judge.pardons(port.now) && port.allows(k4K) && !port.judge.pardons(port.now), @"%u", n);
    }
    for (const int64_t says : { 0x600, 0x60f, -1 }) for (const bool hasShown : { false, true }) {       // never shown: once, if it never had a clock, and has shown another mode since
        Port fresh;
        fresh.wants(k4K);
        XCTAssertTrue(fresh.says(60'000'000, says) == Verdict::refused);
        fresh.wants(k4K30), fresh.says(5'000'000, hasShown ? 0xf : 0x0), fresh.dark(ModeJudge::kPardon);
        const bool is = says != 0x60f && hasShown;
        XCTAssertTrue(fresh.judge.pardons(fresh.now) == is && fresh.allows(k4K) == is, @"%llx %d", says, hasShown);
        if (is) {
            fresh.wants(k4K), fresh.says(60'000'000, says), fresh.wants(k4K30), fresh.says(5'000'000, 0xf), fresh.dark(1'000 * ModeJudge::kPardon);
            XCTAssertFalse(fresh.judge.pardons(fresh.now) || fresh.allows(k4K));
        }
    }
    Port woken;                                                 // it had a clock in the mode before: that says nothing of this one. And the firmware's mode is asked about, too, if somebody has slept
    XCTAssertTrue(woken.shown(k4K30));
    woken.wants(k4K);
    XCTAssertTrue(woken.says(60'000'000, 0x600) == Verdict::refused);
    woken.wants(kOwn, true);
    XCTAssertTrue(woken.judge.asks(woken.now + ModeJudge::kFirst) && woken.says(5'000'000, 0xf) == Verdict::good);
    woken.dark(ModeJudge::kPardon);
    XCTAssertTrue(woken.judge.pardons(woken.now) && woken.allows(k4K));
    Port awake;
    awake.wants(k4K), awake.says(60'000'000, 0x60f), awake.wants(kOwn, true);
    XCTAssertTrue(!awake.allows(k4K) && !awake.judge.asks(awake.now + 60'000'000));
    Port deaf;                                                  // it did not take the word, several times
    XCTAssertTrue(deaf.shown(k4K));
    deaf.judge.tookNothing(k4K, kFirmwares, deaf.now), deaf.judge.tookNothing(kOwn, kFirmwares, deaf.now);
    XCTAssertTrue(!deaf.allows(k4K) && deaf.allows(kOwn) && deaf.allows(k4K30));
    deaf.dark(ModeJudge::kPardon);
    XCTAssertTrue(deaf.judge.pardons(deaf.now) && deaf.allows(k4K));
}

/// Whether another lighting is one of the same trial goes by who asked for it, and for what
- (void)testMacOSWantsAnotherModeInBetween
{
    Port port;
    port.wants(k4K);
    port.says(8'000'000, 0x600);
    XCTAssertEqual(port.anew.size(), 2u);
    port.judge.ends(port.now), port.wants(k4K30), port.says(3'000'000, 0xf), port.wants(k4K);
    port.says(8'000'000, 0x600);
    XCTAssertTrue(port.anew.size() == 2 && port.refused == 0);
    ModeJudge judge;                                            // lost, and before it is lit anew macOS sets another mode: that is one of its own
    judge.begin(true), judge.lit(k4K, false, kFirmwares, true, 0);
    XCTAssertTrue(judge.word(true, 0x10f, 1'000'000) == Verdict::lost && judge.anew() == 1);
    judge.ends(1'000'000), judge.lit(kSlow, false, kFirmwares, false, 1'100'000);
    XCTAssertEqual(judge.anew(), 0u);
}

- (void)testPulledOutSoonAfterANewMode                          // twice, by the user of a monitor that cannot say anything: the way back for whoever sees nothing
{
    for (const uint64_t after : { 5'000'000ull, 29'000'000ull, 40'000'000ull }) {
        for (const bool answers : { false, true }) {
            ModeJudge judge;
            judge.begin(answers);
            for (uint32_t pull = 1; pull <= 3; pull++) {
                judge.lit(kSlow, false, kFirmwares, false, 1'000'000), judge.pulledOut(1'000'000 + after), judge.beginAgain(answers);
                XCTAssertEqual(judge.allows(kSlow, kFirmwares), answers || after > ModeJudge::kNew || pull < 2, @"%llu, %u", after, pull);
                XCTAssertTrue(judge.allows(kOwn, kFirmwares));
            }
            judge.begin(answers);                               // another monitor
            XCTAssertTrue(judge.allows(kSlow, kFirmwares));
        }
    }
    ModeJudge judge;                                            // the last mode of the list never goes
    judge.begin(false);
    for (uint32_t pull = 0; pull < 3; pull++) { judge.lit(kSlow, true, kFirmwares, false, 0), judge.pulledOut(5'000'000), judge.beginAgain(false); }
    XCTAssertTrue(judge.allows(kSlow, kFirmwares));
    judge.begin(false);                                         // another mode between them: neither was pulled out twice
    for (uint32_t pull = 0; pull < 6; pull++) { judge.lit(pull % 2 ? kSlow : mode(1600, 70'000'000), false, kFirmwares, false, 0), judge.pulledOut(5'000'000), judge.beginAgain(false); }
    XCTAssertTrue(judge.allows(kSlow, kFirmwares) && judge.allows(mode(1600, 70'000'000), kFirmwares));
    judge.begin(false), judge.lit(kSlow, false, kFirmwares, false, 0), judge.ends(3'600'000'000);            // shown for an hour: a pull soon after a waking is no answer, however often
    for (uint64_t pull = 0; pull < 5; pull++) { judge.lit(kSlow, false, kFirmwares, false, 4'000'000'000), judge.pulledOut(4'005'000'000), judge.beginAgain(false); }
    XCTAssertTrue(judge.allows(kSlow, kFirmwares));
    judge.begin(false);                                         // in the dark, and told more than once
    for (uint32_t pull = 0; pull < 3; pull++) { judge.lit(kSlow, false, kFirmwares, false, 0), judge.ends(5'000'000), judge.pulledOut(6'000'000), judge.pulledOut(7'000'000), judge.beginAgain(false); }
    XCTAssertTrue(judge.allows(kSlow, kFirmwares));
}

- (void)testNobodyIsRefusedBecauseTheCableIsOut                 // HotPlug.hpp tells at the latest some twelve seconds after a new mode, and then the port is dark
{
    for (uint64_t out = 0; out <= 12'000'000; out += 100'000) {
        ModeJudge judge;
        uint64_t now = 0;
        judge.begin(true), judge.lit(kFast, false, kFirmwares, false, now);
        XCTAssertTrue(run(judge, now, out + 12'000'000, [&](uint64_t time) { return time < out ? int64_t(kLocked) : int64_t(-1); }) != Verdict::refused, @"%llu", out);
    }
}

- (void)testTheFirmwaresModeIsNeverRefused
{
    ModeJudge judge;
    judge.begin(true), judge.lit(kOwn, true, kFirmwares, false, 0);
    XCTAssertFalse(judge.asks(60'000'000));
}

- (void)testNobodyIsAskedInTheDark
{
    ModeJudge judge;
    judge.begin(true), judge.lit(kFast, false, kFirmwares, false, 0), judge.ends(0);
    XCTAssertFalse(judge.asks(60'000'000));
    judge.lit(kFast, false, kFirmwares, false, 100'000'000);                       // and the time begins anew
    XCTAssertTrue(judge.asks(101'000'000) && judge.word(true, 0, 101'000'000) == Verdict::waits);
}

- (void)testMoreThanItCanRemember
{
    ModeJudge judge;
    judge.begin(true);
    for (uint32_t i = 0; i < 40; i++) {
        uint64_t now = 100'000'000ull * i;
        const Timing one = mode(static_cast<uint16_t>(800 + i), 50'000'000 + i);
        judge.lit(one, false, kFirmwares, false, now);
        if (i == 0) {                                           // its no counts once it has said yes, also for a slow mode
            XCTAssertTrue(run(judge, now, 30'000'000, [](uint64_t) { return kLocked; }) == Verdict::good);
            continue;
        }
        XCTAssertTrue(run(judge, now, 30'000'000, [](uint64_t) { return 0; }) == Verdict::refused, @"%u", i);
        XCTAssertFalse(judge.allows(mode(static_cast<uint16_t>(800 + i), 50'000'000 + i), kFirmwares));
    }
}

@end
