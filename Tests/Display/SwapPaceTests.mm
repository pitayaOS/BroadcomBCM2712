//
//  SwapPaceTests.mm
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include <vector>
#include "../../BroadcomBCM2712Display/SwapPace.hpp"

using Display::SwapPace;

@interface SwapPaceTests : XCTestCase
@end

@implementation SwapPaceTests

- (void)testOnlySomeOfThoseUnderWayEnd
{
    for (uint32_t swaps = 1; swaps <= 6; swaps++) {
        for (uint32_t keeps = 0; keeps < swaps; keeps++) {
            std::vector<uint32_t> memory(SwapPace::kBytes / 4);
            SwapPace pace;
            pace.use(memory.data());
            for (uint32_t i = 0; i < swaps; i++) { pace.begin(100 * i, &pace, i, i, 100 * i); }
            pace.end(1'000, keeps);
            XCTAssertEqual(header(memory).count, swaps - keeps);
            XCTAssertEqual(pace.isOpen(), keeps != 0);
            pace.told(2'000, 7);
            if (keeps != 0) { pace.end(2'000); }
            XCTAssertEqual(header(memory).count, swaps);
            for (uint32_t i = 0; i < swaps; i++) {
                const SwapPace::Record &r = record(memory, i);
                const bool stays = i >= swaps - keeps;
                XCTAssert(r.arrived == 100 * i && r.row == i && r.who >> 24 == i && r.ended == (stays ? 2'000 : 1'000) - 100 * i, @"%u of %u, %u kept", i, swaps, keeps);
                XCTAssertEqual(r.who >> 18 & 1, i != 0 && i != swaps - keeps);       // joined to the one before it
                XCTAssert(!stays || r.told == 2'007 - 100 * i);
            }
        }
    }
}

static const SwapPace::Header &header(const std::vector<uint32_t> &memory) { return *reinterpret_cast<const SwapPace::Header *>(memory.data()); }
static const SwapPace::Record &record(const std::vector<uint32_t> &memory, uint32_t n) { return reinterpret_cast<const SwapPace::Record *>(&header(memory) + 1)[n]; }

- (void)testOneSwap
{
    std::vector<uint32_t> memory(SwapPace::kBytes / 4 + 1, 0xdeadbeef);
    SwapPace pace;
    XCTAssertFalse(pace.isUsed());
    pace.use(memory.data());
    XCTAssertTrue(pace.isUsed() && !pace.isOpen());
    XCTAssertEqual(header(memory).version, 4u);
    XCTAssertEqual(header(memory).bytes, 56u);
    XCTAssertEqual(header(memory).records, 512u);
    XCTAssertEqual(header(memory).count, 0u);
    int thread = 0, surface = 0;
    pace.begin(0x1'0000'0005, &thread, 0x83, 700, 0x1'0000'0006);
    XCTAssertTrue(pace.isOpen());
    pace.wanted(-5, 0x1'0000'0009);                             // looked up 4 us after it came: another thread may take it
    pace.theirs(-15'004, 0x1'0000'0009);
    pace.surface(&surface);
    pace.turned(0x1'0000'0007);
    pace.copied(0x1'0000'0105, 99, 740);
    pace.looked(0x1'0000'0205, 12);
    XCTAssertEqual(header(memory).count, 0u);
    pace.told(0x1'0000'4005, -300);
    pace.end(0x1'0000'4005);
    XCTAssertFalse(pace.isOpen());
    XCTAssertEqual(header(memory).count, 1u);
    const SwapPace::Record &r = record(memory, 0);
    XCTAssertEqual(r.arrived, 5u);
    XCTAssertEqual(r.taken, 1u);
    XCTAssertEqual(r.turned, 2u);
    XCTAssertEqual(r.copied, 0x100u);
    XCTAssertEqual(r.looked, 0x200u);
    XCTAssertEqual(r.ended, 0x4000u);
    XCTAssertEqual(r.written, 99u);
    XCTAssertEqual(r.news, 12u);
    XCTAssertEqual(r.who, 0x83000101u);
    XCTAssertEqual(r.row, 700u);
    XCTAssertEqual(r.rowThen, 740u);
    XCTAssertEqual(static_cast<int32_t>(r.wanted), -1);
    XCTAssertEqual(static_cast<int32_t>(r.theirs), -15'000);
    XCTAssertEqual(r.told, 0x4000u - 300);
    XCTAssertEqual(memory.back(), 0xdeadbeef);
}

/// The next one has nothing of the one before
- (void)testNothingDrawn
{
    std::vector<uint32_t> memory(SwapPace::kBytes / 4);
    SwapPace pace;
    pace.use(memory.data());
    pace.begin(10, nullptr, 1, 0, 10);
    pace.surface(&pace);
    pace.copied(20, 5, 3);
    pace.looked(30, 1);
    pace.end(40);
    pace.begin(50, &pace, 2, SwapPace::kNoRow, 50);
    pace.end(70);
    const SwapPace::Record &r = record(memory, 1);
    XCTAssertEqual(r.copied + r.looked + r.turned + r.written, 0u);
    XCTAssertEqual(r.news, SwapPace::kNotDrawn);
    XCTAssertEqual(r.who, 0x02000001u);
    XCTAssertEqual(r.row, SwapPace::kNoRow);
    XCTAssertEqual(r.rowThen, SwapPace::kNoRow);
    XCTAssertEqual(r.wanted, SwapPace::kNoTime);
    XCTAssertEqual(r.told, SwapPace::kNoTime);
    pace.begin(80, &pace, 2, 0, 80);
    pace.wanted(1ll << 40, 0);
    pace.told(80, -(1ll << 40));
    pace.end(80);
    XCTAssertEqual(record(memory, 2).wanted, 0x7fffffffu);
    XCTAssertEqual(static_cast<int32_t>(record(memory, 2).told), -0x7fffffff);
    XCTAssertEqual(r.ended, 20u);
}

- (void)testTheRingKeepsTheLast512
{
    std::vector<uint32_t> memory(SwapPace::kBytes / 4 + 1, 0xdeadbeef);
    SwapPace pace;
    pace.use(memory.data());
    for (uint32_t i = 0; i < 1300; i++) {
        pace.begin(i, nullptr, 0, i, i);
        pace.end(i);
    }
    XCTAssertEqual(header(memory).count, 1300u);
    for (uint32_t i = 1300 - 512; i < 1300; i++) {
        XCTAssertEqual(record(memory, i % 512).row, i);
    }
    XCTAssertEqual(memory.back(), 0xdeadbeef);
}

- (void)testThreadsAndSurfacesAreOnlyNumbered
{
    std::vector<uint32_t> memory(SwapPace::kBytes / 4);
    SwapPace pace;
    pace.use(memory.data());
    char many[17];
    for (uint32_t i = 0; i < 34; i++) {
        pace.begin(0, &many[i % 17], 0, 0, 0);
        pace.surface(&many[16 - i % 17]);
        pace.end(0);
        const uint32_t number = i % 17 < 15 ? i % 17 + 1 : 0;           // the 16th and 17th have none
        XCTAssertEqual(record(memory, i).who, number | number << 8);
    }
}

/// By turns of four seconds; and only one without news in a row, a picture between them or not
- (void)testGoesAtOnce
{
    std::vector<uint32_t> memory(SwapPace::kBytes / 4);
    for (const bool isInTurn : { false, true }) {
        SwapPace pace;
        pace.use(memory.data(), isInTurn);
        for (uint64_t turn = 0; turn < 4; turn++) {
            const bool isSwift = isInTurn && turn % 2 == 1;
            constexpr uint32_t kNews[] = { 5, 0, 5, 0, 0, 0, SwapPace::kNotDrawn, SwapPace::kNotDrawn, 1, SwapPace::kNotDrawn, 1, 1 };
            constexpr bool kGoes[] = { false, true, false, true, false, true, false, true, false, true, false, false };
            for (uint32_t i = 0; i < 12; i++) {
                pace.begin(turn * SwapPace::kTurn + (i == 11 ? SwapPace::kTurn - 1 : i), nullptr, 0, 0, turn * SwapPace::kTurn + (i == 11 ? SwapPace::kTurn - 1 : i));
                if (kNews[i] != SwapPace::kNotDrawn) {
                    pace.looked(turn * SwapPace::kTurn + i, kNews[i]);
                }
                XCTAssertEqual(pace.goesAtOnce(), isSwift && kGoes[i]);
                pace.end(turn * SwapPace::kTurn + i);
                XCTAssertEqual(record(memory, header(memory).count - 1).who >> 16 & 1, isSwift ? 1u : 0u);
            }
        }
    }
}

/// A picture shown from where it lies: said so, news, and no time for a copying; the next one's record has nothing of it
- (void)testShownFromWhereItLies
{
    std::vector<uint32_t> memory(SwapPace::kBytes / 4);
    SwapPace pace;
    pace.use(memory.data());
    pace.begin(1000, nullptr, 1, 5, 1000);
    pace.straight(1040, 77);
    pace.end(9000);
    pace.begin(10000, nullptr, 1, 6, 10000);
    pace.end(10001);
    const auto &straight = record(memory, 0), &next = record(memory, 1);
    XCTAssertEqual(straight.who >> 19 & 1, 1u);
    XCTAssertEqual(straight.rowThen, 77u);
    XCTAssertEqual(straight.turned, 40u);
    XCTAssertEqual(straight.copied, 40u);
    XCTAssertEqual(straight.looked, 40u);
    XCTAssertEqual(straight.news, 1u);
    XCTAssertEqual(straight.written, 0u);
    XCTAssertEqual(straight.ended, 8000u);
    XCTAssertEqual(next.who >> 19 & 1, 0u);
    XCTAssertEqual(next.news, SwapPace::kNotDrawn);
}

/// Another pointer, another place, or another drawing in it: all of that must be seen, so such a swap waits
- (void)testThePointerIsNews
{
    std::vector<uint32_t> memory(SwapPace::kBytes / 4);
    SwapPace pace;
    pace.use(memory.data(), true);
    const char one = 0, other = 0;
    const struct { const void *surface; uint32_t seed; int x, y; bool isNew; } swaps[] = { { nullptr, 0, 0, 0, false }, { nullptr, 1, 2, 3, false }, { &one, 1, 2, 3, true }, { &one, 1, 2, 3, false }, { &one, 1, 2, 4, true },
        { &one, 1, 2, 4, false }, { &one, 1, 3, 4, true }, { &one, 2, 3, 4, true }, { &one, 2, 3, 4, false }, { &other, 2, 3, 4, true }, { nullptr, 2, 3, 4, true }, { nullptr, 5, 6, 7, false } };
    bool went = false;
    for (const auto &swap : swaps) {
        pace.begin(SwapPace::kTurn, nullptr, 2, 0, SwapPace::kTurn);
        pace.pointer(swap.surface, swap.seed, swap.x, swap.y);
        pace.looked(SwapPace::kTurn, 0);
        went = !swap.isNew && !went;
        XCTAssertEqual(pace.goesAtOnce(), went);
        pace.end(SwapPace::kTurn);
        XCTAssertEqual(record(memory, header(memory).count - 1).who >> 17 & 1, swap.isNew ? 1u : 0u);
    }
}

@end
