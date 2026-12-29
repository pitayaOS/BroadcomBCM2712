//
//  PointerListTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs PointerList.hpp on the Mac. That real lists look like this is known from our own recording: see PointerList.hpp.
//

#import <XCTest/XCTest.h>
#include <initializer_list>
#include "../../BroadcomBCM2712Display/PointerList.hpp"

using namespace Display;

@interface PointerListTests : XCTestCase
@end

@implementation PointerListTests

/// Every place around a small picture, dot for dot: what the words say is shown where the image has it, and nothing beside the picture
- (void)testItIsCutAtEachEdge
{
    constexpr int32_t kWide = 20, kHigh = 14, kOwn = 6, kOwnHigh = 5;
    constexpr uint32_t kRow = 40;
    for (int32_t x = -9; x < kWide + 3; x++) {
        for (int32_t y = -8; y < kHigh + 3; y++) {
            const PointerLayer layer = { 0x812345000, kOwn, kOwnHigh, kRow, x, y };
            const PointerList list = PointerList::of(layer, kWide, kHigh);
            uint32_t dots = 0, wanted = 0;
            for (int32_t sy = 0; sy < kHigh; sy++) {
                for (int32_t sx = 0; sx < kWide; sx++) {
                    const bool isWanted = sx >= x && sx < x + kOwn && sy >= y && sy < y + kOwnHigh;
                    const int32_t left = list.words[1] & 0xffff, top = list.words[1] >> 16;
                    const bool isShown = list.isThere && sx >= left && sx <= left + static_cast<int32_t>(list.words[3] & 0xffff) && sy >= top && sy <= top + static_cast<int32_t>(list.words[3] >> 16);
                    XCTAssertEqual(isShown, isWanted, @"%d, %d", x, y);
                    wanted += isWanted;
                    if (isShown) {
                        dots++;
                        const uint64_t at = (static_cast<uint64_t>(list.words[5]) << 32 | list.words[6]) + static_cast<uint32_t>(sy - top) * list.words[7] + 4u * static_cast<uint32_t>(sx - left);
                        XCTAssertEqual(at, layer.address + static_cast<uint32_t>(sy - y) * kRow + 4u * static_cast<uint32_t>(sx - x));
                    }
                }
            }
            XCTAssertEqual(list.isThere, wanted != 0);
            XCTAssertEqual(dots, wanted);
        }
    }
}

- (void)testEachPartIsInItsPlace
{
    const PointerList list = PointerList::of({ 0x212345000, 64, 64, 256, 100, 200 }, 1920, 1080);
    XCTAssertTrue(list.isThere);
    XCTAssertEqual(list.words[0], 0x4900c007u);
    XCTAssertEqual(list.words[1], 200u << 16 | 100);
    XCTAssertEqual(list.words[2], 0x2000fff0u);
    XCTAssertEqual(list.words[3], 63u << 16 | 63);
    XCTAssertEqual(list.words[5], 2u);
    XCTAssertEqual(list.words[8], 0x80000000u);
}

- (void)testWhatCannotBeShownIsNotThere
{
    const PointerLayer good = { 0x2000, 128, 128, 512, 0, 0 };
    XCTAssertTrue(PointerList::isPossible(good));
    PointerLayer bad[5] = { good, good, good, good, good };
    bad[0].width = 129;
    bad[1].height = 129;
    bad[2].width = 0;
    bad[3].address = 1ull << 40;
    bad[4].rowBytes = 508;
    for (const PointerLayer &layer : bad) {
        XCTAssertFalse(PointerList::isPossible(layer));
        XCTAssertFalse(PointerList::of(layer, 1920, 1080).isThere);
    }
    for (int32_t far : { INT32_MIN, INT32_MAX }) {
        PointerLayer away = good;
        away.x = far;
        XCTAssertFalse(PointerList::of(away, 1920, 1080).isThere);
        away.x = 0;
        away.y = far;
        XCTAssertFalse(PointerList::of(away, 1920, 1080).isThere);
    }
}

@end
