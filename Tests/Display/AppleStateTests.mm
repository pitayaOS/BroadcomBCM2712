//
//  AppleStateTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The tests of ApplePlaces.hpp, DisplayNumbers.hpp, LayerHooks.hpp and AppleState.hpp, which came with these files: Tools/Display/own/framebuffer-frame/tests.
//

#import <XCTest/XCTest.h>
#include "../../BroadcomBCM2712Display/ApplePlaces.hpp"
#include "../../BroadcomBCM2712Display/AppleState.hpp"
#include "../../BroadcomBCM2712Display/DisplayNumbers.hpp"
#include "../../BroadcomBCM2712Display/LayerHooks.hpp"
#include "../../Tools/Display/own/framebuffer-frame/tests/Check.hpp"
#include "../../Tools/Display/own/framebuffer-frame/tests/fields.cpp"
#include "../../Tools/Display/own/framebuffer-frame/tests/hooks.cpp"
#include "../../Tools/Display/own/framebuffer-frame/tests/numbers.cpp"
#include "../../Tools/Display/own/framebuffer-frame/tests/state.cpp"

@interface AppleStateTests : XCTestCase
@end

@implementation AppleStateTests

- (void)setUp { failures = 0; }

- (void)testEachPlaceIsReadAndWrittenAndNothingBesideIt
{
    testFields();
    XCTAssertEqual(failures, 0);
}

- (void)testNumbersOfModesAndColourAndDotsPerInch
{
    testNumbers();
    XCTAssertEqual(failures, 0);
}

- (void)testHooksForSurfacesLeaveTheCounts
{
    testHooks();
    XCTAssertEqual(failures, 0);
}

- (void)testPowerSizeAndDots
{
    testState();
    XCTAssertEqual(failures, 0);
}

@end
