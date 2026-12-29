//
//  PictureFlipTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs PictureFlip.hpp on the Mac against a picture unit that exists only here: at each port that is on it reads line after line of a picture, takes a new list only when a picture begins, or up to
//  some lines before that. The two ports do not keep the same pace. The firmware's lists are as on a Pi with a D0 chip: eight words, filled up to 32, and then empty places of 32 words each. It
//  goes through a list as the real one does: from head to head until one has bit 31, shows every picture on the way, and notes the row in it. Lists that lie in port 1's way are not taken by it.
//

#import <XCTest/XCTest.h>
#include <algorithm>
#include <vector>
#include "../../BroadcomBCM2712Display/PictureFlip.hpp"

using namespace Display;

namespace {

constexpr uint64_t kFirst = 0x3f400000, kSecond = 0x1a2340000, kThird = 0x1b2340000;
constexpr uint32_t kWidth = 1920, kHeight = 1080, kRow = 7680, kLines = 1125, kFirmwares[2] = { 0x2a0, 0x160 };
constexpr uint32_t kPlaces[2] = { 0, 0x00c82400 };              // invented: port 1's rows are kept from 200 on

struct Unit {
    std::vector<uint32_t> words = std::vector<uint32_t>(0x1a000 / 4);
    uint32_t firmwares[2] = { kFirmwares[0], kFirmwares[1] };
    struct Port { uint64_t time = 0; uint32_t taken = 0, pending = 0; std::vector<uint32_t> pictures; } ports[2];
    unsigned shared = 0, mixed = 0;                     // pictures begun with a list that the other port reads, too, and with none or more than one
    unsigned crossed = 0;                               // and with rows kept where the other port keeps its own
    bool notes = true;
    uint32_t without = 0;                               // bits for the ports that have no picture
    uint32_t on, late = 0;                              // bits for the ports; lines before a picture's begin from which on it no longer takes a new list
    unsigned writes = 0, outside = 0;
    bool keeps = true, hasPointer = false;              // the second: our lists have a second group, and begin eight words earlier
    unsigned torn = 0;                                  // pointers over another picture than the one of the same list, or behind it, or off the screen
    uint64_t clock = 0;                                 // by port 0: 60 pictures a second

    explicit Unit(uint32_t on = 3, bool likeLinux = false) : on(on)
    {
        for (uint32_t p = 0; p < 2; p++) {
            words[(0x100 + 0x40 * p) / 4] = (on >> p & 1) << 31 | 0x077f0437;
            words[(0x110 + 0x40 * p) / 4] = ports[p].taken = ports[p].pending = kFirmwares[p];
            uint32_t *l = list(kFirmwares[p]);
            const PictureList of = PictureList::of(kFirst, kWidth, kHeight, kRow, PictureList::kXRGB8);
            memcpy(l, of.words, sizeof(of.words));
            if (!likeLinux) {
                l[0] = 0x600cc007;
                for (uint32_t i = 8; i < 64; i++) {
                    l[i] = 0xb0b0b0b0;
                }
                l[32] = 0x20000000;
            }
            l[4] = 0x80000382;                          // the unit's notes
            l[2] = 0xfff0 - p;                          // so that each port must get its own list
            l[5] |= kPlaces[p];
        }
        if (!likeLinux) {
            empty(0x180, 0x280);
            empty(0x2c0, 0x2e0);
        } else {
            memset(list(0x1a0), 0x5e, 4 * 0xf0);
        }
        ports[1].time = 400;
        for (uint32_t p = 0; p < 2; p++) {
            begin(p);
        }
    }
    /// As the firmware leaves a port without a monitor: on, at 640 x 480, with a list that ends with its first word
    void leaveEmpty(uint32_t p)
    {
        words[(0x100 + 0x40 * p) / 4] = 0x827f01df;
        words[(0x110 + 0x40 * p) / 4] = firmwares[p] = ports[p].taken = ports[p].pending = 0;
        list(0)[0] = 0x80000000;
        without |= 1u << p;
        begin(p);
    }
    /// Empty places from one word to another, where the list ends
    void empty(uint32_t from, uint32_t to)
    {
        for (; from < to; from += 32) {
            list(from)[0] = 0x20000000;
        }
        list(to)[0] = 0x80000000;
    }
    void begin(uint32_t p)
    {
        Port &port = ports[p];
        port.pictures.clear();
        uint32_t at = port.taken;
        for (unsigned i = 0; (on >> p & 1) != 0 && at < 0x5800 && i < 100 && list(at)[0] >> 31 == 0; i++) {
            if ((list(at)[0] >> 30 & 1) != 0) {
                port.pictures.push_back(at);
            }
            at += list(at)[0] >> 24 & 0x3f;
        }
        const auto isPointer = [this](uint32_t one) { return (list(one)[2] >> 29 & 1) != 0; };
        mixed += ((on & ~without) >> p & 1) != 0 && port.pictures.size() != 1 && !(hasPointer && port.pictures.size() == 2 && !isPointer(port.pictures[0]) && isPointer(port.pictures[1]));
        if (port.pictures.size() == 2) {
            const uint32_t *pointer = list(port.pictures[1]);
            torn += (pointer[1] & 0xffff) + (pointer[3] & 0xffff) >= kWidth || (pointer[1] >> 16) + (pointer[3] >> 16) >= kHeight || meet(list(port.pictures[0]), pointer);
        }
        for (uint32_t mine : port.pictures) {
            for (uint32_t theirs : ports[1 - p].pictures) {
                crossed += (hasPointer || (port.pictures.size() == 1 && ports[1 - p].pictures.size() == 1)) && meet(list(mine), list(theirs));
            }
        }
        for (uint32_t one : port.pictures) {
            shared += static_cast<unsigned>(std::count(ports[1 - p].pictures.begin(), ports[1 - p].pictures.end(), one));
        }
    }
    uint32_t *list(uint32_t at) { return &words[(0x4000 + 4 * at) / 4]; }
    /// Whether two lists keep their rows at one place: the same number, or from the start on, in units of 128 bytes, a row and one more
    static bool meet(const uint32_t *a, const uint32_t *b)
    {
        const auto units = [](const uint32_t *l) { return (4 * ((l[3] & 0x1fff) + 1) + 127) / 128 + 1; };
        const uint32_t x = a[5] >> 16, y = b[5] >> 16;
        return ((a[5] ^ b[5]) & 0xff00) == 0 || (x < y + units(b) && y < x + units(a));
    }

    void pass(uint64_t lines)
    {
        clock += lines * 1'000'000 / (60 * kLines);
        for (; lines > 0; lines--) {
            for (uint32_t p = 0; p < 2; p++) {
                Port &port = ports[p];
                port.time += p == 1 && lines % 100 == 0 ? 2 : 1;                // port 1 is a little faster
                const uint64_t line = port.time % kLines;
                if (line == (late == 0 ? 0 : kLines - late) || (p == 1 && line == (late == 0 ? 1 : (kLines - late + 1) % kLines))) {
                    port.pending = words[(0x110 + 0x40 * p) / 4];
                }
                if (line <= 1 && (line == 0 || port.taken != port.pending)) {
                    port.taken = port.pending;
                    begin(p);
                }
                for (uint32_t one : port.pictures) {
                    if (notes && line < kHeight) {
                        list(one)[4] = 0x80000000 | static_cast<uint32_t>(line + 8 < kHeight ? line + 8 : kHeight);
                    }
                }
            }
        }
    }
    bool shows(uint64_t address)
    {
        for (uint32_t p = 0; p < 2; p++) {
            if ((on >> p & 1) != 0 && address == shown(p)) {
                return true;
            }
        }
        return false;
    }
    uint64_t shown(uint32_t p) { const uint32_t *l = list(ports[p].taken); return static_cast<uint64_t>(l[5] & 0xff) << 32 | l[6]; }

    /// A word of the list memory that is there for certain: one of a list of the firmware's, which the unit reads itself, or one of our place. On the real one the bus ends the kernel at others
    bool isThere(uint32_t offset, bool isWritten) const
    {
        const uint32_t at = (offset - 0x4000) / 4;
        bool isTheirs = false;
        for (uint32_t begin : firmwares) {
            isTheirs = isTheirs || (at >= begin && at <= begin + (words[0x1000 + begin] >> 24 & 0x3f));
        }
        return (isTheirs && !isWritten) || (at >= 0x1a0 && at < 0x290 && (!isWritten || (at % 32 >= (hasPointer ? 8 : 16) && at % 32 < (hasPointer ? 27 : 26) && at < 0x260)));
    }

    uint32_t read(uint32_t offset)
    {
        if (offset >= 0x4000 ? !isThere(offset, false) : offset != 0x100 && offset != 0x110 && offset != 0x118 && offset != 0x140 && offset != 0x150 && offset != 0x158) {
            outside++;
            return 0xdeadbeef;
        }
        for (uint32_t p = 0; p < 2; p++) {
            if (offset == 0x118 + 0x40 * p) {
                const uint64_t line = ports[p].time % kLines;
                return 0x8a4000 | ((on >> p & 1) == 0 ? 0 : static_cast<uint32_t>(line < kHeight ? line : kHeight));
            }
        }
        return words[offset / 4];
    }
    void write(uint32_t offset, uint32_t value)
    {
        writes++;
        const bool ours = offset >= 0x4000 && isThere(offset, true);
        outside += !ours && !((on & 1) != 0 && offset == 0x110) && !((on & 2) != 0 && offset == 0x150);
        if (offset < 0x4000 || keeps) {
            words[offset / 4] = value;
        }
    }
    uint64_t held = 0;                                  // lines that pass at the next barrier: whoever asks was held up there
    void barrier()
    {
        const uint64_t lines = held;
        held = 0;
        pass(lines);
    }
    uint64_t microseconds() const { return clock; }
};
using Flip = PictureFlip<Unit>;

/// All of the list memory but our place
std::vector<uint32_t> firmwaresWords(Unit &unit)
{
    std::vector<uint32_t> all(unit.words.begin() + 0x1000, unit.words.end());
    all.erase(all.begin() + 0x1a0, all.begin() + 0x290);
    all[0x164] = all[0x2a4 - 0xf0] = 0;                 // the unit's notes in them
    return all;
}

Flip::Refusal adopt(Unit &unit) { return Flip(unit).adopt(kFirst, kSecond, kWidth, kHeight, kRow); }

} // namespace

@interface PictureFlipTests : XCTestCase
@end

@implementation PictureFlipTests

- (void)testNobodyDrawsInThePictureThatIsRead
{
    for (uint32_t on : { 1u, 2u, 3u }) {
        for (uint32_t late : { 0u, 1u, 20u, 44u }) {
            for (uint64_t begin = 0; begin < kLines; begin += 7) {         // the first flip at every place of a picture
                Unit unit(on, late == 20);
                unit.late = late;
                unit.pass(begin);
                Flip flip(unit);
                XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow) == Flip::Refusal::none);
                XCTAssertEqual(flip.ports(), on);
                XCTAssertFalse(unit.shows(kSecond));
                uint64_t slowest = 0;
                for (uint32_t n = 1; n < 9; n++) {
                    flip.show(n & 1);
                    uint64_t took = 0;
                    for (; !flip.isShown(); took += 60) {
                        unit.pass(60);                                      // about a millisecond
                    }
                    slowest = slowest > took ? slowest : took;
                    if (unit.shows((n & 1) != 0 ? kFirst : kSecond) || unit.shared != 0 || unit.mixed != 0 || unit.crossed != 0) {
                        XCTFail(@"ports %u, late %u, begin %llu, flip %u", on, late, begin, n);
                        return;
                    }
                    unit.pass(137 * n % 900);                               // drawing
                }
                XCTAssertLessThan(slowest, 2 * kLines + 120);
                XCTAssertEqual(unit.outside, 0u);
            }
        }
    }
}

- (void)testOurListsAreTheFirmwaresWithAnotherAddress
{
    Unit unit;
    XCTAssertTrue(adopt(unit) == Flip::Refusal::none);
    for (uint32_t p = 0; p < 2; p++) {
        for (uint32_t n = 0; n < 2; n++) {
            const uint32_t *ours = unit.list(Flip::ours(p, n)), *theirs = unit.list(kFirmwares[p]);
            const uint64_t address = n == 0 ? kFirst : kSecond;
            const uint32_t expected[] = { 0x490cc007, theirs[1], theirs[2], theirs[3], 0xc0c0c0c0, kPlaces[p] | static_cast<uint32_t>(address >> 32), static_cast<uint32_t>(address), theirs[7], 0x80000000, 0x80000000 };
            for (uint32_t i = 0; i < 10; i++) {
                XCTAssertEqual(ours[i], expected[i], @"port %u, list %u, word %u", p, n, i);
            }
        }
    }
}

/// Whatever way the firmware's lists go, nothing of ours is where one passes, or nothing is changed at all
- (void)testNoListRunsThroughOurs
{
    for (uint32_t end = 0x180; end <= 0x280; end += 0x20) {             // where port 1's list ends
        Unit unit;
        unit.empty(0x180, end);
        Flip flip(unit);
        XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none, @"end 0x%x", end);
        XCTAssertEqual(flip.end(1), end);
        XCTAssertEqual(flip.end(0), 0x2e0u, @"not read there");
        bool isNoted = false;
        XCTAssertTrue(flip.prove(isNoted, [&] { unit.pass(67); }) == Flip::Refusal::none);
        XCTAssertTrue(isNoted);
        for (uint32_t n = 1; n < 12; n++) {
            flip.show(n % 3);
            unit.pass(1700);
        }
        XCTAssertEqual(unit.shared + unit.mixed + unit.crossed + unit.outside, 0u, @"end 0x%x", end);
        XCTAssertGreaterThan(flip.apart(), 0u);
        XCTAssertLessThan(flip.apart(), 16u);
    }
    for (uint32_t p = 0; p < 2; p++) {
        for (uint32_t ports : { 1u, 3u }) {                             // also at a port that is nobody's concern
            const struct { Flip::Refusal why; uint32_t head; } kCases[] = {
                { Flip::Refusal::runsThrough, 0x10000000 },             // 16 words on: the first of ours
                { Flip::Refusal::runsThrough, 0x19000000 },             // its last word
                { Flip::Refusal::runsThrough, 0x0f000000 | 1u << 30 },  // unknown to us what a picture of 15 words is, and from 0x1a0 on it ends right before ours: see below
                { Flip::Refusal::endless, 0x00000000 },
            };
            for (const auto &c : kCases) {
                Unit unit(2);
                unit.list(0x1a0)[0] = c.head;
                unit.list(0x1af)[0] = 0x01000000;                       // one word on
                Flip flip(unit);
                const Flip::Refusal why = flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, ports);
                XCTAssertTrue(why == (ports == 3 && c.head >> 30 == 1 ? Flip::Refusal::notOnePicture : c.why), @"0x%x: %s", c.head, Flip::text(why));
                XCTAssertEqual(unit.writes + unit.outside, 0u);
            }
        }
    }
    Unit alone;                                                         // each screen with lists of its own, and the other port's way is looked at
    alone.list(0x1c0)[0] = 0x10000000;
    Flip flip(alone);
    XCTAssertTrue(flip.adoptAlone(0, { kFirst, kSecond, kThird }, kRow) == Flip::Refusal::runsThrough);
    XCTAssertEqual(alone.writes, 0u);
    Unit across;                                                        // a picture of theirs that is nobody's concern, and lies across ours
    across.words[0x150 / 4] = across.firmwares[1] = 0x1a4;
    across.list(0x1a4)[5] = kPlaces[1];
    across.list(0x1a4)[0] = 0x600cc007;                                 // the next head is between two of ours
    XCTAssertTrue(Flip(across).adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::runsThrough);
    XCTAssertEqual(across.writes, 0u);
    Unit behind;                                                        // a second picture behind empty places
    behind.list(0x1c0)[0] = 0x4e0cc007;
    XCTAssertTrue(adopt(behind) == Flip::Refusal::notOnePicture);
    XCTAssertEqual(behind.writes, 0u);
}

/// What we do not know of lists, the unit's own notes tell
- (void)testSomebodyElseReadsOurs
{
    for (uint32_t p = 0; p < 2; p++) {
        for (uint32_t n = 0; n < 3; n++) {
            Unit unit;
            Flip flip(unit);
            XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
            bool isNoted = false;
            unsigned milliseconds = 0;
            XCTAssertTrue(flip.prove(isNoted, [&] {
                unit.pass(67);
                if (++milliseconds == 49) {
                    unit.list(Flip::ours(p, n))[4] = 0x80000001;
                }
            }) == Flip::Refusal::isRead);
            XCTAssertTrue(isNoted);
            XCTAssertEqual(milliseconds, 50u);
        }
    }
    Unit silent;
    silent.notes = false;
    Flip flip(silent);
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
    bool isNoted = true;
    XCTAssertTrue(flip.prove(isNoted, [&] { silent.pass(67); }) == Flip::Refusal::none);
    XCTAssertFalse(isNoted, @"then the answer says nothing, and the log says so");
    Unit twice;                                                         // two readers move one row
    Flip second(twice);
    XCTAssertTrue(second.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
    second.show(1);
    while (!second.isShown() || second.line(0) < 300 || second.line(0) > 500) {
        twice.pass(60);
    }
    twice.list(Flip::ours(0, 1))[4] = 0x80000000 | 900;
    second.show(2);
    XCTAssertGreaterThan(second.apart(), 300u);
}

- (void)testWhatIsNotAsExpectedIsLeftAlone
{
    const struct { Flip::Refusal why; void (*change)(Unit &, uint32_t *, uint32_t); } kCases[] = {
        { Flip::Refusal::listOutside, [](Unit &u, uint32_t *, uint32_t p) { u.words[(0x110 + p) / 4] = 0x400 - 7; } },
        { Flip::Refusal::listOutside, [](Unit &u, uint32_t *, uint32_t p) { u.words[(0x110 + p) / 4] = 0xffffffff; } },
        { Flip::Refusal::listOutside, [](Unit &u, uint32_t *, uint32_t p) { u.words[(0x110 + p) / 4] = 0x1b0 - 32; u.firmwares[p / 0x40] = 0x1b0 - 32; memmove(u.list(0x1b0 - 32), u.list(kFirmwares[p / 0x40]), 4 * 33); } },
        { Flip::Refusal::listOutside, [](Unit &u, uint32_t *, uint32_t p) { u.words[(0x110 + p) / 4] = 0x259; u.firmwares[p / 0x40] = 0x259; u.list(0x259)[0] = 0x600cc007; u.list(0x259)[5] = kPlaces[p / 0x40]; } },
        { Flip::Refusal::notOnePicture, [](Unit &, uint32_t *l, uint32_t) { l[32] = 0x600cc007; } },
        { Flip::Refusal::notOnePicture, [](Unit &, uint32_t *l, uint32_t) { l[0] = 0x470cc007; } },
        { Flip::Refusal::notOnePicture, [](Unit &, uint32_t *l, uint32_t) { l[0] = 0x680cc007; l[0x28] = 0; } },
        { Flip::Refusal::listOutside, [](Unit &u, uint32_t *, uint32_t p) { u.words[(0x110 + p) / 4] = u.firmwares[p / 0x40] = 0x400 - 32; memcpy(u.list(0x400 - 32), u.list(kFirmwares[p / 0x40]), 4 * 33); } },
        { Flip::Refusal::notOnePicture, [](Unit &, uint32_t *l, uint32_t) { l[0] &= ~(1u << 30); } },
        { Flip::Refusal::scaled, [](Unit &, uint32_t *l, uint32_t) { l[0] &= ~(1u << 15); } },
        { Flip::Refusal::anotherPicture, [](Unit &, uint32_t *l, uint32_t) { l[6] += 4096; } },
        { Flip::Refusal::anotherPicture, [](Unit &, uint32_t *l, uint32_t) { l[5] |= 0xa; } },
        { Flip::Refusal::anotherSize, [](Unit &, uint32_t *l, uint32_t) { l[3]--; } },
        { Flip::Refusal::anotherSize, [](Unit &, uint32_t *l, uint32_t) { l[1] = 1; } },
        { Flip::Refusal::anotherSize, [](Unit &, uint32_t *l, uint32_t) { l[7] = 8192; } },
        { Flip::Refusal::anotherSize, [](Unit &u, uint32_t *, uint32_t p) { u.words[(0x100 + p) / 4]--; } },
    };
    for (const auto &c : kCases) {
        for (uint32_t p = 0; p < 2; p++) {              // the other port is as it should be, and must not be changed either
            Unit unit;
            c.change(unit, unit.list(kFirmwares[p]), 0x40 * p);
            const Flip::Refusal why = adopt(unit);
            XCTAssertTrue(why == c.why, @"port %u: %s, not %s", p, Flip::text(why), Flip::text(c.why));
            XCTAssertEqual(unit.writes, 0u, @"%s", Flip::text(c.why));
            XCTAssertEqual(unit.outside, 0u, @"%s", Flip::text(c.why));
        }
    }
    Unit none(0);
    XCTAssertTrue(adopt(none) == Flip::Refusal::noPort);
    XCTAssertEqual(none.writes, 0u);
    for (uint32_t begin : { 0x400u - 33, 0x1b0u - 33, 0x25au }) {       // the last words that we believe, and right beside our place
        Unit moved(1);
        moved.words[0x110 / 4] = moved.firmwares[0] = begin;
        memmove(moved.list(begin), moved.list(kFirmwares[0]), 4 * 33);
        moved.list(begin + 32)[0] = 0x80000000;
        XCTAssertTrue(adopt(moved) == Flip::Refusal::none, @"list at 0x%x", begin);
        XCTAssertEqual(moved.outside, 0u);
    }
    Unit longest(1);
    longest.list(kFirmwares[0])[0] = 0x670cc007;
    longest.list(kFirmwares[0])[0x27] = 0x20000000;
    XCTAssertTrue(adopt(longest) == Flip::Refusal::none);
    XCTAssertEqual(longest.outside, 0u);
    Unit forgets;
    forgets.keeps = false;
    Flip flip(forgets);
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow) == Flip::Refusal::taken);
    XCTAssertFalse(flip.isAdopted());
    XCTAssertEqual(forgets.words[0x110 / 4], kFirmwares[0], @"the firmware's picture goes on");
}

/// As one of the two on a Pi with a D0 chip
- (void)testAPortWithQuiteOtherMemoryKeepsTheFirmwaresList
{
    constexpr uint32_t kSize = kHeight * kRow;
    const uint32_t ours = static_cast<uint32_t>(kFirst);
    const struct { uint32_t low, high; bool isElsewhere; } kCases[] = {
        { ours + kSize, 0, true }, { ours - kSize, 0, true }, { ours + kSize - 4, 0, false }, { ours - kSize + 4, 0, false }, { ours + 4, 0, false },
        { ours ^ 0x40000000, 0, false }, { ours ^ 0x80000000, 0, false }, { ours ^ 0xc0000000, 0, false }, { ours, 1, false },           // perhaps ours under another name
        { (ours ^ 0xc0000000) + kSize, 0, true },
    };
    for (const auto &c : kCases) {
        for (uint32_t p = 0; p < 2; p++) {
            Unit unit;
            unit.list(kFirmwares[p])[6] = c.low;
            unit.list(kFirmwares[p])[5] = kPlaces[p] | c.high;
            const std::vector<uint32_t> before = firmwaresWords(unit);
            Flip flip(unit);
            const Flip::Refusal why = flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow);
            XCTAssertTrue(why == (c.isElsewhere ? Flip::Refusal::none : Flip::Refusal::anotherPicture), @"0x%x: %s", c.low, Flip::text(why));
            if (!c.isElsewhere) {
                XCTAssertEqual(unit.writes, 0u);
                continue;
            }
            XCTAssertEqual(flip.ports(), 2u - p);
            XCTAssertEqual(flip.elsewhere(), 1u << p);
            flip.show(1);
            for (uint32_t i = 0; i < 40 && !flip.isShown(); i++) {
                unit.pass(kLines / 8);
            }
            XCTAssertTrue(flip.isShown());
            XCTAssertEqual(unit.shown(1 - p), kSecond);
            XCTAssertEqual(unit.words[(0x110 + 0x40 * p) / 4], kFirmwares[p], @"it still has the firmware's");
            flip.release();
            XCTAssertEqual(unit.words[(0x110 + 0x40 * p) / 4], kFirmwares[p]);
            XCTAssertEqual(unit.words[(0x150 - 0x40 * p) / 4], kFirmwares[1 - p]);
            XCTAssertTrue(firmwaresWords(unit) == before);
            for (uint32_t n = 0; n < 2; n++) {
                XCTAssertEqual(unit.list(Flip::ours(p, n))[0], 0u, @"nothing is written for it");
            }
        }
    }
    Unit both;
    both.list(kFirmwares[0])[6] = both.list(kFirmwares[1])[6] = ours + kSize;
    XCTAssertTrue(adopt(both) == Flip::Refusal::anotherPicture);
    XCTAssertEqual(both.writes, 0u);
    Unit scaled;                                        // at the other port: then none at all
    scaled.list(kFirmwares[0])[6] = ours + kSize;
    scaled.list(kFirmwares[1])[0] &= ~(1u << 15);
    XCTAssertTrue(adopt(scaled) == Flip::Refusal::scaled);
    XCTAssertEqual(scaled.writes, 0u);
}

/// The same desktop at both monitors
/// It has nothing to show and nothing to tear: the port with the monitor gets its pictures, and nothing is written for the other
- (void)testAPortWithoutAMonitorIsNobodysConcern
{
    for (uint32_t p = 0; p < 2; p++) {
        for (uint32_t ports : { 3u, 1u << p }) {
            Unit unit;
            unit.leaveEmpty(1 - p);
            Flip flip(unit);
            XCTAssertTrue(flip.isEmpty(1 - p) && !flip.isEmpty(p) && flip.isOn(1 - p));
            const Flip::Refusal why = flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, ports);
            XCTAssertTrue(why == Flip::Refusal::none, @"port %u: %s", p, Flip::text(why));
            XCTAssertEqual(flip.ports(), 1u << p);
            XCTAssertEqual(flip.elsewhere(), 0u);
            XCTAssertEqual(flip.join(), 0u, @"nothing of ours at a port without a monitor");
            bool isNoted = false;
            XCTAssertTrue(flip.prove(isNoted, [&] { unit.pass(67); }) == Flip::Refusal::none && isNoted);
            for (uint32_t n = 1; n < 12; n++) {
                flip.show(n % 3);
                uint32_t took = 0;
                for (; !flip.isShown() && took < 3 * kLines; took += 60) {
                    unit.pass(60);
                }
                XCTAssertLessThan(took, 2 * kLines + 120);
                XCTAssertTrue(flip.watch() == Flip::Change::none);
            }
            XCTAssertEqual(unit.shared + unit.mixed + unit.crossed + unit.outside, 0u);
            XCTAssertEqual(unit.words[(0x100 + 0x40 * (1 - p)) / 4], 0x827f01dfu);
            XCTAssertEqual(unit.words[(0x110 + 0x40 * (1 - p)) / 4], 0u);
            XCTAssertEqual(unit.list(0)[0], 0x80000000u);
            unit.words[(0x100 + 0x40 * (1 - p)) / 4] &= 0x7fffffff;         // the driver switches it off
            unit.on = 1u << p;
            XCTAssertTrue(!flip.isEmpty(1 - p) && flip.watch() == Flip::Change::none);
            flip.release();
            XCTAssertEqual(unit.words[(0x110 + 0x40 * p) / 4], kFirmwares[p]);
        }
    }
    Unit both;
    both.leaveEmpty(0), both.leaveEmpty(1);
    XCTAssertTrue(adopt(both) == Flip::Refusal::noPort);
    Unit alone;                                                         // not a port of its own: it has no picture whose form could be taken
    alone.leaveEmpty(1);
    XCTAssertTrue(Flip(alone).adoptAlone(1, { kFirst, kSecond, kThird }, 4 * 640) == Flip::Refusal::notOnePicture);
    Unit later;                                                         // an empty place is no end: nobody knows this
    later.leaveEmpty(1);
    later.list(0)[0] = 0x20000000;
    XCTAssertFalse(Flip(later).isEmpty(1));
    Unit outside;                                                       // a beginning beyond what we believe of the memory is not looked at
    outside.leaveEmpty(1);
    outside.words[0x150 / 4] = 0x5000;
    XCTAssertFalse(Flip(outside).isEmpty(1));
    XCTAssertTrue(adopt(outside) == Flip::Refusal::listOutside);
    Unit ours;                                                          // its end lies where our first list would come: it would run into that
    ours.leaveEmpty(1);
    ours.words[0x150 / 4] = Flip::kOurs + 1;
    ours.list(Flip::kOurs + 1)[0] = 0x80000000;
    XCTAssertTrue(adopt(ours) == Flip::Refusal::runsThrough);
    for (Unit *unit : { &both, &alone, &outside, &ours }) {
        XCTAssertEqual(unit->writes + unit->outside, 0u);
    }
}

/// A mode of our own at the port that had no monitor, once one has come, while the other port shows its pictures
- (void)testAModeOfOurOwnAtAPortThatWasEmpty
{
    for (uint32_t p = 0; p < 2; p++) {
        Unit unit;
        unit.leaveEmpty(1 - p);
        Flip lit(unit), late(unit);
        XCTAssertTrue(lit.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1u << p) == Flip::Refusal::none);
        lit.show(1);
        unit.pass(1700);
        unit.words[(0x100 + 0x40 * (1 - p)) / 4] = 0;
        unit.on = 1u << p;
        XCTAssertTrue(late.begin(1 - p, 0x5000000, 0x7000000, 3840, 2160, 4 * 3840, 0x9000000) == Flip::Refusal::none);
        unit.words[(0x110 + 0x40 * (1 - p)) / 4] = Flip::ours(1 - p, 0);        // PortProgram.hpp
        unit.words[(0x100 + 0x40 * (1 - p)) / 4] = 0x8eff086f;
        unit.on = 3, unit.without = 0;
        for (uint32_t n = 1; n < 12; n++) {
            late.show(n % 3), lit.show(n % 3);
            unit.pass(1700);
            XCTAssertTrue(lit.watch() == Flip::Change::none && late.watch() == Flip::Change::none);
        }
        XCTAssertEqual(unit.shared + unit.mixed + unit.crossed + unit.outside, 0u);
    }
}

- (void)testAPortWithOtherMemoryJoins
{
    constexpr uint32_t kElsewhere = static_cast<uint32_t>(kFirst) + 2 * kHeight * kRow;
    for (uint32_t p = 0; p < 2; p++) {
        Unit unit;
        unit.list(kFirmwares[p])[6] = kElsewhere;
        const std::vector<uint32_t> before = firmwaresWords(unit);
        Flip flip(unit);
        XCTAssertEqual(flip.join(), 0u, @"not before adopt()");
        XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
        XCTAssertEqual(flip.pictures(), 3u);
        XCTAssertEqual(flip.join(), 1u << p);
        XCTAssertEqual(flip.join(), 0u, @"once");
        XCTAssertEqual(flip.ports(), 3u);
        XCTAssertEqual(flip.elsewhere(), 0u);
        for (uint32_t n = 0; n < 3; n++) {
            const uint64_t addresses[] = { kFirst, kSecond, kThird };
            uint32_t *here = unit.list(Flip::ours(p, n)), *there = unit.list(Flip::ours(1 - p, n));
            XCTAssertTrue(std::equal(here, here + 4, there) && std::equal(here + 6, here + 10, there + 6));
            XCTAssertEqual(here[5] & ~0xffu, kPlaces[p], @"at its own place");
            XCTAssertEqual(static_cast<uint64_t>(unit.list(Flip::ours(p, n))[5] & 0xff) << 32 | unit.list(Flip::ours(p, n))[6], addresses[n]);
        }
        unit.pass(2 * kLines);
        XCTAssertEqual(unit.shown(p), kFirst, @"before the first turn, too");
        for (uint32_t n = 1; n < 9; n++) {
            flip.show(n & 1);
            for (uint32_t i = 0; i < 100 && !flip.isShown(); i++) {
                unit.pass(60);
            }
            XCTAssertTrue(flip.isShown());
            XCTAssertFalse(unit.shows((n & 1) != 0 ? kFirst : kSecond));
            unit.pass(137 * n % 900);
        }
        XCTAssertFalse(flip.leave(), @"it runs");
        flip.release();
        XCTAssertEqual(unit.words[(0x110 + 0x40 * p) / 4], kFirmwares[p]);
        XCTAssertEqual(unit.words[(0x150 - 0x40 * p) / 4], kFirmwares[1 - p]);
        XCTAssertTrue(firmwaresWords(unit) == before);
    }
}

/// Two screens: each port with a PictureFlip of its own, each at its own pace, and neither reads what the other one draws
- (void)testTwoPortsWithPicturesOfTheirOwn
{
    constexpr uint64_t kOwn[] = { 0x1c2340000, 0x1d2340000, 0x1e2340000 };
    constexpr uint32_t kSmallRow = 5120;
    for (uint32_t late = 0; late < 50; late += 7) {
        Unit unit;
        unit.late = late;
        unit.words[0x140 / 4] = 1u << 31 | 1279u << 16 | 719;                   // the second monitor has another size
        unit.list(kFirmwares[1])[3] = 719u << 16 | 1279;
        unit.list(kFirmwares[1])[6] = static_cast<uint32_t>(kFirst) + 2 * kHeight * kRow;
        const std::vector<uint32_t> before = firmwaresWords(unit);
        Flip first(unit), second(unit);
        XCTAssertTrue(first.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
        XCTAssertEqual(first.ports(), 1u);
        XCTAssertEqual(first.elsewhere(), 0u, @"so nobody joins it");
        XCTAssertEqual(first.join(), 0u);
        XCTAssertTrue(second.isOn(1));
        XCTAssertEqual(second.width(1), 1280u);
        XCTAssertEqual(second.height(1), 720u);
        XCTAssertTrue(second.adoptAlone(1, kOwn, kSmallRow) == Flip::Refusal::none);
        XCTAssertEqual(second.ports(), 2u);
        XCTAssertEqual(unit.words[0x150 / 4], kFirmwares[1], @"nothing is shown yet");
        for (uint32_t n = 0; n < 3; n++) {
            const uint32_t *theirs = unit.list(kFirmwares[1]), *ours = unit.list(Flip::ours(1, n));
            const uint32_t expected[] = { 0x490cc007, theirs[1], theirs[2], theirs[3], 0xc0c0c0c0, kPlaces[1] | static_cast<uint32_t>(kOwn[n] >> 32), static_cast<uint32_t>(kOwn[n]), kSmallRow, 0x80000000, 0x80000000 };
            for (uint32_t i = 0; i < 10; i++) {
                XCTAssertEqual(ours[i], expected[i], @"picture %u, word %u", n, i);
            }
        }
        second.show(0);
        uint32_t drawn[] = { 0, 0 };
        Flip *const flips[] = { &first, &second };
        const uint64_t addresses[2][3] = { { kFirst, kSecond, kThird }, { kOwn[0], kOwn[1], kOwn[2] } };
        for (uint32_t i = 0; i < 400; i++) {
            const uint32_t p = i * 7 % 5 % 2;
            unit.pass(i * 37 % 700);
            for (uint32_t back = 1; back < 3; back++) {
                const uint32_t n = (drawn[p] + 3 - back) % 3;
                if (flips[p]->isFree(n)) {
                    XCTAssertFalse(unit.shows(addresses[p][n]), @"late %u, turn %u: port %u reads picture %u", late, i, p, n);
                    flips[p]->show(n);
                    drawn[p] = n;
                    break;
                }
            }
        }
        unit.pass(3 * kLines);
        for (uint32_t p = 0; p < 2; p++) {
            XCTAssertEqual(unit.shown(p), addresses[p][drawn[p]]);
        }
        second.release();
        XCTAssertEqual(unit.words[0x150 / 4], kFirmwares[1]);
        XCTAssertNotEqual(unit.words[0x110 / 4], kFirmwares[0], @"the first one goes on");
        first.release();
        XCTAssertEqual(unit.words[0x110 / 4], kFirmwares[0]);
        XCTAssertTrue(firmwaresWords(unit) == before);
        XCTAssertEqual(unit.outside + unit.shared + unit.mixed + unit.crossed, 0u);
    }
}

- (void)testAPortAloneThatIsNotAsExpected
{
    constexpr uint64_t kOwn[] = { 0x1c2340000, 0x1d2340000, 0x1e2340000 };
    const struct { Flip::Refusal why; void (*change)(Unit &, uint32_t *); } kCases[] = {
        { Flip::Refusal::noPort, [](Unit &unit, uint32_t *) { unit.words[0x140 / 4] &= 0x7fffffff; } },
        { Flip::Refusal::listOutside, [](Unit &unit, uint32_t *) { unit.words[0x150 / 4] = 0x3f9; } },
        { Flip::Refusal::listOutside, [](Unit &unit, uint32_t *) { unit.words[0x150 / 4] = Flip::ours(1, 0); } },
        { Flip::Refusal::notOnePicture, [](Unit &, uint32_t *list) { list[0] = 0x80000000; } },
        { Flip::Refusal::notOnePicture, [](Unit &, uint32_t *list) { list[32] |= 1 << 30; } },
        { Flip::Refusal::scaled, [](Unit &, uint32_t *list) { list[0] &= ~(1u << 15); } },
        { Flip::Refusal::anotherSize, [](Unit &, uint32_t *list) { list[3] -= 1; } },
        { Flip::Refusal::anotherSize, [](Unit &, uint32_t *list) { list[1] = 1; } },
        { Flip::Refusal::anotherSize, [](Unit &unit, uint32_t *) { unit.words[0x140 / 4] = 1u << 31 | 4099u << 16 | 1079; } },
        { Flip::Refusal::anotherForm, [](Unit &, uint32_t *list) { list[0] ^= 0x10; } },
        { Flip::Refusal::taken, [](Unit &unit, uint32_t *) { unit.keeps = false; } },
    };
    for (const auto &c : kCases) {
        Unit unit;
        c.change(unit, unit.list(kFirmwares[1]));
        const uint32_t begin = unit.words[0x150 / 4];
        Flip flip(unit);
        const Flip::Refusal why = flip.adoptAlone(1, kOwn, kRow);
        XCTAssertTrue(why == c.why, @"%s and not %s", Flip::text(why), Flip::text(c.why));
        XCTAssertFalse(flip.isAdopted());
        flip.release();
        XCTAssertEqual(unit.words[0x150 / 4], begin);
        XCTAssertEqual(unit.outside, 0u);
    }
    Unit unit;
    const uint64_t kHigh[] = { kOwn[0], 1ull << 40, kOwn[2] };
    XCTAssertTrue(Flip(unit).adoptAlone(1, kHigh, kRow) == Flip::Refusal::anotherSize);
}

/// Lines that the drawing waits in all, for 30 pictures at the first port's pace at each begin; nobody may read what is drawn in
- (uint64_t)waitsWith:(uint32_t)pictures ports:(uint32_t)ports drawing:(uint32_t)draws late:(uint32_t)late
{
    const uint64_t addresses[] = { kFirst, kSecond, kThird };
    uint64_t waits = 0;
    uint32_t used = 0;
    for (uint64_t begin = 0; begin < kLines; begin += 75) {
        Unit unit(ports);
        unit.late = late;
        unit.list(kFirmwares[1])[6] = static_cast<uint32_t>(kFirst) + 2 * kHeight * kRow;
        unit.pass(begin);
        Flip flip(unit);
        XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, pictures == 3 ? kThird : 0) == Flip::Refusal::none);
        XCTAssertEqual(flip.join(), ports == 3 && pictures == 3 ? 2u : 0u);
        for (uint32_t i = 0; i < 30; i++) {
            uint64_t passed = 0;
            uint32_t n = 0;
            for (;; passed += 60) {
                for (n = 0; n < pictures && !flip.isFree(n); n++) { }
                if (n < pictures || passed > 3 * kLines) {
                    break;
                }
                unit.pass(60);
            }
            XCTAssertLessThan(n, pictures);
            waits += passed;
            for (uint32_t k = 0; k < draws; k += 10) {
                unit.pass(10);
                if (unit.shows(addresses[n])) {
                    XCTFail(@"late %u, draws %u, begin %llu, picture %u", late, draws, begin, i);
                    return ~0ull;
                }
            }
            flip.show(n);
            used |= 1u << n;
            if (passed + draws < kLines) {
                unit.pass(kLines - passed - draws);
            }
        }
        XCTAssertEqual(unit.outside, 0u);
    }
    XCTAssertEqual(used, (1u << pictures) - 1);
    return waits / (15 * 30);
}
- (void)testTheSecondPortCostsTheFirstOneNothing
{
    for (uint32_t late : { 0u, 44u }) {
        for (uint32_t draws = 200; draws < 1000; draws += 130) {
            const uint64_t alone = [self waitsWith:2 ports:1 drawing:draws late:late], both = [self waitsWith:3 ports:3 drawing:draws late:late];
            XCTAssertLessThan(both, 20u, @"0.3 ms; draws %u", draws);
            XCTAssertLessThan(both, alone);
            XCTAssertLessThan([self waitsWith:3 ports:1 drawing:draws late:late], 20u);
        }
    }
}

/// show() is held up between its look at the clock and the new list, for some pictures' time: the old picture has been the latest until then, and that time does not count
- (void)testHeldUpBeforeTheListIsGiven
{
    for (uint32_t ports : { 1u, 3u }) {
        for (uint32_t late : { 0u, 44u }) {
            for (uint64_t begin = 0; begin < kLines; begin += 13) {
                for (uint64_t held : { 1 * kLines, 2 * kLines, 3 * kLines + 500, 6 * kLines }) {
                    Unit unit(ports);
                    unit.late = late;
                    Flip flip(unit);
                    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
                    unit.pass(begin);
                    unit.held = held;
                    flip.show(1);
                    XCTAssertEqual(unit.held, 0u);
                    uint32_t polls = 0;
                    for (; !flip.isFree(0) && polls < 1000; polls++) {
                        unit.pass(20);
                    }
                    XCTAssertLessThan(polls, 1000u);
                    XCTAssertNotEqual(unit.shown(0), kFirst, @"held %llu, from %llu, late %u", held, begin, late);
                }
            }
        }
    }
}

/// The pictures that a port was given when its own had ended, each port for itself: only there it could still read the old list, so somebody at a Pi wants to know how often it comes to that
- (void)testPicturesGivenAfterTheEndAreCounted
{
    for (uint32_t ports : { 1u, 3u }) {
        Unit unit(ports);
        Flip flip(unit);
        XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, ports) == Flip::Refusal::none);
        flip.show(0);
        uint32_t late = flip.late(), before = 0, after = 0;
        for (uint32_t n = 1; n < 400; n++) {
            unit.pass(kLines + 37);                         // each time at another line
            flip.show(n % 3);
            uint32_t ended = 0;
            for (uint32_t p = 0; p < 2; p++) {
                if ((ports >> p & 1) != 0) {
                    const uint32_t line = flip.line(p);
                    ended += line >= kHeight || line == 0 ? 1 : 0;
                }
            }
            XCTAssertEqual(flip.late() - late, ended, @"picture %u", n);
            late = flip.late();
            (ended != 0 ? after : before)++;
            flip.show(n % 3);                               // the same once more is no other picture
            XCTAssertEqual(flip.late(), late);
        }
        XCTAssertGreaterThan(before, 100u);
        XCTAssertGreaterThan(after, 5u);
        flip.release();
        XCTAssertEqual(flip.late(), late);                  // a port that goes and comes begins no new count
    }
}

- (void)testAfterAPauseNobodyWaits
{
    for (uint32_t late : { 0u, 44u }) {
        for (uint64_t begin = 0; begin < kLines; begin += 7) {
            for (uint64_t pause = 6 * kLines; pause < 7 * kLines; pause += 111) {
                Unit unit(1);
                unit.late = late;
                unit.pass(begin);
                Flip flip(unit);
                XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow) == Flip::Refusal::none);
                flip.show(1);
                const uint32_t line = flip.line(0), other = flip.line(1);
                unit.pass(pause);
                const bool seemsToStand = flip.line(0) == line || flip.line(1) == other;       // by chance at the same line, or both times behind the last: one picture more, as it may have stood
                uint32_t polls = 0;
                for (; !flip.isShown(); polls++) {                          // more than once only if the line is by chance the same, or behind the last one, where it says nothing
                    unit.pass(60);
                }
                XCTAssertLessThanOrEqual(polls, seemsToStand ? 2u + (line == 0 || line >= kHeight ? 2 : 1) * (kLines / 60 + 1) : 2u, @"late %u, begin %llu, pause %llu", late, begin, pause);
            }
        }
    }
}

/// As when a monitor is lit anew: the line stops, and goes on later in the same picture. The time of the stand does not count, or the first line that moves would give the old picture free
- (void)testAPictureIsStillReadAfterAStandstill
{
    for (uint64_t begin : { 3ull, 500ull, 1'000ull }) {
        for (uint32_t looks : { 1u, 2u, 40u }) {                    // while it stands: one is the least that tells, each quarter of a second
            for (bool isGivenMeanwhile : { false, true }) {         // the picture is given before the stand, or in it
                Unit unit(1);
                unit.pass(begin);
                Flip flip(unit);
                XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
                if (!isGivenMeanwhile) { flip.show(1); }
                const uint64_t stands = unit.ports[0].time;
                const auto stand = [&] { unit.pass(kLines / 5 * 60 / 20); unit.ports[0].time = stands; unit.ports[0].taken = kFirmwares[0]; };
                stand();
                if (isGivenMeanwhile) { flip.show(1); stand(); }
                for (uint32_t i = 0; i < looks; i++) {
                    XCTAssertFalse(flip.isFree(0));
                    stand();
                }
                for (uint32_t i = 0; i < 4 * kLines && !flip.isFree(0); i++) { unit.pass(1); }
                XCTAssertTrue(flip.isFree(0) && unit.shown(0) == kSecond, @"begin %llu, looks %u, given meanwhile %d", begin, looks, isGivenMeanwhile);
            }
        }
    }
}

- (void)testAPortThatRunsDoesNotSeemToStand
{
    Unit unit(1);
    unit.pass(500);
    Flip flip(unit);
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
    flip.show(1);
    XCTAssertFalse(flip.isFree(0));                         // twice within one line
    unit.pass(6 * kLines + 100);
    XCTAssertTrue(flip.isFree(0));
    unit.pass(6 * kLines);                                  // by chance at the same line when the next one is given, after a time in which nothing had to be free
    flip.show(2);
    XCTAssertFalse(flip.isFree(1));
    unit.pass(6 * kLines + 100);
    XCTAssertTrue(flip.isFree(1));
}

- (void)testAfterAStandstillTheTimeCountsAgain
{
    Unit unit(1);
    unit.pass(500);
    Flip flip(unit);
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
    flip.show(1);
    const uint64_t stands = unit.ports[0].time;
    for (int i = 0; i < 10; i++) { XCTAssertFalse(flip.isFree(0)); unit.pass(5'000); unit.ports[0].time = stands; unit.ports[0].taken = kFirmwares[0]; }
    unit.pass(1);
    XCTAssertFalse(flip.isFree(0));                         // moves again, in the old picture
    unit.pass(4 * kLines + 7);                              // nobody looks for four pictures, and the line has not gone back
    XCTAssertTrue(flip.isFree(0));
}

- (void)testAPictureGivenInTheStandstillChangesNothingAboutTheOneBefore
{
    Unit unit(1);
    unit.pass(500);
    Flip flip(unit);
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
    flip.show(1);
    const uint64_t stands = unit.ports[0].time;
    const auto stand = [&](uint64_t lines) { unit.pass(lines); unit.ports[0].time = stands; unit.ports[0].taken = kFirmwares[0]; };
    stand(20'000);
    XCTAssertFalse(flip.isFree(0));
    flip.show(2);
    stand(20);                                              // and goes on right after it
    unit.pass(3);
    XCTAssertFalse(flip.isFree(0));
    XCTAssertEqual(unit.shown(0), kFirst);
}

- (void)testAPortThatStandsLeavesAlone
{
    for (uint32_t p = 0; p < 2; p++) {
        Unit unit;
        unit.list(kFirmwares[p])[6] = static_cast<uint32_t>(kFirst) + 2 * kHeight * kRow;
        Flip flip(unit);
        XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
        XCTAssertEqual(flip.join(), 1u << p);
        flip.show(1);
        const uint64_t stands = unit.ports[p].time;
        for (uint32_t i = 0; i < 100; i++) {
            unit.pass(60);
            unit.ports[p].time = stands;
            XCTAssertFalse(flip.isShown());
        }
        XCTAssertTrue(flip.leave());
        XCTAssertTrue(flip.isShown(), @"the other one goes on");
        XCTAssertEqual(flip.ports(), 2u - p);
        XCTAssertEqual(flip.elsewhere(), 1u << p);
        XCTAssertEqual(unit.words[(0x110 + 0x40 * p) / 4], kFirmwares[p]);
        XCTAssertEqual(unit.words[(0x150 - 0x40 * p) / 4], Flip::ours(1 - p, 1));
        flip.show(0);
        XCTAssertEqual(unit.words[(0x110 + 0x40 * p) / 4], kFirmwares[p]);
        XCTAssertFalse(flip.leave(), @"the port that showed ours from the beginning stays");
        XCTAssertEqual(flip.ports(), 2u - p);
    }
}

- (void)testAPortThatIsOtherwiseDoesNotJoin
{
    constexpr uint32_t kElsewhere = static_cast<uint32_t>(kFirst) + 2 * kHeight * kRow;
    Unit both;                                          // none of the two shows our picture
    both.list(kFirmwares[0])[6] = both.list(kFirmwares[1])[6] = kElsewhere;
    Flip without(both);
    XCTAssertTrue(without.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::anotherPicture);
    XCTAssertEqual(without.join(), 0u);
    XCTAssertEqual(both.writes, 0u);
    Unit two;
    two.list(kFirmwares[1])[6] = kElsewhere;
    Flip ofTwo(two);
    XCTAssertTrue(ofTwo.adopt(kFirst, kSecond, kWidth, kHeight, kRow) == Flip::Refusal::none);
    XCTAssertEqual(ofTwo.pictures(), 2u);
    XCTAssertEqual(ofTwo.join(), 0u, @"the first port would have to wait for it");
    XCTAssertTrue(ofTwo.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
    XCTAssertTrue(ofTwo.begin(0, 0x100000000, 0x101000000, 1280, 720, 5120) == Flip::Refusal::none);
    XCTAssertEqual(ofTwo.pictures(), 2u);
    void (*const kChanges[])(Unit &, uint32_t *, uint32_t) = {
        [](Unit &u, uint32_t *, uint32_t p) { u.words[(0x100 + p) / 4] &= ~(1u << 31); },        // switched off in between
        [](Unit &u, uint32_t *, uint32_t p) { u.words[(0x100 + p) / 4]--; },
        [](Unit &u, uint32_t *, uint32_t p) { u.words[(0x100 + p) / 4] -= 1 << 16; },
        [](Unit &, uint32_t *l, uint32_t) { l[0] ^= 1; },
        [](Unit &, uint32_t *l, uint32_t) { l[1] = 1; },
        [](Unit &, uint32_t *l, uint32_t) { l[3]--; },
        [](Unit &u, uint32_t *, uint32_t) { u.keeps = false; },
    };
    for (const auto change : kChanges) {
        for (uint32_t p = 0; p < 2; p++) {
            Unit unit;
            unit.list(kFirmwares[p])[6] = static_cast<uint32_t>(kFirst) + 2 * kHeight * kRow;
            Flip flip(unit);
            XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
            change(unit, unit.list(kFirmwares[p]), 0x40 * p);
            XCTAssertEqual(flip.join(), 0u);
            XCTAssertEqual(flip.ports(), 2u - p);
            XCTAssertEqual(flip.elsewhere(), 1u << p);
            XCTAssertEqual(unit.words[(0x110 + 0x40 * p) / 4], kFirmwares[p]);
        }
    }
}

- (void)testTheFirmwaresListsComeBack
{
    Unit unit;
    Flip flip(unit);
    const std::vector<uint32_t> before = firmwaresWords(unit);
    flip.release();
    XCTAssertEqual(unit.writes, 0u, @"nothing was taken over yet");
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow) == Flip::Refusal::none);
    flip.show(1);
    unit.pass(3 * kLines);
    XCTAssertEqual(unit.shown(0), kSecond);
    XCTAssertEqual(unit.shown(1), kSecond);
    flip.release();
    unit.pass(2 * kLines);
    for (uint32_t p = 0; p < 2; p++) {
        XCTAssertEqual(unit.shown(p), kFirst);
        XCTAssertEqual(unit.ports[p].taken, kFirmwares[p]);
    }
    XCTAssertFalse(flip.isAdopted());
    XCTAssertTrue(flip.isShown(), @"nobody waits for it any more");
    XCTAssertTrue(firmwaresWords(unit) == before);
}

- (void)testOurOwnModeAtOnePort
{
    Unit unit;
    Flip flip(unit);
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow) == Flip::Refusal::none);
    const unsigned before = unit.outside;
    XCTAssertTrue(flip.begin(0, 0x100000000, 0x101000000, 1280, 720, 5120) == Flip::Refusal::none);
    XCTAssertEqual(unit.words[0x150 / 4], kFirmwares[1], @"the other port has the firmware's list again");
    XCTAssertEqual(flip.ports(), 1u);
    XCTAssertEqual(unit.outside, before);
    for (uint32_t n = 0; n < 2; n++) {
        const PictureList wanted = PictureList::of(n == 0 ? 0x100000000 : 0x101000000, 1280, 720, 5120, PictureList::kXRGB8);
        XCTAssertEqual(memcmp(unit.list(Flip::ours(0, n)), wanted.words, sizeof(wanted.words)), 0);
    }
    unit.words[0x110 / 4] = Flip::ours(0, 0);           // the port's program does it
    flip.show(1);
    unit.pass(3 * kLines);
    while (!flip.isShown()) {
        unit.pass(60);
    }
    XCTAssertEqual(unit.shown(0), 0x101000000u);
    XCTAssertTrue(flip.begin(0, 1ull << 40, kSecond, 1280, 720, 5120) == Flip::Refusal::anotherSize);
    XCTAssertFalse(flip.isAdopted());
}

/// With a third page two pictures go into one refresh: after both of them there is a free one again as soon as the port has begun the last one
- (void)testThreePagesForOurOwnMode
{
    Unit unit;
    const uint64_t third = 0x102000000;
    Flip flip(unit);
    XCTAssertTrue(flip.begin(0, 0x100000000, 0x101000000, 1280, 720, 5120, 1ull << 40) == Flip::Refusal::anotherSize);
    XCTAssertTrue(flip.begin(0, 0x100000000, 0x101000000, 1280, 720, 5120, third) == Flip::Refusal::none);
    XCTAssertEqual(flip.pictures(), 3u);
    const uint32_t *const last = unit.list(Flip::ours(0, 2));
    XCTAssertEqual(static_cast<uint64_t>(last[5] & 0xff) << 32 | last[6], third);
    flip.show(1);
    XCTAssertTrue(flip.isFree(2));
    flip.show(2);
    XCTAssertFalse(flip.isFree(0) || flip.isFree(1) || flip.isFree(2), @"the port may be at any of them until it begins the next one");
    XCTAssertTrue(flip.begin(0, 0x100000000, 0x101000000, 1280, 720, 5120) == Flip::Refusal::none);
    XCTAssertEqual(flip.pictures(), 2u);
}

/// Both ports with lists of ours never have one place in the unit's buffer for the two. With the kinds of sharing that the driver knows, in every order
- (void)testEachPortKeepsItsPlace
{
    constexpr uint64_t kOwn[] = { 0x1c2340000, 0x1d2340000, 0x1e2340000 };
    constexpr uint32_t kElsewhere = static_cast<uint32_t>(kFirst) + 2 * kHeight * kRow;
    for (uint32_t way = 0; way < 3; way++) {
        for (uint32_t swapped = 0; swapped < 2; swapped++) {                    // which port has the place at the beginning is the firmware's matter
            Unit unit;
            for (uint32_t p = 0; swapped != 0 && p < 2; p++) {
                unit.list(kFirmwares[p])[5] = kPlaces[1 - p];
            }
            if (way != 0) {
                unit.list(kFirmwares[1])[6] = kElsewhere;
            }
            Flip first(unit), second(unit);
            XCTAssertTrue(first.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, way == 2 ? 1 : 3) == Flip::Refusal::none);
            XCTAssertEqual(first.join(), way == 1 ? 2u : 0u);
            if (way == 2) {
                XCTAssertTrue(second.adoptAlone(1, kOwn, kRow) == Flip::Refusal::none);
                second.show(0);
            }
            for (uint32_t n = 1; n < 12; n++) {
                first.show(n % 3);
                unit.pass(kLines + 200);
                if (way == 2) {
                    second.show(n % 3);
                    unit.pass(kLines + 200);
                }
            }
            XCTAssertEqual(first.watch(), Flip::Change::none);
            XCTAssertEqual(second.watch(), Flip::Change::none);
            XCTAssertEqual(first.ports() | second.ports(), 3u);
            XCTAssertEqual(unit.crossed + unit.shared + unit.mixed + unit.outside, 0u, @"way %u", way);
        }
    }
    // The firmware itself has one place for both: then no list of ours, wherever the two meet
    for (uint32_t place : { 0u, 0x00002400u, 0x003c2400u, 0x00c80000u }) {
        Unit unit;
        unit.list(kFirmwares[1])[5] = place;
        unit.list(kFirmwares[1])[6] = kElsewhere;
        XCTAssertTrue(Flip(unit).adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::samePlace, @"0x%x", place);
        XCTAssertTrue(Flip(unit).adoptAlone(1, kOwn, kRow) == Flip::Refusal::samePlace);
        XCTAssertTrue(Flip(unit).adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::samePlace);
        XCTAssertEqual(unit.writes, 0u);
        unit.on = 1;                                                            // and if the other port is off, nobody is there to be met
        unit.words[0x140 / 4] &= ~(1u << 31);
        XCTAssertTrue(Flip(unit).adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
    }
}

/// Modes of our own, with rows of up to 4096 dots: a place that is the port's alone, whatever the other one does. Only if the firmware's own picture lies there does a port take the other one's place
- (void)testAPlaceForAModeOfOurOwn
{
    const uint32_t widths[] = { 640, 1280, 1920, 2560, 3840, 4096 };
    for (uint32_t on = 1; on < 8; on++) {
        const bool isLayer = on > 3;
        for (uint32_t swapped = 0; swapped < 2; swapped++) {
            for (uint32_t first = 0; first < 2; first++) {
                for (uint32_t one : widths) {
                    for (uint32_t two : widths) {
                        Unit unit(on & 3);
                        unit.hasPointer = isLayer;
                        for (uint32_t p = 0; swapped != 0 && p < 2; p++) {
                            unit.list(kFirmwares[p])[5] = kPlaces[1 - p];
                        }
                        Flip flips[2] = { Flip(unit), Flip(unit) };
                        for (Flip &flip : flips) {
                            if (isLayer) {
                                flip.wantPointer();
                            }
                            (void)flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow);
                            flip.release();
                        }
                        for (uint32_t i = 0; i < 4; i++) {                      // one port, the other, and both once more with the other's width
                            const uint32_t p = (first + i) % 2, width = i < 2 ? (i == 0 ? one : two) : (i == 2 ? two : one);
                            unit.words[(0x100 + 0x40 * p) / 4] &= ~(1u << 31);  // as the port's program does it: off, and on with our list
                            XCTAssertTrue(flips[p].begin(p, 0x100000000, 0x102000000, width, 720, 4 * width) == Flip::Refusal::none);
                            unit.words[(0x110 + 0x40 * p) / 4] = flips[p].place(p, 0);
                            unit.words[(0x100 + 0x40 * p) / 4] = 1u << 31 | (width - 1) << 16 | 719;
                            unit.on |= 1u << p;
                            const uint32_t *mine = unit.list(flips[p].place(p, 0)), *again = unit.list(flips[p].place(p, 1));
                            const uint32_t other = unit.words[(0x150 - 0x40 * p) / 4];
                            XCTAssertEqual(mine[5] & ~0xffu, again[5] & ~0xffu);
                            XCTAssertEqual(mine[5] & 0xff, 1u);
                            const uint32_t units = (4 * width + 127) / 128 + 1, end = (mine[5] >> 16) + units;
                            XCTAssertLessThanOrEqual(end, 262u);
                            const uint32_t own = p == 0 ? 0 : 129u << 16 | 4 << 8, others = p == 1 ? 0 : 129u << 16 | 4 << 8;
                            XCTAssertTrue((mine[5] & ~0xffu) == own || (swapped != 0 && mine[5] >> 16 == others >> 16), @"on %u, port %u, %u: 0x%x", on, p, width, mine[5]);
                            if ((unit.words[(0x140 - 0x40 * p) / 4] >> 31) != 0) {
                                XCTAssertFalse(Unit::meet(mine, unit.list(other)), @"on %u, port %u, %u and %u, step %u: 0x%x, 0x%x", on, p, one, two, i, mine[5], unit.list(other)[5]);
                            }
                        }
                    }
                }
            }
        }
    }
}

/// Without the pointer the places of our own modes are the same as with it: each port's own, in whatever order they come
- (void)testPlacesWithoutAPointer
{
    Unit unit(3);
    Flip flips[] = { Flip(unit), Flip(unit) };
    for (Flip &flip : flips) {
        (void)flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow);
        flip.release();
    }
    const struct { uint32_t port, width, start; } kSteps[] = { { 0, 1920, 0 }, { 1, 1920, 129 }, { 1, 3840, 129 }, { 0, 3840, 0 }, { 1, 1920, 129 }, { 1, 3840, 129 }, { 0, 1920, 0 } };
    for (const auto &step : kSteps) {
        unit.words[(0x100 + 0x40 * step.port) / 4] = 0;
        XCTAssertTrue(flips[step.port].begin(step.port, 0x100000000, 0x102000000, step.width, 1080, 4 * step.width) == Flip::Refusal::none);
        unit.words[(0x110 + 0x40 * step.port) / 4] = Flip::ours(step.port, 0);
        unit.words[(0x100 + 0x40 * step.port) / 4] = 1u << 31 | (step.width - 1) << 16 | 1079;
        XCTAssertEqual(unit.list(Flip::ours(step.port, 0))[5] >> 16, step.start, @"port %u, %u", step.port, step.width);
    }
}

/// Somebody else at work while our pictures are shown: found, nothing written by looking, and what is theirs is left to them
- (void)testWatch
{
    using Change = Flip::Change;
    struct { const char *what; uint32_t on; Change change; void (*happens)(Unit &); uint32_t begin; } all[] = {
        { "nothing", 1, Change::none, [](Unit &) {}, 0x2a0 },
        { "port 1 on later, with its list as today", 1, Change::none, [](Unit &u) { u.on = 3; u.words[0x140 / 4] |= 1u << 31; }, 0x2a0 },
        { "port 1 on later, with a list that comes by ours", 1, Change::runsThrough, [](Unit &u) { u.on = 3; u.words[0x140 / 4] |= 1u << 31; u.list(0x180)[0] = 0x30000000; }, 0x2a0 },
        { "port 1 on later, with its rows where ours are", 1, Change::samePlace, [](Unit &u) { u.on = 3; u.words[0x140 / 4] |= 1u << 31; u.list(0x160)[5] = 0x003c2400; }, 0x2a0 },
        { "port 1 on later, with our number", 1, Change::samePlace, [](Unit &u) { u.on = 3; u.words[0x140 / 4] |= 1u << 31; u.list(0x160)[5] = 0x00c80000; }, 0x2a0 },
        { "port 1 on later, with its rows right behind ours", 1, Change::none, [](Unit &u) { u.on = 3; u.words[0x140 / 4] |= 1u << 31; u.list(0x160)[5] = 0x003d2400; }, 0x2a0 },
        { "the firmware writes its steps anew", 1, Change::listWritten, [](Unit &u) { for (uint32_t at = 0x1a0; at < 0x280; at++) u.list(at)[0] = at % 32 == 0 ? 0x20000000 : 0xb0b0b0b0; }, 0x2a0 },
        { "one word of the list that is not shown", 1, Change::listWritten, [](Unit &u) { u.list(0x1f0)[6] ^= 4; }, 0x2a0 },
        { "the firmware gives port 0 its own list again", 1, Change::listTaken, [](Unit &u) { u.words[0x110 / 4] = 0x2a0; }, 0x2a0 },
        { "and another one", 1, Change::listTaken, [](Unit &u) { u.words[0x110 / 4] = 0x160; }, 0x160 },
        { "port 0 goes off", 1, Change::portIsOther, [](Unit &u) { u.words[0x100 / 4] &= ~(1u << 31); }, 0x2a0 },
        { "port 0 gets another size", 1, Change::portIsOther, [](Unit &u) { u.words[0x100 / 4] = 1u << 31 | 1279u << 16 | 719; }, 0x2a0 },
    };
    for (auto &one : all) {
        Unit unit(one.on);
        Flip flip(unit);
        XCTAssertEqual(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird), Flip::Refusal::none);
        XCTAssertEqual(flip.watch(), Change::none, @"before the first picture");
        for (uint32_t n = 1; n < 8; n++) {
            flip.show(n % 3);
            unit.pass(kLines + 300);
            XCTAssertEqual(flip.watch(), Change::none);
        }
        one.happens(unit);
        const auto words = unit.words;
        const unsigned writes = unit.writes, outside = unit.outside;
        flip.clear();                                    // the port is still ours: its lists stay
        XCTAssertEqual(unit.writes, writes, @"%s", one.what);
        XCTAssertEqual(flip.watch(), one.change, @"%s", one.what);
        XCTAssertEqual(unit.writes, writes, @"%s", one.what);
        XCTAssert(unit.words == words);
        flip.letGo();
        XCTAssertEqual(unit.words[0x110 / 4], one.begin, @"%s", one.what);
        XCTAssertFalse(flip.isAdopted());
        XCTAssertEqual(flip.watch(), Change::none);

        // An end at the head of each list of ours, if it is still ours, and nothing else; and only once
        auto ended = unit.words;
        const unsigned before = unit.writes;
        unsigned ends = 0;
        for (uint32_t n = 0; n < 3; n++) {
            uint32_t &head = ended[0x4000 / 4 + flip.ours(0, n)];
            if (head == words[0x4000 / 4 + 0x1b0] && head >> 30 == 1) { head = PictureList::kEnd; ends++; }
        }
        XCTAssertEqual(ends, one.change == Change::listWritten && one.what[0] == 't' ? 0u : 3u, @"%s", one.what);
        flip.clear();
        XCTAssert(unit.words == ended, @"%s", one.what);
        XCTAssertEqual(unit.writes, before + ends, @"%s", one.what);
        flip.clear();
        XCTAssertEqual(unit.writes, before + ends, @"%s", one.what);
        XCTAssertEqual(unit.outside, outside, @"%s", one.what);
    }
}

/// A second reader that nobody can see in the lists: only the row in ours tells, and three times in a row. A unit that notes nothing is no stranger
- (void)testStranger
{
    for (int stranger = 0; stranger < 4; stranger++) {
        Unit unit(1);
        unit.notes = stranger != 2;
        Flip flip(unit);
        XCTAssertEqual(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird), Flip::Refusal::none);
        unsigned found = 0;
        unit.pass(300);                                  // in the middle of a picture, where the row says something
        flip.show(1);                                    // and stands
        for (uint32_t n = 1; n < 24 && found == 0; n++) {
            unit.pass(2 * kLines + 7);
            if (stranger == 1 || (stranger == 3 && n % 2 == 0)) {       // 3: a row that is odd now and then is no stranger
                unit.list(flip.ours(0, 1))[4] = 0x80000000 | 900;
            }
            found = flip.watch() == Flip::Change::twoReaders ? n : 0;
        }
        XCTAssertEqual(found >= 3, stranger == 1);
        XCTAssertEqual(flip.apart() >= 64, stranger == 1 || stranger == 3);
    }
}

/// A mode of our own, for which begin() writes the lists and somebody else shows the first one: watched from runs() on, whether a picture is given or not, and refused if the other port comes by our lists by now
- (void)testWatchOwnMode
{
    using Change = Flip::Change;
    Unit unit(1);
    Flip flip(unit);
    XCTAssertEqual(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow), Flip::Refusal::none);
    XCTAssertEqual(flip.begin(0, 0x100000000, 0x101000000, 1280, 720, 5120), Flip::Refusal::none);
    unit.words[0x100 / 4] = 1u << 31 | 1279u << 16 | 719;       // as PortRunner does it
    unit.words[0x110 / 4] = flip.ours(0, 0);
    XCTAssertEqual(flip.watch(), Change::none, @"nobody has said that it runs, so nothing can be other");
    flip.runs(0);
    XCTAssertEqual(flip.watch(), Change::none);
    unit.words[0x110 / 4] = kFirmwares[0];
    XCTAssertEqual(flip.watch(), Change::listTaken, @"no picture has been given yet");
    unit.words[0x110 / 4] = flip.ours(0, 0);
    unit.words[0x100 / 4] &= ~(1u << 31);
    XCTAssertEqual(flip.watch(), Change::portIsOther);
    flip.show(0);
    XCTAssertEqual(flip.watch(), Change::portIsOther, @"the first picture does not make it right");
    unit.words[0x100 / 4] |= 1u << 31;
    XCTAssertEqual(flip.watch(), Change::none);
    flip.show(1);
    XCTAssertEqual(flip.watch(), Change::none);
    unit.words[0x100 / 4] = 1u << 31 | 1919u << 16 | 1079;
    XCTAssertEqual(flip.watch(), Change::portIsOther);

    unit.on = 3;
    unit.words[0x140 / 4] |= 1u << 31;
    XCTAssertEqual(flip.begin(0, 0x100000000, 0x101000000, 1280, 720, 5120), Flip::Refusal::none, @"port 1 with its list as it was");
    unit.list(0x180)[0] = 0x30000000;                           // and now one that comes by ours
    XCTAssertEqual(flip.begin(0, 0x100000000, 0x101000000, 1280, 720, 5120), Flip::Refusal::runsThrough);
    for (uint32_t n = 0; n < 2; n++) {
        XCTAssertEqual(unit.list(flip.ours(0, n))[0], PictureList::kEnd, @"nobody comes to a picture of ours");
    }
}

#pragma mark - The pointer as a layer of its own

/// Pictures and moves of the pointer in any order and at any pace: what a port reads is never written, neither a list nor a picture; the pointer is where it was put last; nothing is written elsewhere
- (void)testThePointerMovesOverAnyPicture
{
    const uint64_t pages[] = { kFirst, kSecond, kThird, 0x233330000 };              // the last: a surface of macOS's, say, with a longer row
    const uint32_t rows[] = { kRow, kRow, kRow, kRow + 256 };
    for (uint32_t on : { 1u, 2u, 3u }) {
        for (uint32_t late : { 0u, 1u, 20u, 44u }) {
            for (uint32_t seed = 1; seed < 40; seed++) {
                Unit unit(on, seed % 2 != 0);
                unit.hasPointer = true;
                unit.late = late;
                unit.list(kFirmwares[1])[5] = seed % 3 == 0 ? kPlaces[1] : 0x003d0400;       // far behind port 0's, or right behind
                unit.pass(seed * 97 % kLines);
                Flip flip(unit);
                flip.wantPointer();
                XCTAssertFalse(flip.hasPointer());
                XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
                XCTAssertTrue(flip.hasPointer());
                uint32_t random = seed, shown = 0;
                unsigned given = 0, refused = 0;
                for (unsigned step = 0; step < 300; step++) {
                    random = random * 1103515245 + 12345;
                    const uint32_t any = random >> 8;
                    uint32_t next = any % 3 == 0 ? any / 3 % 4 : shown;
                    if (next != shown && flip.isRead(pages[next])) {                // it would be drawn in now
                        next = shown;
                    } else if (next != shown && unit.shows(pages[next])) {
                        XCTFail(@"ports %u, late %u, seed %u, step %u: a picture that is read is said to be free", on, late, seed, step);
                        return;
                    }
                    const PointerLayer pointer = { 0x2aaa0000, any % 5 == 0 ? 0u : 64u, 64, 256, static_cast<int32_t>(any % 2100) - 90, static_cast<int32_t>(any / 7 % 1300) - 90 };
                    if (!flip.point(pointer)) {
                        XCTFail(@"no place for the pointer");
                        return;
                    }
                    const std::vector<uint32_t> before = unit.words;
                    if (!flip.show(pages[next], rows[next], pointer)) {
                        refused++;
                        XCTAssertFalse(flip.hasFreeList());
                        XCTAssertTrue(before == unit.words);
                    } else {
                        given++;
                        shown = next;
                        for (uint32_t p = 0; p < 2; p++) {
                            if ((on >> p & 1) == 0) {
                                continue;
                            }
                            const uint32_t begin = unit.words[(0x110 + 0x40 * p) / 4], *list = unit.list(begin);
                            const PointerList wanted = PointerList::of(pointer, kWidth, kHeight);
                            if (begin == unit.ports[p].taken || memcmp(&before[0x1000 + unit.ports[p].taken], unit.list(unit.ports[p].taken), 4 * Flip::kMostWords) != 0) {
                                XCTFail(@"ports %u, late %u, seed %u, step %u: written in a list that is read", on, late, seed, step);
                                return;
                            }
                            XCTAssertEqual(static_cast<uint64_t>(list[5] & 0xff) << 32 | list[6], pages[next]);
                            XCTAssertEqual(list[7], rows[next]);
                            XCTAssertEqual(list[wanted.isThere ? 18 : 9], PictureList::kEnd);
                            for (uint32_t i = 0; wanted.isThere && i < PointerList::kWords; i++) {
                                XCTAssertEqual(i == 5 ? list[9 + i] & 0xff : list[9 + i], wanted.words[i]);
                            }
                        }
                    }
                    unit.pass(any % 4 == 0 ? any % 3000 : any % 200);
                    if (unit.mixed + unit.shared + unit.crossed + unit.torn + unit.outside != 0 || flip.watch() != Flip::Change::none) {
                        XCTFail(@"ports %u, late %u, seed %u, step %u: mixed %u, shared %u, crossed %u, torn %u, outside %u, %s", on, late, seed, step, unit.mixed, unit.shared, unit.crossed, unit.torn,
                                unit.outside, Flip::text(flip.watch()));
                        return;
                    }
                }
                XCTAssertGreaterThan(given, 80u);
                XCTAssertGreaterThan(refused, 5u);
                for (unsigned milliseconds = 0; milliseconds < 60; milliseconds++) {
                    unit.pass(67);
                    (void)flip.isShown();
                }
                XCTAssertTrue(flip.isShown());
                for (uint32_t i = 0; i < 4; i++) {
                    XCTAssertEqual(flip.isRead(pages[i]), i == shown);
                }
                flip.release();
                unit.pass(3 * kLines);
                XCTAssertTrue(unit.shows(kFirst));
                flip.clear();
                for (uint32_t n = 0; n < 3 && (on & 1) != 0; n++) {
                    XCTAssertEqual(unit.list(flip.place(0, n))[0], PictureList::kEnd);
                }
            }
        }
    }
}

/// As a port uses it: turn() to a picture that is free, wrote(), and moves of the pointer alone between them, some at a port that stands
- (void)testPicturesInTurnWithAPointerOverThem
{
    for (uint32_t on : { 1u, 3u }) {
        for (uint32_t seed = 1; seed < 60; seed++) {
            Unit unit(on);
            unit.hasPointer = true;
            unit.late = seed % 45;
            unit.list(kFirmwares[1])[5] = 0x003d0400;
            const uint64_t pages[] = { kFirst, kSecond, kThird };
            Flip flip(unit);
            flip.wantPointer();
            XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
            uint32_t random = seed, drawn = 0;
            unsigned pictures = 0, waits = 0;
            for (unsigned step = 0; step < 300; step++) {
                random = random * 1103515245 + 12345;
                const uint32_t any = random >> 8;
                const uint32_t image = 0x2aaa0000 + (any / 5 % 4 << 16);
                XCTAssertTrue(flip.point({ image, 64, 64, 256, static_cast<int32_t>(any % 1900), 100 }));
                if (any % 3 == 0) {
                    uint32_t next = 3;
                    for (unsigned milliseconds = 0; next == 3 && milliseconds < 100; milliseconds++) {
                        for (uint32_t back = 1; back < 3 && next == 3; back++) {
                            next = flip.isFree((drawn + 3 - back) % 3) ? (drawn + 3 - back) % 3 : next;
                        }
                        if (next == 3) {
                            unit.pass(67);
                            waits++;
                        }
                    }
                    if (next == 3 || unit.shows(pages[next])) {
                        XCTFail(@"seed %u, step %u: %s", seed, step, next == 3 ? "nothing is free" : "it is read");
                        return;
                    }
                    drawn = next;
                    pictures++;
                    unit.pass(any % 700);
                } else {
                    for (; !flip.hasFreeList(); waits++) {
                        unit.pass(67);
                    }
                }
                const std::vector<uint32_t> before = unit.words;
                flip.show(drawn);
                for (uint32_t p = 0; p < 2; p++) {
                    if ((on >> p & 1) != 0 && memcmp(&before[0x1000 + unit.ports[p].taken], unit.list(unit.ports[p].taken), 4 * Flip::kMostWords) != 0) {
                        XCTFail(@"seed %u, step %u: written in a list that port %u reads", seed, step, p);
                        return;
                    }
                }
                const uint32_t *list = unit.list(unit.words[(on == 1 ? 0x110 : 0x150) / 4]);
                XCTAssertEqual(static_cast<uint64_t>(list[5] & 0xff) << 32 | list[6], pages[drawn]);
                XCTAssertEqual(list[15], image);
                XCTAssertTrue(flip.isPointed(image));
                unit.pass(any / 11 % 500);
                if (unit.mixed + unit.shared + unit.crossed + unit.torn + unit.outside != 0 || flip.watch() != Flip::Change::none) {
                    XCTFail(@"seed %u, step %u", seed, step);
                    return;
                }
            }
            XCTAssertGreaterThan(pictures, 50u);
            XCTAssertGreaterThan(waits, 20u);
            for (unsigned i = 0; i < 9; i++) {                                      // the port stands: nobody waits, and the last list is never written over
                const uint32_t before = unit.words[0x110 / 4];
                flip.show(i % 3);
                XCTAssertNotEqual(unit.words[0x110 / 4], before);
            }
        }
    }
}

/// Without wantPointer() the lists begin at kOurs; with it eight words earlier, and a list that ends where ours were would meet the next head
- (void)testWhereTheListsLie
{
    Unit unit;
    Flip flip(unit), other(unit);
    XCTAssertEqual(flip.place(0, 0), 0x1b0u);
    XCTAssertEqual(flip.place(1, 2), 0x250u);
    XCTAssertFalse(flip.hasPointer());
    XCTAssertTrue(flip.meetsOurs(0x1b9, 1));
    XCTAssertFalse(flip.meetsOurs(0x1ba, 1));
    other.wantPointer();
    XCTAssertEqual(other.place(0, 0), 0x1a8u);
    XCTAssertTrue(other.meetsOurs(0x1ba, 1));
    XCTAssertFalse(other.meetsOurs(0x1bb, 1));
    XCTAssertFalse(other.meetsOurs(0x1a0, 8));
    XCTAssertTrue(other.meetsOurs(0x1a0, 9));
}

/// A place and a number for each port's, whatever the pictures are
- (void)testWhereThePointersRowsAre
{
    const auto rowsOf = [](Unit &unit, uint32_t begin) { return unit.list(begin)[9 + 5] >> 8; };
    for (uint32_t start : { 200u, 61u }) {
        for (uint32_t width : { 64u, 128u }) {
            Unit unit;
            unit.hasPointer = true;
            unit.list(kFirmwares[1])[5] = start << 16 | 0x2400;
            Flip flip(unit);
            flip.wantPointer();
            XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird) == Flip::Refusal::none);
            XCTAssertTrue(flip.point({ 0x2aaa0000, width, 64, 4 * width, 10, 10 }));
            flip.show(1);
            XCTAssertEqual(rowsOf(unit, unit.words[0x110 / 4]), 262u << 8 | 8);
            XCTAssertEqual(rowsOf(unit, unit.words[0x150 / 4]), 279u << 8 | 12);
            XCTAssertFalse(flip.isPointerMisplaced());
        }
    }
    // Two ports of 3840, each with somebody else who has it: there is room for each port's
    for (uint32_t p : { 0u, 1u }) {
        Unit wide(3);
        wide.hasPointer = true;
        wide.words[0x100 / 4] = wide.words[0x140 / 4] = 1u << 31 | 0x0eff086f;
        for (uint32_t q : { 0u, 1u }) {
            uint32_t *l = wide.list(kFirmwares[q]);
            l[3] = 0x086f0eff;
            l[7] = 15360;
            l[5] = q == 0 ? 0 : 121u << 16 | 4 << 8;
            l[6] = q == p ? kFirst : 0x10000000;
        }
        Flip one(wide);
        one.wantPointer();
        XCTAssertTrue(one.adopt(kFirst, kSecond, 3840, 2160, 15360, kThird, 1u << p) == Flip::Refusal::none);
        XCTAssertTrue(one.point({ 0x2aaa0000, 128, 128, 512, 10, 10 }));
        XCTAssertFalse(one.point({ 0x2aaa0000, 129, 128, 516, 10, 10 }));
        XCTAssertFalse(one.point({ 0x2aaa0000, 32, 129, 128, 10, 10 }));
        XCTAssertFalse(one.point({ 0x2aaa0001, 32, 32, 128, 10, 10 }));
        XCTAssertTrue(one.point({}));
    }
}

/// The firmware's own picture keeps its place. If the pointer's rows would lie there it is drawn into the picture, and if somebody gives the other port such a list later, that is noticed
- (void)testAPictureOfTheFirmwaresWhereThePointersAre
{
    const struct { uint32_t start, number, ports; bool fits; } kCases[] = {         // 1920 dots take 61
        { 200, 0x24, 3, true }, { 201, 0x24, 3, true }, { 202, 0x24, 3, false }, { 266, 0x24, 1, false }, { 267, 0x24, 1, true }, { 267, 0x24, 3, false }, { 283, 0x24, 3, false }, { 284, 0x24, 3, true },
        { 200, 8, 1, false }, { 200, 12, 1, true }, { 200, 12, 3, false },
    };
    const PointerLayer pointer = { 0x2aaa0000, 64, 64, 256, 10, 10 };
    for (const auto &c : kCases) {
        Unit unit;
        unit.hasPointer = true;
        unit.list(kFirmwares[1])[5] = c.start << 16 | c.number << 8;
        Flip flip(unit);
        flip.wantPointer();
        XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, c.ports) == Flip::Refusal::none);
        XCTAssertEqual(flip.point(pointer), c.fits, @"%u, 0x%x, ports %u", c.start, c.number, c.ports);
        flip.show(1);
        XCTAssertEqual(unit.list(unit.words[0x110 / 4])[9] != PictureList::kEnd, c.fits);
        XCTAssertFalse(flip.isPointerMisplaced());
        unit.pass(3 * kLines);
        XCTAssertEqual(unit.crossed + unit.torn, 0u, @"%u, 0x%x, ports %u", c.start, c.number, c.ports);
    }
    Unit unit;
    unit.hasPointer = true;
    Flip flip(unit);
    flip.wantPointer();
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
    XCTAssertTrue(flip.point(pointer));
    XCTAssertFalse(flip.isPointerMisplaced());
    flip.show(1);
    XCTAssertFalse(flip.isPointerMisplaced());
    unit.list(kFirmwares[1])[5] = 250u << 16 | 0x2400;
    XCTAssertTrue(flip.isPointerMisplaced());
    XCTAssertFalse(flip.point(pointer));
    unit.pass(3 * kLines);
    flip.show(2);
    XCTAssertFalse(flip.isPointerMisplaced());                                      // drawn into the picture now
}

/// If the firmware's picture lies across both places, no mode of ours is lit beside it
- (void)testNoPlaceForAModeOfOurOwn
{
    for (uint32_t start : { 60u, 68u, 69u, 100u, 128u, 129u }) {
        Unit unit;
        unit.list(kFirmwares[1])[5] = start << 16 | 0x2400;
        Flip flip(unit);
        const uint32_t before = unit.words[0x110 / 4];
        const auto why = flip.begin(0, 0x100000000, 0x102000000, 4096, 720, 16384);
        const bool isRefused = start > 68 && start < 129;                           // up to 129 the second place is free, from 129 on the first
        XCTAssertTrue(why == (isRefused ? Flip::Refusal::samePlace : Flip::Refusal::none), @"%u", start);
        XCTAssertEqual(unit.words[0x110 / 4], before);
        XCTAssertEqual(flip.isAdopted(), !isRefused);
        if (!isRefused) {
            XCTAssertFalse(Unit::meet(unit.list(Flip::ours(0, 0)), unit.list(kFirmwares[1])), @"%u", start);
        }
    }
}

/// The firmware's number is one of ours: the other one then, at the same place
- (void)testANumberThatTheFirmwareHas
{
    for (uint32_t p = 0; p < 2; p++) {
        for (uint32_t number : { 0u, 4u, 8u, 0x24u }) {
            Unit unit;
            unit.list(kFirmwares[1 - p])[5] = (p == 0 ? 200u : 0u) << 16 | number << 8;
            Flip flip(unit);
            XCTAssertTrue(flip.begin(p, 0x100000000, 0x102000000, 3840, 720, 15360) == Flip::Refusal::none);
            const uint32_t *mine = unit.list(Flip::ours(p, 0)), own = 4 * p;
            XCTAssertEqual(mine[5] >> 16, p == 0 ? 0u : 129u);
            XCTAssertEqual(mine[5] >> 8 & 0xff, number == own ? 4 - own : own);
            XCTAssertFalse(Unit::meet(mine, unit.list(kFirmwares[1 - p])));
        }
    }
}

/// Both ports begin with the firmware's lists, or copies of them, and get modes and darkness, and their pointers come, go and change their width, in any order. Nobody waits for anybody. The unit looks at the begin of each picture
- (void)testNoPictureBeginsWhereSomethingElseIsRead
{
    constexpr uint32_t kWidths[] = { 3840, 1920, 2560, 4096 };
    const uint32_t kStarts[][2] = { { 0, 0x00c82400 }, { 0x00c82400, 0 }, { 0, 0x003d0400 }, { 0x003d0400, 0 } };
    unsigned lights = 0, layers = 0, swapped = 0;
    for (uint32_t seed = 1; seed < 400 && self.testRun.failureCount == 0; seed++) {
        Unit unit;
        unit.hasPointer = true;
        unit.late = seed % 3 * 8;
        unit.list(kFirmwares[1])[6] = static_cast<uint32_t>(kFirst) + 2 * kHeight * kRow;
        for (uint32_t p = 0; p < 2; p++) {
            unit.list(kFirmwares[p])[5] = kStarts[seed % 4][p];
        }
        Flip flips[] = { Flip(unit), Flip(unit) };
        uint32_t random = seed, width[2] = { kWidth, kWidth };
        bool isLit[2] = { true, true };
        const auto dice = [&](uint32_t n) { random = random * 1103515245 + 12345; return (random >> 8) % n; };
        for (Flip &flip : flips) {
            flip.wantPointer();
        }
        constexpr uint64_t kOwn[] = { 0x1c2340000, 0x1d2340000, 0x1e2340000 };
        XCTAssertTrue(flips[0].adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
        XCTAssertTrue(flips[1].adoptAlone(1, kOwn, kRow) == Flip::Refusal::none);
        for (unsigned step = 0; step < 200; step++) {
            const uint32_t p = dice(2), what = dice(10);
            if (what < 2 || !isLit[p]) {
                unit.on &= ~(1u << p);
                unit.words[(0x100 + 0x40 * p) / 4] &= ~(1u << 31);
                unit.begin(p);
                isLit[p] = what != 1;
                if (isLit[p]) {
                    width[p] = kWidths[dice(4)];
                    XCTAssertTrue(flips[p].begin(p, 0x30000000 + (p << 28), 0x32000000 + (p << 28), width[p], kHeight, 4 * width[p], 0x34000000 + (p << 28)) == Flip::Refusal::none);
                    swapped += unit.list(flips[p].place(p, 0))[5] >> 16 != (p == 0 ? 0u : 129u);
                    unit.words[(0x110 + 0x40 * p) / 4] = unit.ports[p].taken = unit.ports[p].pending = flips[p].place(p, 0);
                    unit.words[(0x100 + 0x40 * p) / 4] = 1u << 31 | (width[p] - 1) << 16 | (kHeight - 1);
                    unit.on |= 1u << p;
                    unit.begin(p);
                    lights++;
                }
            } else if (flips[p].hasFreeList()) {
                XCTAssertTrue(flips[p].point({ 0x2aaa0000, dice(5) == 0 ? 0u : dice(3) == 0 ? 128u : 64u, 64, 512, static_cast<int32_t>(dice(1000)), 100 }));
                flips[p].show(dice(3));
            }
            if (dice(3) != 0) {
                unit.pass(dice(900));
            }
            XCTAssertFalse(flips[0].isPointerMisplaced() || flips[1].isPointerMisplaced());
            layers += isLit[0] && isLit[1] && unit.ports[0].pictures.size() == 2 && unit.ports[1].pictures.size() == 2;
            XCTAssertEqual(unit.crossed + unit.torn + unit.shared + unit.mixed, 0u, @"seed %u, step %u", seed, step);
            if (self.testRun.failureCount != 0) {
                return;
            }
        }
    }
    XCTAssertGreaterThan(lights, 5000u);
    XCTAssertGreaterThan(layers, 5000u);
    XCTAssertGreaterThan(swapped, 100u);
}

/// A port that is left as it is: it keeps the page that is drawn in, without a pointer, and reads nobody else's picture any more. If somebody has given it another list, that stays, and ours is read until the port has begun
/// its next picture, at whatever line the list was given and seen. Nothing says that it is read for ever, and nothing that it is not while it is
- (void)testAPortThatIsLeft
{
    constexpr uint64_t kOther = 0x40000000;
    unsigned readOn = 0;
    for (bool isTheirs : { false, true }) {
        for (uint32_t late : { 0u, 40u }) {
            for (uint32_t line = 0; line < kLines; line += 15) {
                Unit unit(1);
                unit.hasPointer = true;
                unit.late = late;
                Flip flip(unit);
                flip.wantPointer();
                XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
                XCTAssertTrue(flip.point({ 0x2aaa0000, 64, 64, 256, 10, 10 }));
                XCTAssertTrue(flip.showOther(kOther, kWidth, kHeight, kRow));
                unit.pass(2 * kLines + 300);
                XCTAssertTrue(flip.isRead(kOther));
                unit.pass(kLines - 300 + line);                                     // since then nobody has looked where the port is
                if (isTheirs) {
                    unit.words[0x110 / 4] = kFirmwares[0];
                }
                flip.leaveWith(2);
                XCTAssertEqual(unit.words[0x110 / 4] == kFirmwares[0], isTheirs);
                if (!isTheirs) {
                    const uint32_t *list = unit.list(unit.words[0x110 / 4]);
                    XCTAssertEqual(static_cast<uint64_t>(list[5] & 0xff) << 32 | list[6], kThird);
                    XCTAssertEqual(list[9], PictureList::kEnd);
                }
                for (unsigned i = 0; i < 40; i++) {
                    unit.pass(67);
                    const bool isRead = flip.isRead(kOther), isPointed = flip.isPointed(0x2aaa0000);
                    XCTAssertTrue(!unit.shows(kOther) || (isRead && isPointed), @"another list %d, given at line %u: still shown", isTheirs, line);
                    readOn += isTheirs && unit.shows(kOther);
                }
                XCTAssertFalse(flip.isRead(kOther) || flip.isPointed(0x2aaa0000), @"another list %d, given at line %u: said to be read for ever", isTheirs, line);
                XCTAssertEqual(flip.ports(), 1u);                                   // its row is still that of what is shown
            }
        }
    }
    XCTAssertGreaterThan(readOn, 100u);
}

/// Switched off by somebody else: nothing is read, at once, although no line moves any more. And whoever switches it on finds our own picture there and not WindowServer's; but another one's list is left to him
- (void)testAPortThatIsLeftIsOff
{
    constexpr uint64_t kOther = 0x40000000;
    for (bool isTheirs : { false, true }) {
        Unit unit(1);
        unit.hasPointer = true;
        Flip flip(unit);
        flip.wantPointer();
        XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
        XCTAssertTrue(flip.point({ 0x2aaa0000, 64, 64, 256, 10, 10 }));
        XCTAssertTrue(flip.showOther(kOther, kWidth, kHeight, kRow));
        unit.pass(2 * kLines + 500);
        unit.words[0x100 / 4] &= ~(1u << 31);
        if (isTheirs) {
            unit.words[0x110 / 4] = kFirmwares[0];
        }
        flip.leaveWith(2);
        XCTAssertFalse(flip.isRead(kOther) || flip.isPointed(0x2aaa0000));
        const uint32_t *list = unit.list(unit.words[0x110 / 4]);
        XCTAssertEqual(static_cast<uint64_t>(list[5] & 0xff) << 32 | list[6], isTheirs ? kFirst : kThird);
    }
}

/// Without the pointer's group no picture but our own is ever shown: nothing is written
- (void)testAPortThatIsLeftWithoutAPointer
{
    Unit unit(1);
    Flip flip(unit);
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
    flip.show(1);
    unit.pass(2 * kLines);
    const unsigned writes = unit.writes;
    flip.leaveWith(2);
    XCTAssertEqual(unit.writes, writes);
    XCTAssertFalse(flip.isFree(1));
}

/// A page that was thrown away waits while other pictures take all lists: whoever gives it after all waits for one, but not for ever
- (void)testWaitsForAList
{
    Unit unit(1);
    unit.hasPointer = true;
    Flip flip(unit);
    flip.wantPointer();
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
    unit.pass(100);
    XCTAssertTrue(flip.showOther(0x40000000, kWidth, kHeight, kRow));
    XCTAssertTrue(flip.showOther(0x41000000, kWidth, kHeight, kRow));
    XCTAssertFalse(flip.hasFreeList());
    unsigned sleeps = 0;
    flip.waitForList([&] { unit.pass(67); sleeps++; });
    XCTAssertTrue(flip.hasFreeList());
    XCTAssertGreaterThan(sleeps, 5u);
    XCTAssertLessThan(sleeps, 40u);
    XCTAssertTrue(flip.showOther(0x42000000, kWidth, kHeight, kRow));
    XCTAssertFalse(flip.showOther(0x43000000, kWidth, kHeight, kRow) && flip.showOther(0x44000000, kWidth, kHeight, kRow));
    sleeps = 0;
    flip.waitForList([&] { sleeps++; });                                            // it stands
    XCTAssertEqual(sleeps, 200u);
}

/// Somebody else's picture with the pointer of point(): what the list has then, that it is read until another one has begun, and what is refused
- (void)testSomebodyElsesPicture
{
    constexpr uint64_t kOther = 0x40000000;
    Unit plain(1), unit(1);
    Flip without(plain), flip(unit);
    XCTAssertTrue(without.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
    XCTAssertFalse(without.showOther(kOther, kWidth, kHeight, kRow));
    unit.hasPointer = true;
    flip.wantPointer();
    XCTAssertFalse(flip.showOther(kOther, kWidth, kHeight, kRow));
    XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
    const uint32_t before = unit.words[0x110 / 4];
    XCTAssertFalse(flip.showOther(kOther + 2, kWidth, kHeight, kRow));
    XCTAssertFalse(flip.showOther(kOther, kWidth, kHeight, 4 * kWidth - 4));
    XCTAssertFalse(flip.showOther(1ull << 40, kWidth, kHeight, kRow));
    XCTAssertEqual(unit.words[0x110 / 4], before);
    XCTAssertFalse(flip.isRead(kOther));
    XCTAssertTrue(flip.point({ 0x2aaa0000, 64, 64, 256, 10, 10 }));
    XCTAssertTrue(flip.showOther(kOther, kWidth, kHeight, kRow + 64));
    const uint32_t *list = unit.list(unit.words[0x110 / 4]);
    XCTAssertEqual(list[6], static_cast<uint32_t>(kOther));
    XCTAssertEqual(list[7], kRow + 64);
    XCTAssertEqual(list[15], 0x2aaa0000u);
    XCTAssertTrue(flip.isRead(kOther));
    flip.show(1);
    XCTAssertEqual(unit.list(unit.words[0x110 / 4])[7], kRow);
    XCTAssertTrue(flip.isRead(kOther));
    XCTAssertTrue(flip.watch() == Flip::Change::none);
}

/// Somebody writes into the pointer's group: seen, but for the word in which the unit keeps its notes, and what an older list had there
- (void)testAWordOfThePointerThatSomebodyElseWrote
{
    for (uint32_t i = 0; i < Flip::kMostWords; i++) {
        for (bool isPointer : { false, true }) {
            Unit unit(1);
            unit.hasPointer = true;
            Flip flip(unit);
            flip.wantPointer();
            XCTAssertTrue(flip.adopt(kFirst, kSecond, kWidth, kHeight, kRow, kThird, 1) == Flip::Refusal::none);
            const PointerLayer pointer = { 0x2aaa0000, 64, 64, 256, 10, 10 };
            XCTAssertTrue(flip.point(pointer));
            XCTAssertTrue(flip.show(kSecond, kRow, isPointer ? pointer : PointerLayer {}));
            XCTAssertTrue(flip.watch() == Flip::Change::none);
            unit.list(unit.words[0x110 / 4])[i] ^= 1u << 7;
            const bool isSeen = i != 4 && i != 13 && (isPointer || i < 10);
            XCTAssertEqual(flip.watch() == Flip::Change::listWritten, isSeen, @"word %u", i);
        }
    }
}

@end
