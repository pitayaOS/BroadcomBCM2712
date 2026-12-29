//
//  StraightPictureTests.mm
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include <set>
#include <string>
#include <vector>
#include "../../BroadcomBCM2712Display/StraightPicture.hpp"

using namespace Display;

@interface StraightPictureTests : XCTestCase
@end

@implementation StraightPictureTests

/// Every single thing that is not as it has to be is a reason of its own, and of several the one comes first that lies in the picture itself
- (void)testWhichWay
{
    const StraightPicture good = { 0x3000000000, 3840, 2160, 15360, 'BGRA', 0x44 };
    XCTAssertTrue(good.way(3840, 2160) == Way::straight);
    StraightPicture other = good;
    other.memoryType = 0xff;
    XCTAssertTrue(other.way(3840, 2160) == Way::cached);
    other.address = 0;
    XCTAssertTrue(other.way(3840, 2160) == Way::pieces);
    XCTAssertTrue(good.way(3840, 2161) == Way::size);
    XCTAssertTrue(good.way(3841, 2160) == Way::size);
    XCTAssertTrue(other.way(1920, 1080) == Way::size);
    other.format = '420v';
    XCTAssertTrue(other.way(1920, 1080) == Way::format);
    XCTAssertTrue(StraightPicture {}.way(0, 0) == Way::format);
}

- (void)testEachWayHasItsName
{
    std::set<std::string> names;
    for (uint32_t i = 0; i < static_cast<uint32_t>(Way::kWays); i++) {
        names.insert(nameOf(static_cast<Way>(i)));
    }
    XCTAssertEqual(names.size(), static_cast<size_t>(Way::kWays));
    XCTAssertEqual(names.count("?"), 0u);
}

/// Every dot of the picture is seen by some turn, and nothing beside it by any
- (void)testSums
{
    for (uint32_t height : { 1u, 31u, 32u, 33u, 90u, 1080u }) {
        const uint32_t width = 40, row = 48;
        std::vector<uint32_t> dots(row * height, 0x11);
        const StraightPicture picture = { 0x1000, width, height, 4 * row, 'BGRA', 0x44 };
        const auto sums = [&] {
            std::vector<uint64_t> all;
            for (uint32_t turn = 0; turn < height / StraightPicture::kRows + 1; turn++) {
                all.push_back(picture.sum(reinterpret_cast<const uint8_t *>(dots.data()), turn));
            }
            return all;
        };
        const auto before = sums();
        XCTAssertTrue(before == sums());
        XCTAssertEqual(picture.sum(reinterpret_cast<const uint8_t *>(dots.data()), static_cast<uint32_t>(before.size())), before[0]);
        for (uint32_t y = 0; y < height; y += height > 100 ? 7 : 1) {
            for (uint32_t x : { 0u, 17u, width - 1, width, row - 1 }) {
                dots[y * row + x] ^= 0x01000000;
                const auto after = sums();
                uint32_t others = 0;
                for (size_t i = 0; i < before.size(); i++) {
                    others += before[i] != after[i];
                }
                XCTAssertEqual(others, x < width ? 1u : 0u, @"%u, %u of %u rows", x, y, height);
                dots[y * row + x] ^= 0x01000000;
            }
        }
    }
}

@end
