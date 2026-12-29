//
//  ClocksTests.mm
//  BroadcomBCM2712Clocks
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Clocks.hpp against PretendBoard, a Raspberry Pi 5's firmware, in a pretended time.
//

#import <XCTest/XCTest.h>
#include <algorithm>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>
#include "../../BroadcomBCM2712Clocks/Clocks.hpp"
#include "PretendBoard.hpp"

namespace {

using Clocks::Outcome;
using Clocks::State;
constexpr uint64_t kSecond = 1'000'000, kMinute = 60 * kSecond, kHour = 60 * kMinute;
constexpr uint32_t kSet = 0x00038002;

struct Request {
    uint64_t at;
    uint32_t clock, rate, skipsTurbo;
};

struct Firmware {
    PretendBoard board;
    uint64_t now = 10 * kSecond;                                ///< Since the board's start
    uint64_t slow = 0;                                          ///< Microseconds for each question; 0: as on a Pi
    uint64_t silentUntil = 0;
    uint32_t silentFor = 0;                                     ///< Only this tag gets no answer
    bool noWay = false;                                         ///< A kernel without the function: no question reaches the board
    int endsWith = -1;                                          ///< The driver ends while this question, by number, is with the firmware
    bool ends = false;
    uint32_t questions = 0;
    uint64_t busy = 0;
    uint64_t lastEnd = 0, lastTook = 0;
    std::vector<uint32_t> tags, abouts;                         ///< and the first word: the clock
    std::vector<uint64_t> measured;                             ///< When ARM's clock was
    bool heardWell = false;                                     ///< The question before was about throttling, and the answer that all is well
    std::vector<Request> requests;
    std::vector<uint64_t> rests;
    std::vector<std::string> lines, details;
    uint64_t clearSince = 0;                                    ///< Since when each answer about throttling has said that all is well; ~0: the last one did not
    bool wasSlow = false;                                       ///< One of them did not
    uint64_t shortestClear = ~0ull;                             ///< When a clock was asked for
    std::function<void()> each = [] {};                         ///< Before each question

    uint64_t microseconds() const { return now; }
    void sleep(uint64_t microseconds) { now += microseconds; }
    bool ending() const { return ends; }
    void log(const char *text) { lines.push_back(text); }
    void detail(const char *text) { details.push_back(text); }

    Outcome ask(uint32_t tag, uint32_t *words, uint32_t count)
    {
        each();
        if (lastEnd != 0) {
            rests.push_back(now - lastEnd);
            XCTAssertGreaterThanOrEqual(now - lastEnd, std::clamp<uint64_t>(3 * lastTook, 1'000, kSecond));
        }
        tags.push_back(tag);
        abouts.push_back(tag == 0x00030080 ? 0 : words[0]);
        if (tag == 0x00030047 && words[0] == 3) { measured.push_back(now); }
        const bool heard = heardWell;
        heardWell = false;
        if (static_cast<int>(questions++) == endsWith) { ends = true; }
        if (tag == kSet) {
            XCTAssertEqual(count, 3u);
            requests.push_back({ now, words[0], words[1], words[2] });
            XCTAssertTrue(ends || heard);                       // never without knowing, right before, that nothing is wrong
            if (!ends && wasSlow) { shortestClear = std::min(shortestClear, clearSince == ~0ull ? 0 : now - clearSince); }
        }
        const bool silent = now < silentUntil || silentFor == tag;
        lastTook = silent ? 500'000 : slow != 0 ? slow : tag == 0x00030047 ? 11'400 : tag == 0x00030080 ? 1'300 : 1'000;
        now += lastTook;
        lastEnd = now;
        busy += lastTook;
        if (silent) {
            clearSince = ~0ull;                                 // who knows what is now
            return Outcome::timeout;
        }
        const Outcome outcome = !noWay && board.answer(tag, words, count, now) ? Outcome::good : Outcome::unsupported;
        if (tag == 0x00030080) {
            uint32_t said = board.slows;
            const bool known = outcome == Outcome::good && board.code == 0 && (board.says == nullptr || Clocks::parseThrottled(board.says, said));
            wasSlow = wasSlow || board.slowed != 0;
            heardWell = known && (said & 0xf) == 0;
            clearSince = heardWell ? std::min(clearSince, now) : ~0ull;
        }
        return outcome;
    }
};

struct Machine {
    Clocks::Keeper<Firmware> keeper;
    Firmware &firmware = keeper.firmware;
    PretendBoard &board = firmware.board;
    uint64_t next = 0;                                          ///< When the next look is due

    explicit Machine(bool wanted) : keeper(wanted) { next = firmware.now; }

    uint64_t look()
    {
        firmware.now = std::max(firmware.now, next);
        const uint64_t pause = keeper.look();
        next = firmware.now + pause;
        return pause;
    }
    /// All looks that are due within this time
    void run(uint64_t microseconds)
    {
        const uint64_t until = std::max(firmware.now, next - std::min<uint64_t>(next, 1)) + microseconds;
        while (next <= until) { look(); }
        firmware.now = std::max(firmware.now, until);
    }
    const Clocks::Shown &shown() const { return keeper.shown; }
    std::string log() const
    {
        std::string all;
        for (const std::string &line : firmware.lines) { all += line + "\n"; }
        return all;
    }
    /// Low voltage or heat that takes ARM's rate away, for so long, seen or not
    void slowFor(uint64_t microseconds, uint32_t bits = 0x1)
    {
        board.slows = bits;
        board.slowed |= bits;
        board.set[0] = 1500000000;
        run(microseconds);
        board.slows = 0;
    }
    size_t linesWith(const char *what) const { return static_cast<size_t>(std::count_if(firmware.lines.begin(), firmware.lines.end(), [&](const std::string &l) { return l.find(what) != std::string::npos; })); }
};

bool is(const Request &r, uint32_t clock, uint32_t rate) { return r.clock == clock && r.rate == rate && r.skipsTurbo == 0; }

} // namespace

@interface ClocksTests : XCTestCase
@end

@implementation ClocksTests

/// Nobody has to type anything. Only 0 switches it off
- (void)testWhoeverTypesNothingHasTheFullClocks
{
    XCTAssertTrue(Clocks::isWanted(false, 0));
    XCTAssertTrue(Clocks::isWanted(true, 1));                   // as loaders give it
    XCTAssertTrue(Clocks::isWanted(true, 2));
    XCTAssertFalse(Clocks::isWanted(true, 0));
}

/// Whatever happens: with bcm2712-full-clocks=0 no tag goes out that changes something.
- (void)testSwitchedOffItOnlyReads
{
    Machine m(Clocks::isWanted(true, 0));
    m.look();
    XCTAssertEqual(m.keeper.arm().measured, 2400030464u);
    XCTAssertEqual(m.keeper.core().measured, 910007424u);
    XCTAssertEqual(m.keeper.arm().largest, 2400000000u);
    XCTAssertEqual(m.keeper.arm().smallest, 1500000000u);
    XCTAssertEqual(m.keeper.core().largest, 910000000u);
    XCTAssertEqual(m.keeper.core().smallest, 500000000u);
    XCTAssertEqual(m.shown().temperature, 51600u);
    m.run(kHour);
    XCTAssertEqual(m.keeper.arm().measured, 1500030464u);
    XCTAssertEqual(m.keeper.core().measured, 500007424u);
    XCTAssertTrue(m.firmware.lines == (std::vector<std::string> {
        "started, only reads: ARM 2400 MHz, core 910 MHz, 51.6 C, throttled 0x0; the firmware gives ARM 1500 to 2400 MHz, core 500 to 910",
        "now ARM 1500 MHz, core 500 MHz, 51.6 C, throttled 0x0" }), @"%s", m.log().c_str());
    m.board.slows = 0x5; m.run(kHour);
    m.board.slows = 0; m.run(kHour);
    m.firmware.silentUntil = m.firmware.now + 10 * kMinute; m.run(kHour);
    m.board.largest[0] = 0; m.run(kHour);
    XCTAssertEqual(m.shown().state, State::reads);
    XCTAssertEqual(m.shown().throttled, 0x50000u);
    XCTAssertEqual(m.shown().slowdowns, 1u);
    m.firmware.ends = true;
    m.keeper.giveBack();
    XCTAssertEqual(m.board.changes, 0u);
    XCTAssertEqual(m.board.wrong, 0u);
    XCTAssertEqual(m.shown().requests, 0u);
    XCTAssertTrue(m.firmware.requests.empty());
    for (uint32_t tag : m.firmware.tags) { XCTAssertEqual(tag >> 12, 0x30u); }
    XCTAssertEqual(m.linesWith("ended"), 0u);
}

/// The first look, question by question: ARM before the core clock, the only request after the second question about throttling, and a measurement after it.
- (void)testTheFirstLook
{
    Machine m(true);
    m.look();
    XCTAssertTrue(m.firmware.tags == (std::vector<uint32_t> { 0x00030080, 0x00030004, 0x00030007, 0x00030004, 0x00030007, 0x00030002, 0x00030006, 0x00030047, 0x00030047, 0x00030080, 0x00038002,
        0x00030006, 0x00030047, 0x00030047 }));
    XCTAssertTrue(m.firmware.abouts == (std::vector<uint32_t> { 0, 3, 3, 4, 4, 3, 0, 3, 4, 0, 3, 0, 3, 4 }));
    XCTAssertEqual(m.board.wrong, 0u);
}

/// Once, with the rate that the firmware has named and the turbo's other settings, right in the first look. Then it stays, and nothing more is asked for or said.
- (void)testAsksForTheLargestRateOnce
{
    for (uint32_t largest : { 2400000000u, 2600000000u, 1800000000u }) {
        Machine m(true);
        m.board.largest[0] = largest;
        m.look();
        XCTAssertEqual(m.firmware.requests.size(), 1u);
        XCTAssertTrue(is(m.firmware.requests[0], 3, largest));
        XCTAssertEqual(m.keeper.arm().asked, largest);
        XCTAssertEqual(m.shown().state, State::holds);
        XCTAssertEqual(m.firmware.tags.back(), 0x00030047u);    // measured after it
        m.run(5 * kHour);
        XCTAssertEqual(m.board.changes, 1u);
        XCTAssertEqual(m.board.wrong, 0u);
        XCTAssertEqual(m.keeper.arm().measured, largest + 30464);
        XCTAssertEqual(m.keeper.core().measured, 910007424u);
        XCTAssertEqual(m.firmware.lines.size(), 2u, @"%s", m.log().c_str());
        XCTAssertEqual(m.shown().requests, 1u);
        XCTAssertEqual(m.shown().again, 0u);
        XCTAssertEqual(m.shown().state, State::holds);
    }
    Machine m(true);                                            // long after the turbo's end
    m.firmware.now = m.next = kHour;
    m.look();
    XCTAssertTrue(m.firmware.lines == (std::vector<std::string> {
        "started, asks for the full clocks: ARM 1500 MHz, core 500 MHz, 51.6 C, throttled 0x0; the firmware gives ARM 1500 to 2400 MHz, core 500 to 910",
        "ARM asked for 2400 MHz, before 1500: ARM 2400 MHz, core 910 MHz, 51.6 C, throttled 0x0" }), @"%s", m.log().c_str());
}

/// The turbo ends 60 s after the board's start and takes the rate with it, though it was asked for before: asked again, once, soon after, whenever macOS has started.
- (void)testAsksAgainWhenTheTurboEnds
{
    for (bool named : { true, false }) {
        for (uint64_t start : { 5, 10, 25, 38, 50, 58 }) {
            Machine m(true);
            m.firmware.now = m.next = start * kSecond;
            m.board.setEndsTurbo = false;
            m.board.endTakesBack = true;
            m.board.namesTurbosEnd = named;
            m.run(5 * kHour);
            XCTAssertEqual(m.firmware.requests.size(), 2u);
            XCTAssertGreaterThanOrEqual(m.firmware.requests[1].at, 60 * kSecond);
            XCTAssertLessThan(m.firmware.requests[1].at, (std::max<uint64_t>(60, start + 15) + (named ? 17 : 47)) * kSecond, @"%d %llu", named, start);
            XCTAssertEqual(m.board.arm(m.firmware.now), 2400000000u);
            XCTAssertEqual(m.board.core(m.firmware.now), 910000000u);
            XCTAssertEqual(m.linesWith("(try 1 of 4)"), 1u, @"%s", m.log().c_str());
            XCTAssertEqual(m.shown().state, State::holds);
        }
    }
}

/// A rate that comes late is waited for: asked for once.
- (void)testARateThatComesLate
{
    for (uint64_t late : { 100'000ull, 1 * kSecond, 6 * kSecond, 14 * kSecond }) {
        Machine m(true);
        m.firmware.now = m.next = kHour;
        m.board.late = late;
        m.run(kHour);
        XCTAssertEqual(m.firmware.requests.size(), 1u, @"%llu", late);
        XCTAssertEqual(m.shown().state, State::holds);
        XCTAssertEqual(m.keeper.arm().measured, 2400030464u);
    }
}

/// A rate that is gone a second after the request: asked again after 15 s.
- (void)testAsksAgainWhenTheRateIsTakenBack
{
    Machine m(true);
    m.board.takesBack = 1;
    m.look();
    XCTAssertEqual(m.keeper.arm().measured, 2400030464u);
    m.run(kMinute);
    XCTAssertEqual(m.firmware.requests.size(), 2u);
    XCTAssertTrue(is(m.firmware.requests[1], 3, 2400000000u));
    XCTAssertGreaterThanOrEqual(m.firmware.requests[1].at - m.firmware.requests[0].at, 15 * kSecond);
    XCTAssertLessThan(m.firmware.requests[1].at - m.firmware.requests[0].at, 31 * kSecond);
    XCTAssertEqual(m.keeper.arm().measured, 2400030464u);
    XCTAssertEqual(m.shown().again, 1u);
    XCTAssertEqual(m.shown().requests, 2u);
    XCTAssertTrue(m.firmware.lines.back() == "ARM had fallen to 1500 MHz, asked for 2400 MHz again (try 1 of 4): ARM 2400 MHz, core 910 MHz, 51.6 C, throttled 0x0", @"%s", m.log().c_str());
    m.run(5 * kHour);
    XCTAssertEqual(m.board.changes, 2u);
    XCTAssertEqual(m.firmware.lines.size(), 4u, @"%s", m.log().c_str());
    XCTAssertTrue(m.firmware.lines[2] == "now ARM 1500 MHz, core 500 MHz, 51.6 C, throttled 0x0", @"%s", m.log().c_str());      // seen before it is time to ask
}

/// A fall that the short question does not show is found by a measurement: soon after a request, and within five minutes and a look at any time.
- (void)testFindsAFallThatTheFirmwareDoesNotName
{
    for (uint64_t falls : { 20 * kSecond, 3 * kMinute, 2 * kHour + 7 * kSecond }) {
        Machine m(true);
        m.look();
        m.run(falls);
        const uint64_t fell = m.firmware.now;
        m.board.ceiling = 1500000000;
        m.run(6 * kMinute);
        XCTAssertGreaterThanOrEqual(m.firmware.requests.size(), 2u);
        XCTAssertLessThan(m.firmware.requests[1].at - fell, std::min(falls + 40 * kSecond, 5 * kMinute + 20 * kSecond));
    }
    Machine m(false);                                           // the turbo's end, without the argument
    m.board.namesTurbosEnd = false;
    m.look();
    m.run(100 * kSecond);
    XCTAssertEqual(m.keeper.arm().measured, 1500030464u);
}

- (void)testAsksForTheCoreClockOnlyIfItDoesNotFollow
{
    Machine m(true);
    m.board.coreFollows = false;
    m.look();
    XCTAssertEqual(m.firmware.requests.size(), 1u);             // it gets time to follow
    XCTAssertEqual(m.shown().state, State::waits);
    m.run(5 * kHour);
    XCTAssertEqual(m.firmware.requests.size(), 2u);
    XCTAssertTrue(is(m.firmware.requests[1], 4, 910000000u));
    XCTAssertGreaterThanOrEqual(m.firmware.requests[1].at - m.firmware.requests[0].at, 5 * kSecond);
    XCTAssertLessThan(m.firmware.requests[1].at - m.firmware.requests[0].at, 10 * kSecond);
    XCTAssertEqual(m.keeper.core().asked, 910000000u);
    XCTAssertEqual(m.keeper.core().measured, 910007424u);
    XCTAssertEqual(m.shown().state, State::holds);
    XCTAssertEqual(m.shown().again, 0u);
    XCTAssertTrue(m.firmware.lines.back() == "core asked for 910 MHz, before 500: ARM 2400 MHz, core 910 MHz, 51.6 C, throttled 0x0", @"%s", m.log().c_str());

    // One that never goes up: a few tries, ARM is not touched
    Machine n(true);
    n.board.coreFollows = false;
    n.board.measures[1] = 500000000;
    n.run(5 * kHour);
    XCTAssertEqual(n.firmware.requests.size(), 6u);
    XCTAssertTrue(std::all_of(n.firmware.requests.begin() + 1, n.firmware.requests.end(), [](const Request &r) { return is(r, 4, 910000000u); }));
    XCTAssertEqual(n.shown().state, State::leftAlone);
    XCTAssertEqual(n.linesWith("left alone"), 1u);

    // Rates that are not believable, or none, or a clock that is not measured: only ARM, and it is said
    for (int what = 0; what < 4; what++) {
        Machine o(true);
        o.board.coreFollows = false;
        if (what == 0) { o.board.largest[1] = 0; }
        if (what == 1) { o.board.smallest[1] = 950000000; o.board.set[1] = 400000000; }
        if (what == 2) { o.board.refuses = 0x00030047; o.board.refusesFor = 4; }
        if (what == 3) { o.board.ceiling = 1500000000; }        // ARM does not have its rate either
        o.run(kHour);
        XCTAssertTrue(std::all_of(o.firmware.requests.begin(), o.firmware.requests.end(), [](const Request &r) { return r.clock == 3; }), @"%d", what);
        XCTAssertEqual(o.shown().state, what == 3 ? State::leftAlone : State::onlyArm);
        XCTAssertEqual(o.linesWith("core stays as it is"), what == 3 ? 0u : 1u, @"%s", o.log().c_str());
        XCTAssertTrue(what == 3 || o.board.set[0] == 2400000000);
    }
}

/// The core clock falls by itself, for itself: asked for as ARM's is. Falls more than an hour apart are no row, and heat explains one.
- (void)testACoreClockThatFalls
{
    Machine m(true);
    m.board.coreFollows = false;
    m.run(kMinute);
    XCTAssertEqual(m.firmware.requests.size(), 2u);
    for (size_t i = 0; i < 12; i++) {
        m.run(66 * kMinute);
        m.board.set[1] = 500000000;
        m.run(6 * kMinute);                                     // the short question is about ARM only
        XCTAssertEqual(m.firmware.requests.size(), 3 + i);
        XCTAssertTrue(is(m.firmware.requests.back(), 4, 910000000u));
        XCTAssertEqual(m.keeper.core().tries, 1u);
        XCTAssertEqual(m.keeper.arm().tries, 0u);
    }
    XCTAssertEqual(m.shown().state, State::holds);
    m.run(66 * kMinute);
    m.board.set[1] = 500000000;                                 // with heat
    m.board.slows = 0x4;
    m.run(5 * kMinute);
    XCTAssertEqual(m.firmware.requests.size(), 14u);
    m.board.slows = 0;
    m.run(2 * kMinute);
    XCTAssertEqual(m.firmware.requests.size(), 15u);
    XCTAssertTrue(is(m.firmware.requests.back(), 4, 910000000u));
    XCTAssertEqual(m.keeper.core().tries, 0u);
    XCTAssertTrue(m.firmware.lines.back().find("core had fallen to 500 MHz, asked for 910 MHz again (after the slowdown)") != std::string::npos, @"%s", m.log().c_str());

    Machine n(true);                                            // the first request for it, after an unseen slowdown: a minute of calm, too
    n.board.slowed = 0x1;
    n.run(10 * kMinute);
    n.board.coreFollows = false;
    const uint64_t fell = n.firmware.now;
    n.run(10 * kMinute);
    XCTAssertEqual(n.firmware.requests.size(), 2u);
    XCTAssertGreaterThanOrEqual(n.firmware.requests.back().at - fell, kMinute);
}

/// A rate that never comes: five requests with growing pauses, one line, then nothing more, ever.
- (void)testLeavesAClockAloneAfterAFewTries
{
    for (int what = 0; what < 3; what++) {
        Machine m(true);
        m.firmware.now = m.next = kHour;
        if (what == 0) { m.board.ceiling = 2000000000; }
        if (what == 1) { m.board.refuses = kSet; }
        if (what == 2) { m.board.clamps = 2000000000; }         // and the answer says so
        m.run(100 * kHour);
        const auto &r = m.firmware.requests;
        XCTAssertEqual(r.size(), 5u);
        const uint64_t least[] = { 15, 30, 60, 120 };
        for (size_t i = 0; i + 1 < r.size() && i < 4; i++) {
            XCTAssertGreaterThanOrEqual(r[i + 1].at - r[i].at, least[i] * kSecond);
            XCTAssertLessThan(r[i + 1].at - r[i].at, (least[i] + 45) * kSecond);
        }
        XCTAssertEqual(m.shown().state, State::leftAlone);
        XCTAssertEqual(m.shown().requests, 5u);
        XCTAssertEqual(m.shown().again, 4u);
        XCTAssertEqual(m.linesWith("does not stay at 2400 MHz, though asked for 5 times in a row: left alone"), 1u, @"%s", m.log().c_str());
        XCTAssertEqual(m.firmware.lines.size(), 7u, @"%s", m.log().c_str());
        XCTAssertEqual(m.linesWith(", refused: "), what == 1 ? 5u : 0u);
        XCTAssertEqual(m.linesWith("since the board's start"), 0u);
        XCTAssertEqual(m.shown().silences, 0u);                 // a refusal is an answer
        XCTAssertTrue(m.keeper.arm().leftAlone && !m.keeper.core().leftAlone);
    }
}

/// One that comes back by itself between two measurements is not asked for on the strength of the old one.
- (void)testMeasuresBeforeItAsksAgain
{
    Machine m(true);
    m.firmware.now = m.next = kHour;
    m.board.ceiling = 1500000000;
    while (m.firmware.requests.size() < 2) { m.look(); }
    m.look();                                                   // measured, and too soon to ask
    XCTAssertEqual(m.firmware.requests.size(), 2u);
    XCTAssertEqual(m.keeper.arm().measured, 1500030464u);
    m.board.ceiling = 0;
    m.run(kHour);
    XCTAssertEqual(m.firmware.requests.size(), 2u);
    XCTAssertEqual(m.shown().state, State::holds);
}

/// Falls that are more than an hour apart are no row.
- (void)testAnHourWithoutTroubleBeginsAnew
{
    Machine m(true);
    m.look();
    for (int i = 0; i < 12; i++) {
        m.run(61 * kMinute);
        m.board.set[0] = 1500000000;
        m.run(kMinute);
        XCTAssertEqual(m.firmware.requests.size(), 2u + static_cast<size_t>(i));
        XCTAssertEqual(m.keeper.arm().tries, 1u);
    }
    // and those that are 58 minutes apart are
    Machine n(true);
    n.look();
    for (int i = 0; i < 12; i++) {
        n.run(57 * kMinute);
        n.board.set[0] = 1500000000;
        n.run(kMinute);
    }
    XCTAssertEqual(n.firmware.requests.size(), 5u);
    XCTAssertEqual(n.shown().state, State::leftAlone);
    // Heat is trouble as well: the calm has not become short again when it comes back soon after a long time of it
    Machine o(true);
    o.look();
    o.run(5 * kMinute);
    for (int i = 0; i < 2; i++) {
        o.board.slows = 0x4;
        o.run(70 * kMinute);
        o.board.slows = 0;
        if (i == 0) { o.run(10 * kMinute); }                    // the clock has come back by itself: nothing was asked for
    }
    XCTAssertEqual(o.firmware.requests.size(), 1u);
    o.board.set[0] = 1500000000;
    const uint64_t over = o.firmware.now;
    o.run(10 * kMinute);
    XCTAssertEqual(o.firmware.requests.size(), 2u);
    XCTAssertGreaterThanOrEqual(o.firmware.requests.back().at - over, 2 * kMinute);
}

/// While the firmware slows the board down, and for a minute after, nothing is asked for. A line when it begins and one when it is over.
- (void)testDoesNotFightHeatOrLowVoltage
{
    for (uint32_t bits : { 0x1u, 0x2u, 0x4u, 0x8u, 0x5u, 0xfu }) {
        Machine m(true);
        m.look();
        m.run(10 * kMinute);
        m.board.slows = bits;
        m.board.temperature = 82900;
        m.board.set[0] = 1500000000;                            // and it forgets the rate
        m.run(30 * kMinute);
        XCTAssertEqual(m.firmware.requests.size(), 1u);
        XCTAssertEqual(m.shown().state, State::slowed);
        XCTAssertEqual(m.shown().throttled, bits << 16 | bits);
        XCTAssertEqual(m.shown().slowdowns, 1u);
        XCTAssertEqual(m.shown().temperature, 82900u);
        XCTAssertEqual(m.firmware.lines.size(), 3u, @"%s", m.log().c_str());
        m.board.slows = 0;
        const uint64_t over = m.firmware.now;
        m.run(10 * kMinute);
        XCTAssertEqual(m.firmware.requests.size(), 2u);
        XCTAssertGreaterThanOrEqual(m.firmware.requests[1].at - over, 60 * kSecond);
        XCTAssertLessThan(m.firmware.requests[1].at - over, 80 * kSecond);
        XCTAssertEqual(m.keeper.arm().tries, 0u);               // the firmware had a reason
        XCTAssertEqual(m.shown().again, 1u);
        XCTAssertEqual(m.shown().state, State::holds);
        XCTAssertEqual(m.shown().throttled, bits << 16);
        m.run(5 * kHour);
        XCTAssertEqual(m.firmware.requests.size(), 2u);
        XCTAssertEqual(m.firmware.lines.size(), 4u, @"%s", m.log().c_str());
    }
    Machine m(true);                                            // the clock comes back by itself: nothing to ask for
    m.look();
    m.run(10 * kMinute);
    m.board.slows = 0x5;
    m.run(kMinute);
    XCTAssertTrue(m.firmware.lines.back() == "the firmware slows the board down (low voltage, throttled): ARM 1500 MHz, core 500 MHz, 51.6 C, throttled 0x50005", @"%s", m.log().c_str());
    m.board.slows = 0;
    m.run(10 * kMinute);
    XCTAssertTrue(m.firmware.lines.back() == "the firmware no longer slows the board down: ARM 2400 MHz, core 910 MHz, 51.6 C, throttled 0x50000", @"%s", m.log().c_str());
    XCTAssertEqual(m.firmware.requests.size(), 1u);
    m.board.set[0] = 1500000000;                                // a fall long after that has no reason that is named: it counts, and gets a minute of calm all the same
    const uint64_t fell = m.firmware.now;
    m.run(3 * kMinute);
    XCTAssertEqual(m.keeper.arm().tries, 1u);
    XCTAssertEqual(m.firmware.requests.size(), 2u);
    XCTAssertGreaterThanOrEqual(m.firmware.requests.back().at - fell, kMinute);
}

/// 8 s of low voltage after each request, which take the rate away: seen, as the driver looks closely then, and never answered with a request in less than a minute.
- (void)testAShortSlowdownAfterEachRequest
{
    for (uint32_t before : { 0u, 1u }) {                        // whether the board has had some already
        for (uint64_t lasts : { 5, 8, 20 }) {
            Machine m(true);
            m.firmware.now = m.next = kHour;
            m.board.slowed = before;
            size_t seen = 0;
            uint64_t until = 0, shortest = ~0ull;
            m.firmware.each = [&] {
                if (m.firmware.requests.size() != seen) {
                    if (seen != 0) { shortest = std::min(shortest, m.firmware.requests.back().at - until); }
                    seen = m.firmware.requests.size();
                    until = m.firmware.now + lasts * kSecond;
                    m.board.slows = 0x1;
                    m.board.slowed |= 0x1;
                    m.board.set[0] = 1500000000;
                } else if (m.board.slows != 0 && m.firmware.now >= until) {
                    m.board.slows = 0;
                }
            };
            m.run(6 * kHour);
            const auto &r = m.firmware.requests;
            XCTAssertGreaterThanOrEqual(shortest, 58 * kSecond, @"%u %llu: %s", before, lasts, m.log().c_str());
            XCTAssertGreaterThan(r.size(), 20u);
            XCTAssertLessThan(r.size(), 30u);
            XCTAssertTrue(r.size() > 8 && r[8].at - r[7].at >= 16 * kMinute);
            XCTAssertEqual(m.keeper.arm().tries, 0u);           // each had a reason
            XCTAssertEqual(m.linesWith("left alone"), 0u);
        }
    }
}

/// One between two looks, when the bits since the start are set already: nothing shows it but the fall. A minute of calm all the same, then 2, 4, 8, and then it is left alone.
- (void)testAShortSlowdownThatNobodySees
{
    Machine m(true);
    m.firmware.now = m.next = kHour;
    m.board.slowed = 0x1;
    size_t seen = 0;
    m.firmware.each = [&] {                                     // over before the next question
        if (m.firmware.requests.size() != seen) {
            seen = m.firmware.requests.size();
            m.board.set[0] = 1500000000;
        }
    };
    m.run(10 * kHour);
    const auto &r = m.firmware.requests;
    XCTAssertEqual(r.size(), 5u);
    for (size_t i = 0; i + 1 < r.size(); i++) {
        XCTAssertGreaterThanOrEqual(r[i + 1].at - r[i].at, kMinute << i);
        XCTAssertLessThan(r[i + 1].at - r[i].at, (kMinute << i) + 20 * kSecond);
    }
    XCTAssertEqual(m.shown().state, State::leftAlone);
    XCTAssertEqual(m.linesWith("(try 1 of 4, perhaps after a slowdown)"), 1u, @"%s", m.log().c_str());
    XCTAssertEqual(m.linesWith("left alone, perhaps because of what has been since the board's start: low voltage. ARM 1500 MHz"), 1u, @"%s", m.log().c_str());

    // 10 s every 100 s, between two looks as far as they come: never less than a minute after one
    Machine n(true);
    n.firmware.now = n.next = kHour;
    n.board.slowed = 0x1;
    n.run(5 * kMinute);
    XCTAssertEqual(n.firmware.requests.size(), 1u);
    uint64_t over = 0, shortest = ~0ull;
    for (int i = 0; i < 100; i++) {
        n.slowFor(10 * kSecond);
        over = n.firmware.now;
        const size_t before = n.firmware.requests.size();
        n.run(90 * kSecond);
        if (n.firmware.requests.size() != before) { shortest = std::min(shortest, n.firmware.requests[before].at - over); }
    }
    XCTAssertGreaterThanOrEqual(shortest, 58 * kSecond, @"%s", n.log().c_str());
}

/// In the minute before a request that has waited for calm it looks every 4 s, not sooner: 6 s of low voltage are seen then, and the calm begins anew.
- (void)testLooksCloselyBeforeARequest
{
    for (int what = 0; what < 2; what++) {                      // a fall that may have come from low voltage, and low voltage itself; two minutes of calm each
        for (bool again : { false, true }) {
            Machine m(true);
            m.look();
            m.run(5 * kMinute);
            m.slowFor(30 * kSecond);
            m.run(3 * kMinute);
            XCTAssertEqual(m.firmware.requests.size(), 2u);
            if (what == 0) {
                m.board.set[0] = 1500000000;
                m.run(3 * kMinute);
                XCTAssertEqual(m.keeper.arm().tries, 1u);
                m.board.set[0] = 1500000000;
            } else {
                m.slowFor(30 * kSecond);
            }
            const size_t before = m.firmware.requests.size();
            uint64_t over = m.firmware.now;
            if (again) {                                        // in the last minute
                m.run(95 * kSecond);
                XCTAssertEqual(m.firmware.requests.size(), before);
                m.board.slows = 0x1;
                m.run(6 * kSecond);
                m.board.slows = 0;
                over = m.firmware.now;
            }
            std::vector<uint64_t> looks;
            m.firmware.each = [&] { if (looks.empty() || m.firmware.now - looks.back() > kSecond) { looks.push_back(m.firmware.now); } };
            while (m.firmware.requests.size() == before) { m.look(); }
            const uint64_t at = m.firmware.requests.back().at;
            XCTAssertGreaterThanOrEqual(at - over, kMinute, @"%d %d", what, again);
            size_t rare = 0;
            for (size_t i = 0; i + 1 < looks.size(); i++) {
                if (looks[i] + kMinute >= at) { XCTAssertLessThan(looks[i + 1] - looks[i], 5 * kSecond, @"%d %d", what, again); }
                rare += looks[i + 1] - looks[i] > 14 * kSecond;
            }
            XCTAssertTrue(again || rare >= 2, @"%d: %zu", what, rare);
        }
    }
}

/// Low voltage that comes back while the firmware is silent, and is over just before it answers: that time was no calm.
- (void)testSlowdownDuringASilence
{
    for (int what = 0; what < 3; what++) {
        for (uint64_t silence : { 20, 40, 180, 1000 }) {
            Machine m(true);
            m.look();
            m.run(5 * kMinute);
            if (what == 2) { m.slowFor(kMinute); m.run(5 * kMinute); }      // the second in a row: two minutes of calm, and all of it anew
            if (what != 1) { m.slowFor(kMinute); } else { m.board.slowed = 0x1; m.run(kMinute); m.run(5 * kMinute); m.board.set[0] = 1500000000; }     // still slow, or a fall that is waited with
            m.run(20 * kSecond);
            const size_t before = m.firmware.requests.size();
            m.firmware.silentUntil = m.firmware.now + silence * kSecond;
            const uint64_t answers = m.firmware.silentUntil;
            m.run(silence * kSecond);
            m.run(30 * kMinute);
            XCTAssertEqual(m.firmware.requests.size(), before + 1, @"%d %llu: %s", what, silence, m.log().c_str());
            XCTAssertGreaterThanOrEqual(m.firmware.requests.back().at - answers, (what == 2 ? 2 : 1) * kMinute, @"%d %llu", what, silence);
        }
    }
}

/// Heat that begins in the middle of a look, when that has just heard that all is well.
- (void)testHeatThatBeginsDuringALook
{
    for (uint32_t tag : { 0x00030002u, 0x00030006u, 0x00030047u }) {
        Machine m(true);
        m.look();
        m.run(20 * kMinute);
        const size_t before = m.firmware.tags.size();
        m.board.set[0] = 1500000000;
        m.firmware.each = [&, tag] {                            // before the question after that one
            if (m.firmware.tags.size() > before && m.firmware.tags.back() == tag) { m.board.slows = 0x4; }
        };
        m.run(10 * kMinute);
        XCTAssertEqual(m.firmware.requests.size(), 1u);
        XCTAssertEqual(m.shown().state, State::slowed);
        XCTAssertEqual(m.shown().slowdowns, 1u);
        XCTAssertEqual(m.linesWith("slows the board down (throttled)"), 1u, @"%s", m.log().c_str());
        m.firmware.each = [] {};
        m.board.slows = 0;
        m.run(3 * kMinute);
        XCTAssertEqual(m.firmware.requests.size(), 2u);
        XCTAssertEqual(m.keeper.arm().tries, 0u);
    }
    Machine m(true);                                            // the same in the very first look
    m.firmware.each = [&] { m.board.slows = m.firmware.questions == 3 ? 0x1 : m.board.slows; };
    m.run(10 * kMinute);
    XCTAssertTrue(m.firmware.requests.empty());
}

/// The question about throttling right before a request gets no answer that can be read: nothing is asked for.
- (void)testCannotSeeRightBeforeARequest
{
    for (int what = 0; what < 3; what++) {
        Machine m(true);
        m.look();
        m.run(20 * kMinute);
        m.board.set[0] = 1500000000;
        int asked = 0;
        const uint32_t looks = static_cast<uint32_t>(m.shown().looks);
        uint32_t in = looks;
        m.firmware.each = [&] {
            if (m.shown().looks != in) { in = static_cast<uint32_t>(m.shown().looks); asked = 0; }
            const bool second = asked++ > 3;                    // after the two short questions and a measurement
            m.board.says = second && what == 0 ? "error=1" : nullptr;
            m.board.code = second && what == 1 ? 1 : 0;
            m.board.refuses = second && what == 2 ? 0x00030080 : 0;
        };
        m.run(10 * kMinute);
        XCTAssertEqual(m.firmware.requests.size(), 1u, @"%d", what);
        m.firmware.each = [&] { m.board.says = nullptr; m.board.code = 0; m.board.refuses = 0; };
        m.run(6 * kMinute);
        XCTAssertEqual(m.firmware.requests.size(), 2u, @"%d", what);
    }
}

/// Hot, and for two hours the firmware does not answer, or not about that. Then it is still hot, and the time without news is no time without heat.
- (void)testHeatThatLastsThroughSilence
{
    for (int what = 0; what < 2; what++) {
        Machine m(true);
        m.look();
        m.run(10 * kMinute);
        m.board.slows = 0x8;
        m.board.set[0] = 1500000000;
        m.run(kMinute);
        if (what == 0) { m.firmware.silentUntil = m.firmware.now + 2 * kHour; } else { m.board.refuses = 0x00030080; }
        m.run(2 * kHour);
        m.board.refuses = 0;
        m.run(kHour);
        XCTAssertEqual(m.firmware.requests.size(), 1u, @"%s", m.log().c_str());
        XCTAssertEqual(m.shown().state, State::slowed);
        XCTAssertEqual(m.shown().slowdowns, 1u);
        m.board.slows = 0;
        m.run(5 * kMinute);
        XCTAssertEqual(m.firmware.requests.size(), 2u);
        XCTAssertTrue(m.firmware.lines.back().find("asked for 2400 MHz again (after the slowdown): ARM 2400 MHz") != std::string::npos, @"%s", m.log().c_str());
    }
}

/// Hot or short of voltage at the start, or before it: first a minute without that.
- (void)testHeatAtTheStart
{
    Machine m(true);
    m.board.slows = 0x4;
    m.firmware.now = m.next = kHour;
    m.run(20 * kMinute);
    XCTAssertTrue(m.firmware.requests.empty());
    XCTAssertEqual(m.firmware.lines.size(), 2u, @"%s", m.log().c_str());
    m.board.slows = 0;
    m.run(2 * kMinute);
    XCTAssertEqual(m.firmware.requests.size(), 1u);

    Machine n(true);
    n.board.slowed = 0x1;
    n.look();
    XCTAssertTrue(n.firmware.requests.empty());
    XCTAssertEqual(n.linesWith("(low voltage)"), 1u, @"%s", n.log().c_str());
    n.run(2 * kMinute);
    XCTAssertEqual(n.firmware.requests.size(), 1u);
    XCTAssertGreaterThanOrEqual(n.firmware.requests[0].at, 70 * kSecond);
    XCTAssertEqual(n.shown().slowdowns, 1u);
}

/// One that comes back whenever the clock is up: the pauses grow to a quarter of an hour, so a supply that is too weak is not driven down each minute.
- (void)testHeatThatComesBack
{
    Machine m(true);
    m.look();
    m.run(kMinute);
    size_t seen = m.firmware.requests.size();
    uint64_t until = 0;
    m.firmware.each = [&] {
        if (m.firmware.requests.size() != seen) {               // each request brings half a minute of it, which takes the rate away
            seen = m.firmware.requests.size();
            until = m.firmware.now + 30 * kSecond;
            m.board.slows = 0x5;
            m.board.set[0] = 1500000000;
        } else if (m.board.slows != 0 && m.firmware.now >= until) {
            m.board.slows = 0;
        }
    };
    m.board.set[0] = 1500000000;
    m.run(12 * kHour);
    const auto &r = m.firmware.requests;
    XCTAssertLessThan(r.size(), 50u);
    XCTAssertGreaterThan(r.size(), 40u);
    const uint64_t least[] = { 60, 120, 240, 480, 960, 960, 960 };
    for (size_t i = 0; i < 7; i++) { XCTAssertGreaterThanOrEqual(r[i + 2].at - r[i + 1].at, (least[i] + 30) * kSecond); }
    for (size_t i = 8; i + 1 < r.size(); i++) { XCTAssertLessThan(r[i + 1].at - r[i].at, 18 * kMinute); }
    XCTAssertEqual(m.shown().slowdowns, r.size() - 1);
    XCTAssertGreaterThanOrEqual(m.firmware.shortestClear, 60 * kSecond);
    // It is over for more than an hour: the next one waits a minute again
    m.firmware.each = [] {};
    m.board.slows = 0;
    m.run(2 * kHour);
    m.board.slows = 0x1;
    m.run(kMinute);
    m.board.slows = 0;
    m.board.set[0] = 1500000000;
    const uint64_t over = m.firmware.now;
    m.run(2 * kMinute);
    XCTAssertLessThan(m.firmware.requests.back().at - over, 95 * kSecond);
    XCTAssertGreaterThan(m.firmware.requests.back().at, over);
}

/// It came and went between two looks: only the bits since the start show it, and it counts once.
- (void)testHeatBetweenTwoLooks
{
    Machine m(true);
    m.look();
    m.run(5 * kMinute);
    m.board.slowed = 0x4;
    m.board.set[0] = 1500000000;
    m.run(30 * kSecond);
    XCTAssertEqual(m.shown().state, State::slowed);
    XCTAssertEqual(m.shown().slowdowns, 1u);
    XCTAssertEqual(m.linesWith("(throttled)"), 1u, @"%s", m.log().c_str());
    XCTAssertEqual(m.firmware.requests.size(), 1u);
    m.run(2 * kMinute);
    XCTAssertEqual(m.firmware.requests.size(), 2u);
    m.board.slows = 0x1;                                        // another kind joins while the first lasts: one slowdown
    m.run(kMinute);
    m.board.slows = 0x3;
    m.run(kMinute);
    m.board.slows = 0x2;
    m.run(kMinute);
    XCTAssertEqual(m.shown().slowdowns, 2u);
}

- (void)testRatesThatAreNotBelievable
{
    const struct { uint32_t smallest, largest, measured; } all[] = {
        { 1500000000, 0, 0 }, { 0, 2400000000, 0 }, { 0, 0, 0 }, { 2400000000, 1500000000, 0 }, { 1500000000, 1499999999, 0 }, { 1500000000, 4000000001, 0 }, { 1500000000, ~0u, 0 },
        { 99999999, 2400000000, 0 }, { 1, 2, 0 }, { 1500000000, 2000000000, 2100000000 },
    };
    for (const auto &one : all) {
        Machine m(true);
        m.board.smallest[0] = one.smallest;
        m.board.largest[0] = one.largest;
        m.board.measures[0] = one.measured != 0 ? one.measured : 1500000000;
        m.firmware.now = m.next = kHour;                        // the turbo is long over
        m.run(3 * kHour);
        XCTAssertEqual(m.board.changes, 0u);
        XCTAssertEqual(m.shown().state, State::notBelieved);
        XCTAssertEqual(m.linesWith("not believable"), 1u, @"%s", m.log().c_str());
        XCTAssertEqual(m.firmware.lines.size(), 2u, @"%s", m.log().c_str());
        m.firmware.ends = true;
        m.keeper.giveBack();
        XCTAssertEqual(m.board.changes, 0u);
    }
    for (uint32_t clock : { 0u, 4u }) {                         // refused in the first look only, both or the core clock's: read again, and all is well
        for (uint32_t tag : { 0x00030004u, 0x00030007u }) {
            Machine m(true);
            m.board.coreFollows = false;
            m.board.refuses = tag;
            m.board.refusesFor = clock;
            m.look();
            XCTAssertEqual(m.shown().state, clock == 0 ? State::notBelieved : State::onlyArm);
            XCTAssertEqual(m.firmware.requests.size(), clock == 0 ? 0u : 1u);
            m.board.refuses = 0;
            m.run(2 * kMinute);
            XCTAssertEqual(m.firmware.requests.size(), 2u);
            XCTAssertEqual(m.board.set[0], 2400000000u);
            XCTAssertEqual(m.board.set[1], 910000000u);
            XCTAssertEqual(m.shown().state, State::holds);
            const auto count = std::count(m.firmware.tags.begin(), m.firmware.tags.end(), tag);
            m.run(kHour);
            XCTAssertEqual(std::count(m.firmware.tags.begin(), m.firmware.tags.end(), tag), count);     // and then no more
        }
    }
    for (uint32_t tag : { 0x00030004u, 0x00030007u }) {         // refused
        Machine m(true);
        m.board.refuses = tag;
        m.run(kHour);
        XCTAssertEqual(m.board.changes, 0u);
        XCTAssertEqual(m.shown().state, State::notBelieved);
    }
    const struct { uint32_t smallest, largest; } good[] = { { 1500000000, 1500000000 }, { 100000000, 4000000000 } };
    for (const auto &one : good) {
        Machine m(true);
        m.board.smallest[0] = one.smallest;
        m.board.largest[0] = one.largest;
        m.look();
        XCTAssertEqual(m.firmware.requests.size(), 1u);
        XCTAssertTrue(is(m.firmware.requests[0], 3, one.largest));
    }
}

/// Whoever does not know whether it is hot, or how fast it runs, changes nothing.
- (void)testAsksForNothingIfItCannotSee
{
    for (const char *says : { "", "throttled=", "throttled=0x", "throttled=0x5000g", "throttled=0x123456789", "throttled=50000", "error=1 error_msg=\"Command not registered\"", "0x0" }) {
        Machine m(true);
        m.board.says = says;
        m.run(kHour);
        XCTAssertEqual(m.board.changes, 0u, @"%s", says);
        XCTAssertEqual(m.shown().state, State::noThrottling);
        XCTAssertEqual(m.firmware.lines.size(), 3u, @"%s", m.log().c_str());        // with the turbo's end
        XCTAssertEqual(m.linesWith("does not say if it slows"), 1u);
    }
    Machine code(true);                                         // a good text beside a result code that says otherwise
    code.board.code = 0x80000001;
    code.run(kHour);
    XCTAssertEqual(code.board.changes, 0u);
    XCTAssertEqual(code.shown().state, State::noThrottling);
    for (const char *says : { "throttled=0x10", "throttled=0xfff0", "throttled=0x100000", "throttled=0xfff00000" }) {
        Machine m(true);                                        // bits that nobody has explained are not heat
        m.board.says = says;
        m.look();
        XCTAssertEqual(m.shown().state, State::holds, @"%s", says);
        XCTAssertEqual(m.shown().slowdowns, 0u);
        XCTAssertEqual(m.board.changes, 1u);
    }
    for (uint32_t tag : { 0x00030080u, 0x00030047u }) {
        Machine m(true);
        m.board.refuses = tag;
        m.run(kHour);
        XCTAssertEqual(m.board.changes, 0u);
        XCTAssertEqual(m.shown().state, tag == 0x00030080 ? State::noThrottling : State::notMeasured);
        m.board.refuses = 0;                                    // and it goes on when it can
        m.run(6 * kMinute);
        XCTAssertEqual(m.board.changes, 1u);
    }
    Machine m(true);                                            // the temperature is only shown
    m.board.refuses = 0x00030006;
    m.look();
    XCTAssertEqual(m.shown().temperature, 0u);
    XCTAssertEqual(m.board.changes, 1u);
}

/// A kernel without the function bcm2712-firmware: one line that says so, and none that says that something is asked for or that blames the firmware
- (void)testNoWayToTheFirmware
{
    for (bool wanted : { true, false }) {
        Machine m(wanted);
        m.firmware.noWay = true;
        m.run(kHour);
        XCTAssertEqual(m.firmware.requests.size(), 0u);
        XCTAssertEqual(m.shown().state, State::noWay);
        XCTAssertEqual(std::string(Clocks::kStates[static_cast<uint32_t>(m.shown().state)]), "nothing asked: no question reaches the firmware");
        XCTAssertEqual(m.log(), "no question reaches the firmware, the kernel may lack bcm2712-firmware: nothing is asked for\n");
        m.firmware.noWay = false;                               // the first answer: all begins as at a start, at once
        m.look();
        XCTAssertEqual(m.firmware.requests.size(), wanted ? 1u : 0u);
        XCTAssertEqual(m.shown().state, wanted ? State::holds : State::reads);
        XCTAssertEqual(m.firmware.lines.size(), wanted ? 3u : 2u);
        XCTAssertEqual(m.firmware.lines[1].rfind(wanted ? "started, asks for the full clocks: ARM 1500 MHz" : "started, only reads: ARM 1500 MHz", 0), 0u, @"%s", m.log().c_str());
        XCTAssertNotEqual(m.firmware.lines[1].find("ARM 1500 to 2400 MHz"), std::string::npos);
    }
    Machine m(true);                                            // one that has been silent is there
    m.firmware.silentUntil = m.firmware.now + kSecond;
    m.look();
    m.firmware.noWay = true;
    m.look();
    XCTAssertEqual(m.shown().state, State::noThrottling);
}

/// The words with which a Pi's firmware answers. A measurement's answer has 0 where the others repeat the clock's number.
- (void)testTheWordsOfARealAnswer
{
    struct Real {
        uint64_t now = 0;
        std::vector<Request> requests;
        uint64_t microseconds() const { return now; }
        void sleep(uint64_t microseconds) { now += microseconds; }
        bool ending() const { return false; }
        void log(const char *) {}
        void detail(const char *) {}
        Outcome ask(uint32_t tag, uint32_t *words, uint32_t)
        {
            now += 1'000;
            const struct { uint32_t tag, about, first, second; } all[] = {
                { 0x00030047, 3, 0, 0x8f0d9c00 }, { 0x00030047, 4, 0, 0x363da980 }, { 0x00030002, 3, 3, 0x8f0d1800 }, { 0x00030004, 3, 3, 0x8f0d1800 }, { 0x00030007, 4, 4, 0x1dcd6500 },
                { 0x00030007, 3, 3, 1500000000 }, { 0x00030004, 4, 4, 910000000 }, { 0x00030006, 0, 0, 49300 },     // the driver's log has only the numbers of these; the first words follow the rule
            };
            if (tag == 0x00030080) {
                words[0] = 0;
                strlcpy(reinterpret_cast<char *>(words + 1), "throttled=0x0", 57 * 4);
                return Outcome::good;
            }
            if (tag == kSet) {
                requests.push_back({ now, words[0], words[1], words[2] });
                return Outcome::good;
            }
            for (const auto &one : all) {
                if (one.tag == tag && one.about == words[0]) {
                    words[0] = one.first;
                    words[1] = one.second;
                    return Outcome::good;
                }
            }
            XCTFail(@"tag %08x about %u", tag, words[0]);
            return Outcome::unsupported;
        }
    };
    for (bool wanted : { false, true }) {
        Clocks::Keeper<Real> keeper(wanted);
        keeper.look();
        XCTAssertEqual(keeper.arm().measured, 2400033792u);     // a little over the largest: no reason not to believe it
        XCTAssertEqual(keeper.core().measured, 910010752u);
        XCTAssertEqual(keeper.shown.state, wanted ? State::holds : State::reads);
        XCTAssertEqual(keeper.firmware.requests.size(), wanted ? 1u : 0u);
        XCTAssertTrue(!wanted || (keeper.firmware.requests[0].clock == 3 && keeper.firmware.requests[0].rate == 2400000000));
    }
}

- (void)testAnswersAboutAnotherClock
{
    Machine repeated(true);                                     // a firmware that repeats the number here, too, is as good
    repeated.board.measuredAs = PretendBoard::kRepeated;
    repeated.look();
    XCTAssertEqual(repeated.keeper.arm().measured, 2400030464u);
    XCTAssertEqual(repeated.keeper.core().measured, 910007424u);
    XCTAssertEqual(repeated.board.changes, 1u);
    Machine another(true);
    another.board.measuredAs = 5;
    another.run(kHour);
    XCTAssertEqual(another.keeper.arm().measured, 0u);
    XCTAssertEqual(another.shown().state, State::notMeasured);
    XCTAssertEqual(another.board.changes, 0u);
    for (uint32_t tag : { 0x00030004u, 0x00030007u }) {         // only a measurement may have 0 there
        Machine m(true);
        m.board.misnames = tag;
        m.run(kHour);
        XCTAssertEqual(tag == 0x00030004 ? m.keeper.arm().largest : m.keeper.arm().smallest, 0u);
        XCTAssertEqual(m.shown().state, State::notBelieved);
        XCTAssertEqual(m.board.changes, 0u);
    }
}

- (void)testParsesTheAnswerAboutThrottling
{
    const struct { const char *text; bool good; uint32_t value; } all[] = {
        { "throttled=0x0", true, 0 }, { "throttled=0x50005", true, 0x50005 }, { "throttled=0xE0008\n", true, 0xe0008 }, { "throttled=0xffffffff", true, 0xffffffff },
        { "throttled=0xabcdef09", true, 0xabcdef09 }, { "throttled=0x1ffffffff", false, 77 }, { "throttled=0x", false, 77 }, { "throttled=0x 1", false, 77 }, { "throttled=0x5:", false, 77 },
        { "throttled=0xG", false, 77 }, { "throttled=0x@", false, 77 }, { "Throttled=0x1", false, 77 }, { "", false, 77 },
    };
    for (const auto &one : all) {
        uint32_t value = 77;
        const bool good = Clocks::parseThrottled(one.text, value);
        XCTAssertEqual(good, one.good, @"%s", one.text);
        if (good) { XCTAssertEqual(value, one.value, @"%s", one.text); }
    }
}

/// The pauses grow to a quarter of an hour. What was asked for in vain is measured, not asked for again blindly.
- (void)testSilence
{
    Machine m(true);
    m.firmware.silentUntil = 3 * kHour;
    const uint64_t pauses[] = { 15, 30, 60, 120, 240, 480, 900, 900, 900 };
    for (uint64_t pause : pauses) {
        const uint32_t before = m.firmware.questions;
        XCTAssertEqual(m.look(), pause * kSecond);
        XCTAssertEqual(m.firmware.questions, before + 1);       // the first silence ends the look
    }
    XCTAssertEqual(m.shown().state, State::silent);
    XCTAssertEqual(m.shown().silences, 9u);
    XCTAssertTrue(m.firmware.lines == std::vector<std::string> { "started, asks for the full clocks: the firmware does not answer yet" }, @"%s", m.log().c_str());
    m.firmware.silentUntil = 0;
    m.look();
    XCTAssertEqual(m.firmware.requests.size(), 1u);
    XCTAssertEqual(m.shown().state, State::holds);
    XCTAssertEqual(m.firmware.lines.size(), 2u, @"%s", m.log().c_str());
    XCTAssertEqual(m.linesWith("ARM asked for 2400 MHz"), 1u);
    XCTAssertLessThan(m.look(), 60 * kSecond);
    m.firmware.silentUntil = m.firmware.now + kSecond + 15 * kSecond;
    XCTAssertEqual(m.look(), 900 * kSecond);                    // soon after that: the pauses go on where they were
    m.run(70 * kMinute);
    m.firmware.silentUntil = m.next + kSecond;                  // later than an hour, for a moment
    XCTAssertEqual(m.look(), 15 * kSecond);                     // the pauses begin anew
    m.run(kMinute);
    XCTAssertEqual(m.linesWith("the firmware does not answer"), 3u, @"%s", m.log().c_str());
    XCTAssertEqual(m.linesWith("the firmware answers again: ARM 2400"), 2u, @"%s", m.log().c_str());
    XCTAssertEqual(m.firmware.requests.size(), 1u);

    m.run(70 * kMinute);                                        // whatever happened meanwhile is seen at once: it measures
    m.look();
    m.firmware.silentUntil = m.firmware.now + 16 * kSecond;
    m.look();
    XCTAssertEqual(m.shown().state, State::silent);
    m.look();
    XCTAssertEqual(m.shown().state, State::holds);
    XCTAssertGreaterThan(m.shown().lastMeasured, m.shown().lastLook);

    Machine days(true);                                         // for days: the pause stays at its longest
    days.firmware.silentUntil = ~0ull;
    for (int i = 0; i < 300; i++) { XCTAssertEqual(days.look(), i < 6 ? (15 * kSecond) << i : 900 * kSecond); }

    // Each question in turn gets no answer
    for (uint32_t tag : { 0x00030002u, 0x00030004u, 0x00030006u, 0x00030007u, 0x00030047u, 0x00030080u, kSet }) {
        Machine n(true);
        n.firmware.silentFor = tag;
        n.look();
        XCTAssertEqual(n.shown().state, State::silent);
        XCTAssertEqual(n.firmware.tags.back(), tag);
        XCTAssertEqual(n.firmware.requests.size(), tag == kSet ? 1u : 0u);
        XCTAssertEqual(n.keeper.arm().requests, tag == kSet ? 1u : 0u);         // it may have been carried out
        n.firmware.silentFor = 0;
        n.run(5 * kMinute);
        XCTAssertEqual(n.firmware.requests.size(), tag == kSet ? 2u : 1u);
        XCTAssertEqual(n.shown().again, tag == kSet ? 1u : 0u);
        XCTAssertTrue(tag != kSet || n.firmware.requests[1].at - n.firmware.requests[0].at >= 15 * kSecond);
        XCTAssertEqual(n.shown().state, State::holds);
        XCTAssertEqual(n.board.set[0], 2400000000u);
        XCTAssertEqual(n.board.wrong, 0u);
    }
}

/// Of one core: 0.025 % with the times of a Pi, and never more than 0.06 %, whatever changes all the time, how long the questions take, or how often there is no answer.
/// Only a firmware that takes almost half a second for each question comes to 0.3 %.
- (void)testShareOfACore
{
    const auto share = [](const Machine &m) { return static_cast<double>(m.firmware.busy) / (24.0 * kHour); };
    for (bool wanted : { false, true }) {
        Machine m(wanted);
        m.run(24 * kHour);
        XCTAssertLessThan(share(m), 0.00026);
        XCTAssertGreaterThan(m.shown().looks, 24u * 3600 / 16);
        XCTAssertEqual(m.shown().all, m.firmware.busy);
        XCTAssertEqual(m.shown().questions, m.firmware.questions);
        XCTAssertEqual(m.shown().longest, 11'400u);
        XCTAssertLessThan(m.firmware.now - m.shown().lastLook, 16 * kSecond);
        XCTAssertLessThan(m.firmware.now - m.shown().lastMeasured, 5 * kMinute + 16 * kSecond);
        for (int what = 0; what < 6; what++) {                  // something is different at each look
            Machine n(wanted);
            n.firmware.now = n.next = kHour;
            for (uint32_t i = 0; n.firmware.now < 25 * kHour; i++) {
                const bool odd = i % 2 != 0;
                if (what == 0) { n.board.slows = odd ? 0x1 : 0; }
                if (what == 1) { n.board.says = odd ? "throttled=0x10" : "throttled=0x0"; }
                if (what == 2) { n.board.set[0] = odd ? 2400000000 : 1500000000; }
                if (what == 3) { n.firmware.silentUntil = odd ? n.next + 1 : 0; }
                if (what == 4) { n.board.refuses = odd ? 0x00030047 : 0; }
                if (what == 5) { n.board.largest[1] = 0; }
                n.look();
            }
            XCTAssertLessThan(share(n), 0.00065, @"%d %d", wanted, what);
            // a rate that is not believable is read again when it is measured, not in each look
            XCTAssertLessThan(std::count(n.firmware.tags.begin(), n.firmware.tags.end(), 0x00030004u), 24 * 13 + 10, @"%d", what);
        }
        Machine silent(wanted);
        silent.firmware.silentUntil = ~0ull;
        silent.run(24 * kHour);
        XCTAssertLessThan(share(silent), 0.0006);
    }
    // Slow ones: what the questions take is paid for with longer pauses, up to 15 minutes
    for (uint64_t slow : { 5'000ull, 12'000ull, 25'000ull, 100'000ull, 450'000ull }) {
        Machine m(true);
        m.firmware.slow = slow;
        const uint64_t first = m.look();
        XCTAssertTrue(first == 4 * kSecond || slow > 25'000);   // a first look that somebody else has held up is not paid for
        m.run(24 * kHour);
        XCTAssertLessThan(share(m), slow == 450'000 ? 0.003 : 0.0006, @"%llu", slow);
        uint64_t longest = 0;
        for (int i = 0; i < 100; i++) { longest = std::max(longest, m.look()); }
        XCTAssertLessThanOrEqual(longest, 15 * kMinute, @"%llu", slow);
        XCTAssertTrue(slow > 25'000 || longest < 6 * kMinute, @"%llu: %llu", slow, longest);        // with a measurement in the look
        XCTAssertEqual(m.board.changes, 1u);
        XCTAssertEqual(*std::min_element(m.firmware.rests.begin(), m.firmware.rests.end()), std::min<uint64_t>(3 * slow, kSecond));
    }
}

/// If nothing happens: after 15 s, 30 s and so on up to five minutes. A request begins that anew, with one more after 4 s, as the short question names another rate then.
- (void)testMeasuresMoreAndMoreSeldom
{
    const auto compare = [&](const std::vector<uint64_t> &measured, size_t from, std::vector<uint64_t> pauses) {
        XCTAssertGreaterThan(measured.size(), from + pauses.size());
        for (size_t i = 0; i < pauses.size() && from + i + 1 < measured.size(); i++) {
            const uint64_t pause = measured[from + i + 1] - measured[from + i];
            XCTAssertGreaterThanOrEqual(pause, pauses[i] * kSecond - 100'000, @"%zu", i);
            XCTAssertLessThan(pause, (pauses[i] + (pauses[i] < 15 ? 1 : 16)) * kSecond, @"%zu", i);
        }
    };
    Machine m(false);
    m.board.turboEnds = 0;
    m.run(kHour);
    compare(m.firmware.measured, 0, { 15, 30, 60, 120, 240, 300, 300, 300 });
    Machine n(true);
    n.look();
    n.run(2 * kHour);
    n.board.set[0] = 1500000000;
    while (n.firmware.requests.size() < 2) { n.look(); }
    const size_t from = n.firmware.measured.size() - 1;         // the one after the request
    n.run(kHour);
    XCTAssertEqual(n.firmware.requests.size(), 2u);
    compare(n.firmware.measured, from, { 4, 30, 60, 120, 240, 300, 300, 300 });
}

/// Stopped while any of the first look's questions is with the firmware: none comes after it but what gives the clocks back.
- (void)testEnd
{
    for (int question = 0; question < 16; question++) {
        Machine m(true);
        m.board.coreFollows = false;
        m.look();
        const int before = static_cast<int>(m.firmware.questions);
        m.firmware.endsWith = before + question;
        while (!m.firmware.ends) { m.look(); }
        const uint32_t then = m.firmware.questions;
        XCTAssertEqual(static_cast<int>(then), before + question + 1);
        const size_t asked = m.firmware.requests.size();
        m.keeper.giveBack();
        XCTAssertEqual(m.firmware.requests.size(), asked + asked);      // each clock that was asked for
        XCTAssertTrue(is(m.firmware.requests.back(), 3, 1500000000u));
        XCTAssertTrue(asked == 1 || is(m.firmware.requests[asked], 4, 500000000u));
        XCTAssertEqual(m.board.set[0], 1500000000u);
        XCTAssertEqual(m.board.set[1], 500000000u);
        XCTAssertEqual(m.board.wrong, 0u);
        XCTAssertTrue(m.firmware.lines.back() == "ended: ARM asked for 1500 MHz, its smallest rate");
        XCTAssertEqual(m.linesWith("ended: core asked for 500 MHz, its smallest rate"), asked == 1 ? 0u : 1u);
        XCTAssertEqual(m.keeper.arm().asked, 1500000000u);
        XCTAssertEqual(m.keeper.core().asked, asked == 1 ? 0u : 500000000u);
    }
    for (int question = 0; question < 10; question++) {         // before the first request: nothing to give back
        Machine m(true);
        m.firmware.endsWith = question;
        m.look();
        m.keeper.giveBack();
        XCTAssertEqual(static_cast<int>(m.firmware.questions), question + 1);
        XCTAssertEqual(m.board.changes, 0u);
    }
    Machine m(true);                                            // a silent firmware is left alone
    m.look();
    m.firmware.silentUntil = ~0ull;
    m.look();
    const uint32_t then = m.firmware.questions;
    m.firmware.ends = true;
    m.keeper.giveBack();
    XCTAssertEqual(m.firmware.questions, then);
    XCTAssertTrue(m.firmware.lines.back() == "ended: the firmware does not answer, the clocks stay as they are");
    Machine n(true);                                            // and one that falls silent then is asked once
    n.board.coreFollows = false;
    n.run(kMinute);
    n.firmware.silentUntil = ~0ull;
    n.firmware.ends = true;
    const size_t asked = n.firmware.requests.size();
    n.keeper.giveBack();
    XCTAssertEqual(n.firmware.requests.size(), asked + 1);
    XCTAssertEqual(n.linesWith("ended: the firmware did not take core's smallest rate, 500 MHz: no answer, nothing more is asked"), 1u);
    XCTAssertEqual(n.linesWith("ended"), 1u);
    for (int what = 0; what < 2; what++) {                      // the core clock is refused, at the end or always: ARM is given back all the same
        Machine o(true);
        o.board.coreFollows = false;
        if (what == 0) { o.run(kMinute); }
        o.board.refuses = kSet;
        o.board.refusesFor = 4;
        o.run(20 * kMinute);
        o.firmware.ends = true;
        o.keeper.giveBack();
        XCTAssertTrue(is(o.firmware.requests.back(), 3, 1500000000u));
        XCTAssertEqual(o.board.set[0], 1500000000u);
        XCTAssertEqual(o.linesWith("ended: the firmware did not take core's smallest rate, 500 MHz: refused"), 1u, @"%s", o.log().c_str());
        XCTAssertEqual(o.linesWith("ended: ARM asked for 1500 MHz, its smallest rate"), 1u);
        XCTAssertEqual(o.linesWith("did not take ARM"), 0u);
    }
    Machine refused(true);                                      // and if ARM is, that is said
    refused.look();
    refused.board.refuses = kSet;
    refused.firmware.ends = true;
    refused.keeper.giveBack();
    XCTAssertTrue(refused.firmware.lines.back() == "ended: the firmware did not take ARM's smallest rate, 1500 MHz: refused");
}

/// Ending the driver waits for one question that is under way, and for two of its own with their rests: 5 s if each takes almost a second.
- (void)testTheEndDoesNotTakeLong
{
    uint64_t longest = 0;
    for (uint32_t question = 0; question < 20; question++) {
        Machine m(true);
        m.board.coreFollows = false;
        m.run(2 * kMinute);
        const uint32_t before = m.firmware.questions;
        uint64_t at = 0;
        m.firmware.each = [&] {
            if (!m.firmware.ends && m.firmware.questions == before + question) {
                m.firmware.ends = true;
                at = m.firmware.now;
                m.firmware.slow = 990'000;
            }
        };
        while (!m.firmware.ends) { m.look(); }
        m.keeper.giveBack();
        longest = std::max(longest, m.firmware.now - at);
    }
    XCTAssertLessThan(longest, 5 * kSecond);
    XCTAssertGreaterThan(longest, 2 * kSecond);
}

/// Somebody else moves the clock all day: a few lines, then one in five minutes, and in the end the log says how it is.
- (void)testDoesNotFloodTheLog
{
    Machine m(false);
    m.look();
    for (int i = 0; i < 24 * 60; i++) {
        m.board.set[0] = i % 2 == 0 ? 2400000000 : 1500000000;
        m.run(kMinute);
    }
    XCTAssertLessThan(m.firmware.lines.size(), 1u + 5 + 24 * 12);
    XCTAssertGreaterThan(m.firmware.lines.size(), 24u * 11);
    XCTAssertGreaterThan(m.firmware.details.size(), 1000u);
    m.run(20 * kMinute);
    XCTAssertTrue(m.firmware.lines.back().starts_with("now ARM 1500 MHz, core 500 MHz"), @"%s", m.firmware.lines.back().c_str());
    m.run(kHour);
    const size_t before = m.firmware.lines.size();
    for (int i = 0; i < 6; i++) {                               // after an hour of rest there is room for four again
        m.board.set[0] = i % 2 == 0 ? 2400000000 : 1500000000;
        m.run(20 * kSecond);
    }
    XCTAssertEqual(m.firmware.lines.size(), before + 4);
    m.run(3 * kMinute + 10 * kSecond);
    XCTAssertEqual(m.firmware.lines.size(), before + 4);        // it is as it was last said
    m.board.set[0] = 2400000000;                                // the next one is due five minutes after the first of the four, not after the last
    m.run(20 * kSecond);
    XCTAssertEqual(m.firmware.lines.size(), before + 5);
    m.run(5 * kHour);
    XCTAssertEqual(m.firmware.lines.size(), before + 5);
}

- (void)testMargins
{
    Clocks::Clock clock { 3, "ARM" };
    clock.smallest = 1500000000;
    clock.largest = 2400000000;
    const struct { uint32_t measured; bool below; } all[] = { { 0, false }, { 2352000000, false }, { 2351999999, true }, { 2400030464, false }, { 1500000000, true }, { 1, true } };
    for (const auto &one : all) {
        clock.measured = one.measured;
        XCTAssertEqual(Clocks::isBelow(clock), one.below, @"%u", one.measured);
    }
    XCTAssertEqual(Clocks::rateFor(clock), 2400000000u);
    Machine m(false);
    m.board.measures[0] = 1499500000;                           // is said as 1500
    m.board.measures[1] = 499499999;
    m.board.temperature = 60049;
    m.look();
    XCTAssertTrue(m.firmware.lines[0].starts_with("started, only reads: ARM 1500 MHz, core 499 MHz, 60.0 C, throttled 0x0;"), @"%s", m.log().c_str());
}

/// A thousand days at random. Whatever the firmware does: only the two clocks, only their largest rate, never within a minute of heat, no more than five times an hour or so, and
/// in the end, when all is well for long enough, the full clock or a word that it was given up.
- (void)testAtRandom
{
    size_t held = 0;
    for (unsigned seed = 0; seed < 1000; seed++) {
        std::mt19937 random(seed);
        Machine m(true);
        m.board.coreFollows = random() % 2;
        m.board.setEndsTurbo = random() % 2;
        m.board.namesTurbosEnd = random() % 2;
        const bool isMild = seed % 2 == 0;                      // whatever takes the rate away has a reason
        m.board.takesBack = isMild ? 0 : random() % 4;
        for (int i = 0; i < 100; i++) {
            switch (random() % 8) {
            case 0: m.board.slows = 1u << random() % 4; break;
            case 1: case 2: m.board.slows = 0; break;
            case 3: m.firmware.silentUntil = m.firmware.now + random() % (20 * kMinute); break;
            case 4: if (!isMild) { m.board.set[0] = 1500000000; } break;
            case 5: m.board.ceiling = !isMild && random() % 2 ? 1800000000 : 0; break;
            case 6: m.board.refuses = random() % 3 ? 0 : (const uint32_t[]) { 0x00030047, 0x00030002, 0x00030080, kSet }[random() % (isMild ? 3 : 4)]; break;
            case 7: m.firmware.slow = random() % 3 ? 0 : random() % 450'000; break;
            }
            m.run(random() % (30 * kMinute));
        }
        for (const Request &r : m.firmware.requests) { XCTAssertTrue(is(r, 3, 2400000000u) || is(r, 4, 910000000u)); }
        for (size_t i = 0; i + 14 < m.firmware.requests.size(); i++) { XCTAssertGreaterThan(m.firmware.requests[i + 14].at - m.firmware.requests[i].at, kHour); }
        XCTAssertEqual(m.board.wrong, 0u);
        XCTAssertGreaterThanOrEqual(m.firmware.shortestClear, 58 * kSecond, @"seed %u: %s", seed, m.log().c_str());
        m.board.slows = 0;
        m.board.ceiling = 0;
        m.board.refuses = 0;
        m.firmware.silentUntil = 0;
        m.firmware.slow = 0;
        m.run(3 * kHour);
        const bool leftAlone = m.keeper.arm().leftAlone || m.keeper.core().leftAlone;
        XCTAssertEqual(m.shown().state, m.shown().state == State::holds ? State::holds : State::leftAlone, @"seed %u", seed);
        XCTAssertTrue(leftAlone || (m.board.arm(m.firmware.now) == 2400000000 && m.board.core(m.firmware.now) == 910000000), @"seed %u", seed);
        XCTAssertTrue(!leftAlone || m.linesWith("left alone") >= 1);
        XCTAssertFalse(isMild && leftAlone, @"seed %u: %s", seed, m.log().c_str());
        held += !leftAlone;
        m.firmware.ends = true;
        m.keeper.giveBack();
        XCTAssertEqual(m.board.set[0], 1500000000u);
        XCTAssertLessThan(m.firmware.lines.size(), 250u);
    }
    XCTAssertGreaterThanOrEqual(held, 500u);
    XCTAssertLessThan(held, 600u);                              // the others see enough to be given up
}

@end
