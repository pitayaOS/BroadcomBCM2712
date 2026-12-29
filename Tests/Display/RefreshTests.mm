//
//  RefreshTests.mm
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include <initializer_list>
#include "../../BroadcomBCM2712Display/Refresh.hpp"

using Display::Refresh;

@interface RefreshTests : XCTestCase
@end

@implementation RefreshTests

/// A port with its real blank, sleeps that are late by up to `late`: it must end in the picture after the one it began in, soon after that picture's begin, and know when that was
- (void)testAgainstAPortThatRuns
{
    const struct { uint32_t height, total; double period; } ports[] = { { 1080, 1125, 16666.7 }, { 1080, 1125, 16683.3 }, { 2160, 2250, 16666.7 }, { 2160, 2250, 33333.3 }, { 1080, 1125, 8333.3 }, { 1440, 1481, 16666.7 }, { 720, 750, 20000 } };
    for (const auto &port : ports) {
        for (const uint32_t late : { 0u, 150u, 900u }) {
            for (uint64_t from = 7'000'000; from < 7'000'000 + 2 * static_cast<uint64_t>(port.period); from += 97) {
                const auto row = [&](uint64_t now) { const uint32_t line = static_cast<uint32_t>(fmod(now / port.period, 1) * port.total); return line < port.height ? line : port.height; };
                uint64_t now = from;
                Refresh refresh(now, row(now), port.height, static_cast<uint32_t>(port.period));
                XCTAssertTrue(refresh.isPossible());
                Refresh::End end = Refresh::End::waits;
                for (uint32_t looks = 0; end == Refresh::End::waits && looks < 100; looks++) {
                    const uint32_t sleep = refresh.sleep() / 1000 * 1000;
                    XCTAssertGreaterThanOrEqual(sleep, 1000u);
                    now += sleep + late;
                    end = refresh.look(now, row(now));
                }
                XCTAssert(end == Refresh::End::begun);
                const double begin = floor(now / port.period) * port.period;
                XCTAssert(floor(now / port.period) == floor(from / port.period) + 1);
                XCTAssertLessThan(now - begin, 2000 + late);
                XCTAssertEqualWithAccuracy(now - Refresh::sinceBegin(row(now), port.height, static_cast<uint32_t>(port.period)), begin, 60);
            }
        }
    }
}

/// Somebody has worked after the giving, and asks late: a picture that has begun meanwhile is the one, without a sleep
- (void)testAskedLate
{
    const auto row = [](uint64_t now) { const uint32_t line = static_cast<uint32_t>(fmod(now / 16666.7, 1) * 1125); return line < 1080 ? line : 1080; };
    for (uint64_t from = 7'000'000; from < 7'016'667; from += 97) {
        for (uint64_t later = 0; later < 20'000; later += 331) {
            Refresh refresh(from, row(from), 1080, 16'667);
            const bool isBegun = floor((from + later) / 16666.7) > floor(from / 16666.7) && row(from + later) < 1080;
            XCTAssert(refresh.look(from + later, row(from + later)) == (isBegun ? Refresh::End::begun : Refresh::End::waits), @"%llu, %llu later", from, later);
        }
    }
}

- (void)testAPortThatStands
{
    for (const uint32_t row : { 0u, 500u, 1080u }) {
        uint64_t now = 100;
        Refresh refresh(now, row, 1080, 16'667);
        Refresh::End end = Refresh::End::waits;
        for (uint32_t looks = 0; looks < 100 && end == Refresh::End::waits; looks++) {
            now += refresh.sleep();
            end = refresh.look(now, row);
        }
        XCTAssertLessThan(now, 60'000u);
        XCTAssert(end == (row == 1080 ? Refresh::End::stands : Refresh::End::begun));      // a row that stands in the picture looks like one a whole picture later: it costs no more than the clock would
    }
    XCTAssertFalse(Refresh(0, Refresh::kNoRow, 1080, 16'667).isPossible());
    XCTAssertFalse(Refresh(0, 5, 0, 16'667).isPossible());
    XCTAssertFalse(Refresh(0, 5, 1080, 0).isPossible());
    Refresh gone(0, 5, 1080, 16'667);
    XCTAssert(gone.look(1, Refresh::kNoRow) == Refresh::End::stands);
}

@end
