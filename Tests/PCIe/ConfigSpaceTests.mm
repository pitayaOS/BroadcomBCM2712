//
//  ConfigSpaceTests.mm
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include <set>
#include "../../BroadcomBCM2712PCIe/ConfigSpace.hpp"

using namespace PCIe;

@interface ConfigSpaceTests : XCTestCase
@end

@implementation ConfigSpaceTests

- (void)testTheRootPortIsAtTheControllersStart
{
    for (uint32_t offset : { 0u, 4u, 0x3cu, 0xacu, 0x100u, 0xffcu }) {
        const Place place = placeInController({ 0, 0, 0 }, offset);
        XCTAssertTrue(place.exists);
        XCTAssertFalse(place.isWindow);
        XCTAssertEqual(place.offset, offset);
    }
    for (uint32_t device = 0; device < 32; device++) {
        for (uint32_t function = 0; function < 8; function++) {
            XCTAssertEqual(placeInController({ 0, device, function }, 0).exists, device == 0 && function == 0);
        }
    }
}

- (void)testWhatIsBehindItIsInTheWindow
{
    const Place drive = placeInController({ 1, 0, 0 }, 0x10);
    XCTAssertTrue(drive.exists && drive.isWindow);
    XCTAssertEqual(drive.offset, 0x8010u);
    XCTAssertEqual(drive.index, 0x100000u);
    const Place far = placeInController({ 2, 31, 7 }, 0xffc);
    XCTAssertTrue(far.exists && far.isWindow);
    XCTAssertEqual(far.offset, 0x8ffcu);
    XCTAssertEqual(far.index, 0x2ff000u);
}

/// Else the drive would be there 32 times.
- (void)testOneDeviceOnTheLink
{
    for (uint32_t device = 1; device < 32; device++) {
        XCTAssertFalse(placeInController({ 1, device, 0 }, 0).exists);
        XCTAssertTrue(placeInController({ 2, device, 0 }, 0).exists);
    }
    XCTAssertTrue(placeInController({ 1, 0, 1 }, 0).exists);
}

/// No access may reach the controller's other registers, or the index register.
- (void)testNothingElseIsReached
{
    for (uint32_t bus = 0; bus < 300; bus++) {
        for (uint32_t device = 0; device < 34; device++) {
            for (uint32_t offset : { 0u, 0xffcu, 0x1000u, 0x4008u, 0x9000u }) {
                const Place place = placeInController({ bus, device, 0 }, offset);
                if (place.exists) {
                    XCTAssertLessThan(place.offset, place.isWindow ? kWindowIndex : 0x1000u);
                    XCTAssertLessThan(offset, 0x1000u);
                    XCTAssertEqual(place.index & 0xf0000fffu, 0u);
                }
            }
        }
    }
}

- (void)testABlockHasAPlaceForEach
{
    std::set<uint32_t> places;
    for (uint32_t bus = 0; bus < 18; bus++) {
        for (uint32_t device = 0; device < 33; device++) {
            for (uint32_t function = 0; function < 9; function++) {
                const Place place = placeInBlock({ bus, device, function }, 0xffc, 16);
                XCTAssertEqual(place.exists, bus < 16 && device < 32 && function < 8);
                XCTAssertFalse(place.isWindow);
                if (place.exists) {
                    XCTAssertLessThan(place.offset, 16u << 20);
                    XCTAssertTrue(places.insert(place.offset).second);
                }
            }
        }
    }
    XCTAssertFalse(placeInBlock({ 0, 0, 0 }, 0x1000, 16).exists);
    XCTAssertEqual(placeInBlock({ 1, 2, 3 }, 0x44, 16).offset, 0x113044u);
}

- (void)testInterruptLines
{
    XCTAssertEqual(lineAbove(0, 0), 0u);                    // the drive, INTA, through the BCM2712's root port
    XCTAssertEqual(lineAbove(0, 3), 3u);
    XCTAssertEqual(lineAbove(1, lineAbove(0, 0)), 1u);      // through a root port that is device 1, as in QEMU
    XCTAssertEqual(lineAbove(3, lineAbove(2, 3)), 0u);
    XCTAssertEqual(lineAbove(31, 3), 2u);
}

@end
