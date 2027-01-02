//
//  LightColoursTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2027 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs LightColours.hpp on the Mac, against the same reckoned in floating point and in linear light.
//

#import <XCTest/XCTest.h>
#include <cmath>
#include <random>
#include "../../BroadcomBCM2712Display/LightColours.hpp"

using namespace Display;
using Says = SystemGamma::Says;

namespace {

double curve(double l) { return l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1 / 2.4) - 0.055; }
double light(double e) { return e <= 0.04045 ? e / 12.92 : std::pow((e + 0.055) / 1.055, 2.4); }
int64_t fixed(double v) { return std::llround(v * 4294967296.0); }
double real(int64_t v) { return static_cast<double>(v) / 4294967296.0; }
uint32_t bits(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }

/// Night Shift at its full strength and at a third, as macOS 27.3.1 sent them
const double kSent[2][3][3] = {
    { { 0.6757, 0.2876, 0.0367 }, { -0.0138, 0.4286, 0.0033 }, { -0.0178, -0.0572, 0.1701 } },
    { { 0.8904, 0.0917, 0.0178 }, { -0.0043, 0.8145, 0.0025 }, { -0.0100, -0.0372, 0.6230 } },
};
bool night(const double (&m)[3][3], PictureColours &to)
{
    unsigned long long given[3][3];
    for (int i = 0; i < 9; i++) { given[i / 3][i % 3] = static_cast<unsigned long long>(fixed(m[i / 3][i % 3])); }
    return NightShift::of(given, to);
}

} // namespace

@interface LightColoursTests : XCTestCase
@end

@implementation LightColoursTests

- (void)testTheCurve
{
    for (int i = 0; i <= 100'000; i++) {
        const double x = i / 100'000.0;
        if (std::fabs(real(encoded(fixed(x))) - curve(x)) > (x < 0.02 ? 0.006 : 0.0003)) { XCTFail(@"at %f: %f", x, real(encoded(fixed(x)))); return; }
    }
    XCTAssert(encoded(-5) == 0 && encoded(0) == 0 && encoded(PictureColours::kOne) == PictureColours::kOne && encoded(INT64_MAX) == PictureColours::kOne);
}

- (void)testNightShift
{
    for (const auto &m : kSent) {
        PictureColours c;
        XCTAssertTrue(night(m, c));
        for (int row = 0; row < 3; row++) {
            const double sum = m[row][0] + m[row][1] + m[row][2], mine = real(c.factors[row][0] + c.factors[row][1] + c.factors[row][2]);
            XCTAssertEqualWithAccuracy(mine, curve(sum), 0.0005);                           // white
            for (int column = 0; column < 3; column++) { XCTAssertEqualWithAccuracy(real(c.factors[row][column]), m[row][column] * curve(sum) / sum, 0.0005); }
            for (int step = 0; step < 256; step++) {                                        // and every grey
                XCTAssertEqualWithAccuracy(255 * mine * step / 255, 255 * curve(sum * light(step / 255.0)), 7.5);
            }
            XCTAssertEqual(c.offsets[row], 0);
        }
        PortColours words;
        XCTAssertTrue(c.words(false, words) && c.words(true, words));
    }
    PictureColours c;
    XCTAssertTrue(night({ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }, c) && c.changesNothing());
    XCTAssertFalse(night({ { 1.02, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }, c));
    XCTAssertFalse(night({ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 0 } }, c));
    XCTAssertFalse(night({ { 1, 0, 0 }, { 3, -2, 0 }, { 0, 0, 1 } }, c));
    unsigned long long wild[3][3] = {}; wild[1][1] = ~0ull >> 1;
    XCTAssertFalse(NightShift::of(wild, c));
}

- (void)testOneAfterAnother
{
    std::mt19937 dice(3);
    std::uniform_real_distribution<double> part(-1, 1);
    for (int i = 0; i < 5'000; i++) {
        PictureColours a, b;
        double x[3], first[3] = {}, second[3] = {};
        for (double &v : x) { v = part(dice); }
        for (int r = 0; r < 3; r++) {
            first[r] = part(dice); a.offsets[r] = fixed(first[r]);
            for (int k = 0; k < 3; k++) { const double f = part(dice); a.factors[r][k] = fixed(f); first[r] += f * x[k]; }
        }
        for (int r = 0; r < 3; r++) {
            second[r] = part(dice); b.offsets[r] = fixed(second[r]);
            for (int k = 0; k < 3; k++) { const double f = part(dice); b.factors[r][k] = fixed(f); second[r] += f * first[k]; }
        }
        XCTAssertTrue(a.follow(b));
        for (int r = 0; r < 3; r++) { XCTAssertEqualWithAccuracy(real(a.offsets[r]) + real(a.factors[r][0]) * x[0] + real(a.factors[r][1]) * x[1] + real(a.factors[r][2]) * x[2], second[r], 1e-6); }
    }
    PictureColours large, before;
    for (int i = 0; i < 3; i++) { large.factors[i][i] = 3 * PictureColours::kOne; }
    before = large;
    XCTAssertFalse(large.follow(before));
    XCTAssertEqual(memcmp(&large, &before, sizeof(large)), 0);
}

- (void)testAFactorForEachColour
{
    for (int i = 0; i <= 1'000; i++) { int64_t v = -1; const float f = static_cast<float>(i) / 1'000; XCTAssertTrue(SystemGamma::fixed(bits(f), v)); XCTAssertEqualWithAccuracy(real(v), f, 1e-9); }
    for (const float f : { -0.5f, -0.0f, 1.0001f, INFINITY, NAN }) { int64_t v = 7; XCTAssertFalse(SystemGamma::fixed(bits(f), v)); XCTAssertEqual(v, 7); }
    const auto words = [](float factor, float power = 1, float added = 0, uint32_t kind = 3) { struct { uint32_t w[4]; } s = { { kind, bits(power), bits(factor), bits(added) } }; return s; };
    SystemGamma g;
    const auto are = [&](double r, double gr, double b) { const auto c = g.colours(); return std::fabs(real(c.factors[0][0]) - r) < 1e-6 && std::fabs(real(c.factors[1][1]) - gr) < 1e-6 && std::fabs(real(c.factors[2][2]) - b) < 1e-6 && c.factors[0][1] == 0; };
    XCTAssertTrue(g.take(5, 1, words(1).w) == Says::waits && g.take(5, 2, words(0.8f).w) == Says::waits && are(1, 1, 1));          // nothing half
    XCTAssertTrue(g.take(5, 4, words(0.5f).w) == Says::complete && are(1, 0.8, 0.5));
    XCTAssertTrue(g.take(6, 7, words(0.25f).w) == Says::complete && are(0.25, 0.25, 0.25));
    XCTAssertTrue(g.take(7, 3, words(0.75f).w) == Says::waits && g.take(8, 4, words(0.5f).w) == Says::waits && are(0.25, 0.25, 0.25));     // the rest of 7 never came
    XCTAssertTrue(g.take(8, 3, words(1).w) == Says::complete && are(1, 1, 0.5));
    for (const auto &wrong : { words(0.5f, 2.2f), words(0.5f, 1, 0.1f), words(0.5f, 1, 0, 12), words(1.5f) }) {                     // one of three is a curve: all are at an end
        XCTAssertTrue(g.take(20, 7, words(0.5f).w) == Says::complete);
        XCTAssertTrue(g.take(21, 1, words(0.9f).w) == Says::waits && g.take(21, 2, wrong.w) == Says::refused && are(0.5, 0.5, 0.5) && g.take(21, 4, words(0.9f).w) == Says::refusedAll && are(1, 1, 1));
        XCTAssertTrue(g.take(22, 7, wrong.w) == Says::refusedAll);
    }
    XCTAssertTrue(g.take(30, 0, words(0.5f).w) == Says::refused && g.take(30, 8, words(0.5f).w) == Says::refused && are(1, 1, 1));
}

@end
