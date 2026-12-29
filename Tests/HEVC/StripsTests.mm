//
//  StripsTests.mm
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Strips.hpp on planes of random samples, held against a plain account of the layout that goes from sample to sample. This shows that the code does what the account says. That the decoder
//  writes its pictures so was seen in recordings, which are not here.
//

#import <XCTest/XCTest.h>
#include <random>
#include <type_traits>
#include <vector>
#include "../../BroadcomBCM2712HEVC/Strips.hpp"

using namespace BroadcomBCM2712HEVC;

namespace {

/// The plain account. A strip is 128 bytes wide and as tall as the plane. 8 bits: a sample is a byte. Above: three samples in 32 bits, lower byte first, so 96 in a strip's row
uint16_t sampleAt(const std::vector<uint8_t> &strips, bool deep, uint32_t down, uint32_t x, uint32_t y)
{
    const uint32_t inRow = deep ? 96 : 128;
    const size_t row = size_t(x / inRow) * down * 128 + size_t(y) * 128;
    if (!deep) return strips[row + x % 128];
    const uint8_t *word = &strips[row + x % 96 / 3 * 4];
    return (uint32_t(word[0]) | uint32_t(word[1]) << 8 | uint32_t(word[2]) << 16 | uint32_t(word[3]) << 24) >> (10 * (x % 96 % 3)) & 0x3ff;
}

struct PlaneSize { uint32_t across, down; };
/// Ordinary planes, and those around the width of a strip
const PlaneSize sizes[] = {
    { 1920, 1088 }, { 1920, 544 }, { 416, 240 }, { 640, 360 }, { 1, 1 }, { 2, 3 }, { 95, 5 }, { 96, 5 }, { 97, 5 }, { 127, 4 }, { 128, 4 }, { 129, 4 }, { 191, 7 }, { 192, 7 }, { 193, 7 }, { 256, 1 }, { 1000, 17 }
};

// Both kinds with one name: Sample is uint8_t for 8 bits and uint16_t above, where the samples can be shifted
template <class Sample> constexpr bool isDeep = std::is_same_v<Sample, uint16_t>;
template <class Sample> bool out(const Strips &s, const std::vector<uint8_t> &from, Sample *to, size_t samples, size_t row, uint32_t shift)
{
    if constexpr (isDeep<Sample>) return s.out(from.data(), from.size(), to, samples, row, shift); else return s.out(from.data(), from.size(), to, samples, row);
}
template <class Sample> bool part(const Strips &s, const std::vector<uint8_t> &from, uint32_t left, uint32_t top, uint32_t wide, uint32_t tall, Sample *to, size_t samples, size_t row, uint32_t shift)
{
    if constexpr (isDeep<Sample>) return s.out(from.data(), from.size(), left, top, wide, tall, to, samples, row, shift);
    else return s.out(from.data(), from.size(), left, top, wide, tall, to, samples, row);
}
template <class Sample> bool in(const Strips &s, const Sample *from, size_t samples, size_t row, uint32_t shift, std::vector<uint8_t> &to)
{
    if constexpr (isDeep<Sample>) return s.in(from, samples, row, shift, to.data(), to.size()); else return s.in(from, samples, row, to.data(), to.size());
}

/// What is wrong, or nil
template <class Sample> NSString *tryPlane(PlaneSize size, uint32_t shift, std::minstd_rand &random)
{
    constexpr bool deep = isDeep<Sample>;
    constexpr Sample mark = Sample(0xa5a5);
    const Strips strips = { size.across, size.down, deep };
    if (strips.bytes() != uint64_t((size.across + (deep ? 95 : 127)) / (deep ? 96 : 128)) * 128 * size.down) return @"the size of the buffer";

    // Into the strips
    const size_t row = size.across + random() % 9, samples = row * (size.down - 1) + size.across;
    std::vector<Sample> plane(samples);
    for (Sample &one : plane) one = Sample((random() >> 8 & (deep ? 0x3ff : 0xff)) << shift);
    std::vector<uint8_t> buffer(strips.bytes(), 0xff);
    if (!in(strips, plane.data(), samples, row, shift, buffer)) return @"in refused";
    size_t wrong = 0;
    for (uint32_t y = 0; y < size.down; y++) {
        for (uint32_t x = 0; x < strips.count() * strips.inRow(); x++) wrong += sampleAt(buffer, deep, size.down, x, y) != (x < size.across ? plane[row * y + x] >> shift : 0);
    }
    if (wrong) return [NSString stringWithFormat:@"in: %zu samples", wrong];

    // And out again, with a mark behind the last sample that has to stay
    const size_t row2 = size.across + random() % 9, samples2 = row2 * (size.down - 1) + size.across;
    std::vector<Sample> back(samples2 + 1, mark);
    if (!out(strips, buffer, back.data(), samples2, row2, shift)) return @"out refused";
    for (uint32_t y = 0; y < size.down; y++) {
        for (uint32_t x = 0; x < row2 && row2 * y + x <= samples2; x++) wrong += back[row2 * y + x] != (x < size.across ? plane[row * y + x] : mark);
    }
    if (wrong || back[samples2] != mark) return [NSString stringWithFormat:@"out: %zu samples", wrong];

    // Parts of it, as a film that shows less than it codes needs them
    for (int round = 0; round < 40; round++) {
        const uint32_t left = uint32_t(random() % (size.across + 1)), top = uint32_t(random() % (size.down + 1));
        const uint32_t wide = uint32_t(random() % (size.across - left + 1)), tall = uint32_t(random() % (size.down - top + 1));
        const size_t partRow = wide + random() % 9, partSamples = tall ? partRow * (tall - 1) + wide : 0;
        std::vector<Sample> some(partSamples + 1, mark);
        if (!part(strips, buffer, left, top, wide, tall, some.data(), partSamples, partRow, shift)) return @"a part was refused";
        for (uint32_t y = 0; y < tall; y++) for (uint32_t x = 0; x < wide; x++) wrong += some[partRow * y + x] != plane[row * (top + y) + left + x];
        if (wrong || some[partSamples] != mark) return [NSString stringWithFormat:@"the part %u x %u at %u, %u: %zu samples", wide, tall, left, top, wrong];
        // One sample more than there is
        if (part(strips, buffer, left, top, size.across - left + 1, tall, some.data(), SIZE_MAX, size_t(size.across) + 1, shift)) return @"a part that is too wide was taken";
        if (part(strips, buffer, left, top, wide, size.down - top + 1, some.data(), SIZE_MAX, partRow, shift)) return @"a part that is too tall was taken";
    }

    // A side that is too small
    if (out(strips, buffer, back.data(), samples2 - 1, row2, shift) || out(strips, buffer, back.data(), samples2, size.across - 1, shift)) return @"out into too little was taken";
    if (in(strips, plane.data(), samples - 1, row, shift, buffer) || in(strips, plane.data(), samples, size.across - 1, shift, buffer)) return @"in from too little was taken";
    buffer.pop_back();
    if (out(strips, buffer, back.data(), samples2, row2, shift) || in(strips, plane.data(), samples, row, shift, buffer)) return @"a buffer that is too small was taken";
    return nil;
}

} // namespace

@interface StripsTests : XCTestCase
@end

@implementation StripsTests

- (void)testPlanesOfEightBits
{
    std::minstd_rand random(1);
    for (PlaneSize size : sizes) XCTAssertNil(tryPlane<uint8_t>(size, 0, random), @"%u x %u", size.across, size.down);
}

/// Shifted by 6 is how a surface of macOS has 10 bits
- (void)testPlanesOfTenBits
{
    std::minstd_rand random(2);
    for (PlaneSize size : sizes) for (uint32_t shift : { 0u, 6u }) XCTAssertNil(tryPlane<uint16_t>(size, shift, random), @"%u x %u, shifted by %u", size.across, size.down, shift);
}

- (void)testTheWrongKindIsRefused
{
    const Strips plain = { 96, 2, false }, deep = { 96, 2, true };
    std::vector<uint8_t> buffer(256), bytes(192);
    std::vector<uint16_t> words(192);
    XCTAssertFalse(deep.out(buffer.data(), buffer.size(), bytes.data(), bytes.size(), 96));
    XCTAssertFalse(deep.in(bytes.data(), bytes.size(), 96, buffer.data(), buffer.size()));
    XCTAssertFalse(plain.out(buffer.data(), buffer.size(), words.data(), words.size(), 96, 0));
    XCTAssertFalse(plain.in(words.data(), words.size(), 96, 0, buffer.data(), buffer.size()));
    XCTAssertFalse(deep.out(buffer.data(), buffer.size(), words.data(), words.size(), 96, 7), @"a shift that pushes bits out");
}

@end
