//
//  PictureListTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs PictureList.hpp on the Mac. That real lists look like this is known from our own recording: see PictureList.hpp.
//

#import <XCTest/XCTest.h>
#include "../../BroadcomBCM2712Display/PictureList.hpp"

using namespace Display;

@interface PictureListTests : XCTestCase
@end

@implementation PictureListTests

- (void)testEachPartIsInItsPlace
{
    const PictureList list = PictureList::of(0xa12345000, 3840, 2160, 15360, PictureList::kXRGB10);
    XCTAssertEqual(list.words[0] >> 24 & 0x3f, 9u);
    XCTAssertEqual(list.words[0] & 0x1f, 0x10u);
    XCTAssertEqual(list.words[3], 2159u << 16 | 3839);
    XCTAssertEqual(list.words[5], 0xau);
    XCTAssertEqual(list.words[6], 0x12345000u);
    XCTAssertEqual(list.words[7], 15360u);
    XCTAssertEqual(list.words[9], PictureList::kEnd);
    XCTAssertEqual(PictureList::of(0, 640, 480, 2560, PictureList::kXRGB8).words[0] & 0x1f, 7u);
}

- (void)testWhatCannotBeShownIsRefused
{
    XCTAssertTrue(PictureList::isPossible(0xffffffffffull - 3, 4096, 4096, 16384));
    XCTAssertFalse(PictureList::isPossible(1ull << 40, 640, 480, 2560));
    XCTAssertFalse(PictureList::isPossible(2, 640, 480, 2560));
    XCTAssertFalse(PictureList::isPossible(0, 0, 480, 2560));
    XCTAssertFalse(PictureList::isPossible(0, 640, 0, 2560));
    XCTAssertFalse(PictureList::isPossible(0, 4097, 480, 32768));
    XCTAssertFalse(PictureList::isPossible(0, 640, 4097, 2560));
    XCTAssertFalse(PictureList::isPossible(0, 640, 480, 2556));
    XCTAssertFalse(PictureList::isPossible(0, 640, 480, 2562));
    XCTAssertFalse(PictureList::isPossible(0, 640, 480, 0x10000));
}

@end
