//
//  PortWordsTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs PortWords.hpp on the Mac. What is expected here comes from the standards or is worked out by hand from the layout.
//

#import <XCTest/XCTest.h>
#include <cmath>
#include "../../BroadcomBCM2712Display/PortWords.hpp"

using namespace Display;

namespace {

constexpr Timing k1080p60 = Tables::kHz(Tables::plus(1920, 88, 44, 148), Tables::plus(1080, 4, 5, 36), 148500);
constexpr Timing k4K60 = Tables::kHz(Tables::plus(3840, 176, 88, 296), Tables::plus(2160, 8, 10, 72), 594000);
constexpr Timing k1440p = Tables::kHz(Tables::plus(2560, 48, 32, 80), Tables::minus(1440, 3, 5, 33), 241500);

/// The packet's bytes again, checksum first, and whether all of them with the header add up to 0
bool isWhole(const PortPacket &p, uint8_t (&bytes)[28])
{
    uint32_t sum = (p.words[0] & 0xff) + (p.words[0] >> 8 & 0xff) + (p.words[0] >> 16 & 0xff);
    for (int i = 0; i < 28; i++) {
        const int at = i % 7;
        bytes[i] = static_cast<uint8_t>(p.words[1 + i / 7 * 2 + (at >= 4)] >> 8 * (at >= 4 ? at - 4 : at));
        sum += bytes[i];
    }
    return (sum & 0xff) == 0;
}

/// What the matrix makes of a colour with 10 bits, in 10 bits
double through(const PortColours &c, int row, double r, double g, double b)
{
    const auto part = [](uint32_t word, int shift) { return static_cast<double>(static_cast<int16_t>(word >> shift)); };
    return (part(c.words[2 * row], 0) * r + part(c.words[2 * row], 16) * g + part(c.words[2 * row + 1], 0) * b) / PortColours::kOne + part(c.words[2 * row + 1], 16) / 16;
}

} // namespace

@interface PortWordsTests : XCTestCase
@end

@implementation PortWordsTests

- (void)testTimingsHaveEachPartInItsPlace
{
    const PortTiming p = PortTiming::of(k1080p60);
    XCTAssertEqual(p.size, 88u << 16 | 0xc000 | 1920);
    XCTAssertEqual(p.line, 148u << 16 | 44);
    XCTAssertEqual(p.field, 5u << 24 | 4 << 16 | 1080);
    XCTAssertEqual(p.back0, 36u);
    XCTAssertEqual(p.back1, 1100u << 16 | 36);
    XCTAssertEqual(p.valveLineBack, 148u << 16 | 44);
    XCTAssertEqual(p.valveLineFront, 88u << 16 | 1920);
    XCTAssertEqual(p.valveFieldBack, 36u << 16 | 5);
    XCTAssertEqual(p.valveFieldFront, 4u << 16 | 1080);
    XCTAssertEqual(PortTiming::of(k1440p).size, 48u << 16 | 0x4000 | 2560, @"only the line's pulse is positive");
}

- (void)testEveryTimingOfTheTablesFits
{
    unsigned odd = 0;
    for (const auto &entry : Tables::kShortCodes) {
        odd += entry.timing.h.total() % 2;
        XCTAssertEqual(PortTiming::fits(entry.timing), entry.timing.h.total() % 2 == 0);
    }
    XCTAssertEqual(odd, 0u);
    Timing wide = k4K60;
    wide.h.active = 0x4000;
    XCTAssertFalse(PortTiming::fits(wide));
    Timing slow = k4K60;
    slow.v.front = 256;
    XCTAssertFalse(PortTiming::fits(slow));
    Timing uneven = k4K60;
    uneven.h.front++;
    XCTAssertFalse(PortTiming::fits(uneven));
}

- (void)testTheClockComesOutAsAskedFor
{
    // from HDMI's slowest to 600 MHz, in steps that are no round number
    for (uint64_t rate = 25'000'000; rate <= 600'000'000; rate += 98'765) {
        const PortClock c = PortClock::forRate(static_cast<uint32_t>(rate));
        const uint32_t divider = c.divider & 0x3f;
        XCTAssertEqual(c.divider & ~0x3fu, 0x400u);
        XCTAssertGreaterThan(divider, 0u);
        const double oscillator = (c.oscillator & 0x1fffffff) * 54e6 / (1 << 22), made = oscillator / 5 / divider;
        XCTAssertEqual(c.oscillator >> 29, 4u, @"nothing runs over into the switch");
        XCTAssertLessThanOrEqual(made, static_cast<double>(rate));
        XCTAssertGreaterThan(made, static_cast<double>(rate) - 13, @"%llu", rate);          // a step of the last bit
        XCTAssertGreaterThanOrEqual(oscillator, 3.999e9, @"%llu", rate);
        XCTAssertLessThanOrEqual(oscillator, 6.001e9, @"%llu", rate);
    }
}

- (void)testRatesAndForms
{
    XCTAssertEqual(portRate(k4K60.clock, kRGB8), 594'000'000u);
    XCTAssertEqual(portRate(k4K60.clock, k422), 594'000'000u);
    XCTAssertEqual(portRate(k1080p60.clock, kRGB10), 185'625'000u);
    XCTAssertTrue(portCanSend(kRGB8) && portCanSend(kRGB10) && portCanSend(k422));
    XCTAssertFalse(portCanSend(kRGB12) || portCanSend(k420x8) || portCanSend(k420x10) || portCanSend(k420x12));
    XCTAssertFalse(isScrambled(340'000'000));
    XCTAssertTrue(isScrambled(340'000'001));
    XCTAssertEqual(blockClock(594'000'000), 599'940'000u);
    XCTAssertEqual(blockClock(25'175'000), 120'000'000u);
    XCTAssertEqual(depthWord(kRGB10), 0x205u);
    XCTAssertEqual(depthWord(k422), depthWord(kRGB8));
    XCTAssertEqual(depthPacketWord(kRGB10), 0x510u);
    XCTAssertEqual(depthPacketWord(k422), depthPacketWord(kRGB8));
}

- (void)testColoursAsBT709HasThem
{
    // white, black, and the three colours at 100 %: Y, Cb, Cr with 10 bits, worked out from BT.709 (E'Y, then the quantization of its table 4)
    const struct { double r, g, b, y, cb, cr; } kColours[] = {
        { 1023, 1023, 1023, 940, 512, 512 }, { 0, 0, 0, 64, 512, 512 }, { 1023, 0, 0, 250, 409, 960 }, { 0, 1023, 0, 691, 167, 105 }, { 0, 0, 1023, 127, 960, 471 },
    };
    const PortColours c = PortColours::bt709();
    for (const auto &k : kColours) {
        XCTAssertEqualWithAccuracy(through(c, 0, k.r, k.g, k.b), k.y, 0.6);
        XCTAssertEqualWithAccuracy(through(c, 1, k.r, k.g, k.b), k.cb, 0.6);
        XCTAssertEqualWithAccuracy(through(c, 2, k.r, k.g, k.b), k.cr, 0.6);
    }
    // each factor is the nearest number to the exact one
    const double red = .2126, blue = .0722, green = 1 - red - blue, luma = 8192 * 876 / 1023.0, chroma = 8192 * 896 / 1023.0;
    const double exact[3][3] = { { red * luma, green * luma, blue * luma }, { -red * chroma / 2 / (1 - blue), -green * chroma / 2 / (1 - blue), chroma / 2 },
        { chroma / 2, -green * chroma / 2 / (1 - red), -blue * chroma / 2 / (1 - red) } };
    for (int row = 0; row < 3; row++) {
        const uint32_t *w = &c.words[2 * row];
        const double factors[3] = { static_cast<double>(static_cast<int16_t>(w[0])), static_cast<double>(static_cast<int16_t>(w[0] >> 16)), static_cast<double>(static_cast<int16_t>(w[1])) };
        for (int i = 0; i < 3; i++) {
            XCTAssertEqualWithAccuracy(factors[i], exact[row][i], 0.501);
        }
    }
    const PortColours limited = PortColours::rgb(true), full = PortColours::rgb(false);
    for (int row = 0; row < 3; row++) {
        const double white = 255, one = row == 0 ? through(limited, 0, white, 0, 0) : row == 1 ? through(limited, 1, 0, white, 0) : through(limited, 2, 0, 0, white);
        XCTAssertEqualWithAccuracy(one - 64, 219, 0.05);                                  // a picture of 8 bits, and the offset still in 10
        XCTAssertEqual(through(full, row, 7, 7, 7), 7);
    }
    XCTAssertEqual(limited.control, 7u);
    XCTAssertEqual(c.control, 0x7fu);
    XCTAssertEqual(c.extra, 0x80u);
    XCTAssertEqual(limited.extra, 0u);
}

- (void)testPacketsAsTheStandardsHaveThem
{
    uint8_t b[28];
    PortPacket p = PortPacket::picture(16, PortPacket::k16to9, kRGB8, true);
    XCTAssertTrue(isWhole(p, b));
    XCTAssertEqual(p.words[0], 0x0d0282u);
    XCTAssertEqual(b[1] >> 5, 0);                           // RGB
    XCTAssertEqual(b[2] >> 4 & 3, 2);                       // 16:9
    XCTAssertEqual(b[3] >> 2 & 3, 1);                       // the limited range
    XCTAssertEqual(b[4], 16);
    p = PortPacket::picture(97, PortPacket::k16to9, k422, true);
    XCTAssertTrue(isWhole(p, b));
    XCTAssertEqual(b[1] >> 5, 1);                           // 4:2:2
    XCTAssertEqual(b[4], 97);
    p = PortPacket::picture(0, PortPacket::kUnknown, kRGB10, false);
    XCTAssertTrue(isWhole(p, b));
    XCTAssertEqual(b[3] >> 2 & 3, 2);                       // the full range
    XCTAssertEqual(b[5] >> 6, 1);
    p = PortPacket::vendor(1);
    XCTAssertTrue(isWhole(p, b));
    XCTAssertEqual(p.words[0], 0x050181u);
    XCTAssertEqual(b[1] | b[2] << 8 | b[3] << 16, 0x000c03);        // HDMI's number
    XCTAssertEqual(b[4], 0x20);
    XCTAssertEqual(b[5], 1);
    p = PortPacket::vendor(0);
    XCTAssertTrue(isWhole(p, b));
    XCTAssertEqual(p.words[0], 0x040181u);
    XCTAssertEqual(b[4], 0);
}

@end
