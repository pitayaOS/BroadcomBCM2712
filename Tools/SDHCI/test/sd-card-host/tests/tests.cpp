// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

#include "Test.hpp"

// MARK: Finding the card

static void ready(Pi &pi, uint32_t megahertz10 = 500)
{
    CHECK(pi.model.megahertz10() == megahertz10 && pi.model.wide() && !pi.model.line());
    CHECK((pi.model.readPins() & 0x18) == 0x10 && (pi.model.pinSelect() & 3) == 2);
    CHECK((pi.model.read(0x38)) == 0 && (pi.model.read(0x3c) >> 16) == 0);
    CHECK(pi.host.writable().count == 0 && pi.host.blocks() == 0);
}

TEST(finds_a_card)
{
    Pi pi;
    CHECK(pi.identify() == Found::card);
    ready(pi);
    const Card &card = pi.host.card();
    CHECK(card.sectors == pi.model.sectors && card.address == 0xaaaa && card.highSpeed && card.revision == 0x85);
    CHECK(!strcmp(card.product, "SN32G") && card.operatingConditions == 0xc0ff8000);
    const uint8_t identity[15] = { 3, 0x53, 0x44, 0x53, 0x4e, 0x33, 0x32, 0x47, 0x85, 0x12, 0x12, 0x34, 0x56, 0x78, 0x01 };
    CHECK(!memcmp(card.identity, identity, 15));
    CHECK(pi.host.capabilities(0) == 0x1168c832 && pi.host.capabilities(1) == 0 && pi.host.capabilities(2) == 0);
    CHECK(pi.host.addressLimit() == ~0ull);
    CHECK(pi.model.now < 1000000);
    CHECK(pi.model.written.empty());
    CLEAN(pi);
}

TEST(finds_a_card_that_another_system_used)
{
    for (int bits = 0; bits < 8; bits++) {
        Pi pi;
        if (bits & 1) { pi.model.leaveAt1V8(); }
        pi.model.resetClearsControl2 = !(bits & 2);
        if (bits & 4) {     // in the middle of a transfer, with interrupts on
            CHECK(pi.start());
            Request request { .count = 1024, .write = true };
            CHECK(pi.host.begin(request) == Status::ok);
            pi.host.arm();
            pi.model.mappedFrom = pi.model.mappedTo = 0;    // that system is gone
            pi.host.~Host<Hardware>();
            new (&pi.host) Host<Hardware>;
            pi.host.hardware.model = &pi.model;
        }
        CHECK(pi.identify() == Found::card);
        ready(pi);
        CHECK(pi.read(5, 3) && pi.holds(0, 5, 3));
        CLEAN(pi);
    }
}

TEST(finds_a_card_twice)
{
    Pi pi;
    CHECK(pi.start());
    CHECK(pi.host.writable().count == pi.model.sectors);
    CHECK(pi.identify() == Found::card);
    ready(pi);
    CHECK(!pi.write(0, 1) && pi.model.written.empty());
    pi.model.present = false;
    CHECK(pi.identify() == Found::noCard && pi.host.card().sectors == 0 && pi.host.card().identity[0] == 0);
    CHECK(!pi.read(0, 1));
    CLEAN(pi);
}

TEST(finds_out_the_speed)
{
    for (int i = 0; i < 2; i++) {
        Pi pi;
        if (i) { pi.model.capabilities[0] &= ~(1u << 21); } else { pi.model.hasHighSpeed = false; }
        CHECK(pi.identify() == Found::card && !pi.host.card().highSpeed);
        ready(pi, 250);
        CHECK(pi.read(0, 10) && pi.holds(0, 0, 10));
        CLEAN(pi);
    }
    // Other base clocks: never too fast. The model reckons with 200 MHz, so only the divisor counts.
    for (uint32_t mhz : { 0u, 100u, 150u, 199u, 201u, 250u, 255u }) {
        Pi pi;
        pi.model.capabilities[0] = (pi.model.capabilities[0] & ~0xff00u) | mhz << 8;
        std::vector<uint32_t> divisors;
        pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) {
            if (offset == 0x2c && v & 4) { divisors.push_back((v >> 8 & 0xff) | (v >> 6 & 3) << 8); }
            return v;
        };
        pi.host.identify();
        const uint32_t base = mhz ? mhz : 200;
        CHECK(!divisors.empty());
        for (uint32_t n : divisors) {
            const double got = n ? base / 2.0 / n : base;
            CHECK(got <= 0.4 || (got <= 25 && got > 18) || (got <= 50 && got > 36));
        }
        CHECK(!divisors.empty() && base / 2.0 / divisors.front() <= 0.4 && base / 2.0 / divisors.front() > 0.39);
    }
}

TEST(data_that_do_not_get_through_at_high_speed)
{
    Pi pi;
    pi.model.faults = { { Fault::dataCRC, 18, 2 } };        // the two rounds that try it
    CHECK(pi.identify() == Found::card && !pi.host.card().highSpeed);
    ready(pi, 250);
    CHECK(pi.model.now < 5000000);
    CLEAN(pi);
}

TEST(card_that_does_not_change_its_speed)
{
    for (int says : { 0, 15 }) {
        Pi pi;
        pi.host.hardware.switched = says;
        CHECK(pi.identify() == Found::card && !pi.host.card().highSpeed);
        ready(pi, 250);
        CLEAN(pi);
    }
}

TEST(says_why_there_is_no_card)
{
    auto check = [](const char *what, Found wanted, uint64_t limit, auto change) {
        Pi pi;
        change(pi);
        const Found found = pi.identify();
        if (found != wanted || pi.model.now >= limit) { failures++; printf("  %s: %s: %u after %llu us\n", current, what, unsigned(found), (unsigned long long)pi.model.now); }
        CHECK(pi.host.card().sectors == 0 && !pi.model.line() && pi.model.written.empty());
        Request request { .count = 1 };
        CHECK(pi.host.begin(request) == Status::refused && pi.host.end(request, Status::refused) && request.done == 0);
        CLEAN(pi);
        if (wanted == Found::noDMA || wanted == Found::noClock || wanted == Found::hostDoesNotReset) { CHECK(pi.model.commands.empty()); }
    };
    check("no card", Found::noCard, 1000000, [](Pi &pi) { pi.model.present = false; });
    check("no card, silent host", Found::noCard, 1000000, [](Pi &pi) { pi.model.present = false; pi.model.faults = { { Fault::silent, 8, kOften } }; });
    // The host says that a card is there: so it may be one that needs a longer cut, and all of the time is used for that.
    check("old card", Found::noCard, 5000000, [](Pi &pi) { pi.model.answersCMD8 = false; });
    check("wrong echo", Found::noCard, 5000000, [](Pi &pi) { pi.host.hardware.answer = [](int c, uint32_t v) { return c == 8 ? v ^ 1 : v; }; });
    check("no reset", Found::hostDoesNotReset, 1000000, [](Pi &pi) { pi.model.resets = false; });
    check("no clock", Found::noClock, 1000000, [](Pi &pi) { pi.model.clockStabilises = false; });
    check("no ADMA2", Found::noDMA, 1000000, [](Pi &pi) { pi.model.capabilities[0] &= ~(1u << 19); });
    check("buffer out of reach", Found::noDMA, 1000000, [](Pi &pi) { pi.model.capabilities[0] &= ~(1u << 28); });
    check("never ready", Found::notReady, 5000000, [](Pi &pi) { pi.model.looksUntilReady = kOften; });
    check("low capacity", Found::notReady, 5000000, [](Pi &pi) { pi.model.highCapacity = false; });
    check("locked", Found::notReady, 5000000, [](Pi &pi) { pi.host.hardware.answer = [](int c, uint32_t v) { return c == 7 ? v | 1u << 25 : v; }; });
    check("no application commands", Found::noOperatingConditions, 5000000, [](Pi &pi) { pi.host.hardware.answer = [](int c, uint32_t v) { return c == 55 ? v & ~32u : v; }; });
    check("no address", Found::stopsAnswering, 5000000, [](Pi &pi) { pi.host.hardware.answer = [](int c, uint32_t v) { return c == 3 ? v & 0xffff : v; }; });
    for (uint32_t layout : { 0u, 2u, 3u }) {
        check("another CSD", Found::notReady, 5000000, [=](Pi &pi) {
            pi.host.hardware.seen = [&pi, layout](uint32_t offset, uint32_t v) { return offset == 0x1c && pi.host.hardware.last == 9 ? (v & 0x3fffff) | layout << 22 : v; };
        });
    }
}

/// Every command of identify(), failing in every way: once, then for good.
TEST(each_command_of_the_start_fails)
{
    struct { int command; Found forGood; } steps[] = { { 8, Found::noCard }, { 55, Found::noOperatingConditions }, { 141, Found::noOperatingConditions },
        { 2, Found::stopsAnswering }, { 3, Found::stopsAnswering }, { 9, Found::stopsAnswering }, { 7, Found::stopsAnswering }, { 106, Found::stopsAnswering },
        { 6, Found::stopsAnswering }, { 13, Found::stopsAnswering } };
    for (auto step : steps) {
        for (auto kind : { Fault::noAnswer, Fault::badCRC, Fault::badIndex, Fault::silent, Fault::dataTimeout, Fault::dataCRC, Fault::adma, Fault::dataSilent }) {
            if (kind >= Fault::dataTimeout && step.command != 6) { continue; }
            for (int times : { 1, kOften }) {
                for (int skip : { 0, 1 }) {
                    Pi pi;
                    pi.model.faults = { { kind, step.command, times, skip } };
                    const Found found = pi.identify();
                    // For good, CMD6 may work once and then not; without it the card would run at 25 MHz only in the last round.
                    const Found wanted = times == 1 || step.command == 6 || (skip && found == Found::card) ? Found::card : step.forGood;
                    if (found != wanted) { failures++; printf("  %s: CMD%d kind %d times %d skip %d: %u\n", current, step.command, kind, times, skip, unsigned(found)); }
                    if (found == Found::card) { ready(pi, step.command == 6 && times != 1 ? 250 : 500); }
                    CHECK(pi.model.now < 5000000);
                    CLEAN(pi);
                }
            }
        }
    }
    // Errors that the card itself says
    for (int command : { 7, 106, 6 }) {
        Pi pi;
        pi.host.hardware.answer = [n = 0, command](int c, uint32_t v) mutable { return c == command % 100 && n++ == (command == 6 ? 1 : 0) ? v | 1u << 19 : v; };
        CHECK(pi.identify() == Found::card);
        ready(pi);
        CLEAN(pi);
    }
}

TEST(writes_nothing_while_it_looks)
{
    for (int kind = 0; kind <= Fault::cardSays; kind++) {
        Pi pi;
        pi.model.faults = { { Fault::Kind(kind), 18, 1, 0, 1u << 21 } };
        pi.identify();
        CHECK(pi.model.written.empty() && pi.sent(25) == 0);
        CLEAN(pi);
    }
}

// MARK: Data

static const uint64_t kSizes[] = { 1, 2, 3, 31, 32, 33, 127, 128, 129, 1023, 1024, 1025, 2047, 2048, 2049, 2500 };

TEST(reads_every_size)
{
    Pi pi;
    CHECK(pi.start());
    for (uint64_t count : kSizes) {
        for (uint64_t at : { 0ull, 64ull, 512ull, 16384ull, 16384ull + 192 }) {
            pi.fill(uint32_t(count));
            const auto before = pi.model.caller.cpu;
            pi.ways.clear(); pi.model.commands.clear();
            CHECK(pi.read(1000 + at, count, at) && pi.holds(at, 1000 + at, count));
            CHECK(std::equal(before.begin(), before.begin() + long(at), pi.model.caller.cpu.begin()));
            CHECK(std::equal(before.begin() + long(at + count * 512), before.end(), pi.model.caller.cpu.begin() + long(at + count * 512)));
            CHECK(pi.ways == std::vector<bool>((count + 1023) / 1024, true));
            CHECK(pi.sent(18) == (count + 1023) / 1024 && pi.model.commands.size() == pi.sent(18));    // and nothing else: speed
        }
    }
    CHECK(pi.model.written.empty() && pi.host.highestAddress() > SDModel::kCallerAddress && pi.host.highestAddress() <= SDModel::kCallerAddress + SDModel::kPage * SDModel::kPages);
    CLEAN(pi);
}

static void writeAndCompare(Pi &pi, uint64_t block, uint64_t count, uint64_t at, uint32_t seed)
{
    pi.fill(seed);
    const auto before = pi.model.caller.cpu;
    pi.model.written.clear();
    CHECK(pi.write(block, count, at));
    CHECK(pi.model.written.size() == count && pi.holds(at, block, count) && before == pi.model.caller.cpu);
    CHECK(count == 0 || (pi.model.written.begin()->first == block && pi.model.written.rbegin()->first == block + count - 1));
}

TEST(writes_every_size)
{
    Pi pi;
    CHECK(pi.start());
    for (uint64_t count : kSizes) {
        for (uint64_t at : { 0ull, 64ull, 16384ull + 192 }) { writeAndCompare(pi, 777 + at, count, at, uint32_t(count + at)); }
    }
    CHECK(pi.host.hardware.copiesIn == 0);
    CLEAN(pi);
}

/// Memory that the DMA must not touch goes through the buffer, and what lies beside it stays.
TEST(goes_through_the_buffer)
{
    for (int why = 0; why < 9; why++) {
        Pi pi;
        CHECK(pi.start());
        uint64_t at = 16384;
        switch (why) {
        case 0: at += 1; break;
        case 1: at += 4; break;
        case 2: at += 32; break;
        case 3: at += 63; break;
        case 4: pi.host.hardware.mapping = Hardware::cannot; break;
        case 5: pi.host.hardware.mapping = Hardware::tooMany; break;
        case 6: pi.host.hardware.mapping = Hardware::tooShort; break;
        case 7: pi.host.hardware.mostSegments = 2; break;
        case 8: at += 16384 - 32; break;
        }
        for (uint64_t count : { 1ull, 100ull, 1500ull }) {
            if (why == 7 && count == 1) { continue; }
            pi.ways.clear();
            pi.fill(uint32_t(why));
            auto expected = pi.model.caller.cpu;
            CHECK(pi.read(50, count, at));
            for (uint64_t i = 0; i < count; i++) { const auto b = pi.model.content(50 + i); std::copy(b.begin(), b.end(), expected.begin() + long(at + i * 512)); }
            CHECK(expected == pi.model.caller.cpu);
            writeAndCompare(pi, 90, count, at, uint32_t(why + 100));
            CHECK(std::count(pi.ways.begin(), pi.ways.end(), true) == 0);
        }
        CHECK(pi.host.hardware.maps == pi.host.hardware.unmaps && pi.host.highestAddress() == 0);
        CLEAN(pi);
    }
}

/// A host that only reaches 4 GiB: the buffer lies there, the caller's memory does not.
TEST(host_with_short_addresses)
{
    Pi pi;
    pi.host.hardware.lowest = 0xfff7f000 - 0x1000;
    pi.model.capabilities[0] &= ~(1u << 28);
    CHECK(pi.start() && pi.host.addressLimit() == 1ull << 32);
    CHECK(pi.read(7, 1100, 64) && pi.holds(64, 7, 1100));
    writeAndCompare(pi, 7, 1100, 64, 3);
    CHECK(std::count(pi.ways.begin(), pi.ways.end(), true) == 0 && pi.host.highestAddress() == 0);
    CLEAN(pi);
}

TEST(reads_and_writes_up_to_the_last_block)
{
    for (bool says : { true, false }) {
        Pi pi;
        pi.model.endIsOutOfRange = says;
        CHECK(pi.start());
        const uint64_t end = pi.model.sectors;
        for (uint64_t count : { 1ull, 2ull, 1024ull, 1025ull }) {
            CHECK(pi.read(end - count, count) && pi.holds(0, end - count, count));
            writeAndCompare(pi, end - count, count, 0, uint32_t(count));
            CHECK(pi.read(0, 1) && pi.holds(0, 0, 1));
        }
        CHECK(std::count(pi.results.begin(), pi.results.end(), Status::ok) == long(pi.results.size()));
        // Said a little later, in the answer to the next command, it is no error either.
        CHECK(pi.read(end - 1, 1));
        pi.host.hardware.answer = [first = true](int c, uint32_t v) mutable { if (c == 18 || c == 13) { v |= first ? 1u << 31 : 0; first = false; } return v; };
        CHECK(pi.read(3, 1) && pi.results.back() == Status::ok && pi.ways.size() == pi.results.size());
        // Anything else at the last block still is one, and this one is one elsewhere.
        for (auto [block, bits, read] : { std::tuple { end - 1, 1u << 21, true }, { end - 1, 1u << 26, false }, { end - 2, 1u << 31, true }, { end - 2, 1u << 31, false } }) {
            pi.model.faults = { { Fault::cardSays, SDModel::kAutomatic12, kOften, 0, bits } };
            CHECK(!(read ? pi.read(block, 1) : pi.write(block, 1)) && pi.results.back() == Status::cardError && pi.host.cardStatus() & bits);
            pi.model.faults.clear();
        }
        CLEAN(pi);
    }
}

// MARK: Where writes may go

TEST(writes_only_where_they_may)
{
    Pi pi;
    CHECK(pi.identify() == Found::card);
    CHECK(!pi.write(1000, 1));                                 // not yet
    const uint64_t first = 5000, count = 3000, end = first + count, last = pi.model.sectors;
    pi.host.allowWrites({ first, count });
    CHECK(pi.host.writable().first == first && pi.host.writable().count == count);
    const std::pair<uint64_t, uint64_t> no[] = { { first - 1, 1 }, { first - 1, 2 }, { first - 1, count + 2 }, { end, 1 }, { end - 1, 2 }, { end - 1500, 1501 }, { first, count + 1 },
        { 0, 1 }, { last, 1 }, { last - 1, 2 }, { first + (1ull << 32), 1 }, { first + (1ull << 63), 1 }, { ~0ull, 2 }, { first, ~0ull }, { ~0ull, ~0ull }, { first, 0 }, { first - 1024, 2048 } };
    for (auto [block, blocks] : no) {
        pi.results.clear(); pi.model.commands.clear();
        CHECK(!pi.write(block, blocks) || blocks == 0);
        CHECK(pi.results == std::vector<Status> { Status::refused });       // once
        CHECK(pi.model.commands.empty() && pi.model.written.empty());       // and the card has not heard of it
    }
    CHECK(pi.host.hardware.maps == 0 && pi.host.hardware.copiesIn == 0);
    CLEAN(pi);
    for (auto [block, blocks] : { std::pair { first, uint64_t(1) }, { end - 1, 1 }, { end - 1500, 1500 }, { first, 2048 } }) {
        writeAndCompare(pi, block, blocks, 0, uint32_t(block));
        CLEAN(pi);
    }
    pi.model.written.clear();
    // A range that says more than there is does not let a write past the end.
    pi.host.allowWrites({ 0, ~0ull });
    CHECK(!pi.write(last, 1) && !pi.write(last - 1, 2) && pi.model.written.empty());
    // Taken back between two pieces: the next piece does not go any more.
    pi.host.allowWrites({ first, count });
    Request request { .block = first, .count = 2048, .write = true };
    CHECK(!pi.piece(request) && request.done == 1024);
    pi.host.allowWrites({ first, 1024 });
    CHECK(pi.piece(request) && request.done == 1024 && pi.model.written.size() == 1024);
    CLEAN(pi);
}

/// The last look at the range, on the numbers that go to the card: it has changed since begin() looked first.
TEST(looks_again_before_the_card_hears_of_it)
{
    for (bool direct : { true, false }) {
        for (auto [first, count] : { std::pair { 0ull, 0ull }, { 101ull, 100ull }, { 100ull, 9ull }, { 110ull, 100ull } }) {
            Pi pi;
            CHECK(pi.start());
            pi.host.hardware.mapping = direct ? Hardware::good : Hardware::cannot;
            auto change = [&pi, first = first, count = count] { pi.host.allowWrites({ first, count }); };
            pi.host.hardware.mapped = change;
            pi.host.hardware.copied = change;
            CHECK(!pi.write(100, 10) && pi.results == std::vector<Status> { Status::refused });
            CHECK(pi.sent(25) == 0 && pi.model.written.empty() && pi.host.hardware.maps == pi.host.hardware.unmaps);
            CHECK(pi.read(100, 10) && pi.holds(0, 100, 10));
            CLEAN(pi);
        }
    }
}

TEST(refuses_reads_of_nothing_and_past_the_end)
{
    Pi pi;
    CHECK(pi.start());
    for (auto [block, count] : { std::pair { pi.model.sectors, uint64_t(1) }, { pi.model.sectors - 1, 2 }, { 1ull << 32, 1 }, { ~0ull, 2 }, { 5, 0 }, { 0, ~0ull } }) {
        pi.results.clear();
        CHECK(!pi.read(block, count) || count == 0);
        CHECK(pi.results == std::vector<Status> { Status::refused } && pi.model.commands.empty());
    }
    Request over { .block = 1, .count = 2, .done = 2 };
    CHECK(pi.host.begin(over) == Status::refused && pi.host.end(over, Status::refused) && pi.model.commands.empty());
    CLEAN(pi);
}

// MARK: Failures

/// Each way to fail, at the first or the second piece, so often: does it come out right in the end?
TEST(tries_again)
{
    struct { Fault::Kind kind; int command; Status status; } ways[] = {
        { Fault::noAnswer, 0, Status::noResponse }, { Fault::badCRC, 0, Status::error }, { Fault::badIndex, 0, Status::error }, { Fault::silent, 0, Status::timeout },
        { Fault::dataTimeout, 0, Status::error }, { Fault::dataCRC, 0, Status::error }, { Fault::adma, 0, Status::error }, { Fault::auto12, 0, Status::error },
        { Fault::dataSilent, 0, Status::timeout }, { Fault::cardSays, 0, Status::cardError }, { Fault::cardSays, SDModel::kAutomatic12, Status::cardError } };
    for (bool write : { false, true }) {
        for (auto way : ways) {
            for (int times = 1; times <= 9; times++) {
                for (int skip : { 0, 1 }) {
                    Pi pi;
                    pi.model.hasHighSpeed = false;                          // at the slowest speed; from a faster one it would go down first, see tests/driver
                    CHECK(pi.start(100, 3000));
                    pi.fill(9);
                    pi.model.faults = { { way.kind, way.command ? way.command : write ? 25 : 18, times, skip, 1u << 19 } };
                    pi.host.hardware.at = 128;
                    Request request { .block = 100, .count = 2100, .write = write };
                    const bool good = pi.run(request);
                    CHECK(good == (times < 4));
                    if (good) {
                        CHECK(request.done == 2100 && request.tries == 0 && pi.holds(128, 100, 2100));
                        CHECK(pi.ways.size() + (pi.results.size() - pi.ways.size()) == size_t(3 + times));
                    } else {
                        CHECK(request.done == uint64_t(skip) * 1024 && pi.results.size() == size_t(4 + skip));
                    }
                    for (int i = 0; i < std::min(times, 4); i++) { CHECK(pi.results[size_t(skip + i)] == way.status); }
                    if (way.status == Status::cardError) { CHECK(pi.host.cardStatus() & 1u << 19); }
                    if (pi.ways.size() == pi.results.size()) {              // begin() worked each time: the first two straight, then the buffer
                        for (int i = 0; i < std::min(times, 3) + 1; i++) { CHECK(pi.ways[size_t(skip + i)] == (i < 2)); }
                        if (good) { CHECK(pi.ways.back()); }                // and the next piece starts anew
                    }
                    for (auto &[block, data] : pi.model.written) { CHECK(write && block >= 100 && block < 2200); }
                    pi.model.faults.clear();
                    CHECK(pi.read(3000, 5) && pi.holds(0, 3000, 5));        // the reason is gone
                    writeAndCompare(pi, 200, 1030, 0, 5);
                    CLEAN(pi);
                }
            }
        }
    }
}

/// What the card says about a write counts, whichever answer it is in; and so does each bit that means an error.
TEST(a_write_counts_only_when_it_is_stored)
{
    for (int command : { 25, int(SDModel::kAutomatic12), 13 }) {
        for (uint32_t bit = 0; bit < 32; bit++) {
            const bool error = 0xfdf98008u >> bit & 1, before = command == 25 && (bit == 22 || bit == 23);
            for (int times : { 1, kOften }) {
                if (!error || (before && times > 1)) { continue; }
                Pi pi;
                pi.model.hasHighSpeed = false;
                CHECK(pi.start());
                pi.fill(bit);
                pi.model.faults = { { Fault::cardSays, command, times, 0, 1u << bit } };
                const bool good = pi.write(10, 20);
                CHECK(good == (times == 1));
                CHECK(pi.sent(25) == (before ? 1u : times == 1 ? 2u : 4u));
                CHECK(before || pi.host.cardStatus() & 1u << bit);
                if (good) { CHECK(pi.holds(0, 10, 20)); }
                CLEAN(pi);
            }
        }
    }
    for (uint32_t bits : { 1u << 25, 1u << 14, 1u << 13, 1u << 5 }) {      // these say how things are
        Pi pi;
        CHECK(pi.start());
        pi.host.hardware.answer = [=](int, uint32_t v) { return v | bits; };
        CHECK(pi.write(10, 20) && pi.sent(25) == 1);
    }
}

/// An error is said once. If just that answer is lost, the next one is clean, and the write still has to be done again.
TEST(the_answer_with_the_error_is_lost)
{
    for (auto kind : { Fault::noAnswer, Fault::badCRC, Fault::badIndex, Fault::silent }) {
        Pi pi;
        CHECK(pi.start());
        pi.model.faults = { { kind, 13, 1 } };
        CHECK(pi.write(10, 20) && pi.sent(25) == 2);
        CLEAN(pi);
    }
    // A host that keeps no answer to its own CMD12
    for (uint32_t word : { 0u, 0x00400e00u & ~(1u << 22) & ~0x1e00u }) {
        Pi pi;
        CHECK(pi.start());
        pi.host.hardware.stopAnswer = [=](uint32_t) { return word; };
        CHECK(!pi.write(10, 20) && pi.results.back() == Status::cardError && pi.host.cardStatus() == word);
        CHECK(pi.read(10, 20));
        CLEAN(pi);
    }
}

TEST(says_what_the_card_said_after_the_first_transfer)
{
    Pi pi;
    CHECK(pi.start() && pi.host.cardStatus() == 0);
    CHECK(pi.read(0, 1) && pi.host.cardStatus() == 0xb00);
    CHECK(pi.write(0, 1) && pi.host.cardStatus() == 0xb00);
    pi.model.faults = { { Fault::cardSays, SDModel::kAutomatic12, 1, 0, 1u << 21 } };
    CHECK(pi.read(0, 1) && pi.host.cardStatus() == (0xb00 | 1u << 21));     // later good ones do not hide it
    CLEAN(pi);
}

/// The card is busy with its own for a while after a write.
TEST(cards_that_take_their_time)
{
    for (uint64_t us : { 1ull, 100ull, 3000ull, 250000ull, 450000ull }) {
        Pi pi;
        CHECK(pi.start());
        uint64_t since = 0;
        pi.host.hardware.answer = [&](int c, uint32_t v) {
            if (c == 25) { since = pi.model.now; }
            return c == 13 && pi.model.now < since + 1000 + us ? 7u << 9 : v;
        };
        CHECK(pi.write(10, 20) && pi.sent(25) == 1);
        CHECK(pi.sent(13) < 400);
        CLEAN(pi);
    }
    // For good: the request ends within its 20 s, and nothing was sent again to a card that says that it stores.
    for (uint32_t answer : { 7u << 9, 7u << 9 | 0x100, 4u << 9, 6u << 9 | 0x100, 5u << 9 | 0x100, 3u << 9 | 0x100, 0x100u, 0xffffffffu, 0u }) {
        Pi pi;
        CHECK(pi.start());
        pi.host.hardware.answer = [=](int c, uint32_t v) { return c == 13 ? answer : v; };
        const uint64_t before = pi.model.now;
        CHECK(!pi.write(10, 20) && pi.model.now - before < 20000000 && pi.model.written.size() == 20);
        if (answer >> 9 == 7 || answer == 4u << 9) { CHECK(pi.sent(25) == 1 && pi.host.loss() == Loss::none); }
        pi.host.hardware.answer = nullptr;
        pi.model.violations.clear();        // the card was not where it said
        CHECK(pi.write(10, 20) == (pi.host.loss() == Loss::none));
        pi.longest = 0;
        CLEAN(pi);
    }
}

/// After a transfer that broke off, the card is still in it: it has to be asked, and stopped once.
TEST(stops_the_card)
{
    for (int command : { 18, 25 }) {
        for (auto [other, kind] : { std::pair { 0, Fault::noAnswer }, { 12, Fault::noAnswer }, { 12, Fault::badCRC }, { 12, Fault::silent }, { 13, Fault::noAnswer }, { 13, Fault::silent } }) {
            for (int times = 1; times <= 3; times++) {
                Pi pi;
                CHECK(pi.start());
                pi.model.faults = { { Fault::dataCRC, command } };
                if (other) { pi.model.faults.push_back({ kind, other, times }); }
                CHECK((command == 25 ? pi.write(10, 20) : pi.read(10, 20)) && pi.sent(command) >= 2);
                if (!other) { CHECK(pi.sent(12) == 1); }
                CLEAN(pi);
            }
        }
        // It never stops. Then only its power helps, after a write not before 2 s.
        Pi pi;
        CHECK(pi.start());
        pi.model.faults = { { Fault::dataCRC, command }, { Fault::silent, 12, kOften } };
        const uint64_t before = pi.model.now;
        CHECK((command == 25 ? pi.write(10, 20) : pi.read(10, 20)) && pi.sent(command) == (command == 25 ? 2u : 4u));             // two of the four reads are those by which the mode proves itself
        CHECK(pi.host.loss() == Loss::none && pi.model.now - before < 3000000 && (command == 18 || pi.model.now - before > 2000000));
        CHECK(pi.read(10, 20) && pi.holds(0, 10, 20));
        pi.longest = 0;
        CLEAN(pi);
    }
    // One that did not get the command is not told to stop.
    Pi pi;
    CHECK(pi.start());
    pi.model.faults = { { Fault::noAnswer, 18 } };
    CHECK(pi.read(0, 1) && pi.sent(12) == 0);
    CLEAN(pi);
}

/// A card that still stores what it got before the failure is left to it.
TEST(waits_for_a_card_that_stores)
{
    Pi pi;
    CHECK(pi.start());
    uint64_t since = 0;
    pi.host.hardware.answer = [&](int c, uint32_t v) {
        if (c == 25 && !since) { since = pi.model.now; }
        return c == 13 && pi.model.now < since + 50000 ? 7u << 9 : v;
    };
    pi.model.faults = { { Fault::cardSays, SDModel::kAutomatic12, 1, 0, 1u << 19 } };
    CHECK(pi.write(10, 20) && pi.sent(25) == 2 && pi.sent(12) == 0 && pi.sent(7) == 0);
    CHECK(pi.model.now >= since + 50000);
    CLEAN(pi);
}

TEST(card_that_is_gone)
{
    Pi pi;
    CHECK(pi.start());
    pi.model.present = false;
    const uint64_t before = pi.model.now;
    CHECK(!pi.read(0, 1) && pi.host.loss() != Loss::none && pi.model.now - before < 11000000);
    const uint64_t gone = pi.model.now;
    CHECK(!pi.write(0, 1) && !pi.read(0, 1) && pi.model.written.empty() && pi.model.now - gone < 100);
    CHECK(pi.results.back() == Status::refused);
    pi.longest = 0;
    CLEAN(pi);
}

TEST(interrupts_at_the_wrong_moment)
{
    Pi pi;
    Status result = Status::busy;
    uint32_t status = 1;
    CHECK(!pi.host.interrupted(result, status) && status == 0);
    CHECK(pi.start());
    CHECK(!pi.host.interrupted(result, status) && result == Status::busy);
    pi.host.arm();                                          // nothing is under way
    CHECK(pi.model.read(0x38) == 0);
    pi.host.hardware.at = 0;
    for (bool write : { false, true }) {
        Request request { .block = 4, .count = 8, .write = write };
        CHECK(pi.host.begin(request) == Status::ok && pi.host.blocks() == 8 && pi.host.direct());
        CHECK(!pi.model.line());                            // not before arm()
        CHECK(!pi.host.interrupted(result, status) && status == 1 && result == Status::busy);
        pi.host.arm();
        CHECK(!pi.model.line() && !pi.host.interrupted(result, status) && result == Status::busy && pi.host.blocks() == 8);
        pi.model.advance(1000);
        CHECK(pi.model.line() && pi.host.interrupted(result, status) && status == 3 && result == Status::ok);
        CHECK(!pi.model.line() && pi.host.blocks() == 8);
        Status again = Status::busy;
        CHECK(!pi.host.interrupted(again, status) && again == Status::busy);     // it has ended already
        CHECK(pi.host.end(request, result) && request.done == 8 && pi.host.blocks() == 0);
        CHECK(!pi.host.interrupted(again, status) && !pi.model.line());
        result = Status::busy;
    }
    // A transfer that is over before arm(), and one whose timer was faster than its interrupt
    Request request { .block = 4, .count = 8 };
    CHECK(pi.host.begin(request) == Status::ok);
    pi.model.advance(1000);
    pi.host.arm();
    CHECK(pi.model.line());
    CHECK(!pi.host.end(request, Status::timeout) && !pi.model.line() && request.done == 0 && request.tries == 1);
    // A driver that says ok although nobody saw the end
    CHECK(pi.host.begin(request) == Status::ok);
    pi.host.arm();
    CHECK(!pi.host.end(request, Status::ok) && request.done == 0 && !pi.model.line());
    CHECK(pi.run(request) && pi.holds(0, 4, 8));
    CLEAN(pi);
}

/// "It took too long" and "it is done" at once: it was done. With any other error it was not.
TEST(done_wins_over_too_long)
{
    for (uint32_t bits : { 1u << 20 | 2, 1u << 21 | 2, 1u << 20 | 1u << 21 | 2, 1u << 25 | 2, 1u << 24 | 2 }) {
        Pi pi;
        CHECK(pi.start());
        bool once = true;
        pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) { if (offset == 0x30 && v & 2 && once) { once = false; return v | bits | 0x8000; } return v; };
        CHECK(pi.read(0, 4) && pi.holds(0, 0, 4));
        CHECK(pi.results.front() == (bits == (1u << 20 | 2) ? Status::ok : Status::error));
        CLEAN(pi);
    }
}

/// The host itself hangs, and not even the reset of all of it ends: the card has lost its clock and its power for a while, our own buffer is kept, and the disk is gone.
TEST(host_that_hangs)
{
    for (bool write : { false, true }) {
        Pi pi;
        CHECK(pi.start());
        pi.host.hardware.at = 0;
        Request request { .block = 20, .count = 40, .write = write };
        CHECK(pi.host.begin(request) == Status::ok);
        pi.host.arm();
        pi.model.resets = false;
        CHECK(pi.timed([&] { return pi.host.end(request, Status::timeout); }) && request.done == 0 && pi.host.loss() == Loss::hostHangs);
        CHECK(pi.host.keepsBuffer() && pi.host.hardware.maps == pi.host.hardware.unmaps);
        CHECK((pi.model.readPins() & 0x18) == 0x10 && !(pi.model.read(0x2c) & 4));
        const uint64_t before = pi.model.written.size();
        pi.model.commands.clear();
        pi.model.advance(10000000);
        CHECK(pi.model.written.size() == before);
        pi.model.resets = true;                             // too late
        CHECK(!pi.read(1, 5) && pi.host.keepsBuffer() && pi.model.commands.empty() && pi.host.identify() == Found::hostDoesNotReset);
        CLEAN(pi);
    }
    // At the start, before anything was given to it, there is nothing to keep.
    Pi none;
    none.model.resets = false;
    CHECK(none.identify() == Found::hostDoesNotReset && !none.host.keepsBuffer());
    // Only the lines' reset hangs, not the whole one's
    Pi pi;
    CHECK(pi.start());
    bool hangs = false;
    pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) {
        if (offset == 0x2c && hangs) { v = v & 1u << 24 ? v : v | 6u << 24; if (pi.model.read(0x34) == 0) { hangs = false; return pi.model.read(0x2c); } }
        return v;
    };
    pi.model.faults = { { Fault::dataSilent, 18, 1 } };
    Request request { .block = 20, .count = 40 };
    CHECK(pi.host.begin(request) == Status::ok);
    hangs = true;
    CHECK(!pi.host.end(request, Status::timeout));
    CHECK(pi.run(request) && pi.holds(0, 20, 40));
    CLEAN(pi);
}

/// The lines never become free.
TEST(lines_that_stay_busy)
{
    Pi pi;
    CHECK(pi.start());
    bool busy = true;
    pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) { return offset == 0x24 && busy ? v | 2 : v; };
    CHECK(!pi.read(0, 1) && pi.results == std::vector<Status>(4, Status::busy) && pi.sent(18) == 0);
    busy = false;
    CHECK(pi.read(0, 1));
    CLEAN(pi);
}

/// Everything at random. What counts: success means that the data are right, a failed write touches only its own blocks, nothing is forbidden, each call ends.
TEST(at_random)
{
    std::mt19937 random(20261226);
    unsigned good = 0, bad = 0, gone = 0;
    for (int round = 0; round < 400; round++) {
        Pi pi;
        pi.model.leaveAt1V8();
        CHECK(pi.start(1000, 5000));
        std::map<uint64_t, SDModel::Block> before;
        for (int i = 0; i < 12; i++) {
            pi.model.faults.clear();
            for (unsigned n = random() % 5; n; n--) {
                const int commands[] = { 18, 25, 13, 12, SDModel::kAutomatic12, 18, 25 };
                const int command = commands[random() % 7];
                Fault::Kind kind = command == SDModel::kAutomatic12 ? Fault::cardSays : Fault::Kind(random() % 10);
                pi.model.faults.push_back({ kind, command, int(random() % 4 + 1), int(random() % 3), 1u << (19 + random() % 3) });
            }
            const bool write = random() % 2;
            const uint64_t count = random() % 3 ? random() % 40 + 1 : random() % 2300 + 1, at = random() % 3 ? random() % 100 * 64 : random() % 5000, block = 1000 + random() % (5000 - count);
            pi.host.hardware.mapping = random() % 8 ? Hardware::good : Hardware::cannot;
            pi.fill(random());
            const auto memory = pi.model.caller.cpu;
            before = pi.model.written;
            const bool ok = write ? pi.write(block, count, at) : pi.read(block, count, at);
            (ok ? good : bad)++;
            if (ok) { CHECK(pi.holds(at, block, count)); }
            for (auto &[b, data] : pi.model.written) {
                if (!write || b < block || b >= block + count) { CHECK(before.count(b) && before[b] == data); }
            }
            const long from = write ? 0 : long(at), to = write ? 0 : long(at + count * 512);
            CHECK(std::equal(memory.begin(), memory.begin() + from, pi.model.caller.cpu.begin()) && std::equal(memory.begin() + to, memory.end(), pi.model.caller.cpu.begin() + to));
        }
        pi.longest = pi.longest < 5000000 ? 0 : pi.longest;
        gone += pi.host.loss() != Loss::none;
        CHECK(pi.host.loss() == Loss::none || pi.host.loss() == Loss::neverEnds);       // two requests one after the other whose transfers did not end, as the new rules say
        CLEAN(pi);
        if (failures > 20) { break; }
    }
    printf("  %u requests went well, %u did not; %u cards gone\n", good, bad, gone);
    CHECK(good > 1000 && bad > 10 && gone < 4);
}
