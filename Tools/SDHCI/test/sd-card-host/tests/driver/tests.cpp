// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// Cards as people have them: that are slow, that do not answer, that do not end, that are pulled out, that take no more writes; and the end of the system.
// Time is the model's: a test of a minute takes some milliseconds.

#include "Test.hpp"
#include <memory>

constexpr uint64_t kSecond = 1000000;

struct Slot : Pi {
    explicit Slot(uint32_t modes = kAllModes)
    {
        model.capabilities[0] = 0x55eec832;
        model.capabilities[1] = 0x8000a527;
        model.functions = 0x1f;
        model.takes18 = true;
        host.allowModes(modes);
        CHECK(start());
        model.numbers = 0;
    }
    unsigned good = 0, bad = 0;
    uint64_t longestRequest = 0;
    /// One request; success has to mean that the data are right.
    bool one(bool write, uint64_t block, uint64_t count, uint64_t at = 0)
    {
        if (write) { for (uint64_t i = 0, x = block + model.now; i < count * 64; i++) { x = x * 6364136223846793005 + 1442695040888963407; memcpy(&model.caller.cpu[at + i * 8], &x, 8); } }
        const uint64_t before = model.now;
        const bool ok = write ? this->write(block, count, at) : read(block, count, at);
        longestRequest = std::max(longestRequest, model.now - before);
        (ok ? good : bad)++;
        if (ok && model.medium == 0) { CHECK(holds(at, block, count)); }       // else the card was changed right after it
        return ok;
    }
    /// `count` of them that wait one behind the other: reads, writes, or in turn. The first three of the size `blocks`, the others small
    void queue(unsigned count, const char *kinds, uint64_t blocks = 8)
    {
        for (unsigned i = 0; i < count; i++) { one(kinds[i % strlen(kinds)] == 'w', 1000 + i * 10, i < 3 ? blocks : 8); }
    }
    Loss loss() const { return host.loss(); }
};

static void sound(Slot &pi, int line)
{
    pi.longest = 0;         // the limits here are for whole requests, and each test looks at them itself
    clean(pi, line);
}
#define SOUND(pi) sound(pi, __LINE__)
static const uint32_t kBoth[] = { kSlowModes, kAllModes };

static bool nextSystemFinds(SDModel &model);

// MARK: It answers nothing

/// Silent from any point on, with 100 requests waiting; also after an hour without any: all over within 11 s of the first thing that it left without an answer.
TEST(silent_for_good)
{
    for (uint32_t modes : kBoth) {
        for (const char *kinds : { "r", "w", "rw" }) {
            for (uint64_t after = 0; after < 1500; after += 53) {
                for (bool hour : { false, true }) {
                    if (hour && after > 300) { continue; }
                    Slot pi(modes);
                    if (hour) { pi.model.advance(3600 * kSecond); }
                    pi.model.silentFrom = pi.model.now + after;
                    pi.model.ignoredAt = 0;
                    pi.queue(100, kinds, 1500);
                    if (pi.loss() != Loss::silent || pi.bad < 80) { printf("    modes %x %s after %llu hour %d: loss %u good %u bad %u, %.3f s\n", modes, kinds, (unsigned long long)after, hour, unsigned(pi.loss()), pi.good, pi.bad, double(pi.model.now - pi.model.ignoredAt) / 1e6); }
                    CHECK(pi.loss() == Loss::silent && pi.bad >= 80 && pi.model.now - pi.model.ignoredAt < 11 * kSecond);
                    CHECK(pi.model.now - pi.model.ignoredAt >= 10 * kSecond);           // and not sooner
                    pi.model.silentFrom = ~0ull;                                        // for good, also if it answers now
                    const uint64_t before = pi.model.now;
                    const unsigned good = pi.good;
                    pi.queue(20, "rw");
                    pi.host.allowWrites({ 0, 100 });
                    CHECK(pi.good == good && pi.model.now - before < 1000 && pi.host.writable().count == 0);
                    SOUND(pi);
                }
            }
        }
    }
}

/// It answers again after a while, with its state or as after power-on: every request ends well. After 15 s it is gone, and stays gone.
TEST(answers_again)
{
    for (uint32_t modes : kBoth) {
        for (bool forgets : { false, true }) {
            for (const char *kinds : { "r", "w", "rw" }) {
                for (uint64_t after : { 0ull, 30ull, 60ull, 700ull }) {
                    for (uint64_t ms : { 1, 100, 1000, 3000, 9000, 15000 }) {
                        Slot pi(modes);
                        pi.model.forgets = forgets;
                        pi.model.silentFrom = pi.model.now + after;
                        pi.model.silentUntil = pi.model.silentFrom + ms * 1000;
                        pi.queue(100, kinds, 1500);
                        const bool back = ms < 10000;
                        if (back) { CHECK(pi.bad == 0 && pi.loss() == Loss::none && pi.longestRequest < ms * 1000 + 1500000 + (ms > 2000 ? 0 : 4000000) + (kinds[0] == 'w' || kinds[1] == 'w' ? 2000000 : 0)); }
                        else { CHECK(pi.loss() == Loss::silent); pi.model.advance(20 * kSecond); CHECK(!pi.one(false, 0, 1) && !pi.one(true, 0, 1)); }
                        CHECK(pi.host.returns() <= (back ? 1u : 0u) && (ms != 9000 || pi.host.returns() == 1) && (!back || pi.host.lastSilence() <= ms + 4000));
                        if (back) { CHECK(pi.host.card().mode == (modes == kAllModes ? Mode::SDR104 : Mode::highSpeed) && pi.host.stepsDown() == 0); }      // nothing speaks against the mode
                        SOUND(pi);
                    }
                }
            }
        }
    }
}

/// Silent in its fast mode again and again, and each time brought back: at some point that is the mode's fault. And one that no longer goes to 1.8 V comes back at 3.3.
TEST(silences_count_against_the_mode)
{
    Slot pi;
    for (int i = 0; i < 4; i++) {                       // the good requests between them take a little away: so it is the fourth
        CHECK(pi.host.card().mode == Mode::SDR104 && pi.host.stepsDown() == 0);
        pi.model.silentFrom = pi.model.now;
        pi.model.silentUntil = pi.model.now + 2 * kSecond;
        CHECK(pi.one(false, 5, 5));
    }
    CHECK(pi.host.card().mode == Mode::SDR50 && pi.host.stepsDown() == 1 && pi.host.returns() == 4);
    pi.queue(50, "rw");
    pi.model.takes18 = false;
    pi.model.silentFrom = pi.model.now;
    pi.model.silentUntil = pi.model.now + 4 * kSecond;
    CHECK(pi.one(true, 5, 5) && pi.host.card().mode == Mode::highSpeed && pi.host.stepsDown() == 2);
    SOUND(pi);
    // It says that it takes 1.8 V, and is silent there
    Slot other;
    other.model.deafens = [&](int, uint32_t, uint32_t) { return other.model.low(); };
    CHECK(other.one(true, 5, 5) && other.host.card().mode == Mode::highSpeed);
    SOUND(other);
}

/// A mode whose commands get lost now and then is not taken, although all data come through.
TEST(commands_have_to_prove_a_mode)
{
    for (int nth : { 1, 50, 199 }) {
        Slot pi;
        int n = 0;
        pi.model.deafens = [&](int command, uint32_t function, uint32_t mhz) { return command == 13 && function == 3 && mhz > 1000 && ++n == nth; };
        CHECK(pi.start() && pi.host.card().mode == Mode::SDR50 && pi.model.written.empty());
        CHECK(pi.one(true, 5, 5));
        SOUND(pi);
    }
}

/// It stores for long and does not even answer for some of that time: it is neither gone nor cut off, and has as much time as any that stores.
TEST(silent_while_it_stores)
{
    for (uint32_t modes : kBoth) {
        for (bool hostSees : { false, true }) {
            for (uint64_t silent : { 1500000, 5000000, 7000000 }) {
                for (uint64_t stores : { 3000000, 8000000 }) {
                    if (stores < silent || (hostSees && stores > 4000000)) { continue; }        // the driver's timer ends that one: it is sent again and again
                    Slot pi(modes);
                    pi.model.storesFor = stores;
                    pi.model.hostSeesStoring = hostSees;
                    pi.model.silentFrom = pi.model.now + 400;
                    pi.model.silentUntil = pi.model.silentFrom + silent;
                    pi.model.strictPower = silent < 2000000;    // after 2 s of silence its power may go; that it still stores nobody can know
                    const bool ok = pi.one(true, 5, 1000);
                    CHECK(ok && pi.loss() == Loss::none && pi.longestRequest < 20 * kSecond);
                    if (silent < 2000000) { CHECK(pi.model.cuts == 1); }
                    SOUND(pi);
                }
            }
        }
    }
}

/// It was silent for a moment and then stores for longer than a silent card gets: the request ends, for lack of time, but the card is not gone.
TEST(stores_after_a_silence)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        pi.model.storesFor = 25 * kSecond;
        pi.model.silentFrom = pi.model.now + 400;
        pi.model.silentUntil = pi.model.silentFrom + 1000000;
        CHECK(!pi.one(true, 5, 5) && pi.loss() == Loss::none && pi.longestRequest > 19 * kSecond && pi.longestRequest < 20 * kSecond && pi.model.cuts == 1);
        pi.model.storesFor = 0;
        CHECK(pi.one(true, 5, 5) && pi.one(false, 5, 5));
        SOUND(pi);
    }
}

/// The 2 s of a silent card begin with the last thing of the write: the end of its data, the moment when the host was stopped, or the command to stop. The model looks at the cut.
TEST(two_seconds_from_the_last_thing)
{
    for (uint32_t modes : kBoth) {
        for (int last = 0; last < 3; last++) {
            for (uint64_t ms = 0; ms < 1000; ms += 90) {
                Slot pi(modes);
                const uint64_t from = pi.model.now;
                if (last == 0) {                        // the data take 1.5 s and more, and then it is silent
                    pi.model.movesFor = 1500000 + ms * 1000;
                    pi.model.silentFrom = from + pi.model.movesFor + 60;
                } else {                                // the host is stopped after 4 s
                    pi.model.faults = { { Fault::dataSilent, 25 } };
                    pi.model.silentFrom = from + 3900000;
                }
                pi.model.silentUntil = pi.model.silentFrom + (last == 2 ? 600000 + ms * 1000 : 5000000);
                if (last == 2) {                        // it is back for a moment, is told to stop, and is silent again
                    pi.model.forgets = false;
                    pi.model.deafens = [&pi, stopped = 0ull](int command, uint32_t, uint32_t) mutable {
                        if (command == 12 && !stopped) { stopped = pi.model.now; return false; }
                        return stopped && pi.model.now - stopped < 4000000;
                    };
                }
                CHECK(pi.one(true, 5, 5) && pi.model.cuts >= 2 && pi.longestRequest < 20 * kSecond);
                SOUND(pi);
            }
        }
    }
}

/// Between two requests check() finds out the same, and nothing is told to the card but one question if it is well.
TEST(looks_while_nothing_waits)
{
    Slot pi;
    for (int i = 0; i < 10; i++) { pi.model.advance(2 * kSecond); pi.host.check(); }
    CHECK(pi.sent(13) == 10 && pi.model.commands.size() == 10);
    pi.model.silentFrom = pi.model.now;
    pi.model.silentUntil = pi.model.now + 5 * kSecond;
    pi.host.check();
    CHECK(pi.host.returns() == 1 && pi.loss() == Loss::none && pi.one(true, 5, 5));
    pi.model.silentFrom = pi.model.now;
    pi.model.silentUntil = ~0ull;
    const uint64_t before = pi.model.now;
    pi.host.check();
    CHECK(pi.loss() == Loss::silent && pi.model.now - before < 11 * kSecond);
    SOUND(pi);
}

/// Out for longer than the time that a card has, while nobody wants anything of it: gone, although the same card is there again. It may have been written to elsewhere.
TEST(out_and_back_while_nothing_waits)
{
    for (bool detects : { false, true }) {
        for (uint64_t seconds : { 1, 5, 13, 600 }) {
            Slot pi;
            CHECK(pi.one(true, 5, 5));
            bool out = false;
            const uint64_t start = pi.model.now, from = start + 3 * kSecond, until = from + seconds * kSecond;
            auto hand = [&] {
                if (!out && pi.model.now >= from) { pi.model.pull(); out = true; }
                if (out && pi.model.now >= until && !pi.model.present) { pi.model.put(0x3456, 1); }
            };
            pi.model.detects = detects;
            pi.host.hardware.seen = [&](uint32_t, uint32_t v) { hand(); return v; };
            while (pi.model.now < until + 5 * kSecond) { pi.model.advance(2 * kSecond); hand(); pi.host.check(); }
            // Without a switch in the slot, a short absence is not to be told from a card that was silent. That is accepted.
            const bool gone = detects || seconds > 12;
            if ((pi.loss() != Loss::none) != gone) { printf("    detects %d, out for %llu s: loss %u\n", detects, (unsigned long long)seconds, unsigned(pi.loss())); }
            CHECK((pi.loss() != Loss::none) == gone && (!detects || pi.loss() == Loss::wasOut));
            if (gone) { CHECK(!pi.one(true, 5, 5) && !pi.one(false, 5, 5) && pi.model.written.empty()); }
            SOUND(pi);
        }
    }
}

// MARK: It answers, but its transfers do not end

/// 41 s at most, or 61 s if the card first takes no more writes and then cannot be read either.
TEST(transfers_that_never_end)
{
    struct { int never; const char *kinds; bool gone; } cases[] = {
        { 1, "r", true }, { 1, "w", false }, { 1, "rw", true }, { 1, "wr", true }, { 18, "r", true }, { 18, "rw", true }, { 25, "w", false }, { 25, "wr", false }, { 25, "wrrr", false }, { 25, "rw", false } };
    for (uint32_t modes : kBoth) {
        for (auto &c : cases) {
            for (uint64_t blocks : { 8ull, 1500ull }) {
                Slot pi(modes);
                pi.model.neverEnds = c.never;
                const uint64_t before = pi.model.now;
                uint64_t lost = 0;
                for (int i = 0; i < 60; i++) {
                    const uint64_t start = pi.model.now;
                    if (!pi.one(c.kinds[size_t(i) % strlen(c.kinds)] == 'w', 1000 + uint64_t(i) * 2000, blocks)) { lost += pi.model.now - start; }
                }
                CHECK(pi.longestRequest < 20 * kSecond && lost < 41 * kSecond && pi.model.now - before < 42 * kSecond);
                CHECK((pi.loss() == Loss::neverEnds) == c.gone && (pi.host.takesNoWrites() || c.gone));
                if (!c.gone) {
                    CHECK(pi.host.writable().count == 0);
                    pi.model.neverEnds = 0;
                    const unsigned sent = pi.sent(25);
                    CHECK(pi.one(false, 5, 100) && !pi.one(true, 5, 5) && pi.sent(25) == sent);
                    pi.model.neverEnds = 1;             // and now it cannot be read either: once is enough
                    CHECK(!pi.one(false, 5, 5) && pi.loss() == Loss::neverEnds && !pi.one(false, 5, 5));
                    CHECK(pi.model.now - before < 61 * kSecond);
                }
                SOUND(pi);
            }
        }
    }
}

/// The card stores for ever, or says so.
TEST(stores_for_ever)
{
    for (uint32_t modes : kBoth) {
        for (bool hostSees : { false, true }) {
            for (const char *kinds : { "w", "wr" }) {
                Slot pi(modes);
                pi.model.storesFor = ~0ull;
                pi.model.hostSeesStoring = hostSees;
                const uint64_t before = pi.model.now;
                pi.queue(50, kinds);
                CHECK(pi.model.now - before < 41 * kSecond && pi.longestRequest < 20 * kSecond && pi.good == 0 && pi.sent(25) == 1);
                if (kinds[1]) { CHECK(pi.loss() == Loss::neverEnds); } else { CHECK(pi.loss() == Loss::none && pi.host.takesNoWrites()); }
                CHECK(pi.model.cuts == 1 && pi.host.stepsDown() == 0);      // that of the start
                SOUND(pi);
            }
        }
    }
}

/// A part gets through just as the time of the request is over, in the same microsecond: nothing was lost then, whatever the clock's last bit is.
TEST(progress_at_the_last_moment)
{
    std::minstd_rand random(7);
    for (int card = 0; card < 60; card++) {
        Slot pi(only(Mode::defaultSpeed));
        pi.model.records = false;
        pi.model.stopStores = 960000;
        pi.model.breaksAt = [](int command, uint32_t) -> uint32_t { return command == 25 ? 8 : ~0u; };
        for (int i = 0; i < 8; i++) {
            pi.model.advance(random() % 977);
            pi.model.dataAfter = 30 + random() % 60;
            pi.model.breakTakes = 3872230 + random() % 30;
            CHECK(!pi.one(true, 1000, 1000));
        }
        pi.model.breaksAt = nullptr;
        pi.model.neverEnds = 25;                    // the first time that really counts against it; so nothing may have done so before
        CHECK(!pi.one(true, 1000, 8) && !pi.host.takesNoWrites());
    }
}

/// The first piece of each request goes well, and then the card hangs: that costs 16 s twice, not each time. One that is slow, and gets a part through at each try, still takes writes.
TEST(hangs_after_the_first_piece)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        bool first = true;
        pi.model.endless = [&](int command, uint32_t) { const bool hangs = command == 25 && !first; first &= command != 25; return hangs; };
        const uint64_t before = pi.model.now;
        for (int i = 0; i < 12; i++) {
            first = true;
            CHECK(!pi.one(true, 1000, 2048));
            CHECK(pi.host.takesNoWrites() == (i > 0));
        }
        CHECK(pi.model.now - before < 41 * kSecond && pi.longestRequest < 20 * kSecond && pi.loss() == Loss::none && pi.one(false, 1000, 8));
        SOUND(pi);

        Slot slow(modes);
        slow.model.breakTakes = 3900000;
        slow.model.stopStores = 100000;
        slow.model.breaksAt = [](int command, uint32_t) -> uint32_t { return command == 25 ? 8 : ~0u; };
        for (int i = 0; i < 8; i++) { CHECK(!slow.one(true, 1000, 1000)); }
        CHECK(!slow.host.takesNoWrites() && slow.loss() == Loss::none);
        slow.model.breaksAt = nullptr;
        CHECK(slow.one(true, 1000, 1000));
        SOUND(slow);

        // Less than 5 s lost after the first piece, in each of eight requests: that does not add up.
        Slot often(kSlowModes & ~only(Mode::highSpeed));
        often.model.breakTakes = 800000;
        often.model.breaksAt = [&](int command, uint32_t) -> uint32_t { const bool breaks = command == 25 && !first; first &= command != 25; return breaks ? 0 : ~0u; };
        for (int i = 0; i < 8; i++) {
            first = true;
            const uint64_t since = often.model.now;
            CHECK(!often.one(true, 1000, 2048) && often.model.now - since > 2 * kSecond && often.model.now - since < 5 * kSecond);
        }
        CHECK(!often.host.takesNoWrites() && often.loss() == Loss::none);
        SOUND(often);
    }
}

/// Once is not enough, however long it took; and one that went well in between counts for its own kind.
TEST(one_failure_is_not_the_end)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        for (int i = 0; i < 5; i++) {
            pi.model.neverEnds = 25;
            CHECK(!pi.one(true, 5, 5) && !pi.host.takesNoWrites());
            pi.model.neverEnds = 0;
            CHECK(pi.one(false, 5, 5) && pi.one(true, 5, 5));
            pi.model.neverEnds = 18;
            CHECK(!pi.one(false, 5, 5) && pi.loss() == Loss::none);
            pi.model.neverEnds = 0;
            CHECK(pi.one(false, 5, 5));
        }
        // A write that went well does not count for reads.
        pi.model.neverEnds = 18;
        CHECK(!pi.one(false, 5, 5) && pi.one(true, 5, 5) && !pi.one(false, 5, 5) && pi.loss() == Loss::neverEnds);
        SOUND(pi);
    }
}

/// Failures that take less time each, but never stop: seconds are lost, not minutes. Errors that come at once cost nothing and make no card gone.
TEST(short_failures_add_up)
{
    for (bool write : { false, true }) {
        Slot pi(kSlowModes);
        pi.model.deafens = [&](int command, uint32_t, uint32_t) { if (command == (write ? 25 : 18)) { pi.model.advance(400000); return true; } return false; };
        const uint64_t before = pi.model.now;
        pi.queue(100, write ? "w" : "r");
        CHECK(pi.good == 0 && pi.model.now - before < 41 * kSecond && (write ? pi.host.takesNoWrites() : pi.loss() == Loss::neverEnds));
    }
    Slot pi;
    pi.model.faults = { { Fault::cardSays, 18, kOften, 0, 1u << 21 } };
    pi.queue(30, "r");
    CHECK(pi.bad == 30 && pi.loss() == Loss::none && pi.longestRequest < kSecond / 2);
    pi.model.faults.clear();
    CHECK(pi.one(false, 5, 5));
    SOUND(pi);
}

/// It goes silent at each transfer and comes back each time: also that has an end.
TEST(silent_again_and_again)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        uint64_t from = ~0ull;
        pi.model.deafens = [&](int command, uint32_t, uint32_t) {
            if (command == 18 && pi.model.commands.size() > 30) { from = pi.model.now; }
            return from != ~0ull && pi.model.now - from < 1500000;
        };
        const uint64_t before = pi.model.now;
        pi.queue(100, "r");
        CHECK(pi.model.now - before < 50 * kSecond && pi.longestRequest < 20 * kSecond && pi.loss() != Loss::none);
        SOUND(pi);
    }
}

// MARK: Slow, not broken

/// Each write that ended well is sent once, however long the card stores it.
TEST(busy_after_a_write)
{
    for (uint32_t modes : kBoth) {
        for (bool hostSees : { false, true }) {
            for (uint64_t ms : { 1, 300, 1000, 1900, 1999, 3000 }) {
                Slot pi(modes);
                pi.model.storesFor = ms * 1000;
                pi.model.hostSeesStoring = hostSees;
                const Mode mode = pi.host.card().mode;
                CHECK(pi.one(true, 50, 20) && pi.one(true, 5000, 1500) && pi.one(false, 50, 20) && pi.sent(25) == 3);
                CHECK(pi.longestRequest < 20 * kSecond && pi.host.stepsDown() == 0 && pi.host.card().mode == mode && pi.model.cuts == 1);
                SOUND(pi);
            }
        }
    }
}

/// The time of a request is counted from its last good piece; and a try only begins if there is time for all of it.
TEST(time_of_a_long_request)
{
    Slot pi;
    pi.model.storesFor = 8 * kSecond;
    CHECK(pi.one(true, 50, 3000) && pi.longestRequest > 23 * kSecond && pi.sent(25) == 3);
    pi.model.storesFor = 0;
    Request request { .block = 5, .count = 5 };
    request.since = pi.host.hardware.now() - 16 * kSecond;
    const unsigned sent = pi.sent(18);
    CHECK(pi.host.begin(request) == Status::timeout && pi.sent(18) == sent && !pi.host.end(request, Status::timeout));
    request.since = pi.host.hardware.now() - 14 * kSecond;
    CHECK(pi.run(request));
    SOUND(pi);
}

/// Silent for a moment again and again within one request: waiting for a card is not one of the four tries.
TEST(silences_are_no_tries)
{
    Slot pi(kSlowModes);
    int n = 0;
    uint64_t until = 0;
    pi.model.deafens = [&](int command, uint32_t, uint32_t) {
        if (command == 18 && n < 6) { n++; until = pi.model.now + 300000; }
        return pi.model.now < until;
    };
    CHECK(pi.one(false, 5, 5) && n == 6 && pi.model.cuts == 1);
    SOUND(pi);
}

/// The host says "took too long" while the card stores. The card has not failed by that, nor have the lines; and a write that broke off is sent again.
TEST(busy_for_longer_than_the_host_waits)
{
    for (uint32_t modes : kBoth) {
        for (uint64_t ms : { 700, 1000, 1900 }) {
            Slot pi(modes);
            pi.model.storesFor = ms * 1000;
            pi.model.hostSeesStoring = true;
            pi.model.hostGivesUp = 670000;
            int slow = 5;                               // so often one after the other, that is more than there are tries
            pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) { if (offset == 0x30 && v & 1u << 20 && slow > 0 && --slow == 0) { pi.model.storesFor = 1000; } return v; };
            CHECK(pi.one(true, 50, 20) && pi.longestRequest < 20 * kSecond && pi.host.stepsDown() == 0 && pi.model.cuts == 1);
            SOUND(pi);
        }
    }
    // A write that broke off, and then the card is busy with what it got. It broke off, whatever the card did then: that counts against the mode.
    for (uint64_t ms : { 300, 1900 }) {
        for (auto kind : { Fault::dataCRC, Fault::dataTimeout }) {
            Slot pi;
            pi.model.storesFor = ms * 1000;
            pi.model.faults = { { kind, 25, 3 } };
            CHECK(pi.one(true, 50, 20) && pi.sent(25) == 4 && pi.host.stepsDown() == 1 && pi.model.cuts == 1 && pi.host.card().mode == (ms < 1000 ? Mode::SDR50 : Mode::defaultSpeed));     // after 5 s it goes straight to 25 MHz, and needs no cut for that
            SOUND(pi);
        }
    }
}

/// Only the way to the card is bad, and after each damaged write it is busy: the mode is given up all the same, and a write that is always damaged ends after its four tries in the slowest one.
TEST(busy_after_damaged_writes)
{
    Slot pi;
    pi.model.storesFor = 200000;
    pi.model.damages = [](int command, uint32_t, uint32_t mhz) { return command == 25 && mhz > 1000; };
    CHECK(pi.one(true, 100, 1500) && pi.host.card().mode == Mode::SDR50 && pi.host.stepsDown() == 1 && pi.longestRequest < 5 * kSecond);
    SOUND(pi);
    Slot slow(kSlowModes);
    slow.model.storesFor = 200000;
    slow.model.damages = [](int command, uint32_t, uint32_t) { return command == 25; };
    CHECK(!slow.one(true, 100, 20) && slow.sent(25) == 7 && slow.longestRequest < 4 * kSecond);         // three at 50 MHz, and all four at 25
    SOUND(slow);
}

/// One answer lost or damaged, whichever command it belongs to, also amid what is done about the one before
TEST(one_answer_lost)
{
    for (uint32_t modes : kBoth) {
        for (int first = 0; first < 12; first++) {
            for (int kind : { int(Fault::noAnswer), int(Fault::badCRC), int(Fault::badIndex), int(Fault::silent) }) {
                for (int other = -1; other < 6; other++) {
                    Slot pi(modes);
                    pi.model.numbers = 0;
                    pi.model.mishapAt = first;
                    pi.model.mishapKind = kind;
                    if (other >= 0) { pi.model.deafens = [&pi, other, first](int, uint32_t, uint32_t) { return pi.model.numbers == first + 2 + other; }; }
                    CHECK(pi.one(true, 100, 1500) && pi.one(false, 100, 1500) && pi.one(true, 3000, 5) && pi.one(false, 3000, 5));
                    CHECK(pi.loss() == Loss::none && pi.model.cuts == 1 && pi.longestRequest < 2 * kSecond && pi.host.stepsDown() == 0);
                    SOUND(pi);
                }
            }
        }
    }
}

/// Too fast for writing, and at the command to stop the card stores what it has got, for as long as it likes: that makes no slow card of it. No request fails before the mode is
/// given up.
TEST(a_mode_too_fast_and_a_card_that_stores)
{
    for (uint32_t modes : kBoth) {
        for (uint64_t takes : { 0ull, 200000ull, 670000ull, 10000000ull }) {
            for (uint64_t ms : { 0, 4, 6, 50, 250 }) {
                for (uint64_t blocks : { 8, 1000 }) {
                    Slot pi(modes);
                    const uint32_t limit = modes == kAllModes ? 1000 : 250;
                    pi.model.breakTakes = takes;
                    pi.model.stopStores = ms * 1000;
                    pi.model.breaksOff = [=](int command, uint32_t mhz) { return command == 25 && mhz > limit; };
                    for (uint64_t i = 0; i < 6; i++) { pi.one(true, 5 + i * 1000, blocks); }
                    CHECK(pi.bad == 0 && pi.host.stepsDown() == 1 && !pi.host.takesNoWrites() && pi.longestRequest < 20 * kSecond);
                    SOUND(pi);
                }
            }
        }
    }
    // Above 25 MHz none of them can write: the slowest one is reached within the first request, also if each try takes 6 s
    for (uint64_t takes : { 200000, 670000, 10000000 }) {
        for (uint64_t ms : { 250, 1900 }) {
            Slot pi;
            pi.model.breakTakes = takes;
            pi.model.stopStores = ms * 1000;
            pi.model.breaksOff = [](int command, uint32_t mhz) { return command == 25 && mhz > 250; };
            CHECK(pi.one(true, 5, 8) && pi.longestRequest < 20 * kSecond);
            CHECK(pi.host.card().mode == Mode::defaultSpeed);
            SOUND(pi);
        }
    }
}

/// The largest card that there is: 2^32 blocks. Its end is its end, also if a slow write up to there is read back.
TEST(two_terabytes)
{
    Slot pi;
    pi.model.sectors = 1ull << 32;
    CHECK(pi.start() && pi.host.card().sectors == 1ull << 32);
    pi.model.commands.clear();
    CHECK(pi.one(true, pi.model.sectors - 8, 8) && pi.sent(25) == 1);
    pi.model.storesFor = 1000000;
    pi.model.hostSeesStoring = true;
    pi.model.hostGivesUp = 670000;
    CHECK(pi.one(true, pi.model.sectors - 8, 8) && pi.sent(25) == 2);
    SOUND(pi);
}

/// How the card is left when it was not to be asked, or the host hangs. Its power is only kept for a write of ours that may still be being stored.
TEST(how_a_card_is_left)
{
    enum { kept, cut };
    struct { const char *what; int power; uint64_t time; std::function<void(Slot &)> before; } cases[] = {
        { "silent, and nothing was ever written", cut, 0, [](Slot &pi) { pi.model.silentFrom = 0; pi.model.silentUntil = ~0ull; } },
        { "silent after a write that it has stored", cut, 0, [](Slot &pi) { CHECK(pi.one(true, 5, 5)); pi.model.silentFrom = 0; pi.model.silentUntil = ~0ull; } },
        { "gone, since it was silent", cut, 0, [](Slot &pi) { pi.model.silentFrom = 0; pi.model.silentUntil = ~0ull; CHECK(!pi.one(true, 5, 5) && pi.loss() == Loss::silent); } },
        { "pulled out amid a write", cut, 0, [](Slot &pi) { pi.model.storesFor = 60 * kSecond; pi.host.endBy(pi.host.hardware.now() + 1000); CHECK(!pi.one(true, 5, 5)); pi.model.pull(); } },
        { "silent amid a write, and no time", kept, 600000, [](Slot &pi) { pi.host.endBy(pi.host.hardware.now() + 1000); pi.model.silentFrom = pi.model.now + 30; pi.model.silentUntil = ~0ull; CHECK(!pi.one(true, 5, 5)); } },
        { "the same, and the time is there", cut, 2700000, [](Slot &pi) { pi.host.endBy(pi.host.hardware.now() + 1000); pi.model.silentFrom = pi.model.now + 30; pi.model.silentUntil = ~0ull; CHECK(!pi.one(true, 5, 5)); } },
        { "it says that it stores", kept, 900000, [](Slot &pi) { pi.model.storesFor = 60 * kSecond; CHECK(!pi.one(true, 5, 5)); } },
        // The host hangs while the card has been saying for 19 s that it stores: 2 s from the last of these answers, not from the write
        { "it was storing when the host hung", kept, 900000, [](Slot &pi) { pi.model.storesFor = 60 * kSecond; CHECK(!pi.one(true, 5, 5)); pi.model.resets = false; pi.model.faults = { { Fault::silent, 13, kOften } }; pi.host.check(); CHECK(pi.loss() == Loss::hostHangs); } },
        { "the same, and the host had given up", kept, 900000, [](Slot &pi) { pi.model.storesFor = 60 * kSecond; pi.model.hostSeesStoring = true; pi.model.hostGivesUp = 670000; CHECK(!pi.one(true, 5, 5));
            pi.model.resets = false; pi.model.faults = { { Fault::silent, 13, kOften } }; pi.host.check(); CHECK(pi.loss() == Loss::hostHangs); } },
        { "the same, later", cut, 0, [](Slot &pi) { pi.model.storesFor = 20 * kSecond; CHECK(!pi.one(true, 5, 5)); pi.model.resets = false; pi.model.faults = { { Fault::silent, 13, kOften } }; pi.host.check(); pi.model.advance(3 * kSecond); } },
        // The reset hangs just when the card was to start anew: the lines are still at 1.8 V then
        { "the host hung when the card was to start anew", cut, 0, [](Slot &pi) { pi.model.silentFrom = pi.model.now; pi.model.silentUntil = ~0ull;
            pi.model.wholeResetHangs = true;
            CHECK(!pi.one(false, 5, 5) && pi.loss() == Loss::hostHangs); } } };
    for (uint32_t modes : kBoth) {
        for (auto &c : cases) {
            Slot pi(modes);
            c.before(pi);
            const unsigned cuts = pi.model.cuts;
            const uint64_t before = pi.model.now;
            const bool wasLow = pi.model.readPins() & 8;            // a card that was silent for long has lost its power already, when it was to be brought back
            const bool well = pi.host.leave(c.time ? pi.host.hardware.now() + c.time : 0);
            const Left left = pi.host.left();
            const bool low = pi.model.readPins() & 8, again = pi.model.cuts > cuts;
            if (low != (wasLow && c.power == kept) || again != (wasLow && c.power == cut) || well || left.low != low || (left.powerAnew != again && wasLow) || (left.mayStore != (c.power == kept) && wasLow) || (c.power == kept && !left.mayStore)) {
                failures++;
                printf("  %s: %s, modes %x: low %d cut %d, says well %d low %d anew %d stores %d\n", current, c.what, modes, low, again, well, left.low, left.powerAnew, left.mayStore);
            }
            CHECK((pi.model.readPins() & 0x10) && pi.model.now - before < std::max(c.time, kSecond) + 200000);
            SOUND(pi);
        }
    }
}

/// Whether a card was taken out before it was left: only one that does not answer can have been, whatever the switch has said for a moment.
TEST(left_after_it_was_taken_out)
{
    for (uint32_t modes : kBoth) {
        for (bool pin : { false, true }) {
            for (int way = 0; way < 5; way++) {             // well; silent; out; out and another one in; a contact that bounced, and the card is still there
                Slot pi(modes);
                SDModel &model = pi.model;
                model.pinFollows = pin;
                model.detects = !pin;
                CHECK(pi.one(true, 5, 5));
                if (way == 1) { model.silentFrom = 0; model.silentUntil = ~0ull; }
                if (way == 2 || way == 3) { model.pull(); }
                if (way == 3) { pi.host.watchSwitch(); model.put(0x7777, 1); }
                if (way == 4) { model.sayRemoved(); }
                pi.host.leave(pi.host.hardware.now() + 2500000);
                CHECK(pi.host.left().wentOut == (way == 2 || way == 3) && !model.low() && model.written.size() == (way == 3 ? 0u : 5u));
                pi.longest = 0;
                clean(pi, __LINE__);
            }
        }
    }
}

/// A card that says that it stores is not cut off, however short the time: also not one that counts as gone because it never ends. Once it says that it is done, it is.
TEST(left_while_it_says_that_it_stores)
{
    for (uint32_t modes : kBoth) {
        for (bool gone : { false, true }) {
            for (bool done : { false, true }) {
                Slot pi(modes);
                pi.model.storesFor = 60 * kSecond;
                CHECK(!pi.one(true, 5, 5) && (!gone || !pi.one(false, 5, 5)) && pi.loss() == (gone ? Loss::neverEnds : Loss::none));
                pi.model.advance(3 * kSecond);          // since its last answer; the 2 s are for one that gives none
                const unsigned cuts = pi.model.cuts;
                const uint64_t before = pi.model.now;
                CHECK(pi.model.storing());
                if (done) { pi.model.storesStill(1500000); }
                CHECK(pi.host.leave(pi.host.hardware.now() + 2900000) == (done && !gone));
                const Left left = pi.host.left();
                const bool cut = done && modes == kAllModes;
                CHECK(pi.model.now - before < 2900000 && pi.model.cuts == cuts + cut && left.mayStore == !done && left.powerAnew == cut);
                CHECK(left.low == (!done && modes == kAllModes) && left.low == !!(pi.model.readPins() & 8) && pi.model.storing() == !done);
                SOUND(pi);
            }
        }
    }
}

/// It is asked until the time is over, less that for the cut, and not only for half a second.
TEST(asked_until_the_time_is_over)
{
    for (uint64_t stores = 2100000; stores <= 2700000; stores += 50000) {
        Slot pi;
        pi.model.storesFor = stores;
        const uint64_t before = pi.host.hardware.now();
        pi.host.endBy(before + 2050000);
        CHECK(!pi.one(true, 5, 5) && pi.model.storing());
        CHECK(pi.host.leave(before + 2900000) && pi.host.hardware.now() <= before + 2900000 && !pi.model.storing() && !(pi.model.readPins() & 8));
        SOUND(pi);
    }
}

/// No card for us at the end of identify(), but it has gone to 1.8 V on the way: it is locked, or the host hangs then. It must not stay there.
TEST(no_card_and_not_at_1V8)
{
    for (int way = 0; way < 4; way++) {
        Slot pi;                                        // it has run, so another system has left the lines at 1.8 V
        if (way == 0) { pi.model.locked = true; }
        if (way == 1) { pi.model.resets = false; }
        if (way == 2) { pi.model.answersAt18 = false; }     // so there is a second round, and it begins with a reset that hangs
        if (way == 3) { pi.model.capabilities[0] &= ~(1u << 19); }
        pi.host.~Host<Hardware>();
        new (&pi.host) Host<Hardware>;
        pi.host.hardware.model = &pi.model;
        if (way == 2) { pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) { if (offset == 0x30 && pi.model.low() && pi.model.cuts > 1) { pi.model.resets = false; } return v; }; }
        const uint64_t before = pi.model.now;
        const Found found = pi.identify();
        CHECK(found == (way == 0 ? Found::notReady : way == 3 ? Found::noDMA : Found::hostDoesNotReset) && pi.model.now - before < 5 * kSecond);
        CHECK((pi.model.readPins() & 0x18) == 0x10 && !(pi.model.read(0x2c) & 4) && !pi.model.low());
        pi.longest = 0;
        CLEAN(pi);
    }
}

/// A healthy card that takes nearly a second to start, in a slot where 1.8 V does not work: the tries at 1.8 V leave the time for one at 3.3 V.
TEST(slow_start_and_no_1V8)
{
    for (int way = 0; way < 5; way++) {
        for (uint32_t n = 0; n < 36; n++) {
            const uint32_t looks = 20 + n % 18 * 10;
            Slot pi;
            pi.host.hardware.oversleeps = n < 18 ? 0 : 1000;
            if (way == 0) { pi.model.letsGo = false; }
            if (way == 1) { pi.model.answersAt18 = false; }
            if (way == 2) { pi.model.holdsLines = false; }
            if (way == 3) { pi.model.damages = [&](int, uint32_t, uint32_t) { return pi.model.low(); }; }
            if (way == 4) { pi.model.endless = [&](int, uint32_t) { return pi.model.low(); }; }
            pi.model.looksUntilReady = looks;
            const uint64_t before = pi.model.now;
            // One that needs more than its second has time for one round at 3.3 V only, and that one goes without high speed: it must not fail.
            CHECK(pi.identify() == Found::card && (pi.host.card().mode == Mode::highSpeed || (n == 35 && pi.host.card().mode == Mode::defaultSpeed)) && pi.model.now - before < 5 * kSecond && !(pi.model.readPins() & 8));
            pi.longest = 0;
            SOUND(pi);
        }
    }
}

/// A card that went to 1.8 V, failed there, and needs longer without power than the first cuts give it: it is not an empty slot.
TEST(deaf_after_a_try_at_1V8)
{
    for (int way = 0; way < 3; way++) {
        for (uint64_t needs : { 0, 250, 350, 500, 900 }) {
            for (int looks : { 3, 100, 180 }) {
                Pi pi;                      // the slot has its power for the first time
                pi.model.capabilities[0] = 0x55eec832;
                pi.model.capabilities[1] = 0x8000a527;
                pi.model.functions = 0x1f;
                pi.model.takes18 = true;
                if (way == 0) { pi.model.answersAt18 = false; }
                if (way == 1) { pi.model.damages = [&](int, uint32_t, uint32_t) { return pi.model.low(); }; }
                if (way == 2) { pi.model.endless = [&](int, uint32_t) { return pi.model.low(); }; }
                pi.model.needsOff = needs * 1000;
                pi.model.looksUntilReady = looks;
                const uint64_t before = pi.model.now;
                CHECK(pi.identify() == Found::card && (pi.host.card().mode == Mode::highSpeed || (looks == 180 && needs > 300 && pi.host.card().mode == Mode::defaultSpeed)) && !(pi.model.readPins() & 8) && pi.model.now - before < 5 * kSecond);
                pi.longest = 0;
                clean(pi, __LINE__);
            }
        }
    }
}

/// The same card while it is in use: it steps down from 1.8 V, or falls silent there, and only a long cut brings it back. macOS does not lose its disk by that.
TEST(comes_back_after_a_long_cut)
{
    for (int way = 0; way < 2; way++) {
        for (uint64_t needs : { 0, 250, 350, 500, 900 }) {
            for (int looks : { 3, 100, 180 }) {
                for (bool write : { false, true }) {
                    Slot pi;
                    pi.model.needsOff = needs * 1000;
                    pi.model.looksUntilReady = looks;
                    if (way == 0) { pi.model.damages = [&](int, uint32_t, uint32_t) { return pi.model.low(); }; }
                    if (way == 1) { pi.model.silentFrom = pi.model.now; pi.model.silentUntil = pi.model.now + 1200000; }
                    CHECK(pi.one(write, 5, 1000) && pi.longestRequest < 10 * kSecond && pi.loss() == Loss::none);
                    if (way == 0) { CHECK(pi.host.card().mode == Mode::highSpeed); }
                    CHECK(pi.one(true, 2000, 1000) && pi.one(false, 5, 1000));
                    SOUND(pi);
                }
            }
        }
    }
}

/// No answer at the start. The host says that a card is there: it may be one that an earlier system left at 1.8 V, and longer cuts follow. The host says that none is there, or
/// never says that one is: known within a second.
TEST(left_at_1V8_and_not_an_empty_slot)
{
    for (uint32_t modes : kBoth) {
        for (uint64_t needs : { 0, 250, 350, 500, 900 }) {
            for (int looks : { 3, 100, 180 }) {
                for (int way = 0; way < 3; way++) {                 // the host sees the card; there is none; it never sees one
                    Pi pi;
                    pi.model.capabilities[0] = 0x55eec832;
                    pi.model.capabilities[1] = 0x8000a527;
                    pi.model.functions = 0x1f;
                    pi.model.takes18 = true;
                    pi.model.needsOff = needs * 1000;
                    pi.model.looksUntilReady = looks;
                    pi.model.leaveAt1V8();
                    pi.host.allowModes(modes);
                    if (way == 1) { pi.model.pull(); }
                    if (way == 2) { pi.model.neverInserted = true; }
                    const uint64_t before = pi.model.now;
                    const Found found = pi.identify();
                    const uint64_t took = pi.model.now - before;
                    const bool there = way == 0 || (way == 2 && needs <= 300);
                    CHECK(found == (there ? Found::card : Found::noCard) && took < (there ? 5 * kSecond : kSecond));
                    if (there) { CHECK(pi.host.card().mode != Mode::defaultSpeed); }
                    pi.longest = 0;
                    clean(pi, __LINE__);
                }
            }
        }
    }
}

/// Nobody looks afterwards whether the last cut was long enough. So it lasts 300 ms, and less only if there is no time for that.
TEST(the_last_cut_is_a_long_one)
{
    for (int way = 0; way < 4; way++) {
        for (uint64_t time : { 0, 2900000, 400000, 160000 }) {
            Slot pi;
            CHECK(pi.one(true, 5, 5) && (pi.model.readPins() & 8));
            if (way == 1) { pi.model.silentFrom = 0; pi.model.silentUntil = ~0ull; }
            if (way == 2) { pi.model.storesFor = 60 * kSecond; CHECK(!pi.one(true, 5, 5) && !pi.one(false, 5, 5) && pi.loss() == Loss::neverEnds); pi.model.storesStill(10000); }
            if (way == 3) { pi.model.resets = false; }
            const uint64_t before = pi.model.now;
            uint64_t off = 0, away = 0;
            pi.model.pinsChange = [&](uint32_t from, uint32_t to) { if (from & ~to & 0x10) { off = pi.model.now; } if (to & ~from & 0x10) { away = pi.model.now - off; } };
            pi.host.leave(time ? pi.host.hardware.now() + time : 0);
            CHECK(!(pi.model.readPins() & 8) && (pi.model.readPins() & 0x10) && away >= (time == 160000 ? 100000u : time == 400000 ? 200000u : 300000u));
            CHECK(way == 3 || pi.model.now - before <= (time == 160000 ? 260000 : time ? time : kSecond));
            SOUND(pi);
        }
    }
}

/// If the pin of the card's power or that of the voltage is an input, there is no certain way back from 1.8 V. So it is not left for.
TEST(pins_that_are_inputs)
{
    for (uint32_t inputs : { 0x28u, 0x30u, 0x38u }) {
        Pi pi;
        pi.model.capabilities[0] = 0x55eec832;
        pi.model.capabilities[1] = 0x8000a527;
        pi.model.functions = 0x1f;
        pi.model.takes18 = true;
        pi.model.pinInputs = inputs;
        CHECK(pi.start() && pi.host.card().mode == Mode::highSpeed && !pi.host.drivesPins() && pi.sent(11) == 0);
        CHECK(pi.write(5, 100) && pi.read(5, 100));
        pi.model.damages = [=](int c, uint32_t, uint32_t mhz) { return c == 18 && mhz > 250; };       // nor later, when it starts anew
        CHECK(pi.read(5, 1500) && pi.host.card().mode == Mode::defaultSpeed && pi.sent(11) == 0 && pi.host.leave());
        pi.longest = 0;
        clean(pi, __LINE__);
    }
    Slot pi;
    CHECK(pi.host.drivesPins() && pi.host.card().mode == Mode::SDR104);
}

/// The ways in which a mode can fail
enum Way { works, offered, answers, clocks, never, unended, noMoment, commands, patterns, reads, kWays };
static const Step kStepOf[] = { Step::read, Step::offered, Step::answer, Step::clock, Step::tuning, Step::tuning, Step::tuning, Step::commands, Step::pattern, Step::read };

/// Sets the model so that SDR104, SDR50, DDR50 and high speed at 3.3 V fail as `ways` says.
static void fails(SDModel &model, const std::array<Way, 4> &ways)
{
    auto way = [ways](uint32_t function, bool low) { return !low ? function == 1 ? ways[3] : works : function == 3 ? ways[0] : function == 2 ? ways[1] : function == 4 ? ways[2] : works; };
    const uint32_t functions[] = { 3, 2, 4, 1 };
    model.functions = 0x1f;
    model.refuses = 0;
    for (int i = 0; i < 4; i++) {
        if (ways[size_t(i)] == offered) { model.functions &= uint8_t(~(1u << functions[i])); }
        if (ways[size_t(i)] == answers) { model.refuses |= 1u << functions[i]; }
    }
    model.stabilises = [&model, way](uint32_t mhz) { return mhz <= 250 || way(model.function(), model.low()) != clocks; };
    model.tunable = [way](uint32_t function) { return way(function, true) != noMoment; };
    model.tuneEnds = [way](uint32_t function) { return way(function, true) != unended; };
    model.deafens = [&model, way](int command, uint32_t function, uint32_t mhz) { const Way w = way(function, model.low()); return mhz > 250 && ((command == 19 && w == never) || (command == 13 && w == commands)); };
    model.damages = [&model, way](int command, uint32_t function, uint32_t mhz) { const Way w = way(function, model.low()); return mhz > 250 && ((command == 19 && w == patterns) || (command == 18 && w == reads)); };
}

/// SDR104, SDR50, DDR50 and high speed at 3.3 V: each fails at each of its steps, alone and together. It ends in the fastest that works, else at 25 MHz; and for each mode that was
/// tried and given up there is one entry with the right step, and none for the others.
TEST(the_way_back)
{
    const Mode modes[] = { Mode::SDR104, Mode::SDR50, Mode::DDR50, Mode::highSpeed };
    unsigned cases = 0, ends[6] = {};
    for (int a = 0; a < kWays; a++) for (int b = 0; b < kWays; b++) for (int c = 0; c < kWays; c++) for (int d = 0; d < kWays; d++) {
        const std::array<Way, 4> ways = { Way(a), Way(b), Way(c), Way(d) };
        auto tuned = [](int w) { return w == never || w == unended || w == noMoment || w == patterns; };
        if (tuned(c) || tuned(d)) { continue; }                 // these two are not tuned
        Pi pi;
        pi.model.capabilities[0] = 0x55eec832;
        pi.model.capabilities[1] = 0x8000a527;
        pi.model.takes18 = true;
        fails(pi.model, ways);
        const uint64_t before = pi.model.now;
        const Found found = pi.identify();
        const uint64_t took = pi.model.now - before;
        pi.host.allowWrites({ 0, pi.model.sectors });
        size_t end = 0;
        while (end < 4 && ways[end] != works) { end++; }
        const Mode wanted = end < 4 ? modes[end] : Mode::defaultSpeed;
        bool good = found == Found::card && pi.host.card().mode == wanted && took < 5 * kSecond && pi.host.givenUps() == end;
        for (size_t i = 0; i < end; i++) {
            unsigned n = 0;
            for (uint32_t k = 0; k < pi.host.givenUps(); k++) { n += pi.host.givenUp(k).mode == modes[i] && pi.host.givenUp(k).step == kStepOf[ways[i]]; }
            good &= n == 1;
        }
        good = good && pi.write(5, 100) && pi.read(5, 100) && (pi.model.low() == (end < 3)) && pi.host.leave() && !pi.model.low();
        if (!good && failures++ < 5) {
            printf("  %s: %d %d %d %d: found %d, mode %d, wanted %d, %.2f s, %u entries\n", current, a, b, c, d, int(found), int(pi.host.card().mode), int(wanted), double(took) / 1e6, pi.host.givenUps());
            for (uint32_t k = 0; k < pi.host.givenUps(); k++) { printf("     mode %d step %d\n", int(pi.host.givenUp(k).mode), int(pi.host.givenUp(k).step)); }
        }
        pi.longest = 0;
        clean(pi, __LINE__);
        cases++;
        ends[size_t(pi.host.card().mode)]++;
    }
    printf("  %u cases: %u end in SDR104, %u in SDR50, %u in DDR50, %u in high speed, %u at 25 MHz\n", cases, ends[5], ends[4], ends[3], ends[1], ends[0]);
}

/// The way down also with the change to 1.8 V failing at each of its parts, and with one mode allowed at a time. No entry for a mode that is held back.
TEST(the_way_back_from_1V8_itself)
{
    for (int part = 0; part < 4; part++) {
        for (uint32_t allowed : { kAllModes, 0x09u, 0x11u, 0x21u }) {
            Pi pi;
            pi.model.capabilities[0] = 0x55eec832;
            pi.model.capabilities[1] = 0x8000a527;
            pi.model.functions = 0x1f;
            pi.model.takes18 = part != 0;
            if (part == 1) { pi.model.holdsLines = false; }
            if (part == 2) { pi.model.hostKeeps18 = false; }
            if (part == 3) { pi.model.letsGo = false; }
            pi.host.allowModes(allowed);
            CHECK(pi.identify() == Found::card && pi.host.card().mode == (allowed & only(Mode::highSpeed) ? Mode::highSpeed : Mode::defaultSpeed) && !pi.model.low());
            CHECK(pi.host.givenUps() == 1 && pi.host.givenUp(0).step == Step::voltage && pi.host.givenUp(0).count == (part ? uint32_t(part + 1) : 0) && allowed >> uint32_t(pi.host.givenUp(0).mode) & 1);
            pi.longest = 0;
            clean(pi, __LINE__);
        }
    }
    for (uint32_t allowed : { 0x09u, 0x11u, 0x21u }) {
        Pi pi;
        pi.model.capabilities[0] = 0x55eec832;
        pi.model.capabilities[1] = 0x8000a527;
        pi.model.takes18 = true;
        fails(pi.model, { reads, reads, reads, reads });
        pi.host.allowModes(allowed);
        CHECK(pi.identify() == Found::card && pi.host.card().mode == Mode::defaultSpeed && pi.host.givenUps() == 1 && allowed >> uint32_t(pi.host.givenUp(0).mode) & 1);
    }
}

/// The host keeps the data line busy until a tuning block was read out of its buffer, as EDK2 works; or it does not care, as FreeBSD says. Tuning works on both. And CMD19 has no
/// end outside of tuning, as EDK2 says: that is not held against the mode.
TEST(tuning_blocks_are_read_out)
{
    for (bool holds : { false, true }) {
        for (bool ends : { false, true }) {
            for (uint32_t allowed : { kAllModes, 0x11u, 0x21u }) {
                Pi pi;
                pi.model.capabilities[0] = 0x55eec832;
                pi.model.capabilities[1] = 0x8000a527;
                pi.model.functions = 0x1f;
                pi.model.takes18 = true;
                pi.model.holdsUntilRead = holds;
                pi.model.endsCMD19 = ends;
                pi.host.allowModes(allowed);
                CHECK(pi.identify() == Found::card && pi.host.card().mode == (allowed == 0x11 ? Mode::SDR50 : Mode::SDR104) && pi.host.givenUps() == 0 && pi.host.skipsPattern() == !ends);
                pi.host.allowWrites({ 0, pi.model.sectors });
                CHECK(pi.model.blocksRead == 12 && pi.write(5, 100) && pi.read(5, 100));
                pi.model.advance(9 * kSecond);              // and once more, when half of the host's time is over
                CHECK(pi.read(5, 100) && pi.model.tunings == 2 && pi.host.stepsDown() == 0);
                pi.longest = 0;
                clean(pi, __LINE__);
            }
        }
    }
}

/// What a report of tuning has in it
TEST(what_tuning_says)
{
    for (Way way : { never, unended, noMoment }) {
        Pi pi;
        pi.model.capabilities[0] = 0x55eec832;
        pi.model.capabilities[1] = 0x8000a527;
        pi.model.takes18 = true;
        fails(pi.model, { way, works, works, works });
        CHECK(pi.identify() == Found::card && pi.host.card().mode == Mode::SDR50 && pi.host.givenUps() == 1);
        const GivenUp &it = pi.host.givenUp(0);
        CHECK(it.mode == Mode::SDR104 && it.step == Step::tuning && it.has == 0x1f && it.chosen == 3 && it.megahertz == 208 && (it.clock >> 8 & 0xff) == 0 && it.clock & 4 && it.damaged == 0);
        CHECK(it.count == (way == never ? 1u : way == unended ? 40u : 12u) && it.came == (way == never ? 0u : it.count) && (it.state & 0x30000) == 0x30000);
        CHECK((it.control2 >> 22 & 3) == (way == noMoment ? 0u : 1u) && (it.control2 >> 16 & 15) == 11 && !!(it.status & 0x20) == (way != never));
    }
}

/// The modes of a D0 by default, and DDR50 begins to fail while the card is in use: in one of several ways, there only, or everywhere at 1.8 V, or above 25 MHz at all. No request
/// fails, no byte is wrong, and nothing is chosen that is not allowed. The power is only cut if there is no way without it.
TEST(down_from_DDR50)
{
    enum { readsDamaged, writesDamaged, commandsLost, writesBreakOff, partsStored };
    for (int what = 0; what < 5; what++) {
        for (int where = 0; where < 3; where++) {               // DDR50; at 1.8 V; above 25 MHz
            for (uint64_t needs : { 0, 350, 900 }) {
                for (unsigned after : { 1u, 5000u }) {
                    Slot pi(0x0b);
                    SDModel &model = pi.model;
                    CHECK(pi.host.card().mode == Mode::DDR50);
                    bool others = false;
                    const uint64_t from = model.moved + after;
                    auto there = [&, where, from](uint32_t mhz) { return model.moved > from && (where == 1 ? model.low() : mhz > 250 && (where == 2 || model.low())); };
                    model.needsOff = needs * 1000;
                    model.damages = [&, what, there](int c, uint32_t function, uint32_t mhz) { others |= model.low() && function && function != 4; return ((what == readsDamaged && c == 18) || (what == writesDamaged && c == 25)) && there(mhz); };
                    model.deafens = [&, what, there](int c, uint32_t, uint32_t mhz) { return what == commandsLost && c == 13 && there(mhz); };
                    model.breaksOff = [&, what, there](int c, uint32_t mhz) { return what >= writesBreakOff && c == 25 && there(mhz); };
                    if (what == partsStored) { model.stopStores = 300000; model.loses = [](uint64_t block) { return block % 97 == 0; }; }      // some blocks of those writes, without a word
                    const unsigned cuts = model.cuts;
                    for (unsigned i = 0; i < 40; i++) { CHECK(pi.one(i % 2, 100 + i / 2 * 700, 600)); }
                    for (unsigned i = 1; i < 40; i += 2) { CHECK(pi.read(100 + i / 2 * 700, 600)); }
                    CHECK(pi.bad == 0 && pi.loss() == Loss::none && !pi.host.takesNoWrites() && !others && pi.longestRequest < 20 * kSecond);
                    if (where == 0) { CHECK(model.low() && pi.host.card().mode == Mode::defaultSpeed && pi.host.card().megahertz == 25 && model.cuts == cuts); }
                    if (where == 1) { CHECK(!model.low() && pi.host.card().mode == Mode::highSpeed && model.cuts > cuts); }
                    if (where == 2) { CHECK(pi.host.card().mode == Mode::defaultSpeed && model.low() && model.cuts == cuts); }
                    SOUND(pi);
                }
            }
        }
    }
}

static void makeUHS(SDModel &model)
{
    model.capabilities[0] = 0x55eec832;
    model.capabilities[1] = 0x8000a527;
    model.functions = 0x1f;
    model.takes18 = true;
}
/// There is no more than one entry for each mode.
static bool oncePerMode(const Pi &pi)
{
    uint32_t modes = 0;
    for (uint32_t i = 0; i < pi.host.givenUps(); i++) {
        if (modes & only(pi.host.givenUp(i).mode)) { return false; }
        modes |= only(pi.host.givenUp(i).mode);
    }
    return true;
}
static const GivenUp *entry(const Pi &pi, Mode mode)
{
    for (uint32_t i = 0; i < pi.host.givenUps(); i++) { if (pi.host.givenUp(i).mode == mode) { return &pi.host.givenUp(i); } }
    return nullptr;
}
/// Reads fail in these functions of the card, and after one that failed at 1.8 V (or in high speed) it hears nothing until its power was away.
struct Deafened {
    bool deaf = false;
    uint32_t bad = 0;                                       ///< Functions at 1.8 V, a bit for each
    int highFails = 0;                                      ///< So many times high speed at 3.3 V fails
    bool highDeafens = false, lowDeafens = true;
    void begin(SDModel &model)
    {
        model.pinsChange = [this](uint32_t, uint32_t to) { if (!(to & 0x10)) { deaf = false; } };
        model.deafens = [this](int, uint32_t, uint32_t) { return deaf; };
        model.damages = [this, &model](int command, uint32_t function, uint32_t mhz) {
            if (command != 18 || mhz <= 250) { return false; }
            if (model.low()) { if (!(bad >> function & 1)) { return false; } deaf = lowDeafens; return true; }
            if (highFails <= 0) { return false; }
            highFails--; deaf = highDeafens; return true;
        };
    }
};

/// Cards that start slowly, with each combination of modes that fail: a card that works at 25 MHz is always found, and within five seconds. It is not slower than it has to be.
TEST(slow_cards_are_found)
{
    unsigned cases = 0, slower = 0;
    for (int looks : { 3, 76, 95, 115, 145, 180 }) {        // about 15, 400, 500, 620, 780 and 970 ms
        for (uint32_t bad = 0; bad < 8; bad++) {
            for (int high : { 0, 1, 2, 1000 }) {
                for (int deafens = 0; deafens < 4; deafens++) {
                    for (uint32_t allowed : { kAllModes, 0x0bu, 0x03u }) {
                        for (bool reads18 : { true, false }) {
                            if (!reads18 && (bad || allowed == 3)) { continue; }
                            Pi pi;
                            makeUHS(pi.model);
                            pi.model.looksUntilReady = looks;
                            Deafened model { .bad = (bad & 1 ? 8u : 0) | (bad & 2 ? 4u : 0) | (bad & 4 ? 16u : 0), .highFails = high, .highDeafens = (deafens & 1) != 0, .lowDeafens = (deafens & 2) != 0 };
                            model.begin(pi.model);
                            if (!reads18) { pi.model.damages = [&, before = pi.model.damages](int c, uint32_t f, uint32_t mhz) { return (c == 18 && pi.model.low()) || before(c, f, mhz); }; }
                            pi.host.allowModes(allowed);
                            const uint64_t before = pi.model.now;
                            const Found found = pi.identify();
                            const Mode mode = pi.host.card().mode;
                            cases++;
                            const bool lowWorks = reads18 && ((allowed == 0x3f && bad != 7) || (allowed == 0x0b && !(bad & 4)));
                            if (found != Found::card || pi.model.now - before >= 5 * kSecond || !oncePerMode(pi) || (looks == 3 && !(deafens & 1) && lowWorks && mode < Mode::DDR50) || (!lowWorks && !high && looks < 180 && mode != Mode::highSpeed)) {
                                failures++;
                                if (said(__LINE__)) { printf("  %s: looks %d, bad %u, high speed fails %d times, deafens %d, allowed %02x, reads at 1.8 V %d: found %u, mode %u, %.2f s, %u entries\n", current, looks, bad, high, deafens, allowed, reads18, unsigned(found), unsigned(mode), double(pi.model.now - before) / 1e6, pi.host.givenUps()); }
                            }
                            slower += lowWorks && mode < Mode::DDR50;
                            pi.longest = 0;
                            clean(pi, __LINE__);
                        }
                    }
                }
            }
        }
    }
    printf("  %u cases; in %u a mode at 1.8 V would have worked and there was no time for it\n", cases, slower);
}

/// Whatever ends a round at 1.8 V before a mode was chosen has its entry, with the command and with registers; and so has a mode for which there was no time.
TEST(every_end_has_its_entry)
{
    for (int command : { 2, 3, 9, 7, 106, 6 }) {
        for (uint32_t allowed : { kAllModes, 0x21u }) {
            Pi pi;
            makeUHS(pi.model);
            pi.model.deafens = [&](int c, uint32_t, uint32_t) { return c == command && pi.model.low(); };
            pi.host.allowModes(allowed);
            CHECK(pi.identify() == Found::card && pi.host.card().mode == (allowed == 0x21 ? Mode::defaultSpeed : Mode::highSpeed));
            const GivenUp *it = entry(pi, Mode::SDR104);
            CHECK(it && it->step == Step::start && it->command == command % 100 && it->result == Status::noResponse && it->status & 1u << 16 && it->clock & 4 && oncePerMode(pi) && pi.host.givenUps() == 1);
        }
    }
    for (uint32_t allowed : { kAllModes, 0x11u, 0x21u }) {      // the first read
        Pi pi;
        makeUHS(pi.model);
        pi.model.damages = [&](int c, uint32_t, uint32_t) { return c == 18 && pi.model.low(); };
        pi.host.allowModes(allowed);
        CHECK(pi.identify() == Found::card && pi.host.givenUps() == 1);
        const GivenUp &it = pi.host.givenUp(0);
        CHECK(it.step == Step::before && it.result == Status::error && it.command == 18 && it.status & 1u << 21 && it.clock & 4 && (it.control2 >> 16 & 15) == 8 && it.state & 0x10000);
    }
    unsigned left = 0;
    for (int looks : { 3, 60, 76, 95, 115, 145, 180 }) {
        Pi pi;
        makeUHS(pi.model);
        pi.model.looksUntilReady = looks;
        Deafened model { .bad = 8 | 4 };                    // SDR104 and SDR50; DDR50 works
        model.begin(pi.model);
        CHECK(pi.identify() == Found::card && pi.host.card().mode >= Mode::highSpeed && oncePerMode(pi));
        if (pi.host.card().mode == Mode::DDR50) { CHECK(pi.host.givenUps() == 2 && !entry(pi, Mode::DDR50)); continue; }
        left++;
        for (Mode mode : { Mode::SDR104, Mode::SDR50, Mode::DDR50 }) { CHECK(entry(pi, mode)); }
        CHECK(entry(pi, Mode::DDR50) && entry(pi, Mode::DDR50)->step == Step::noTime);
    }
    CHECK(left > 0 && left < 7);
}

/// A mode that is given up while the card is in use has its entry too, and the right reason.
TEST(given_up_in_use)
{
    for (Mode mode : { Mode::SDR104, Mode::DDR50, Mode::highSpeed }) {
        for (int way = 0; way < 2; way++) {                 // data that arrive damaged; a card that falls silent in this mode again and again
            Slot pi(mode == Mode::highSpeed ? kSlowModes : only(mode) | only(Mode::defaultSpeed));
            CHECK(pi.host.card().mode == mode && pi.host.givenUps() == 0);
            if (way == 0) { pi.model.damages = [](int c, uint32_t, uint32_t mhz) { return c == 18 && mhz > 250; }; }
            if (way == 1) { if (mode == Mode::highSpeed) { continue; } pi.model.endless = [](int c, uint32_t mhz) { return c == 18 && mhz > 250; }; }
            pi.queue(3, "r");
            const GivenUp *it = entry(pi, mode);
            CHECK(it && it->step == Step::use && pi.host.givenUps() == 1 && pi.host.notes() == 1 && pi.host.lastStepDown().why == Step::use && (way || it->status & 1u << 21));
        }
    }
    // One block of the pattern that gets lost is no reason; two times in a row it is, and then it is said that it was the tuning.
    for (int lost : { 1, 2 }) {
        for (bool afterError : { false, true }) {
            Slot pi;
            CHECK(pi.host.card().mode == Mode::SDR104);
            pi.model.advance(afterError ? 1000 : 9 * kSecond);
            if (afterError) { pi.model.faults = { { Fault::dataCRC, 18 } }; }
            int n = lost;
            pi.model.deafens = [&](int c, uint32_t, uint32_t) { return c == 19 && n > 0 && n--; };
            CHECK(pi.one(false, 5, 100) && n == 0);
            if (lost == 1) { CHECK(pi.host.card().mode == Mode::SDR104 && pi.host.card().megahertz == 200 && pi.host.stepsDown() == 0 && pi.host.givenUps() == 0); continue; }
            const GivenUp *it = entry(pi, Mode::SDR104);
            CHECK(pi.host.card().mode == Mode::SDR50 && pi.host.stepsDown() == 1 && pi.host.lastStepDown().why == Step::tuning && pi.host.givenUps() == 1 && it && it->step == Step::tuning && it->count == 1 && it->came == 0);
        }
    }
}

/// In use SDR104 and SDR50 begin to fail and leave the card deaf until its power was away; DDR50 is without a fault, and there it ends.
TEST(others_at_1V8_get_their_turn)
{
    Slot pi;
    CHECK(pi.host.card().mode == Mode::SDR104);
    Deafened model { .bad = 8 | 4 };
    model.begin(pi.model);
    pi.queue(20, "rw", 600);
    CHECK(pi.bad == 0 && pi.host.card().mode == Mode::DDR50 && pi.model.low() && oncePerMode(pi) && pi.host.givenUps() == 2 && entry(pi, Mode::SDR104) && entry(pi, Mode::SDR50));
    SOUND(pi);
}

/// CMD19 has no end as ordinary data, and then the reset of the lines hangs, so that the whole host starts anew, at 25 MHz: what is read then proves nothing for a fast mode.
TEST(no_proof_at_25_MHz)
{
    Pi pi;
    makeUHS(pi.model);
    pi.model.endsCMD19 = false;
    bool hangs = false;
    pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) {
        if (offset == 0x2c && pi.model.low() && pi.model.function() == 3 && !pi.model.commands.empty() && pi.model.commands.back().first == 19 && pi.model.tunings) { hangs = true; return v | 6u << 24; }
        return v;
    };
    CHECK(pi.identify() == Found::card && hangs && pi.host.card().mode == Mode::SDR50 && pi.host.card().megahertz == 100 && entry(pi, Mode::SDR104) && entry(pi, Mode::SDR104)->step == Step::pattern);
}

/// The time for 1.8 V ends while a card is still starting for its next try there: that is no answer, and it is found at 3.3 V. With sleeps that last too long, and with high speed held
/// back, so that four modes at 1.8 V are left.
TEST(time_at_1V8_ends_amid_a_start)
{
    unsigned cases = 0;
    for (uint32_t allowed : { kAllModes, 0x3du, 0x0bu, 0x09u, kSlowModes }) {
        for (uint64_t oversleeps : { 0, 500, 1000 }) {
            for (int looks = 3; looks <= 130; looks += 3) {
                for (int way = 0; way < 3; way++) {         // fast reads never end; the same, and the card is deaf until its power is away; first all reads, then only the fast ones
                    Pi pi;
                    makeUHS(pi.model);
                    pi.model.looksUntilReady = looks;
                    pi.host.hardware.oversleeps = oversleeps;
                    bool deaf = false;
                    pi.model.pinsChange = [&](uint32_t, uint32_t to) { if (!(to & 0x10)) { deaf = false; } };
                    pi.model.endless = [&](int, uint32_t mhz) {
                        const bool ends = !pi.model.low() || (mhz <= 250 && !(way == 2 && pi.model.cuts < 2)) || (way == 2 && pi.model.function() == 4);
                        deaf |= !ends && way == 1;
                        return !ends;
                    };
                    pi.model.deafens = [&](int, uint32_t, uint32_t) { return deaf; };
                    pi.host.allowModes(allowed);
                    const uint64_t before = pi.model.now;
                    const Found found = pi.identify();
                    cases++;
                    if (found != Found::card || pi.model.now - before >= 5 * kSecond || !oncePerMode(pi)) {
                        failures++;
                        if (said(__LINE__)) { printf("  %s: allowed %02x, sleeps %llu us too long, looks %d, way %d: found %u after %.2f s\n", current, allowed, (unsigned long long)oversleeps, looks, way, unsigned(found), double(pi.model.now - before) / 1e6); }
                    }
                    pi.longest = 0;
                    clean(pi, __LINE__);
                }
            }
        }
    }
    printf("  %u cases\n", cases);
}

/// The card is silent for a moment just when the host has to be tuned again. That is no failure of the mode, and it stays; nor does a card that was pulled out then leave an entry.
TEST(silent_when_tuning_is_due)
{
    for (uint64_t silent : { 5000, 50000, 100000, 300000, 900000 }) {
        Slot pi;
        pi.model.advance(9 * kSecond);
        pi.model.silentFrom = pi.model.now;
        pi.model.silentUntil = pi.model.now + silent;
        CHECK(pi.one(false, 5, 100) && pi.host.card().mode == Mode::SDR104 && pi.host.card().megahertz == 200 && pi.host.stepsDown() == 0 && pi.host.givenUps() == 0 && pi.host.notes() == 0);
        SOUND(pi);
    }
    Slot pi;
    pi.model.advance(9 * kSecond);
    pi.model.pull();
    CHECK(!pi.one(false, 5, 100) && pi.loss() == Loss::wasOut && pi.host.givenUps() == 0);
}

/// The entry for a mode that is given up in use has the registers with which it ran, not those of the 25 MHz after it.
TEST(registers_of_the_mode_that_failed)
{
    struct { uint32_t allowed; Mode mode; uint32_t divider, high; } cases[] = { { 0x0b, Mode::DDR50, 2, 0x0c }, { kSlowModes, Mode::highSpeed, 2, 0 }, { kAllModes, Mode::SDR104, 0, 0x8b } };
    for (auto &c : cases) {
        Slot pi(c.allowed);
        CHECK(pi.host.card().mode == c.mode);
        pi.model.damages = [&](int command, uint32_t, uint32_t mhz) { return command == 18 && mhz > 250; };
        pi.queue(3, "r");
        const GivenUp *it = entry(pi, c.mode);
        CHECK(it && it->step == Step::use && (it->clock >> 8 & 0xff) == c.divider && it->clock & 4 && it->control2 >> 16 == c.high && it->status & 1u << 21);
    }
}

/// Each step down has its own reason, also after one with another: first tuning does not work any more, then the card hears nothing at 1.8 V.
TEST(a_reason_for_each_step)
{
    Slot pi(0x2b);
    CHECK(pi.host.card().mode == Mode::SDR104);
    pi.model.advance(9 * kSecond);
    pi.model.tunable = [](uint32_t) { return false; };
    CHECK(pi.one(false, 5, 100) && pi.host.card().mode == Mode::DDR50 && pi.host.stepsDown() == 1 && pi.host.lastStepDown().why == Step::tuning && pi.host.lastStepDown().hostStatus & 0x20);
    pi.model.deafens = [&](int, uint32_t, uint32_t) { return pi.model.low(); };
    CHECK(pi.one(false, 5, 100) && pi.host.card().mode == Mode::highSpeed && !pi.model.low() && pi.host.stepsDown() == 2);
    CHECK(pi.host.lastStepDown().from == Mode::DDR50 && pi.host.lastStepDown().why == Step::use && !(pi.host.lastStepDown().hostStatus & 0x20));
    // The host's clock does not become stable any more at 50 MHz: that is neither tuning nor a failure on the lines.
    Slot clock(0x0b);
    clock.model.faults = { { Fault::dataCRC, 18 } };
    clock.model.stabilises = [](uint32_t mhz) { return mhz <= 250; };
    CHECK(clock.one(false, 5, 100) && clock.host.card().mode == Mode::defaultSpeed && clock.model.low() && clock.host.lastStepDown().why == Step::clock);
    CHECK(entry(clock, Mode::DDR50) && entry(clock, Mode::DDR50)->step == Step::clock && clock.host.givenUps() == 1);
}

/// The card says an error at its start at 1.8 V: the entry names that command. And none if it was the host's clock.
TEST(names_the_command_that_failed)
{
    for (int way = 0; way < 3; way++) {
        Pi pi;
        makeUHS(pi.model);
        const uint8_t command = way == 0 ? 7 : way == 1 ? 6 : 0;
        pi.host.hardware.answer = [&](int c, uint32_t v) { return pi.model.low() && ((way == 0 && c == 7) || (way == 1 && c == 6 && pi.model.commands.back().first == 106)) ? v | 1u << 19 : v; };
        if (way == 2) { pi.model.stabilises = [&](uint32_t mhz) { return !pi.model.low() || mhz < 200; }; }
        pi.host.allowModes(0x0b);
        CHECK(pi.identify() == Found::card && pi.host.card().mode == Mode::highSpeed);
        const GivenUp *it = entry(pi, Mode::DDR50);
        CHECK(it && it->step == Step::start && it->command == command && it->result == (way < 2 ? Status::cardError : Status::ok));
    }
}

/// Random cards, to find a block that is called stored and is not: they break off, store before and after the stop, lose blocks without a word, give damaged
/// answers; in all modes, up to the last block, with memory in many parts, and the end at any moment.
TEST(random_cards)
{
    std::minstd_rand random(getenv("SEED") ? unsigned(atoi(getenv("SEED"))) : 20261230);
    const int rounds = getenv("CARDS") ? atoi(getenv("CARDS")) : 400;
    unsigned good = 0, bad = 0, part = 0, wrong = 0, wrongPart = 0, elsewhere = 0;
    for (int round = 0; round < rounds; round++) {
        Slot pi(random() % 3 ? kAllModes : random() % 2 ? kSlowModes : only(Mode::defaultSpeed));
        const uint64_t length = 3000, from = random() % 3 ? random() % 100000 : pi.model.sectors - length;
        pi.host.allowWrites({ from, length });
        pi.host.hardware.mostSegments = random() % 4 ? kSegments : 1 + random() % 20;
        pi.model.hostSeesStoring = random() % 4;
        pi.model.hostGivesUp = random() % 5 ? 670000 : 0;
        const uint32_t breaks = random() % 3 ? random() % 60 : 0, loses = random() % 3 ? 0 : random() % 40, damaged = random() % 3 ? 0 : 200 + random() % 2000, says = random() % 3 ? 0 : random() % 30;
        const uint64_t slowest = random() % 2 ? 1900000 : 400000;
        pi.model.breakTakes = random() % 3 ? 670000 : random() % 2 ? 0 : 10000000;
        pi.model.breaksAt = [&](int command, uint32_t count) -> uint32_t {
            if (command == 25) {
                pi.model.storesFor = random() % 3 ? random() % 20000 : random() % slowest;
                pi.model.stopStores = random() % 3 ? random() % 300000 : 0;
                pi.model.failsToStore = random() % 100 < says;
                pi.model.saysIn1Ch = random() % 100 < says ? 1u << 19 : 0;
            }
            if (random() % 100 < (command == 25 ? breaks : breaks / 6)) { return uint32_t(random() % (count + 1)); }
            return ~0u;
        };
        pi.model.loses = [&](uint64_t) { return loses && random() % 1000 < loses; };
        pi.model.deafens = [&](int, uint32_t, uint32_t) { return damaged && random() % damaged == 0; };
        for (int i = 0; i < 6; i++) {
            const bool write = random() % 4, ends = random() % 12 == 0;
            const uint64_t count = 1 + (random() % 2 ? random() % 16 : random() % 2048), block = random() % 3 ? from + random() % (length - count + 1) : from + length - count;
            uint64_t at = (random() % 2 ? random() % 900 : random() % 57 * 16) * 512 + (random() % 3 ? 0 : random() % 128 * 4);
            auto &memory = pi.model.caller.cpu;
            if (at + count * 512 > memory.size()) { at = 0; }
            if (write) { for (uint64_t k = 0; k < count * 512; k++) { memory[at + k] = uint8_t(random() >> 8); } }
            const auto before = pi.model.written;
            const std::vector<uint8_t> bytes(memory.begin() + long(at), memory.begin() + long(at + count * 512));
            pi.host.hardware.at = at;
            Request request { .block = block, .count = count, .write = write };
            if (ends) { pi.host.endBy(pi.host.hardware.now() + random() % 3000000); }
            const bool ok = pi.run(request);
            if (ends) { pi.host.endBy(~0ull); }
            (ok ? good : bad)++;
            part += !ok && request.done;
            for (uint64_t b = 0; b < request.done; b++) {
                const auto have = pi.model.content(block + b);
                if (memcmp(have.data(), write ? &bytes[b * 512] : &memory[at + b * 512], 512)) { (ok ? wrong : wrongPart)++; break; }
            }
            wrong += write && memcmp(&memory[at], bytes.data(), bytes.size());
            for (auto &[b, data] : pi.model.written) {
                if (write && b >= block && b < block + count) { continue; }
                const auto was = before.find(b);
                if (was == before.end() || was->second != data) { elsewhere++; break; }
            }
            const auto after = pi.model.written;
            pi.model.advance(5 * kSecond);
            elsewhere += after != pi.model.written;
        }
        SOUND(pi);
    }
    printf("  %d cards: %u requests went well, %u did not (%u in part); %u wrong, %u wrong in part, %u elsewhere or late\n", rounds, good, bad, part, wrong, wrongPart, elsewhere);
    CHECK(!wrong && !wrongPart && !elsewhere && good > bad);
}

// MARK: What must never happen

/// Of a write that ended with an error nothing reaches the card afterwards.
TEST(no_late_write)
{
    for (uint32_t modes : kBoth) {
        for (int way = 0; way < 9; way++) {
            for (uint64_t after : { 0ull, 13ull, 40ull, 53ull, 60ull, 120ull, 300ull, 900ull }) {
                Slot pi(modes);
                pi.host.hardware.at = 0;
                pi.fill(1);
                SDModel &model = pi.model;
                switch (way) {
                case 0: model.neverEnds = 25; break;
                case 1: model.storesFor = ~0ull; break;
                case 2: model.faults = { { Fault::dataCRC, 25, kOften } }; break;
                case 3: model.faults = { { Fault::noAnswer, 25, kOften } }; break;
                case 4: model.faults = { { Fault::cardSays, SDModel::kAutomatic12, kOften, 0, 1u << 20 } }; break;
                case 5: model.faults = { { Fault::noAnswer, 13, kOften } }; break;
                case 6: model.silentFrom = model.now + after; break;
                case 7: model.silentFrom = model.now + after; model.neverEnds = 25; break;
                case 8: pi.host.endBy(model.now + 60000000 + after); break;     // the end comes amid it
                }
                Request request { .block = 100, .count = 2500, .write = true };
                const bool ok = pi.run(request);
                if (way != 8 || !ok) { CHECK(!ok && request.done < 2500); }
                const auto stored = model.written;
                if (ok) { continue; }
                // From its completion on: the memory belongs to somebody else, and the card answers again.
                pi.fill(2);
                model.neverEnds = 0;
                model.storesFor = 0;
                model.newSystem();
                model.faults.clear();
                model.silentFrom = ~0ull;
                CHECK(!model.mappedTo && !model.line());
                for (int i = 0; i < 5; i++) {
                    model.advance(3 * kSecond);
                    pi.read(5000, 1200, 0);
                    pi.host.check();
                }
                pi.host.leave();
                CHECK(model.written == stored);
                SOUND(pi);
            }
        }
    }
}

// MARK: Slow writes, resets that hang, sleep, and the end

/// The card stores 0.7 to 2 s after each write, longer than the host waits. What it has stored is read back, and nothing is sent twice.
TEST(slow_after_each_write)
{
    for (uint32_t modes : kBoth) {
        for (uint64_t ms : { 700, 1300, 2000, 5000 }) {
            Slot pi(modes);
            pi.model.storesFor = ms * 1000;
            pi.model.hostSeesStoring = true;
            pi.model.hostGivesUp = 670000;
            const Mode mode = pi.host.card().mode;
            for (uint64_t i = 0; i < 12; i++) { CHECK(pi.one(true, 5000 + i * 3000, i % 4 ? 8 : 2500)); }
            CHECK(pi.sent(25) == 9 + 3 * 3 && pi.sent(18) <= pi.sent(25) && pi.model.moved && !pi.host.takesNoWrites() && pi.host.stepsDown() == 0 && pi.host.card().mode == mode && pi.model.cuts == 1);
            SOUND(pi);
        }
    }
    // Through the buffer, which reading back needs as well; and up to the last block, where the card says that it would have gone on
    for (bool direct : { false, true }) {
        Slot end;
        end.host.hardware.mapping = direct ? Hardware::good : Hardware::cannot;
        end.model.storesFor = 1000000;
        end.model.hostSeesStoring = true;
        end.model.hostGivesUp = 670000;
        CHECK(end.one(true, end.model.sectors - 1500, 1500) && end.one(true, end.model.sectors - 1, 1) && end.sent(25) == 3);
        CHECK(end.one(true, 5, 1500) && end.sent(25) <= 7);         // what was said at the card's end is still in 1Ch, and might belong to this write: one piece is sent again
        SOUND(end);
    }
    // It broke off in the middle: only the rest is sent again.
    Slot pi;
    pi.model.storesFor = 300000;
    pi.model.faults = { { Fault::dataTimeout, 25 } };
    CHECK(pi.one(true, 5, 1000) && pi.sent(25) == 2 && pi.model.commands.size() && pi.host.stepsDown() == 0);
    for (auto &c : pi.model.commands) { if (c.first == 25) { CHECK(c.second == 5 || c.second == 505); } }
    SOUND(pi);
}

/// What it stored is only what is read back from it. A card that stores nothing of it is one that takes no more writes, after two requests.
TEST(slow_and_stores_nothing)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        pi.model.storesFor = 1000000;
        pi.model.hostSeesStoring = true;
        pi.model.hostGivesUp = 670000;
        pi.model.keepsBlocks = 0;
        const uint64_t before = pi.model.now;
        CHECK(!pi.one(true, 5, 8) && pi.sent(25) <= 13 && pi.longestRequest < 20 * kSecond);     // each time one of the tries of its mode
        pi.queue(30, "w");
        CHECK(pi.good == 0 && pi.model.now - before < 41 * kSecond && pi.host.takesNoWrites() && pi.loss() == Loss::none);
        pi.model.storesFor = 0;
        CHECK(pi.one(false, 5, 5));
        SOUND(pi);
    }
}

/// Each time only some of the blocks are there: they count, the rest is sent again, and all of it has an end.
TEST(slow_and_stores_a_part)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        pi.model.storesFor = 1000000;
        pi.model.hostSeesStoring = true;
        pi.model.hostGivesUp = 670000;
        pi.model.keepsBlocks = 300;
        CHECK(pi.one(true, 5, 1000) && pi.sent(25) == 4);       // the rest each time in one piece
        unsigned n = 0;
        for (auto &c : pi.model.commands) { if (c.first == 25) { CHECK(c.second == 5 + 300 * n++); } }
        pi.model.keepsBlocks = 1;                           // one at a time would take a quarter of an hour
        pi.longestRequest = 0;
        for (int i = 0; i < 4; i++) { CHECK(!pi.one(true, 5, 1000) && pi.longestRequest < 20 * kSecond); }
        CHECK(!pi.host.takesNoWrites() && pi.loss() == Loss::none);     // something got through in each of them
        SOUND(pi);
    }
}

/// One wrong byte, an answer that got lost or was damaged, an error in the answer to the host's own CMD12, or an error in reading back: what is not certain is sent again.
TEST(any_doubt_and_it_is_sent_again)
{
    for (int doubt = 0; doubt < 6; doubt++) {
        Slot pi;
        pi.host.hardware.mapping = doubt % 2 ? Hardware::good : Hardware::cannot;
        SDModel &model = pi.model;
        model.storesFor = 1000000;
        model.hostSeesStoring = true;
        model.hostGivesUp = 670000;
        switch (doubt) {
        case 0: model.wrongByteAt = 25; break;
        case 1: model.failsToStore = true; model.faults = { { Fault::badCRC, 13 } }; break;             // it says its error in this answer, and only there
        case 2: model.failsToStore = true; break;                                                       // in the first one that is heard
        case 3: model.saysIn1Ch = 1u << 19; break;
        case 4: model.faults = { { Fault::dataCRC, 18 } }; break;
        case 5: model.faults = { { Fault::cardSays, 18, 1, 0, 1u << 21 } }; break;
        }
        bool second = false;
        pi.host.hardware.seen = [&](uint32_t, uint32_t v) { if (pi.sent(25) == 2 && !second) { second = true; model.failsToStore = false; model.saysIn1Ch = 0; model.wrongByteAt = ~0ull; } return v; };
        CHECK(pi.one(true, 5, 50) && pi.sent(25) >= 2 && !pi.host.takesNoWrites() && pi.host.stepsDown() == 0);
        unsigned n = 0;
        for (auto &c : model.commands) { if (c.first == 25 && ++n == 2) { CHECK(c.second == (doubt ? 5 : 25)); } }
        SOUND(pi);
    }
}

/// The card holds the line after the command to stop: also then it is storing, and what it has got is there.
TEST(stores_after_the_command_to_stop)
{
    for (uint32_t modes : kBoth) {
        for (uint64_t ms : { 30, 400, 1900 }) {
            Slot pi(modes);
            pi.model.storesFor = ms * 1000;
            pi.model.faults = { { Fault::dataTimeout, 25 } };
            CHECK(pi.one(true, 5, 1000) && pi.sent(25) == 2);
            unsigned n = 0;
            for (auto &c : pi.model.commands) { if (c.first == 25 && ++n == 2) { CHECK(c.second == 505); } }
            SOUND(pi);
        }
    }
}

/// Too fast for writing: each write breaks off after half of its blocks, and the card is not storing afterwards. That some get through does not save the mode.
TEST(breaks_off_in_a_mode_that_is_too_fast)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        const uint32_t limit = modes == kAllModes ? 1000 : 250;
        pi.model.breaksOff = [=](int command, uint32_t mhz) { return command == 25 && mhz > limit; };
        CHECK(pi.one(true, 5, 1000) && pi.sent(25) == 4 && pi.host.stepsDown() == 1 && pi.host.card().mode == (modes == kAllModes ? Mode::SDR50 : Mode::defaultSpeed));
        SOUND(pi);
    }
}

/// High speed at 3.3 V is a mode like the others: damaged pieces take it away, and 25 MHz goes on.
TEST(high_speed_is_given_up)
{
    for (int command : { 18, 25 }) {
        Slot pi(kSlowModes);
        CHECK(pi.host.card().mode == Mode::highSpeed);
        pi.model.damages = [=](int c, uint32_t, uint32_t mhz) { return c == command && mhz > 250; };
        CHECK(pi.one(command == 25, 5, 1500) && pi.host.card().mode == Mode::defaultSpeed && pi.host.card().megahertz == 25 && pi.host.stepsDown() == 1);
        CHECK(pi.host.lastStepDown().from == Mode::highSpeed && pi.host.lastStepDown().to == Mode::defaultSpeed && pi.loss() == Loss::none);
        pi.queue(50, "rw", 1500);
        CHECK(pi.bad == 0 && pi.host.stepsDown() == 1);
        SOUND(pi);
    }
    // After a damaged piece it is spoken to at 25 MHz, at which it still hears.
    Slot deaf(kSlowModes);
    deaf.model.faults = { { Fault::dataCRC, 18 } };
    deaf.model.deafens = [](int c, uint32_t, uint32_t mhz) { return (c == 13 || c == 12) && mhz > 250; };
    CHECK(deaf.one(false, 5, 5) && deaf.host.returns() == 0 && deaf.model.cuts == 1 && deaf.host.card().mode == Mode::highSpeed);
    SOUND(deaf);
    // It has to prove itself: not only one block, but a whole piece and the commands
    for (int command : { 13, 18 }) {
        Slot pi(kSlowModes);
        pi.model.damages = [=](int c, uint32_t, uint32_t mhz) { return c == command && mhz > 250; };
        pi.model.deafens = [=, n = 0](int c, uint32_t, uint32_t mhz) mutable { return c == 13 && command == 13 && mhz > 250 && ++n % 150 == 0; };
        CHECK(pi.start() && pi.host.card().mode == Mode::defaultSpeed && pi.host.readable());
        SOUND(pi);
    }
}

/// Whatever goes wrong above 25 MHz and only there, a card is neither gone nor write-protected by it: before the second time that is said, the slowest mode has its try.
TEST(a_slower_clock_would_cure_it)
{
    for (uint32_t modes : kBoth) {
        for (int command : { 18, 25 }) {
            for (int way = 0; way < 2; way++) {
                Slot pi(modes);
                if (way) { pi.model.endless = [=](int c, uint32_t mhz) { return c == command && mhz > 250; }; }
                else { pi.model.damages = [=](int c, uint32_t, uint32_t mhz) { return c == command && mhz > 250; }; }
                pi.queue(20, "wr", 1500);
                CHECK(pi.loss() == Loss::none && !pi.host.takesNoWrites() && pi.bad <= unsigned(way) && pi.host.card().mode == Mode::defaultSpeed);
                CHECK(pi.longestRequest < 20 * kSecond);
                SOUND(pi);
            }
        }
    }
}

/// However long each failure takes: the step to 25 MHz comes while there is still time for it and for a full try after it.
TEST(time_for_the_step_and_a_full_try)
{
    for (uint32_t modes : kBoth) {
        for (uint32_t held = 1000000; held <= 1400000; held += 10000) {
            Slot pi(modes);
            pi.model.stopStores = held;
            pi.model.endless = [](int command, uint32_t mhz) { return command == 25 && mhz > 250; };
            CHECK(pi.one(true, 5, 8) && pi.host.card().mode == Mode::defaultSpeed && pi.longestRequest < 20 * kSecond);
            SOUND(pi);
        }
    }
}

/// The DMA comes at the last moment, while the host is being reset and the time of the system is over: the memory is still there. And no write is taken back too early.
TEST(memory_until_the_host_has_stopped)
{
    for (bool write : { false, true }) {
        for (uint64_t late = 0; late < 60000; late += 3000) {
            Slot pi;
            pi.model.resetTakes = 50000;
            pi.host.hardware.at = 0;
            pi.fill(1);
            pi.host.endBy(pi.host.hardware.now() + 1000000);
            pi.model.dataAfter = 1000000 + late;
            Request request { .block = 5, .count = 50, .write = write };
            CHECK(!pi.run(request) || pi.holds(0, 5, 50));
            const auto stored = pi.model.written;
            const auto memory = pi.model.caller.cpu;
            pi.model.advance(kSecond);
            CHECK(pi.model.written == stored && pi.model.caller.cpu == memory && !pi.model.mappedTo && pi.loss() == Loss::none);
            SOUND(pi);
        }
    }
}

/// The host never says that it has stopped, and would still move the data later: they do not come. What it had already taken comes before the memory goes back. The card is left
/// at 3.3 V, with its power and without a clock, and our own buffer is kept.
TEST(a_host_that_never_stops)
{
    for (uint32_t modes : kBoth) {
        for (bool write : { false, true }) {
            for (bool direct : { true, false }) {
                for (uint64_t later : { 1000ull, 200000ull, 230000ull, 5000000ull }) {
                    Slot pi(modes);
                    pi.host.hardware.mapping = direct ? Hardware::good : Hardware::cannot;
                    pi.host.hardware.at = 0;
                    pi.fill(1);
                    pi.model.dataAfter = 4000000 + later;
                    pi.model.takenAlready = 40000;
                    pi.model.resets = false;
                    const uint64_t before = pi.model.now;
                    Request request { .block = 5, .count = 50, .write = write };
                    CHECK(!pi.run(request) && pi.model.now - before < 5 * kSecond && pi.loss() == Loss::hostHangs && pi.host.keepsBuffer() && pi.model.mappedTo == 0);
                    const auto stored = pi.model.written;
                    const auto memory = pi.model.caller.cpu;
                    pi.model.trace.clear();
                    pi.model.advance(20 * kSecond);
                    CHECK(pi.model.written == stored && pi.model.caller.cpu == memory && (pi.model.readPins() & 0x18) == 0x10 && !(pi.model.read(0x2c) & 5));
                    CHECK(!pi.host.leave() && !pi.one(true, 5, 5) && pi.host.keepsBuffer());
                    pi.host.check();
                    CHECK(pi.host.identify() == Found::hostDoesNotReset && pi.model.trace.empty());      // it is left alone
                    pi.model.resets = true;
                    CHECK(nextSystemFinds(pi.model));
                    SOUND(pi);
                }
            }
        }
    }
}

/// Only at the very end, or amid a question, the host does not come out of its reset. Nothing was under way: the card keeps its power, and the next system finds it at 3.3 V.
TEST(hangs_when_nothing_is_under_way)
{
    for (uint32_t modes : kBoth) {
        for (int which = 0; which < 3; which++) {           // the first reset of leave(), the last one, or one in between two requests
            Slot pi(modes);
            CHECK(pi.one(true, 5, 50));
            int resets = 0;
            if (which < 2) { pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) { if (offset == 0x30 && resets++ == which) { pi.model.resets = false; } return v; }; }
            else { pi.model.resets = false; pi.model.faults = { { Fault::silent, 13, kOften } }; pi.host.check(); CHECK(pi.loss() == Loss::hostHangs && pi.model.cuts == 1); }
            if (which == 2) { pi.model.advance(3 * kSecond); }
            const unsigned cuts = pi.model.cuts;
            CHECK(!pi.host.leave() && pi.loss() == Loss::hostHangs && !pi.host.keepsBuffer());
            CHECK((pi.model.readPins() & 0x18) == 0x10 && !(pi.model.read(0x2c) & 4) && pi.model.cuts == cuts + (modes == kAllModes));
            pi.host.hardware.seen = nullptr;
            pi.model.resets = true;
            pi.model.faults.clear();
            CHECK(nextSystemFinds(pi.model));
            SOUND(pi);
        }
    }
}

/// The thread is held up for longer than the limit just after it looked: it looks again before it calls the host dead.
TEST(held_up_during_a_reset)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        pi.model.faults = { { Fault::dataCRC, 18 } };
        int held = 0;
        pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) { if (offset == 0x2c && v >> 24 & 7 && !held) { held = 1; pi.model.advance(300000); } return v; };
        CHECK(pi.one(false, 5, 50) && held && pi.loss() == Loss::none);
        pi.host.forget();
        held = 0;
        CHECK(pi.one(false, 5, 50) && held && pi.loss() == Loss::none);
        SOUND(pi);
    }
}

/// After a sleep the host has lost everything, also what is not among the standard's registers. And what leave() puts back is what the very first start found.
TEST(all_of_the_host_after_a_sleep)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        for (int i = 0; i < 3; i++) {
            pi.model.loseHost();
            pi.host.forget();
            CHECK(pi.one(true, 5, 1500) && pi.host.card().mode == (modes == kAllModes ? Mode::SDR104 : Mode::highSpeed));
        }
        CHECK(pi.start() && pi.one(false, 5, 5));
        CHECK(pi.host.leave() && pi.model.maximum50() == 1 && nextSystemFinds(pi.model));
        SOUND(pi);
    }
}

/// Silent before the sleep and for some time after it: only the time after it counts, and it is asked before anything is said of it.
TEST(silent_across_a_sleep)
{
    for (uint64_t after : { 0, 8, 11 }) {
        Slot pi;
        pi.host.hardware.at = 0;
        pi.model.silentFrom = pi.model.now;
        pi.model.silentUntil = pi.model.now + (100 + after) * kSecond;
        Request request { .block = 5, .count = 5 };
        CHECK(!pi.piece(request));
        pi.model.advance(100 * kSecond - (pi.model.now - pi.model.silentFrom));
        pi.model.loseHost();
        pi.host.forget();
        CHECK(pi.run(request) == (after < 10) && (pi.loss() == Loss::none) == (after < 10));
        SOUND(pi);
    }
}

/// Another card, or the same with other contents: nothing is written to it, and nothing read from it is given to macOS.
TEST(another_card_or_other_contents)
{
    for (uint32_t modes : kBoth) {
        for (bool detects : { false, true }) {
            for (const char *kinds : { "r", "w", "rw" }) {
                for (uint64_t after : { 0ull, 13ull, 55ull, 100ull, 700ull }) {
                    for (uint64_t out : { 1ull, 300000ull, 2000000ull, 7000000ull, 12000000ull }) {
                        for (bool same : { false, true }) {
                            if (same && out < 10 * kSecond && !detects) { continue; }           // nobody can see that; accepted
                            Slot pi(modes);
                            pi.model.detects = detects;
                            CHECK(pi.one(true, 77, 7));
                            const auto stored = pi.model.written;
                            const uint64_t from = pi.model.now + after, until = from + out;
                            std::map<uint64_t, SDModel::Block> atPull;
                            pi.host.hardware.seen = [&](uint32_t, uint32_t v) {
                                if (pi.model.present && pi.model.medium == 0 && pi.model.now >= from) { atPull = pi.model.written; pi.model.pull(); }
                                if (!pi.model.present && pi.model.now >= until) { pi.model.put(same ? 0x3456 : 0x9999, 1); }
                                return v;
                            };
                            pi.good = pi.bad = 0;
                            for (int i = 0; i < 100; i++) {
                                const bool before = pi.model.now < from;
                                const bool ok = pi.one(kinds[size_t(i) % strlen(kinds)] == 'w', 1000 + uint64_t(i) * 10, i < 3 ? 1500 : 8);
                                CHECK(!ok || before);
                            }
                            CHECK(pi.loss() == (detects ? Loss::wasOut : same || out > 10 * kSecond ? Loss::silent : Loss::otherCard));
                            if (pi.model.medium == 1) { CHECK(pi.model.written.empty() && pi.model.shelf[0] == atPull); }
                            pi.model.advance(20 * kSecond);
                            CHECK(!pi.one(true, 5, 5) && !pi.one(false, 5, 5) && (pi.model.medium == 0 || pi.model.written.empty()));
                            SOUND(pi);
                        }
                    }
                }
            }
        }
    }
}

/// Changed for the same card with other contents while the card is being brought back, or while the host hangs and has to be reset as a whole: the switch has seen it.
TEST(changed_while_it_is_brought_back)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        bool done = false;
        pi.model.silentFrom = pi.model.now;
        pi.model.silentUntil = pi.model.now + 3 * kSecond;
        pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) {
            if (!done && pi.model.cuts > 1 && pi.host.hardware.last == 0 && offset == 0x30 && !pi.model.silentNow()) { done = true; pi.model.pull(); pi.model.put(0x3456, 1); }
            return v;
        };
        CHECK(!pi.one(true, 5, 5) && done && pi.loss() == Loss::wasOut && pi.model.written.empty());
        SOUND(pi);

        Slot hung(modes);
        hung.model.pull();
        hung.model.put(0x3456, 1);
        bool hangs = true;
        hung.host.hardware.seen = [&](uint32_t offset, uint32_t v) {
            if (offset == 0x2c && hangs) { v = v & 1u << 24 ? v : v | 6u << 24; if (hung.model.read(0x34) == 0) { hangs = false; return hung.model.read(0x2c); } }
            return v;
        };
        CHECK(!hung.one(true, 5, 5) && !hangs && hung.loss() == Loss::wasOut && hung.model.written.empty());
        SOUND(hung);
    }
}

/// The switch in the slot is broken or not connected: it says nonsense. A card that answers was not out.
TEST(a_card_detect_that_lies)
{
    for (int lie = 0; lie < 3; lie++) {
        Slot pi;
        bool lies = lie == 0;
        pi.host.hardware.seen = [&](uint32_t offset, uint32_t v) { return !lies ? v : offset == 0x24 ? v & ~0x50000u : offset == 0x30 && lie == 2 ? v | 0x80 : v; };
        if (lie == 0) { CHECK(pi.start()); }            // it never saw the card
        lies = true;
        pi.model.faults = { { Fault::dataCRC, 18, 3 }, { Fault::noAnswer, 13, 3 } };
        CHECK(pi.one(false, 5, 5) && pi.one(true, 5, 5) && pi.loss() == Loss::none);
        if (lie == 0) {
            pi.model.silentFrom = pi.model.now;
            pi.model.silentUntil = pi.model.now + 3 * kSecond;
            CHECK(pi.one(true, 5, 5) && pi.loss() == Loss::none);
        }
        SOUND(pi);
    }
    // It was shaken: the switch opened for a moment, and the card has kept its address
    Slot pi;
    pi.model.advance(1000);
    pi.host.hardware.seen = [n = 0](uint32_t offset, uint32_t v) mutable { return offset == 0x30 && n++ < 200 ? v | 0x80 : v; };
    pi.model.silentFrom = pi.model.now;
    pi.model.silentUntil = pi.model.now + 1000;
    CHECK(pi.one(false, 5, 5) || pi.loss() == Loss::wasOut);
    SOUND(pi);
}

// MARK: A card that takes no more writes

TEST(worn_out)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        CHECK(pi.one(true, 5, 5));
        pi.model.wornOut = true;
        const uint64_t before = pi.model.now;
        CHECK(!pi.one(true, 5, 5) && !pi.host.takesNoWrites() && pi.sent(25) == 5);     // one failed write is not enough
        pi.model.wornOut = false;
        CHECK(pi.one(true, 5, 5));
        pi.model.wornOut = true;
        CHECK(!pi.one(true, 5, 5) && pi.one(false, 5, 5) && !pi.host.takesNoWrites());
        CHECK(!pi.one(true, 5, 5) && pi.host.takesNoWrites() && pi.sent(25) == 11);
        CHECK(pi.model.now - before < 5 * kSecond);
        pi.queue(100, "wr");
        CHECK(pi.sent(25) == 11 && pi.loss() == Loss::none && pi.good == 53 && pi.host.writable().count == 0);
        pi.host.allowWrites({ 0, 1000 });
        CHECK(!pi.one(true, 5, 5) && pi.sent(25) == 11);
        SOUND(pi);
    }
    // One that says so from the start
    Slot pi;
    pi.model.saysProtected = true;
    CHECK(pi.start() && pi.host.card().writeProtected && pi.host.takesNoWrites() && pi.host.writable().count == 0);
    CHECK(!pi.one(true, 5, 5) && pi.sent(25) == 0 && pi.one(false, 5, 5));
    pi.model.saysProtected = false;
    CHECK(pi.start() && !pi.host.takesNoWrites() && pi.one(true, 5, 5));
    SOUND(pi);
}

/// What the kernel could not copy is not written, and what it could not give back is not taken for read.
TEST(copies_that_fail)
{
    for (bool write : { false, true }) {
        Slot pi;
        pi.host.hardware.mapping = Hardware::cannot;
        pi.host.hardware.copyFails = true;
        CHECK(!pi.one(write, 5, 5) && pi.sent(25) == 0 && pi.model.written.empty() && pi.results.back() == Status::error == write);
        pi.host.hardware.copyFails = false;
        CHECK(pi.one(write, 5, 5));
        SOUND(pi);
    }
    Slot pi;
    pi.host.hardware.unmapFails = true;
    CHECK(pi.one(false, 5, 5) && pi.ways == std::vector<bool>({ true, true, false }));
    CHECK(pi.one(true, 5, 5) && pi.sent(25) == 1);
    SOUND(pi);
}

// MARK: The end

/// The next system only speaks at 3.3 V and does not touch the card's power: does the card answer it?
static bool nextSystemFinds(SDModel &model)
{
    if (model.low() || (model.readPins() & 0x18) != 0x10) { return false; }
    model.write(0x2c, (model.read(0x2c) & 0xffffff) | 1u << 24); model.advance(1000);
    model.write(0x28, 0xf00); model.write(0x3c, 0); model.write(0x34, 0x7ff8003);
    model.write(0x2c, 250 << 8 | 1); model.advance(1000);
    model.write(0x2c, 250 << 8 | 5); model.advance(5000);
    auto command = [&](uint32_t what, uint32_t argument) { model.write(0x30, ~0u); model.write(0x08, argument); model.write(0x0c, what); model.advance(100); return model.read(0x30) == 1; };
    command(0, 0);
    if (!command(8u << 24 | 0x1a << 16, 0x1aa) || (model.read(0x10) & 0xfff) != 0x1aa) { return false; }
    for (int i = 0; i < 20; i++) {
        if (!command(55u << 24 | 0x1a << 16, 0) || !command(41u << 24 | 2 << 16, 1u << 30 | 3u << 20)) { return false; }
        if (model.read(0x10) >> 31) { return true; }
        model.advance(10000);
    }
    return false;
}

/// At every step of a write, in whichever mode, with a card that is well, silent, or busy: within 3 s it is over and the card is left.
TEST(the_end_at_every_step)
{
    for (uint32_t modes : kBoth) {
        for (int state = 0; state < 6; state++) {
            for (uint64_t after = 0; after < 900; after += state ? 97 : 7) {
                Slot pi(modes);
                SDModel &model = pi.model;
                const uint64_t end = model.now + after;
                if (state == 1) { model.storesFor = 1800000; }
                if (state == 2) { model.storesFor = 1900000; model.hostSeesStoring = true; }
                if (state == 3) { model.storesFor = 30 * kSecond; }
                if (state == 4) { model.silentFrom = end; }
                if (state == 5) { model.neverEnds = 25; }
                pi.host.endBy(end + 2050000 + 60000000);        // known in advance here; that the driver's wait hears of it when it comes is tested with sd-card
                pi.fill(1);
                pi.host.hardware.at = 0;
                Request request { .block = 100, .count = 1000, .write = true };
                const bool ok = pi.run(request);
                CHECK(ok == (state < 3 || (state == 4 && after > 350)));
                CHECK(model.now < end + 2300000 && (!ok || pi.holds(0, 100, 1000)));
                if (model.now < end) { model.advance(end - model.now); }
                const unsigned cuts = model.cuts;
                const bool left = pi.host.leave();
                CHECK(model.now < end + 3 * kSecond && left == (state < 3 || state == 5));
                const bool silent = state == 4 && !left;    // 2 s after the last thing of the write its power may go as well
                CHECK(silent || model.cuts == cuts + (left && modes == kAllModes));         // only at 1.8 V, and only if it is done
                CHECK(!silent || (model.readPins() & 0x18) == 0x10);
                CHECK(pi.host.left().low == (state == 3 && modes == kAllModes) && pi.host.left().mayStore == (state == 3));
                model.silentFrom = ~0ull;
                CHECK(left || silent ? nextSystemFinds(model) : modes == kSlowModes || !nextSystemFinds(model));
                if (left) { CHECK(model.maximum50() == 1); }
                const auto stored = model.written;
                Request late { .block = 5, .count = 5, .write = true };
                CHECK(pi.host.begin(late) == Status::refused && pi.host.end(late, Status::refused) && model.written == stored);
                pi.host.check();
                CHECK(pi.host.leave() == left);                                  // a second time does nothing
                SOUND(pi);
            }
        }
    }
}

/// A panic or a pulled plug, amid a write that the card then stores: the next start finds it.
TEST(an_end_without_notice)
{
    for (uint32_t modes : kBoth) {
        for (uint64_t after = 0; after < 700; after += 11) {
            for (uint64_t stores : { 0ull, 50000ull }) {
                Slot pi(modes);
                pi.model.storesFor = stores;
                pi.host.hardware.at = 0;
                Request request { .block = 100, .count = 1000, .write = true };
                struct Plug {};
                const uint64_t end = pi.model.now + after;
                pi.host.hardware.seen = [&](uint32_t, uint32_t v) { if (pi.model.now >= end) { throw Plug(); } return v; };
                try { pi.run(request); } catch (Plug) {}
                pi.model.mappedFrom = pi.model.mappedTo = 0;
                pi.host.~Host<Hardware>();
                new (&pi.host) Host<Hardware>;
                pi.host.hardware.model = &pi.model;
                pi.host.allowModes(modes);
                pi.model.foreign = true;
                pi.model.lastWriteThing = 0;            // the new system does not know of it; that the card may still store counts all the same
                const uint64_t before = pi.model.now;
                CHECK(pi.host.identify() == Found::card && pi.model.now - before < 5 * kSecond && pi.read(5, 50) && pi.holds(0, 5, 50));
                SOUND(pi);
            }
        }
    }
}

/// The machine slept all the same: the card has lost its power, or not, or it is another one.
TEST(after_a_sleep)
{
    for (uint32_t modes : kBoth) {
        for (int what = 0; what < 3; what++) {
            Slot pi(modes);
            CHECK(pi.one(true, 5, 5));
            pi.model.advance(100 * kSecond);
            if (what == 1) { pi.model.put(); pi.model.detects = false; }
            if (what == 2) { pi.model.put(0x7777, 1); }
            const unsigned cuts = pi.model.cuts;
            pi.host.forget();
            if (what == 0) { CHECK(pi.one(false, 5, 5) && pi.model.cuts == cuts + 1); }        // nobody knows at which voltage the lines were
            CHECK(pi.one(true, 5, 1500) == (what < 2) && pi.one(false, 5, 5) == (what < 2));
            if (what == 2) { CHECK(pi.model.written.empty() && pi.loss() != Loss::none); }
            SOUND(pi);
        }
    }
}

/// The machine sleeps for `time`, as the driver has it: nothing is under way.
template <class During> static Status slept(Slot &pi, uint64_t time, During during)
{
    const uint64_t before = pi.model.now;
    pi.host.sleepBy(pi.host.hardware.now() + 4 * kSecond);
    CHECK(!pi.host.rests() && pi.host.owes());
    during();
    pi.model.advance(time);
    pi.host.awake(pi.model.now - before);
    return pi.host.ask();
}
static Status slept(Slot &pi, uint64_t time = 1000 * kSecond) { return slept(pi, time, [] {}); }

/// All is well: one question, nothing written to the host beside it, no cut of the power, the same mode, and the next request goes on at once. In every mode.
TEST(one_question_after_a_sleep)
{
    for (uint32_t modes : { only(Mode::defaultSpeed), kSlowModes, only(Mode::SDR25), only(Mode::DDR50), only(Mode::SDR50), kAllModes }) {
        Slot pi(modes);
        pi.model.tunedFor = 16 * kSecond;
        CHECK(pi.one(true, 5, 100));
        const Mode mode = pi.host.card().mode;
        const unsigned cuts = pi.model.cuts;
        for (int i = 0; i < 20; i++) {
            pi.model.commands.clear();
            pi.model.trace.clear();
            CHECK(slept(pi) == Status::ok && pi.loss() == Loss::none && !pi.host.owes());
            CHECK(pi.model.commands.size() == 1 && pi.sent(13) == 1);
            CHECK(std::count_if(pi.model.trace.begin(), pi.model.trace.end(), [](auto &e) { return e.kind == 'p' || (e.kind == 'w' && e.a != 0x08 && e.a != 0x0c && e.a != 0x30); }) == 0);
            if (i % 4 == 0) { CHECK(pi.one(i % 8 != 0, 5, 100)); }
        }
        CHECK(pi.model.cuts == cuts && pi.host.card().mode == mode && pi.host.stepsDown() == 0 && pi.bad == 0);
        SOUND(pi);
    }
}

/// Each register that says whether the host is as it was left, by itself; and the card would answer. The bit for the card's power and the clock the host may take back: that says nothing.
TEST(the_host_is_not_as_it_was_left)
{
    for (uint32_t modes : kBoth) {
        struct { uint32_t offset, bits; bool same; } cases[] = { { 0x28, 2, false }, { 0x28, 0x10, false }, { 0x28, 0xe00, false }, { 0x2c, 0x40, false }, { 0x2c, 0x20000, false }, { 0x34, 2, false },
            { 0x3c, 1u << 19, false }, { 0x3c, 1u << 16, false }, { 0x444, 1, false }, { 0x5ac, 1, false }, { 0x28, 0x100, true }, { 0x2c, 4, true }, { 0x2c, 1, true }, { 0, 0, true } };
        for (auto &c : cases) {
            Slot pi(modes);
            CHECK(pi.one(true, 5, 5));
            const unsigned cuts = pi.model.cuts;
            const Status result = slept(pi, kSecond, [&] { pi.host.hardware.seen = [&](uint32_t offset, uint32_t value) { return offset == c.offset && c.bits && pi.host.owes() ? value ^ c.bits : value; }; pi.model.commands.clear(); });
            CHECK(c.same ? result == Status::ok && pi.loss() == Loss::none : result == Status::refused && pi.loss() == Loss::powerGone && pi.sent(13) == 0);
            CHECK(pi.model.cuts == cuts && pi.one(true, 5, 5) == c.same && pi.one(false, 5, 5) == c.same);
            SOUND(pi);
        }
        for (uint32_t pin : { 0x10u, 8u }) {                // the slot's power, and the voltage of its lines
            if (pin == 8 && modes == kAllModes) { continue; }
            Slot pi(modes);
            CHECK(slept(pi, kSecond, [&] { pi.model.writePins(pi.model.readPins() ^ pin); }) == Status::refused && pi.loss() == Loss::powerGone);
        }
    }
}

/// A bit of a register that reads 0, or 1, whatever was written to it, for each bit that is compared: that is how the host was left, and no sign that it had no power. One that had none is
/// still known.
TEST(bits_that_always_read_the_same)
{
    const std::pair<uint32_t, uint32_t> compared[] = { { 0x28, 0xfeff }, { 0x2c, 0xffff8 }, { 0x34, ~0u }, { 0x3c, 1u << 19 | 7 << 16 }, { 0x444, 3 }, { 0x5ac, 1u << 31 | 1 } };
    unsigned tried = 0;
    for (uint32_t modes : { kSlowModes, only(Mode::DDR50) | kSlowModes, kAllModes }) for (auto [offset, bits] : compared) for (uint32_t bit = 0; bit < 32; bit++) for (bool high : { false, true }) {
        if (!(bits >> bit & 1)) { continue; }
        Slot pi(only(Mode::defaultSpeed));
        pi.model.wiredAt = offset;
        pi.model.wiredBits = 1u << bit;
        pi.model.wiredHigh = high;
        pi.host.allowModes(modes);
        CHECK(pi.start() && pi.one(true, 5, 100));
        const unsigned cuts = pi.model.cuts;
        for (int i = 0; i < 10; i++) { CHECK(slept(pi) == Status::ok && pi.model.cuts == cuts); if (i % 3 == 0) { CHECK(pi.one(i % 2, 5, 100)); } }
        CHECK(slept(pi, kSecond, [&] { pi.model.loseHost(); }) == Status::refused && pi.loss() == Loss::powerGone);
        if (!pi.model.violations.empty()) { printf("  register %x bit %u reads %d: ", offset, bit, high); }
        SOUND(pi);
        tried++;
    }
    CHECK(tried == 3 * 2 * (15 + 17 + 32 + 4 + 2 + 2));
}

/// Before the answer nothing is begun, whoever asks for it; and the time of a request stands still, for the sleep and for the question.
TEST(nothing_before_the_answer)
{
    for (uint32_t modes : kBoth) {
        Slot pi(modes);
        pi.host.hardware.at = 0;
        Request request { .block = 5, .count = 2000, .write = true };
        CHECK(!pi.piece(request) && request.done == 1024);
        for (int i = 0; i < 20; i++) {
            pi.host.sleepBy(pi.host.hardware.now() + 4 * kSecond);
            const uint32_t tries = request.tries;
            pi.model.commands.clear();
            CHECK(!pi.piece(request) && pi.host.isPutOff() && request.tries == tries && pi.model.commands.empty());
            pi.host.rests();
            pi.model.advance(3600 * kSecond);
            pi.host.awake(3600 * kSecond, &request);
            CHECK(!pi.piece(request) && pi.host.isPutOff() && pi.model.commands.empty());       // the card has not been asked yet
            pi.model.silentFrom = pi.model.now;
            pi.model.silentUntil = pi.model.now + 9 * kSecond;
            CHECK(pi.host.ask() == Status::ok && pi.loss() == Loss::none);
        }
        CHECK(pi.sent(25) == 0 && pi.run(request) && pi.holds(0, 5, 2000));
        SOUND(pi);
    }
}

/// The sleep comes at every moment of a request, of bringing a card back and of a step down, and each time the limit is over soon: no wait goes past it by more than the resets and the cut
/// of the power that were under way, and afterwards the request ends well, or the card was without power and counts as out.
TEST(the_time_before_a_sleep_is_over_anywhere)
{
    for (uint32_t modes : { kSlowModes, only(Mode::DDR50) | kSlowModes, kAllModes }) for (int what = 0; what < 5; what++) for (uint64_t after = 0; after < 2600000; after += after < 3000 ? 97 : after < 30000 ? 1999 : 79999) {
        Slot pi(modes);
        if (what == 1) { pi.model.storesFor = 800000; }
        if (what == 2) { pi.model.silentFrom = pi.model.now; pi.model.silentUntil = pi.model.now + 2500000; }
        if (what == 3) { const uint32_t f = pi.model.function(); pi.model.damages = [&pi, f](int, uint32_t function, uint32_t mhz) { return function == f && mhz > 250 && pi.model.now > 0; }; }
        if (what == 4) { pi.model.neverEnds = 18; }
        pi.host.hardware.at = 0;
        const unsigned cuts = pi.model.cuts;
        Request request { .block = 5, .count = 700, .write = what != 4 };
        const uint64_t from = pi.model.now + after, by = from + 30000;
        // It comes while the class itself waits or reads a register.
        pi.host.hardware.seen = [&](uint32_t, uint32_t value) { if (pi.model.now >= from && !pi.host.owes() && !pi.host.goesDown()) { pi.host.sleepBy(pi.host.hardware.now() + (by > pi.model.now ? by - pi.model.now : 0)); } return value; };
        bool over = false;
        while (!over && !pi.host.goesDown()) { over = pi.piece(request); }
        CHECK(!pi.host.goesDown() || what == 4 || pi.model.now < by + 2000000);     // in a transfer that does not end it is the driver that notices
        pi.host.hardware.seen = nullptr;
        if (!pi.host.goesDown()) { continue; }
        if (!over) { CHECK(pi.host.isPutOff() || request.tries == 0 || pi.loss() == Loss::none); }
        const uint64_t slept = pi.model.now;
        pi.host.rests();
        pi.model.neverEnds = 0;
        pi.model.advance(100 * kSecond);
        pi.host.awake(pi.model.now - slept, over ? nullptr : &request);
        const Status result = pi.host.ask();
        CHECK(result == Status::ok || (result == Status::refused && pi.loss() != Loss::none));
        if (result == Status::ok) { CHECK((over || pi.run(request)) && request.done == request.count && pi.holds(0, 5, 700)); } else { CHECK(pi.loss() == Loss::outAsleep && pi.model.cuts > cuts); }
        SOUND(pi);
    }
}

// MARK: Days

/// A million requests with rare errors on the lines, tuning, steps down, and now and then a card that is silent for a while: all of them end well.
TEST(a_million_requests)
{
    Slot pi;
    pi.model.records = false;
    std::minstd_rand random(20261229);
    pi.model.tunedFor = 16 * kSecond;
    unsigned mishaps = 0, silences = 0;
    uint32_t bad = 0;
    pi.model.damages = [&](int, uint32_t function, uint32_t mhz) {
        if (function == bad && mhz > 250) { return random() % 20 == 0; }
        const bool now = random() % 2000 == 0;
        mishaps += now;
        return now;
    };
    pi.model.deafens = [&](int, uint32_t, uint32_t) { const bool now = random() % 4000 == 0; mishaps += now; return now; };
    const unsigned count = getenv("REQUESTS") ? unsigned(atoi(getenv("REQUESTS"))) : 1000000;
    std::map<uint64_t, uint8_t> last;
    unsigned wrong = 0, failed = 0;
    uint64_t longest = 0;
    for (unsigned i = 0; i < count; i++) {
        if (i == count / 3) { bad = 3; }
        if (i == count / 2) { bad = 2; }
        if (i % (count / 10) == count / 20) { pi.model.silentFrom = pi.model.now + random() % 300; pi.model.silentUntil = pi.model.silentFrom + 1 + random() % (6 * kSecond); silences++; }
        const bool write = random() % 2;
        const uint64_t block = random() % 500, blocks = 1 + random() % 4;
        auto &memory = pi.model.caller.cpu;
        if (write) { memset(&memory[0], int(i & 0xff), blocks * 512); }
        const uint64_t before = pi.model.now;
        const bool ok = write ? pi.write(block, blocks) : pi.read(block, blocks);
        longest = std::max(longest, pi.model.now - before);
        pi.results.clear(); pi.ways.clear();
        failed += !ok;
        for (uint64_t b = 0; ok && b < blocks; b++) {
            if (write) { last[block + b] = uint8_t(i); }
            else if (const auto known = last.find(block + b); known != last.end()) { for (int k = 0; k < 512; k += 73) { wrong += memory[b * 512 + size_t(k)] != known->second; } }
        }
        if (random() % 1000 == 0) { pi.model.advance(random() % (3 * kSecond)); pi.host.check(); }
    }
    printf("  %u requests: %u failed, %u wrong bytes; %u mishaps, %u silences, %u tunings, %u steps down; %llu s of the model's time, longest request %llu ms\n", count, failed, wrong, mishaps,
        silences, pi.model.tunings, pi.host.stepsDown(), (unsigned long long)(pi.model.now / kSecond), (unsigned long long)(longest / 1000));
    CHECK(failed == 0 && wrong == 0 && pi.host.stepsDown() >= 1 && mishaps > count / 20000 && pi.loss() == Loss::none && longest < 11 * kSecond);
    SOUND(pi);
}
