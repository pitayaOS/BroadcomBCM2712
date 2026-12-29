//
//  LostTests.mm
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What the kext takes a frame to have held that no helper gave an answer for (Lost.h), on made-up frames: each kind of unit, each size of the length, and frames that are cut off or changed
//  anywhere. A read beyond a frame's end ends the tests (Exact.hpp).
//

#import <XCTest/XCTest.h>
#include <random>
#include <vector>
#include "../../BroadcomBCM2712HEVC/Lost.h"
#include "Exact.hpp"

namespace {

using Bytes = std::vector<uint8_t>;

uint32_t look(const Bytes &frame, uint32_t lengthSize)
{
    static Exact exact(16384);
    return lostUnits(exact.copy(frame), uint32_t(frame.size()), lengthSize);
}
void unit(Bytes &to, uint32_t lengthSize, uint32_t type, uint32_t temporal = 1, uint32_t layer = 0, uint32_t bytes = 5)
{
    for (uint32_t i = lengthSize; i--;) to.push_back(uint8_t(bytes >> (8 * i)));
    to.push_back(uint8_t(type << 1 | layer >> 5));
    to.push_back(uint8_t(layer << 3 | temporal));
    for (uint32_t i = 2; i < bytes; i++) to.push_back(0xff);
}

constexpr uint32_t none = kLostPicture | kLostKey;      // a frame without any slice had one when it was made, and nobody knows which

} // namespace

@interface LostTests : XCTestCase
@end

@implementation LostTests

- (void)testEachKindOfUnit
{
    for (uint32_t size : { 1u, 2u, 4u }) {
        for (uint32_t type = 0; type < 64; type++) {
            for (uint32_t temporal = 1; temporal < 4; temporal++) {
                // H.265, 8.3.1: the numbers are counted from a picture of the lowest layer that is no leading one (6 to 9) and to which others of its layer may refer (odd below 16)
                const uint32_t want = type < 16 ? kLostPicture | (temporal == 1 && (type == 1 || type == 3 || type == 5) ? kLostBase : 0)
                    : type < 24 || type == 36 || type == 37 ? kLostPicture | kLostKey : none | (type == 32 ? kLostVPS : type == 33 ? kLostSPS : type == 34 ? kLostPPS : 0);
                Bytes frame, other;
                unit(frame, size, type, temporal);
                XCTAssertEqual(look(frame, size), want, @"a unit of kind %u, layer %u", type, temporal);
                unit(other, size, type, temporal, 33);
                XCTAssertEqual(look(other, size), none, @"one of another layer, kind %u", type);
            }
        }
    }
}

/// An ordinary picture that nothing is counted from, with other units before or behind it; and all of it cut anywhere
- (void)testAPictureWithAnotherUnit
{
    const struct { uint32_t type, bit; } others[] = { { 33, kLostSPS }, { 34, kLostPPS }, { 32, kLostVPS }, { 36, kLostKey }, { 37, kLostKey }, { 39, 0 } };
    for (uint32_t size : { 1u, 2u, 4u }) {
        for (const auto &other : others) {
            for (bool behind : { false, true }) {
                Bytes frame;
                if (!behind) unit(frame, size, other.type);
                unit(frame, size, 0, 2);
                if (behind) unit(frame, size, other.type);
                const uint32_t whole = kLostPicture | other.bit;
                XCTAssertEqual(look(frame, size), whole, @"an ordinary picture with a unit of kind %u", other.type);
                for (size_t cut = 1; cut < frame.size(); cut++) {
                    const uint32_t got = look(Bytes(frame.begin(), frame.begin() + long(cut)), size);
                    // Between the two units nobody sees a cut. Anywhere else nobody can say what is missing
                    const bool good = cut == size + 5 ? !(got & ~(whole | none)) && got & kLostPicture : (got & kLostUnknown) == kLostUnknown;
                    XCTAssertTrue(good, @"cut after %zu of %zu: %x", cut, frame.size(), got);
                }
            }
        }
    }
}

- (void)testFramesThatAreNone
{
    XCTAssertEqual(look({}, 4), none, @"an empty frame");
    XCTAssertEqual(look({ 0, 0, 2, 2, 1 }, 3), uint32_t(kLostUnknown), @"a length of three bytes");
    XCTAssertEqual(look({ 2, 1 }, 0), uint32_t(kLostUnknown), @"no length at all");
    XCTAssertEqual(look({ 0, 0, 0, 1, 2 }, 4), uint32_t(kLostUnknown), @"a unit without its header");
    XCTAssertEqual(look({ 0xff, 0xff, 0xff, 0xff, 2, 1 }, 4), uint32_t(kLostUnknown), @"the highest length");
    XCTAssertEqual(look({ 0, 0, 0, 2, 0x82, 1 }, 4), uint32_t(kLostUnknown), @"a header that is none");
    XCTAssertEqual(look({ 0, 0, 0, 2, 2, 0 }, 4), uint32_t(kLostUnknown), @"a header without its last bits");
    const struct { uint8_t type; uint32_t bit; } sets[] = { { 32, kLostVPS }, { 33, kLostSPS }, { 34, kLostPPS }, { 35, 0 } };
    for (const auto &set : sets) {
        const uint8_t first = uint8_t(set.type << 1);
        XCTAssertEqual(look({ 0, 0, 0, 2, first, 0 }, 4), kLostUnknown | set.bit, @"a set without its last bits, kind %u", set.type);
        XCTAssertEqual(look({ 0, 0, 0, 2, uint8_t(first | 0x80), 1 }, 4), kLostUnknown | set.bit, @"a set with the forbidden bit, kind %u", set.type);
        XCTAssertEqual(look({ 0, 0, 0, 2, 0x82, 1, 0, 0, 0, 2, first, 1 }, 4), kLostUnknown | set.bit, @"a set behind a header that is none, kind %u", set.type);
        XCTAssertEqual(look({ 0, 0, 0, 2, first, 8 }, 4), uint32_t(kLostUnknown), @"a set of another layer without its last bits, kind %u", set.type);
    }
}

- (void)testWhatNeedNotBeReadBehindALoss
{
    for (uint32_t lost = 0; lost < 64; lost++) {
        for (uint32_t units = 0; units < 64; units++) {
            const bool counted = lost & (kLostBase | kLostKey), key = units & kLostKey, sets = units & (kLostVPS | kLostSPS | kLostPPS);
            XCTAssertEqual(lostUseless(lost, units) != 0, counted && !key && !sets, @"lost %x, units %x", lost, units);
        }
    }
}

- (void)testTheMostUnits
{
    Bytes many;
    for (int i = 0; i < kLostMostUnits; i++) unit(many, 1, 0, 2, 0, 2);
    XCTAssertEqual(look(many, 1), uint32_t(kLostPicture), @"as many units as are looked at");
    unit(many, 1, 34, 1, 0, 2);
    XCTAssertEqual(look(many, 1), uint32_t(kLostUnknown), @"one more");
}

/// Whatever comes, there was a picture in it, and nothing behind its end is read
- (void)testBytesChangedAtRandom
{
    std::minstd_rand random(1);
    long without = 0;
    for (int i = 0; i < 300000; i++) {
        Bytes frame;
        for (uint32_t k = random() % 6 + 1; k; k--) {
            const uint32_t type = random() % 64, temporal = 1 + random() % 7, layer = random() % 2, bytes = 2 + random() % 20;
            unit(frame, 4, type, temporal, layer, bytes);
        }
        for (uint32_t k = random() % 4; k; k--) {
            const size_t at = random() % frame.size();
            frame[at] = uint8_t(random() >> 8);
        }
        frame.resize(frame.size() - random() % frame.size());
        without += !(look(frame, 4) & kLostPicture);
    }
    XCTAssertEqual(without, 0);
}

@end
