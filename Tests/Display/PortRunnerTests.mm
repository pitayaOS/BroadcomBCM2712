//
//  PortRunnerTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs PortRunner.hpp on the Mac against a port that exists only here: it takes a packet's switch some time after it was written, and has a firmware and a monitor that may refuse. The settings
//  in it are invented numbers.
//

#import <XCTest/XCTest.h>
#include <initializer_list>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "../../BroadcomBCM2712Display/PortRunner.hpp"
#include "../../BroadcomBCM2712Sound/SoundPort.hpp"

using namespace Display;

namespace {

constexpr Timing k4K60 = Tables::kHz(Tables::plus(3840, 176, 88, 296), Tables::plus(2160, 8, 10, 72), 594000);
constexpr Timing k1080p60 = Tables::kHz(Tables::plus(1920, 88, 44, 148), Tables::plus(1080, 4, 5, 36), 148500);
constexpr Timing k1080p50 = Tables::kHz(Tables::plus(1920, 528, 44, 148), Tables::plus(1080, 4, 5, 36), 148500);

PortMode mode(const Timing &timing, Form form) { return { timing, form, true, 16, 0, PortPacket::k16to9 }; }

struct World {
    using Place = std::pair<int, uint32_t>;
    std::map<Place, uint32_t> words;
    std::vector<std::pair<Place, uint32_t>> writes;
    std::vector<std::string> said;
    uint64_t now = 5'000'000, taken = 0;                        // when the port will have taken the packets' switches
    uint32_t slowness = 0, overslept = 0;                       // microseconds until a packet's switch is taken; what a wait takes more
    ClockAnswer clock = ClockAnswer::yes;
    bool takesWords = true, isStuck = false;

    uint32_t read(PortStep::Block block, uint32_t offset)
    {
        if (block == PortStep::kPort && offset == 0x4cc && !isStuck && now >= taken) {
            words[{ block, 0x4cc }] = words[{ block, 0x4c4 }];
        }
        return words[{ block, offset }];
    }
    void write(PortStep::Block block, uint32_t offset, uint32_t value)
    {
        words[{ block, offset }] = value;
        writes.push_back({ { block, offset }, value });
        if (block == PortStep::kPort && offset == 0x4c4) {
            taken = now + slowness;
        }
    }
    void wait(uint32_t microseconds) { now += microseconds + overslept; }
    uint64_t microseconds() { return now; }
    ClockAnswer setClock(uint32_t hertz) { said.push_back("clock " + std::to_string(hertz)); return clock; }
    bool tellMonitor(bool isScrambled) { said.push_back(isScrambled ? "scrambled" : "plain"); return takesWords; }

    /// As the firmware would have left it
    void light()
    {
        for (uint32_t i = 0; i < PortSettings::kOutputs; i++) {
            words[{ PortStep::kPort, PortSettings::kOutputPlaces[i] }] = 0x1000 + i;
        }
        for (uint32_t i = 0; i < PortSettings::kStrengths; i++) {
            words[{ PortStep::kPort, PortSettings::kStrengthPlaces[i] }] = 0x2000 + i;
        }
        words[{ PortStep::kPort, Port::kOscillator }] = 0x80000001;
    }
};
using Runner = PortRunner<World>;

} // namespace

@interface PortRunnerTests : XCTestCase
@end

@implementation PortRunnerTests

- (void)testAnotherModeOfTheSameRateWithTheFirmwaresSettings
{
    World world;
    world.light();
    const PortSettings settings = PortSettings::of(world, 148'500'000);
    XCTAssertTrue(world.writes.empty());
    for (uint32_t offset = 0xd00; offset < 0xd84; offset += 4) {        // the port was off meanwhile
        world.words[{ PortStep::kPort, offset }] = 0;
    }
    world.slowness = 30'000;
    const PortMode wanted = mode(k1080p50, kRGB8);
    XCTAssertTrue(Runner(world).light({ 0 }, wanted, 0x2c00, settings) == Runner::End::done);
    const auto at = [&](uint32_t offset) { return world.words[{ PortStep::kPort, offset }]; };
    for (uint32_t i = 0; i < PortSettings::kOutputs; i++) {
        XCTAssertEqual(at(PortSettings::kOutputPlaces[i]), 0x1000 + i);
    }
    for (uint32_t i = 0; i < PortSettings::kStrengths; i++) {
        XCTAssertEqual(at(PortSettings::kStrengthPlaces[i]), 0x2000 + i);
    }
    const PortTiming timing = PortTiming::of(k1080p50);
    XCTAssertEqual(at(Port::kLine), timing.line);
    XCTAssertEqual(at(Port::kOscillator), PortClock::forRate(148'500'000).oscillator);
    XCTAssertEqual((world.words[{ PortStep::kUnit, 0x110 }]), 0x2c00u);
    XCTAssertEqual(at(0x4cc) & 0xeu, 0xeu, @"all three packets go out");
    XCTAssertEqual(world.said, (std::vector<std::string> { "clock 149985000" }));

    // off again, bits of others untouched
    world.words[{ PortStep::kColours, 0x8 }] |= 0x10;
    XCTAssertTrue(Runner(world).darken({ 0 }, false) == Runner::End::done);
    XCTAssertEqual((world.words[{ PortStep::kColours, 0x8 }]), 0x18u);
    XCTAssertEqual((world.words[{ PortStep::kUnit, 0x100 }]) >> 30, 0u);
}

- (void)testTheStrengthOfTheRate
{
    for (const uint32_t rate : { 148'500'000u, 241'500'000u, 297'000'000u, 371'250'000u, 594'000'000u }) {
        World world;
        world.light();
        const PortSettings settings = PortSettings::of(world, 148'500'000);
        PortMode wanted = mode(k4K60, kRGB8);
        wanted.timing.clock = rate;
        XCTAssertTrue(Runner(world).light({ 1 }, wanted, 0, settings) == Runner::End::done, @"%u", rate);
        const RecordedStrength *recorded = rate <= PortSettings::kSlow ? nullptr : RecordedStrength::of(rate);
        XCTAssertEqual(recorded != nullptr, rate > PortSettings::kSlow);
        uint32_t others = 0;
        for (uint32_t i = 0; i < PortSettings::kStrengths; i++) {
            const uint32_t is = world.words[{ PortStep::kPort, PortSettings::kStrengthPlaces[i] }];
            const bool isFirmwares = recorded == nullptr || (recorded->firmwares >> i & 1) != 0;
            XCTAssertEqual(is, isFirmwares ? 0x2000 + i : recorded->words[i], @"%u, %u", rate, i);
            others += !isFirmwares;
        }
        XCTAssertEqual(others, rate <= PortSettings::kSlow ? 0u : rate < 300'000'000 ? 4u : 5u);          // nine numbers in all
        for (uint32_t i = 0; i < PortSettings::kOutputs; i++) {
            XCTAssertEqual((world.words[{ PortStep::kPort, PortSettings::kOutputPlaces[i] }]), 0x1000 + i);
        }
        World tried;                                            // and with the firmware's strength, if somebody asks for a try
        tried.light();
        XCTAssertTrue(Runner(tried).light({ 1 }, wanted, 0, settings, true) == Runner::End::done);
        XCTAssertEqual((tried.words[{ PortStep::kPort, PortSettings::kStrengthPlaces[0] }]), 0x2000u);
    }
    XCTAssertEqual(sizeof(kRecordedStrengths) / sizeof(kRecordedStrengths[0]), 2u);
}

/// A port that had no monitor sends with the settings of the one that has: each of the fifteen counts, and the rate at which they were read does not
- (void)testWhetherTwoPortsHaveTheSameSettings
{
    World one;
    one.light();
    const PortSettings settings = PortSettings::of(one, 148'500'000);
    XCTAssertTrue(PortSettings::of(one, 25'200'000).areSameAs(settings));
    for (uint32_t i = 0; i < PortSettings::kOutputs + PortSettings::kStrengths; i++) {
        World other = one;
        other.words[{ PortStep::kPort, i < PortSettings::kOutputs ? PortSettings::kOutputPlaces[i] : PortSettings::kStrengthPlaces[i - PortSettings::kOutputs] }] ^= 0x100;
        XCTAssertFalse(PortSettings::of(other, 148'500'000).areSameAs(settings), @"%u", i);
    }
}

- (void)testWithoutSettingsNothingIsWritten
{
    World empty, lit;
    XCTAssertEqual(PortSettings::of(empty, 148'500'000).rate, 0u);
    XCTAssertFalse(PortSettings().areFor(0));
    lit.light();
    const PortSettings settings = PortSettings::of(lit, 148'500'000);
    PortMode between = mode(k4K60, k422);
    between.timing.clock = 320'000'000;
    XCTAssertTrue(Runner(lit).light({ 0 }, between, 0, settings) == Runner::End::noSettings, @"a rate for which nobody knows the strength");
    XCTAssertTrue(lit.writes.empty() && lit.said.empty());
    XCTAssertTrue(settings.areFor(25'175'000) && settings.areFor(202'500'000));
    XCTAssertFalse(settings.areFor(202'500'001) || settings.areFor(240'900'000) || settings.areFor(301'870'000) || settings.areFor(345'900'000) || settings.areFor(594'100'000));
    XCTAssertTrue(settings.areFor(241'500'000) && settings.areFor(297'000'000) && settings.areFor(346'500'000) && settings.areFor(593'406'593) && settings.areFor(594'000'000));
    const PortSettings fast = PortSettings::of(lit, 594'000'000);
    XCTAssertTrue(fast.areFor(594'000'000));
    XCTAssertFalse(fast.areFor(148'500'000) || fast.areFor(593'400'000) || fast.areFor(297'000'000), @"what the slow rates need nobody knows then");

    World tried = lit, nothing;
    XCTAssertTrue(Runner(tried).light({ 0 }, mode(k4K60, k422), 0, settings, true) == Runner::End::done, @"a try");
    XCTAssertEqual((tried.words[{ PortStep::kPort, PortSettings::kStrengthPlaces[0] }]), 0x2000u);
    XCTAssertTrue(Runner(nothing).light({ 0 }, mode(k1080p60, kRGB8), 0, PortSettings(), true) == Runner::End::noSettings, @"a try needs something, too");
    XCTAssertTrue(nothing.writes.empty());
    for (int missing = 0; missing < 3; missing++) {
        World half;
        half.light();
        for (uint32_t i = 0; missing == 0 && i < PortSettings::kOutputs; i++) {
            half.words[{ PortStep::kPort, PortSettings::kOutputPlaces[i] }] = 0;
        }
        for (uint32_t i = 0; missing == 1 && i < PortSettings::kStrengths; i++) {
            half.words[{ PortStep::kPort, PortSettings::kStrengthPlaces[i] }] = 0;
        }
        if (missing == 2) {
            half.words[{ PortStep::kPort, Port::kOscillator }] = 0x80000000;
        }
        XCTAssertEqual(PortSettings::of(half, 148'500'000).rate, 0u, @"%d", missing);
    }
}

- (void)testWhoeverRefusesEndsIt
{
    World world;
    world.light();
    const PortSettings slow = PortSettings::of(world, 148'500'000), fast = PortSettings::of(world, 594'000'000);

    for (const auto [answer, end] : { std::pair(ClockAnswer::no, Runner::End::noClock), std::pair(ClockAnswer::none, Runner::End::clockUnanswered) }) {
        World noClock = world;
        noClock.clock = answer;
        XCTAssertTrue(Runner(noClock).light({ 0 }, mode(k1080p60, kRGB8), 0, slow) == end);
        for (const auto &write : noClock.writes) {
            XCTAssertEqual(write.first.first, PortStep::kUnit, @"the port may have no clock");
        }
    }

    World silent = world;
    silent.takesWords = false;
    XCTAssertTrue(Runner(silent).light({ 0 }, mode(k4K60, k422), 0, fast) == Runner::End::monitorSilent);
    XCTAssertEqual((silent.words[{ PortStep::kPort, Port::kOscillator }]), 0x80000001u, @"no signal that the monitor cannot read");
    XCTAssertTrue(Runner(silent).darken({ 0 }, true) == Runner::End::done, @"off, though nobody listens");
    XCTAssertEqual((silent.words[{ PortStep::kPort, Port::kScramble }]) & 1, 0u);
    XCTAssertEqual((silent.words[{ PortStep::kValve, 0x0 }]) & 1, 0u);

    World stuck = world;
    stuck.isStuck = true;
    stuck.words[{ PortStep::kPort, 0x4cc }] = 0xe;
    const uint64_t before = stuck.now;
    XCTAssertTrue(Runner(stuck).light({ 0 }, mode(k1080p60, kRGB8), 0, slow) == Runner::End::tooLate);
    XCTAssertGreaterThan(stuck.now - before, 100'000u);
    XCTAssertLessThan(stuck.now - before, 200'000u);

    World late = world;                                                 // each sleep takes longer than all the time there is: it is looked once more
    late.slowness = 150;
    late.overslept = 400'000;
    XCTAssertTrue(Runner(late).light({ 0 }, mode(k1080p60, kRGB8), 0, slow) == Runner::End::done);
}

/// Each question takes the kernel's half second, or a whole one at the worst, or none at all: whoever waits does so for some two seconds, and an answer ends it at once
- (void)testTheClockIsAskedForUntilThereIsAnAnswer
{
    struct Case { uint32_t takes; uint32_t silent; ClockAnswer then, is; uint32_t asked; };
    for (const Case &c : { Case { 500'000, 0, ClockAnswer::yes, ClockAnswer::yes, 1 }, Case { 500'000, 0, ClockAnswer::no, ClockAnswer::no, 1 }, Case { 500'000, 2, ClockAnswer::yes, ClockAnswer::yes, 3 },
                           Case { 500'000, 2, ClockAnswer::no, ClockAnswer::no, 3 }, Case { 500'000, 3, ClockAnswer::yes, ClockAnswer::none, 3 }, Case { 1'000'000, 9, ClockAnswer::yes, ClockAnswer::none, 2 },
                           Case { 0, 99, ClockAnswer::yes, ClockAnswer::none, 24 } }) {
        World world;
        const uint64_t since = world.now;
        uint32_t asked = 0;
        const auto ask = [&] { world.now += c.takes; return asked++ < c.silent ? ClockAnswer::none : c.then; };
        XCTAssertTrue(untilAnswered(world, since, ask) == c.is, @"%u, %u", c.takes, c.silent);
        XCTAssertEqual(asked, c.asked, @"%u, %u", c.takes, c.silent);
        XCTAssertLessThanOrEqual(world.now - since, 2'250'000u);
        World other;                                            // as for the kernel's text, which somebody waits for
        other.now = since;
        uint32_t once = 0;
        (void)untilAnswered(other, since, [&] { once++; other.now += c.takes; return ClockAnswer::none; }, kOnce);
        XCTAssertTrue(once == (c.takes == 0 ? 8 : 1) && other.now - since <= 1'050'000);
        world.now = since + 1'200'000;                          // the time is over since another question
        XCTAssertTrue(untilAnswered(world, since, ask) == ClockAnswer::none && asked == c.asked);
    }
}

/// The sound's steps come from another thread than the one that sees a port go: it may go before each word that is read or written, and from then on none of its words is touched
- (void)testAPortThatGoesAwayInTheMiddleIsNotTouchedAnyMore
{
    struct Going : World {
        uint32_t left = ~0u, touched = 0;                       // words until it goes
        bool isThere() const { return left != 0; }
        void touch() { XCTAssertTrue(isThere(), @"a word of a port that is off"); touched++; left -= left != 0 && left != ~0u ? 1 : 0; }
        uint32_t read(PortStep::Block block, uint32_t offset) { touch(); return World::read(block, offset); }
        void write(PortStep::Block block, uint32_t offset, uint32_t value) { touch(); World::write(block, offset, value); }
        void wait(uint32_t microseconds) { World::wait(microseconds); }
    };
    const auto play = [](Going &world, const Sound::SoundPort &program) { return PortRunner<Going>(world).play(program, [&world] { return world.isThere(); }); };
    const auto clock = Sound::ClockPacket::of(148'500'000, false, 48'000);
    const auto packet = Sound::SoundPacket::of(2, 0);
    for (const auto &program : { Sound::SoundPort::start(0, 48'000, clock, packet), Sound::SoundPort::again(clock, packet), Sound::SoundPort::stop(0) }) {
        const auto fresh = [] { Going world; world.slowness = 1'000; world.words[{ PortStep::kPort, 0x4c4 }] = world.words[{ PortStep::kPort, 0x4cc }] = 0x1e; return world; };
        Going whole = fresh();
        XCTAssertTrue(play(whole, program) == PortRunner<Going>::End::done);
        XCTAssertEqual((whole.words[{ PortStep::kPort, 0x4c4 }]) & 0xeu, 0xeu, @"the picture's packets stay");
        XCTAssertGreaterThan(whole.touched, program.count);
        for (uint32_t after = 0; after < whole.touched; after++) {
            Going world = fresh();
            world.left = after;
            XCTAssertTrue(play(world, program) == PortRunner<Going>::End::gone, @"%u", after);
            XCTAssertEqual(world.touched, after);
        }
    }
    XCTAssertEqual(std::string(PortRunner<Going>::text(PortRunner<Going>::End::gone)), "the port is off");
}

- (void)testTheModeThatRunsIsKnownAgain
{
    World world;
    world.light();
    const PortTiming words = PortTiming::of(k1080p60);
    const PortClock clock = PortClock::with(148'500'000, 7);
    world.words[{ PortStep::kPort, Port::kSize }] = words.size;
    world.words[{ PortStep::kPort, Port::kLine }] = words.line;
    world.words[{ PortStep::kPort, Port::kField0 }] = words.field & 0xff00ffff;        // as the firmware writes it
    world.words[{ PortStep::kPort, Port::kBack0 }] = words.back0;
    world.words[{ PortStep::kPort, Port::kOscillator }] = clock.oscillator;
    world.words[{ PortStep::kPort, Port::kDivider }] = clock.divider;
    const PortNow now = PortNow::of(world);
    XCTAssertEqualWithAccuracy(now.rate, 148'500'000.0, 10.0);
    XCTAssertTrue(now.is(k1080p60));
    XCTAssertFalse(now.is(k1080p50) || now.is(k4K60));
    XCTAssertFalse(now.is(Tables::kHz(Tables::plus(1920, 88, 44, 148), Tables::plus(1080, 4, 5, 36), 74250)), @"another clock");
    XCTAssertFalse(now.is(Tables::kHz(Tables::minus(1920, 88, 44, 148), Tables::plus(1080, 4, 5, 36), 148500)), @"another sign");
    XCTAssertFalse(now.is(Tables::kHz(Tables::plus(1920, 88, 44, 148), Tables::plus(1080, 4, 6, 35), 148500)), @"another pulse");
    XCTAssertTrue(world.writes.empty());
    World off;
    XCTAssertFalse(PortNow::of(off).is(k1080p60));
}

- (void)testHowAModeIsNamed
{
    const auto isNamed = [](const Timing &t, bool isLimited, int code, int vendor, PortPacket::Shape shape) {
        const PortMode m = PortMode::of(t, kRGB8);
        return m.isLimited == isLimited && m.code == code && m.vendorCode == vendor && m.shape == shape;
    };
    XCTAssertTrue(isNamed(k1080p60, true, 16, 0, PortPacket::k16to9));
    XCTAssertTrue(isNamed(k1080p50, true, 31, 0, PortPacket::k16to9));
    XCTAssertTrue(isNamed(Tables::kHz(Tables::minus(640, 16, 96, 48), Tables::minus(480, 10, 2, 33), 25175), false, 1, 0, PortPacket::k4to3));
    XCTAssertTrue(isNamed(Tables::kHz(Tables::minus(720, 12, 64, 68), Tables::minus(576, 5, 5, 39), 27000), true, 17, 0, PortPacket::k4to3));
    XCTAssertTrue(isNamed(Tables::kHz(Tables::plus(3840, 176, 88, 296), Tables::plus(2160, 8, 10, 72), 297000), true, 0, 1, PortPacket::k16to9));
    XCTAssertTrue(isNamed(Tables::reduced(1920, Tables::minus(1200, 3, 6, 26), 154000), false, 0, 0, PortPacket::kUnknown), @"a computer's");
}

@end
