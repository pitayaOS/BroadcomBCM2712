//
//  PictureColoursTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs PictureColours.hpp on the Mac: what the port makes of a colour by its words is compared with the same reckoned in floating point.
//

#import <XCTest/XCTest.h>
#include <cmath>
#include <random>
#include "../../BroadcomBCM2712Display/PictureColours.hpp"

using namespace Display;
using Compositor::ColorMatrix;

namespace {

/// A colour of 8 bits as it leaves the port, in steps of 8 bits. The block counts its colours one place on, as measured on a D0
double through(const PortColours &c, int row, const double (&in)[3])
{
    const auto part = [](uint32_t word, int shift) { return static_cast<double>(static_cast<int16_t>(word >> shift)); };
    const int at = (row + 1) % 3;
    return (part(c.words[2 * at], 0) * in[2] + part(c.words[2 * at], 16) * in[0] + part(c.words[2 * at + 1], 0) * in[1]) / PortColours::kOne + part(c.words[2 * at + 1], 16) / 64;
}

int64_t fixed(double value) { return std::llround(value * 4294967296.0); }

bool areSame(const PortColours &a, const PortColours &b)
{
    bool is = a.control == b.control && a.extra == b.extra && a.channels == b.channels && a.order == b.order;
    for (int i = 0; i < 6; i++) {
        is = is && a.words[i] == b.words[i];
    }
    return is;
}

} // namespace

@interface PictureColoursTests : XCTestCase
@end

@implementation PictureColoursTests

- (void)testNothingLeavesTheWordsAsTheyWere
{
    ColorMatrix plain = {};
    for (int i = 0; i < 3; i++) {
        plain.factors[i][i] = ColorMatrix::kOne;
    }
    for (const ColorMatrix *filter : { static_cast<const ColorMatrix *>(nullptr), static_cast<const ColorMatrix *>(&plain) }) {
        for (const bool isLimited : { false, true }) {
            PictureColours c;
            PortColours words;
            XCTAssertTrue(PictureColours::of(filter, c) && c.changesNothing() && c.words(isLimited, words));
            XCTAssertTrue(areSame(words, PortColours::rgb(isLimited)));
        }
    }
}

- (void)testFilterThenRange
{
    std::mt19937 dice(5);
    std::uniform_real_distribution<double> part(-1, 1);
    for (int i = 0; i < 20'000; i++) {
        ColorMatrix m;
        double before[3], after[3], f[3][3];
        for (int row = 0; row < 3; row++) {
            m.before[row] = fixed(before[row] = part(dice) / 4);
            m.after[row] = fixed(after[row] = part(dice) / 4);
            for (int column = 0; column < 3; column++) {
                m.factors[row][column] = fixed(f[row][column] = part(dice));
            }
        }
        PictureColours c;
        XCTAssertTrue(PictureColours::of(&m, c));
        for (const bool isLimited : { false, true }) {
            PortColours words;
            XCTAssertTrue(c.words(isLimited, words));
            const double in[3] = { static_cast<double>(dice() % 256), static_cast<double>(dice() % 256), static_cast<double>(dice() % 256) };
            for (int row = 0; row < 3; row++) {
                double x = after[row];
                for (int column = 0; column < 3; column++) {
                    x += f[row][column] * (in[column] / 255 + before[column]);
                }
                const double wanted = isLimited ? 16 + 219 * x : 255 * x;
                if (std::fabs(through(words, row, in) - wanted) > 0.06) {
                    XCTFail(@"row %d is %f and not %f", row, through(words, row, in), wanted);
                    return;
                }
            }
        }
    }
}

/// Nine numbers and three offsets, all different, against words that are written out: red's row is the block's second, and red's column the second in it
- (void)testEachNumberHasItsPlaceInTheBlock
{
    ColorMatrix m = {};
    for (int i = 0; i < 9; i++) {
        m.factors[i / 3][i % 3] = (i + 1) * ColorMatrix::kOne / 8192;       // 1 to 9 of the block's own steps: red's from red is 1, from green 2
    }
    for (int i = 0; i < 3; i++) {
        m.after[i] = (i + 1) * 16 * ColorMatrix::kOne / (255 * 64);         // 16, 32 and 48 of its steps
    }
    PictureColours c;
    PortColours words;
    XCTAssertTrue(PictureColours::of(&m, c) && c.words(false, words));
    const uint32_t wanted[6] = { 7 << 16 | 9, 48 << 16 | 8, 1 << 16 | 3, 16 << 16 | 2, 4 << 16 | 6, 32 << 16 | 5 };
    for (int i = 0; i < 6; i++) {
        XCTAssertEqual(words.words[i], wanted[i], @"word %d", i);
    }
}

/// Night Shift's matrix on a D0 before the numbers were put where the block looks for them: white came out as 173, 87, 254 in place of 255, 173, 87, and blue as 171 of blue, 73 of red and 8 of green
- (void)testWhatWasMeasured
{
    const double f[3][3] = { { 172, 73, 9 }, { 0, 177, 1 }, { 0, 0, 156 } };
    ColorMatrix m = {};
    for (int i = 0; i < 9; i++) {
        m.factors[i / 3][i % 3] = fixed(f[i / 3][i % 3] / 255);
    }
    PictureColours c;
    PortColours words;
    XCTAssertTrue(PictureColours::of(&m, c) && c.words(false, words));
    const double red[3] = { 255, 0, 0 }, green[3] = { 0, 255, 0 }, blue[3] = { 0, 0, 255 };
    XCTAssertEqualWithAccuracy(through(words, 0, red), 172, 0.1);
    XCTAssertEqualWithAccuracy(through(words, 0, green), 73, 0.1);
    XCTAssertEqualWithAccuracy(through(words, 0, blue), 9, 0.1);
    XCTAssertEqualWithAccuracy(through(words, 1, green), 177, 0.1);
    XCTAssertEqualWithAccuracy(through(words, 2, blue), 156, 0.1);
}

- (void)testGreysStayGreyUnderAGreyFilter
{
    const ColorMatrix grey = { {}, { { fixed(0.2126), fixed(0.7152), fixed(0.0722) }, { fixed(0.2126), fixed(0.7152), fixed(0.0722) }, { fixed(0.2126), fixed(0.7152), fixed(0.0722) } }, {} };
    PictureColours c;
    PortColours words;
    XCTAssertTrue(PictureColours::of(&grey, c) && c.words(false, words));
    for (int step = 0; step < 256; step++) {
        const double in[3] = { static_cast<double>(step), static_cast<double>(step), static_cast<double>(step) };
        XCTAssertEqualWithAccuracy(through(words, 0, in), step, 0.05);
        XCTAssertEqual(through(words, 0, in), through(words, 1, in));
        XCTAssertEqual(through(words, 0, in), through(words, 2, in));
    }
}

- (void)testInvertedColoursFit
{
    ColorMatrix m = {};
    for (int i = 0; i < 3; i++) {
        m.factors[i][i] = -ColorMatrix::kOne;
        m.after[i] = ColorMatrix::kOne;
    }
    for (const bool isLimited : { false, true }) {
        PictureColours c;
        PortColours words;
        XCTAssertTrue(PictureColours::of(&m, c) && c.words(isLimited, words));
        const double black[3] = {}, white[3] = { 255, 255, 255 };
        XCTAssertEqualWithAccuracy(through(words, 1, black), isLimited ? 235 : 255, 0.05);
        XCTAssertEqualWithAccuracy(through(words, 1, white), isLimited ? 16 : 0, 0.05);
    }
}

- (void)testWhatDoesNotFitIsRefused
{
    for (int place = 0; place < 15; place++) {
        for (const int64_t value : { fixed(4.001), -fixed(4.001), INT64_MAX, INT64_MIN }) {
            ColorMatrix m = {};
            reinterpret_cast<int64_t *>(&m)[place] = value;
            PictureColours c;
            XCTAssertFalse(PictureColours::of(&m, c));
        }
    }
    ColorMatrix m = {};
    PictureColours c;
    PortColours words;
    m.factors[1][2] = fixed(4);                                 // 32768 of 8192ths
    XCTAssertTrue(PictureColours::of(&m, c));
    XCTAssertFalse(c.words(false, words));
    XCTAssertTrue(c.words(true, words));
    m.factors[1][2] = -fixed(4);
    XCTAssertTrue(PictureColours::of(&m, c) && c.words(false, words));
    m = {};
    m.after[2] = fixed(2.1);                                    // 34272 of 64ths
    XCTAssertTrue(PictureColours::of(&m, c));
    XCTAssertFalse(c.words(false, words));
}

@end
