// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

#include "Test.hpp"
#include <memory>

/// A Pi as it is, with a card that can do everything
struct Fast : Pi {
    explicit Fast(uint32_t modes = kAllModes)
    {
        model.capabilities[0] = 0x55eec832;
        model.capabilities[1] = 0x8000a527;
        model.functions = 0x1f;
        model.takes18 = true;
        host.allowModes(modes);
    }
    Mode mode() const { return host.card().mode; }
};
static const Mode kModes[] = { Mode::defaultSpeed, Mode::highSpeed, Mode::SDR25, Mode::DDR50, Mode::SDR50, Mode::SDR104 };
static const uint32_t kMegahertz[] = { 25, 50, 50, 50, 100, 200 }, kFunctions[] = { 0, 1, 1, 4, 2, 3 };
static uint32_t megahertz(Mode mode) { return kMegahertz[uint32_t(mode)]; }

static void runs(Pi &pi, Mode mode, int line)
{
    const uint32_t function = kFunctions[uint32_t(mode)];
    const bool low = mode >= Mode::SDR25;
    const Card &card = pi.host.card();
    const bool good = card.mode == mode && card.megahertz == megahertz(mode) && card.highSpeed == (mode != Mode::defaultSpeed) && pi.model.megahertz10() == megahertz(mode) * 10
        && pi.model.function() == function && pi.model.low() == low && pi.model.wide() && !pi.model.line() && (pi.model.readPins() & 0x18) == (low ? 0x18 : 0x10)
        && (pi.model.hostMode() & 0x807f) == (low ? 8 | function : 0);
    if (!good) {
        failures++;
        printf("  %s:%d: mode %u instead of %u, %u MHz, function %u, low %d, 3Ch %04x\n", current, line, unsigned(card.mode), unsigned(mode), card.megahertz, pi.model.function(), pi.model.low(), pi.model.hostMode());
    }
}
#define RUNS(pi, mode) runs(pi, mode, __LINE__)

static void writeAndCompare(Pi &pi, uint64_t block, uint64_t count, uint64_t at, uint32_t seed)
{
    pi.fill(seed);
    const auto before = pi.model.caller.cpu, all = before;
    CHECK(pi.write(block, count, at) && pi.holds(at, block, count) && before == pi.model.caller.cpu);
}

// MARK: Finding the mode

TEST(takes_the_fastest_mode)
{
    Fast pi;
    CHECK(pi.identify() == Found::card);
    RUNS(pi, Mode::SDR104);
    CHECK(pi.model.now < 400000 && pi.model.tunings == 1 && pi.model.cuts == 1 && pi.model.written.empty());
    CHECK(pi.model.maximum50() == 0x80000000 && pi.host.stepsDown() == 0 && !pi.host.otherCard());
    CHECK(pi.host.card().operatingConditions == 0xc1ff8000 && pi.host.writable().count == 0);
    CLEAN(pi);
}

TEST(tries_only_what_the_driver_allows)
{
    for (uint32_t set = 0; set <= kAllModes; set++) {
        Fast pi(set);
        CHECK(pi.identify() == Found::card);
        Mode wanted = set & only(Mode::highSpeed) ? Mode::highSpeed : set & only(Mode::SDR25) ? Mode::SDR25 : Mode::defaultSpeed;     // SDR25 only if high speed is held back
        for (Mode mode : { Mode::DDR50, Mode::SDR50, Mode::SDR104 }) { if (set & only(mode)) { wanted = mode; } }
        RUNS(pi, wanted);
        CHECK((pi.model.maximum50() == 1) == (wanted <= Mode::SDR25));      // left alone if there is no use for it
        CLEAN(pi);
    }
    // Nothing said: the fastest that proves itself
    Fast pi;
    pi.host.~Host<Hardware>();
    new (&pi.host) Host<Hardware>;
    pi.host.hardware.model = &pi.model;
    CHECK(pi.identify() == Found::card);
    RUNS(pi, Mode::SDR104);
    CLEAN(pi);
}

TEST(goes_by_what_host_and_card_say)
{
    for (uint32_t host = 0; host < 8; host++) {
        for (uint32_t card = 0; card < 16; card++) {
            Fast pi;
            pi.model.capabilities[1] = (pi.model.capabilities[1] & ~7u) | host;
            pi.model.functions = uint8_t(card << 1 | 1);
            const bool sdr104 = host & 2 && card & 4, sdr50 = host & 1 && card & 2, ddr50 = host & 4 && card & 8;
            CHECK(pi.identify() == Found::card);
            const Mode at33 = card & 1 ? Mode::highSpeed : Mode::defaultSpeed;
            RUNS(pi, sdr104 ? Mode::SDR104 : sdr50 ? Mode::SDR50 : ddr50 ? Mode::DDR50 : at33);
            CHECK(pi.model.now < 5000000);
            CLEAN(pi);
        }
    }
    // A mode that the card does not name is not asked for; one that it names and refuses is not taken.
    Fast asked;
    asked.model.functions = 0x07;
    CHECK(asked.host.identify() == Found::card && asked.sent(6) == 2);
    RUNS(asked, Mode::SDR50);
    Fast refused;
    refused.model.refuses = 1u << 3 | 1u << 2;
    CHECK(refused.identify() == Found::card);
    RUNS(refused, Mode::DDR50);
    CLEAN(refused);
    Fast pi;
    pi.model.takes18 = false;
    CHECK(pi.identify() == Found::card);
    RUNS(pi, Mode::highSpeed);
    CHECK(pi.model.cuts == 1 && pi.model.now < 400000);         // not another round for that
    CLEAN(pi);
}

/// Each step of the change to 1.8 V: once, then for good. In the end there is a disk.
TEST(change_to_1V8_fails)
{
    auto check = [](const char *what, bool once, auto change) {
        Fast pi;
        change(pi);
        const Found found = pi.identify();
        if (found != Found::card || pi.model.now >= 5000000) { failures++; printf("  %s: %s: %u after %llu us\n", current, what, unsigned(found), (unsigned long long)pi.model.now); }
        RUNS(pi, once ? Mode::SDR104 : Mode::highSpeed);
        CHECK(pi.read(7, 100) && pi.holds(0, 7, 100));
        CLEAN(pi);
    };
    check("the card does not hold the lines", false, [](Fast &pi) { pi.model.holdsLines = false; });
    check("the host does not keep 1.8 V", false, [](Fast &pi) { pi.model.hostKeeps18 = false; });
    check("the card does not let go", false, [](Fast &pi) { pi.model.letsGo = false; });
    check("the card says yes and is silent", false, [](Fast &pi) { pi.model.answersAt18 = false; });
    for (auto kind : { Fault::noAnswer, Fault::badCRC, Fault::badIndex, Fault::silent, Fault::cardSays }) {
        check("CMD11 once", true, [=](Fast &pi) { pi.model.faults = { { kind, 11, 1, 0, 1u << 19 } }; });
        check("CMD11", false, [=](Fast &pi) { pi.model.faults = { { kind, 11, kOften, 0, 1u << 19 } }; });
    }
}

TEST(finds_a_card_that_another_system_left_fast)
{
    Fast first;
    CHECK(first.start() && first.mode() == Mode::SDR104);
    Request request { .count = 1024 };
    CHECK(first.host.begin(request) == Status::ok);
    first.model.mappedFrom = first.model.mappedTo = 0;
    first.host.~Host<Hardware>();
    new (&first.host) Host<Hardware>;
    first.host.hardware.model = &first.model;
    first.host.allowModes(kAllModes);
    CHECK(first.identify() == Found::card);
    RUNS(first, Mode::SDR104);
    first.host.allowModes(kSlowModes);
    CHECK(first.identify() == Found::card);
    RUNS(first, Mode::highSpeed);
    CLEAN(first);
}

// MARK: Tuning and proof

TEST(tuning_that_fails)
{
    auto check = [](Mode wanted, auto change) {
        Fast pi;
        change(pi);
        CHECK(pi.identify() == Found::card);
        RUNS(pi, wanted);
        CHECK(pi.model.now < 1500000 && pi.read(0, 1500) && pi.holds(0, 0, 1500));
        CLEAN(pi);
    };
    check(Mode::DDR50, [](Fast &pi) { pi.model.tuningEnds = false; });
    check(Mode::DDR50, [](Fast &pi) { pi.model.tuneBlocks = 41; });
    check(Mode::SDR104, [](Fast &pi) { pi.model.tuneBlocks = 40; });
    check(Mode::SDR50, [](Fast &pi) { pi.model.tunable = [](uint32_t function) { return function != 3; }; });
    check(Mode::DDR50, [](Fast &pi) { pi.model.tunable = [](uint32_t) { return false; }; });
    check(Mode::DDR50, [](Fast &pi) { pi.model.faults = { { Fault::silent, 19, kOften } }; });
    check(Mode::SDR50, [](Fast &pi) { pi.model.faults = { { Fault::silent, 19, 1, 5 } }; });
    // SDR50 without tuning, where the host does not ask for it
    check(Mode::SDR50, [](Fast &pi) { pi.model.capabilities[1] &= ~(1u << 13); pi.model.tunable = [](uint32_t) { return false; }; });
}

/// A mode in which data get damaged is not taken, whatever kind of data it is.
TEST(modes_that_do_not_prove_themselves)
{
    for (int command : { 18, 19 }) {
        for (Mode last : { Mode::SDR104, Mode::SDR50, Mode::DDR50, Mode::SDR25 }) {
            if (command == 19 && last < Mode::SDR50) { continue; }
            Fast pi;
            // The modes from the fastest one down to `last` fail
            pi.model.damages = [=](int c, uint32_t function, uint32_t mhz) {
                bool bad = false;
                for (Mode mode : { Mode::SDR104, Mode::SDR50, Mode::DDR50, Mode::SDR25 }) { bad |= mode >= last && kFunctions[uint32_t(mode)] == function; }
                return c == command && bad && mhz > 250;
            };
            // SDR25 and high speed are the same function, so then high speed fails as well
            CHECK(pi.identify() == Found::card);
            RUNS(pi, last == Mode::SDR104 ? Mode::SDR50 : last == Mode::SDR50 ? Mode::DDR50 : last == Mode::DDR50 ? Mode::highSpeed : Mode::defaultSpeed);
            CHECK(pi.model.now < 5000000 && pi.read(0, 1500) && pi.holds(0, 0, 1500));
            CLEAN(pi);
        }
    }
    // One damaged block among those of the proof is enough
    for (int skip : { 0, 1, 39 }) {
        Fast pi;
        pi.model.damages = [n = 0, skip](int c, uint32_t function, uint32_t) mutable { return c == 19 && function == 3 && n++ == skip; };
        CHECK(pi.identify() == Found::card);
        RUNS(pi, Mode::SDR50);
        CLEAN(pi);
    }
    // Wrong data with a right checksum: only the comparison sees them
    Fast pi;
    pi.host.hardware.flushed = [&](uint32_t offset, uint32_t) { if (offset == 0 && pi.host.hardware.last == 18 && pi.model.function() == 3 && pi.model.megahertz10() == 2000) { pi.model.buffer()[5000] ^= 1; } };
    CHECK(pi.identify() == Found::card);
    RUNS(pi, Mode::SDR50);
    CLEAN(pi);
}

/// Blocks that the card itself cannot read say nothing against a mode, nor for it: others have to prove it. If it can read none, there is no proof and no speed.
TEST(first_blocks_that_cannot_be_read)
{
    Fast pi;
    pi.model.badTo = 100;
    CHECK(pi.identify() == Found::card && pi.host.readable());
    RUNS(pi, Mode::SDR104);
    CHECK(pi.read(5000, 10));
    CLEAN(pi);
    Fast later;                                             // the card reports its error only in the proof: that proves nothing
    later.host.hardware.answer = [&](int command, uint32_t v) { return command == 18 && later.model.megahertz10() > 250 ? v | 1u << 21 : v; };
    CHECK(later.identify() == Found::card);
    RUNS(later, Mode::defaultSpeed);
    CLEAN(later);
    Fast none;
    none.model.badTo = none.model.sectors;
    CHECK(none.identify() == Found::card && !none.host.readable() && none.model.now < 5000000);
    RUNS(none, Mode::defaultSpeed);
    CHECK(!none.read(5000, 10));
    none.model.badTo = 0;
    CHECK(none.read(5000, 10));
    CLEAN(none);
}

TEST(every_command_of_the_start_fails)
{
    for (int command : { 8, 55, 141, 11, 2, 3, 9, 7, 106, 6, 13, 18, 19 }) {
        for (auto kind : { Fault::noAnswer, Fault::badCRC, Fault::silent, Fault::dataCRC, Fault::dataSilent, Fault::adma }) {
            if (kind >= Fault::dataCRC && command != 6 && command < 18) { continue; }
            for (int times : { 1, 2, kOften }) {
                for (int skip : { 0, 1, 2, 3 }) {
                    Fast pi;
                    pi.model.faults = { { kind, command, times, skip } };
                    const Found found = pi.identify();
                    CHECK(pi.model.now < 5000000 && pi.model.written.empty());
                    if (times < 3 && found != Found::card) { failures++; printf("  %s: CMD%d kind %d times %d skip %d: %u\n", current, command, kind, times, skip, unsigned(found)); }
                    pi.model.faults.clear();
                    if (found == Found::card) { runs(pi, pi.mode(), __LINE__); CHECK(pi.read(3, 40) && pi.holds(0, 3, 40)); }
                    CLEAN(pi);
                }
            }
        }
    }
}

/// By the clock, or when the host asks: tuned again between two pieces, and not else.
TEST(tunes_again)
{
    for (Mode mode : { Mode::SDR104, Mode::SDR50, Mode::DDR50 }) {
        Fast pi(kSlowModes | only(mode));
        CHECK(pi.start());
        const unsigned first = pi.model.tunings;
        CHECK(first == (mode == Mode::DDR50 ? 0 : 1));
        pi.model.tunedFor = 16000000;
        for (int i = 0; i < 20; i++) {
            CHECK(pi.read(uint64_t(i), 10) && pi.holds(0, uint64_t(i), 10));
            pi.model.advance(5000000);
        }
        CHECK(pi.results == std::vector<Status>(20, Status::ok));
        CHECK(pi.model.tunings == (first ? first + 9 : 0));                 // each 10 s, at the second read
        CHECK(pi.read(0, 1));
        pi.model.asksForTuning = true;
        const unsigned before = pi.model.tunings;
        CHECK(pi.read(0, 1) && pi.model.tunings == before + first);
        RUNS(pi, mode);
        CLEAN(pi);
    }
    // If it does not work any more, the next mode has to do, before a piece is lost
    Fast pi;
    CHECK(pi.start());
    pi.model.advance(9000000);
    pi.model.tunable = [](uint32_t function) { return function != 3; };
    CHECK(pi.read(0, 100) && pi.holds(0, 0, 100) && pi.results.size() == 1);
    RUNS(pi, Mode::SDR50);
    CHECK(pi.host.stepsDown() == 1 && pi.longest < 1000000);
    CLEAN(pi);
}

// MARK: Data

TEST(reads_and_writes_in_every_mode)
{
    for (Mode mode : kModes) {
        Fast pi(only(mode) | (mode == Mode::SDR25 ? only(Mode::SDR104) : 0));
        if (mode == Mode::SDR25) { pi.model.tunable = [](uint32_t) { return false; }; }
        CHECK(pi.start());
        RUNS(pi, mode);
        for (uint64_t count : { 1ull, 7ull, 1024ull, 1025ull, 2500ull }) {
            for (uint64_t at : { 0ull, 64ull, 33ull }) {
                CHECK(pi.read(count, count, at) && pi.holds(at, count, count));
                writeAndCompare(pi, 90000 + count * 7, count, at, uint32_t(count + at));
            }
        }
        const uint64_t end = pi.model.sectors;
        CHECK(pi.read(end - 1, 1) && pi.write(end - 1030, 1030) && pi.host.stepsDown() == 0);
        CHECK(std::count(pi.results.begin(), pi.results.end(), Status::ok) == long(pi.results.size()));
        RUNS(pi, mode);
        CLEAN(pi);
    }
}

TEST(costs_no_more_of_the_processor)
{
    unsigned counts[2][2] = {};
    for (int fast = 0; fast < 2; fast++) {
        Fast pi(fast ? kAllModes : kSlowModes);
        CHECK(pi.start());
        unsigned reads = 0;
        pi.host.hardware.seen = [&](uint32_t, uint32_t v) { reads++; return v; };
        for (int write = 0; write < 2; write++) {
            reads = 0;
            pi.model.trace.clear();
            CHECK(write ? pi.write(0, 1024) : pi.read(0, 1024));
            counts[fast][write] = reads + unsigned(std::count_if(pi.model.trace.begin(), pi.model.trace.end(), [](auto &e) { return e.kind == 'w'; }));
        }
    }
    CHECK(counts[1][0] <= counts[0][0] + 1 && counts[1][1] <= counts[0][1] + 1);
}

// MARK: The way down

/// The mode works for some time and then no more, in the middle of a request of several pieces.
TEST(a_mode_that_fails_later)
{
    for (bool write : { false, true }) {
        for (uint64_t after : { 0ull, 1ull, 500ull, 1024ull, 1500ull }) {
            for (int steps = 1; steps <= 4; steps++) {
                Fast pi;
                CHECK(pi.start(5000, 10000));
                pi.model.commands.clear();
                const uint64_t from = pi.model.moved + after;
                const uint32_t cuts = pi.model.cuts;
                // So many of the modes at 1.8 V fail from now on
                pi.model.damages = [&pi, from, steps](int, uint32_t function, uint32_t mhz) {
                    static constexpr uint32_t order[] = { 3, 2, 4, 1 };
                    for (int i = 0; i < steps; i++) { if (order[i] == function && pi.model.low() && mhz > 250) { return pi.model.moved >= from; } }
                    return false;
                };
                pi.fill(3);
                pi.host.hardware.at = 64;
                Request request { .block = 6000, .count = 2500, .write = write };
                CHECK(pi.run(request) && pi.holds(64, 6000, 2500));
                const Mode wanted[] = { Mode::SDR50, Mode::DDR50, Mode::SDR25, Mode::defaultSpeed };
                if (steps < 4) { RUNS(pi, wanted[steps - 1]); }
                else { CHECK(pi.host.card().mode == Mode::defaultSpeed && pi.host.card().megahertz == 25 && pi.host.runsAt1V8() && pi.model.low() && pi.model.function() == 0); }     // no cut is needed for that
                CHECK(pi.host.stepsDown() == 1);                                // straight to one that works
                CHECK(pi.host.lastStepDown().from == Mode::SDR104 && pi.host.lastStepDown().to == wanted[steps - 1] && pi.host.lastStepDown().hostStatus & 1u << 21);
                CHECK(pi.model.cuts == cuts && pi.longest < 1000000);
                for (auto &[block, data] : pi.model.written) { CHECK(write && block >= 6000 && block < 8500); }
                // It stays there, and writes still only go where they may
                CHECK(!pi.write(4999, 1) && !pi.write(15000, 1) && pi.write(5000, 1));
                CHECK(pi.read(1, 2000) && pi.holds(0, 1, 2000) && pi.host.stepsDown() == 1);
                pi.longest = 0;
                CLEAN(pi);
            }
        }
    }
}

TEST(down_twice)
{
    Fast pi;
    CHECK(pi.start());
    uint32_t bad = 3;
    pi.model.damages = [&](int, uint32_t function, uint32_t mhz) { return function == bad && mhz > 250; };
    writeAndCompare(pi, 100, 1500, 0, 1);
    RUNS(pi, Mode::SDR50);
    CHECK(pi.host.lastStepDown().from == Mode::SDR104 && pi.host.lastStepDown().to == Mode::SDR50);
    writeAndCompare(pi, 100, 1500, 0, 2);
    CHECK(pi.host.stepsDown() == 1);
    bad = 2;
    writeAndCompare(pi, 100, 1500, 0, 3);
    RUNS(pi, Mode::DDR50);
    CHECK(pi.host.stepsDown() == 2 && pi.host.lastStepDown().from == Mode::SDR50 && pi.host.lastStepDown().to == Mode::DDR50);
    // Not up again, though the faster ones would work now; but from the next identify() on
    bad = 9;
    CHECK(pi.read(0, 3000 - 600) && pi.mode() == Mode::DDR50);
    CHECK(pi.identify() == Found::card && pi.host.stepsDown() == 0);
    RUNS(pi, Mode::SDR104);
    CLEAN(pi);
}

/// Reading is well, only the way to the card is not: no proof can see that, the way down does.
TEST(only_writes_get_damaged)
{
    Fast pi;
    pi.model.damages = [](int command, uint32_t, uint32_t mhz) { return command == 25 && mhz > 1000; };
    CHECK(pi.start());
    RUNS(pi, Mode::SDR104);
    writeAndCompare(pi, 100, 2100, 0, 1);
    RUNS(pi, Mode::SDR50);
    CLEAN(pi);
}

TEST(how_many_failures_are_too_many)
{
    auto run = [](int each, int pieces) {
        auto pi = std::make_unique<Fast>();
        CHECK(pi->start());
        int n = 0;
        pi->model.damages = [&n, each](int command, uint32_t function, uint32_t mhz) { return command == 18 && function == 3 && mhz > 250 && ++n % each == 0; };
        for (int i = 0; i < pieces; i++) { CHECK(pi->read(uint64_t(i), 1) && pi->holds(0, uint64_t(i), 1)); }
        pi->model.damages = [](int, uint32_t, uint32_t) { return false; };
        CLEAN((*pi));
        return pi->mode();
    };
    CHECK(run(1500, 8000) == Mode::SDR104);                                 // now and then: the tries are there for that
    CHECK(run(200, 2000) == Mode::SDR50);
    // The timer alone, without a word of the host's
    Fast silent;
    CHECK(silent.start());
    silent.model.faults = { { Fault::dataSilent, 18, 3 } };
    CHECK(silent.read(0, 10) && silent.host.stepsDown() == 1 && silent.host.lastStepDown().hostStatus == 0);
    CLEAN(silent);
    // Errors that the card itself says, and a host that finds no way to the memory, are not the lines' fault
    for (auto kind : { Fault::cardSays, Fault::adma }) {
        Fast pi;
        CHECK(pi.start());
        pi.model.faults = { { Fault::dataCRC, 18 } };                       // one on the lines before them does not make them count
        CHECK(pi.read(0, 10));
        for (int i = 0; i < 10; i++) {
            pi.model.faults = { { kind, 18, 3, 0, 1u << 21 } };
            CHECK(pi.read(0, 10));
        }
        RUNS(pi, Mode::SDR104);
        pi.model.faults = { { kind, 18, kOften, 0, 1u << 21 } };
        CHECK(!pi.read(0, 10));
        pi.model.faults.clear();
        CHECK(pi.read(0, 10));
        RUNS(pi, Mode::SDR104);
        CLEAN(pi);
    }
    // But a checksum that the card finds wrong is
    Fast pi;
    CHECK(pi.start());
    pi.model.faults = { { Fault::cardSays, SDModel::kAutomatic12, 3, 0, 1u << 23 } };
    writeAndCompare(pi, 0, 10, 0, 1);
    CHECK(pi.host.stepsDown() == 1);
    CLEAN(pi);
}

/// A failure once: tuned again, and on in the same mode.
TEST(one_failure_is_none)
{
    for (auto kind : { Fault::noAnswer, Fault::badCRC, Fault::silent, Fault::dataCRC, Fault::dataTimeout, Fault::dataSilent, Fault::auto12 }) {
        for (int times : { 1, 2 }) {
            Fast pi;
            CHECK(pi.start());
            const unsigned tunings = pi.model.tunings;
            pi.model.faults = { { kind, 25, times } };
            writeAndCompare(pi, 40, 1100, 0, 1);
            RUNS(pi, Mode::SDR104);
            CHECK(pi.model.tunings == tunings + unsigned(times) && pi.host.stepsDown() == 0 && (pi.results.size() == size_t(2 + times) || (kind == Fault::dataTimeout && pi.results.size() <= size_t(2 + times))));
            CLEAN(pi);
        }
    }
}

/// In the next mode the piece has all its tries again.
TEST(tries_in_the_next_mode)
{
    Fast pi;
    CHECK(pi.start());
    pi.model.damages = [n = 0](int command, uint32_t function, uint32_t mhz) mutable { return command == 25 && mhz > 250 && (function == 3 || (function == 2 && n++ < 2)); };
    writeAndCompare(pi, 40, 100, 0, 1);
    CHECK(pi.results.size() == 6 && pi.host.stepsDown() == 1);
    RUNS(pi, Mode::SDR50);
    CLEAN(pi);
}

/// After its power was cut the card takes most of a second to be ready, or never is.
TEST(a_card_that_starts_slowly)
{
    for (int looks : { 60, 150, kOften }) {
        Fast pi;
        CHECK(pi.start());
        pi.model.looksUntilReady = looks;
        pi.model.deafens = [&](int, uint32_t, uint32_t) { return pi.model.low(); };
        CHECK(pi.read(40, 1100) == (looks != kOften));
        CHECK(pi.longest < (looks == kOften ? 11000000 : 5000000) && pi.host.stepsDown() == (looks != kOften));
        pi.longest = 0;
        if (looks == kOften) {
            CHECK(!pi.read(40, 1100) && pi.longest < 100 && pi.host.loss() == Loss::silent);        // for good
        } else {
            RUNS(pi, Mode::highSpeed);
        }
        CLEAN(pi);
    }
}

/// The card hears nothing any more at 1.8 V, from one moment on.
TEST(a_card_that_becomes_silent)
{
    for (bool write : { false, true }) {
        Fast pi;
        CHECK(pi.start());
        pi.model.deafens = [&](int, uint32_t, uint32_t) { return pi.model.low(); };
        if (write) { writeAndCompare(pi, 40, 1100, 0, 1); } else { CHECK(pi.read(40, 1100) && pi.holds(0, 40, 1100)); }
        RUNS(pi, Mode::highSpeed);
        CHECK(pi.longest < 4000000 && pi.host.stepsDown() == 1);          // it is asked for 1 s, after a write for 2 s, before its power goes; then 1.8 V is tried once more
        pi.longest = 0;
        CLEAN(pi);
    }
}

TEST(another_card_after_the_cut)
{
    Fast pi;
    CHECK(pi.start());
    writeAndCompare(pi, 10, 10, 0, 1);
    pi.model.otherAfterCut = true;
    pi.model.deafens = [&](int, uint32_t, uint32_t) { return pi.model.low(); };
    const auto before = pi.model.written;
    CHECK(!pi.write(40, 3000) && pi.host.otherCard() && pi.results.back() != Status::ok);
    CHECK(pi.model.written == before && pi.host.card().sectors == 0 && pi.host.writable().count == 0);
    pi.model.commands.clear();
    pi.results.clear();
    CHECK(!pi.read(0, 1) && !pi.write(0, 1) && pi.model.commands.empty());
    CHECK(pi.results == std::vector<Status>(2, Status::refused));
    pi.host.allowWrites({ 0, 100 });                                        // not even so
    CHECK(!pi.write(0, 1) && pi.model.commands.empty() && pi.model.written == before);
    pi.model.deafens = [](int, uint32_t, uint32_t) { return false; };
    CHECK(pi.identify() == Found::card && !pi.host.otherCard() && pi.read(0, 1));
    pi.longest = 0;
    CLEAN(pi);
}

/// No card, or none that answers, after the power was cut: it is gone for good, also if one is there again.
TEST(a_card_that_does_not_come_back)
{
    Fast pi;
    CHECK(pi.start());
    writeAndCompare(pi, 10, 10, 0, 1);
    pi.model.present = false;
    CHECK(!pi.read(0, 10));
    CHECK(pi.longest < 11000000 && pi.host.loss() != Loss::none);
    pi.longest = 0;
    CHECK(!pi.read(0, 10) && !pi.write(0, 10));
    pi.model.present = true;
    CHECK(!pi.read(5, 20) && !pi.write(5, 20) && pi.longest < 100);
    CLEAN(pi);
}

/// The host hangs at full speed and has to be reset as a whole: the card is still at 1.8 V and in its mode.
TEST(host_that_hangs_at_1V8)
{
    for (Mode mode : { Mode::SDR104, Mode::DDR50 }) {
        Fast pi(only(mode));
        CHECK(pi.start());
        Request request { .block = 20, .count = 40 };
        CHECK(pi.host.begin(request) == Status::ok);
        pi.host.arm();
        bool hangs = true;                                  // the lines' reset; that of the whole host ends
        pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) {
            if (offset == 0x2c && hangs) { v = v & 1u << 24 ? v : v | 6u << 24; if (pi.model.read(0x34) == 0) { hangs = false; return pi.model.read(0x2c); } }
            return v;
        };
        CHECK(!pi.timed([&] { return pi.host.end(request, Status::timeout); }) && !hangs);
        CHECK(pi.run(request) && pi.holds(0, 20, 40) && pi.model.cuts == 1);
        RUNS(pi, mode);
        CLEAN(pi);
    }
}

/// Everything at random, with lines that get worse and better.
TEST(at_random)
{
    std::mt19937 random(getenv("SEED") ? uint32_t(atoi(getenv("SEED"))) : 20261227);
    unsigned good = 0, bad = 0, steps = 0, gone = 0;
    for (int round = 0; round < 250; round++) {
        Fast pi(random() % 4 ? kAllModes : random() % 64);
        uint32_t odds[5] = {};
        pi.model.damages = [&](int, uint32_t function, uint32_t mhz) { return mhz > 250 && pi.model.low() && random() % 1000 < odds[function]; };
        CHECK(pi.start(1000, 5000));
        pi.model.tunedFor = 16000000;
        for (int i = 0; i < 25; i++) {
            pi.model.faults.clear();
            for (unsigned n = random() % 4; n; n--) {
                const int commands[] = { 18, 25, 13, 12, SDModel::kAutomatic12, 6, 19 };
                const int command = commands[random() % 7];
                pi.model.faults.push_back({ command == SDModel::kAutomatic12 ? Fault::cardSays : Fault::Kind(random() % 10), command, int(random() % 4 + 1), int(random() % 3), 1u << (19 + random() % 3) });
            }
            if (random() % 6 == 0) { odds[random() % 4 + 1] = random() % 3 ? random() % 900 : 0; }
            if (random() % 10 == 0) { pi.model.advance(random() % 20000000); }
            const bool write = random() % 2;
            const uint64_t count = random() % 3 ? random() % 40 + 1 : random() % 2300 + 1, at = random() % 3 ? random() % 100 * 64 : random() % 5000, block = 1000 + random() % (5000 - count);
            pi.fill(random());
            const auto memory = pi.model.caller.cpu;
            const auto before = pi.model.written;
            const bool ok = write ? pi.write(block, count, at) : pi.read(block, count, at);
            (ok ? good : bad)++;
            if (ok) { CHECK(pi.holds(at, block, count)); }
            for (auto &[b, data] : pi.model.written) {
                if (!write || b < block || b >= block + count) { const auto was = before.find(b); CHECK(was != before.end() && was->second == data); }
            }
            const long from = write ? 0 : long(at), to = write ? 0 : long(at + count * 512);
            CHECK(std::equal(memory.begin(), memory.begin() + from, pi.model.caller.cpu.begin()) && std::equal(memory.begin() + to, memory.end(), pi.model.caller.cpu.begin() + to));
        }
        steps += pi.host.stepsDown();
        CHECK(pi.longest < 11000000 && !pi.host.otherCard());
        gone += pi.host.loss() != Loss::none;
        pi.longest = 0;
        CLEAN(pi);
        if (failures > 20) { break; }
    }
    printf("  %u requests went well, %u did not; %u steps down, %u cards gone\n", good, bad, steps, gone);
    CHECK(good > 3000 && bad > 10 && steps > 100 && gone == 0);
}
