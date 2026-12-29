//
//  PhysicalMemoryTests.mm
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include <initializer_list>
#include "../../BroadcomBCM2712Display/PhysicalMemory.hpp"

using Display::PhysicalMemory;

@interface PhysicalMemoryTests : XCTestCase
@end

@implementation PhysicalMemoryTests

struct Args {
    uint8_t bytes[128] = {};
    Args(uint64_t start, uint64_t size, uint8_t revision = 2, uint8_t version = 2)
    {
        bytes[0] = revision;
        bytes[2] = version;
        for (int i = 0; i < 8; i++) {
            bytes[16 + i] = static_cast<uint8_t>(start >> 8 * i);
            bytes[24 + i] = static_cast<uint8_t>(size >> 8 * i);
        }
    }
};

/// A Pi with 16 GB
static PhysicalMemory ofAPi()
{
    PhysicalMemory memory;
    XCTAssertTrue(memory.setKernels(Args(0x40000000, 0x3c0000000).bytes, 0));
    return memory;
}

static PhysicalMemory given(uint64_t start, uint64_t length)
{
    uint8_t bytes[16];
    for (int i = 0; i < 16; i++) {
        bytes[i] = static_cast<uint8_t>((i < 8 ? start : length) >> 8 * (i % 8));
    }
    PhysicalMemory memory = ofAPi();
    memory.setLow(bytes, sizeof(bytes));
    return memory;
}

static PhysicalMemory with(const uint8_t *property, size_t size)
{
    PhysicalMemory memory = given(0x200000, 0x4000);        // what was there before is gone
    memory.setLow(property, size);
    return memory;
}

/// What the kernel does not manage it has no view of: behind the end that the boot arguments give, and behind maxmem
- (void)testKernelsMemoryEndsWhereTheArgumentsSay
{
    PhysicalMemory memory;
    XCTAssertFalse(memory.has(0x40000000, 0x4000), @"nobody has said yet");
    XCTAssertTrue(memory.setKernels(Args(0x43000000, 0x7d000000).bytes, 0));
    XCTAssertTrue(memory.has(0x43000000, 0x4000));
    XCTAssertFalse(memory.has(0x42ffc000, 0x4000));
    XCTAssertTrue(memory.has(0xbfffc000, 0x4000));
    XCTAssertFalse(memory.has(0xc0000000, 0x4000), @"a device's");
    XCTAssertFalse(memory.has(0xbfffc000, 0x8000));
    XCTAssertTrue(memory.setKernels(Args(0x40000000, 0x3c0000000).bytes, 4096));
    XCTAssertTrue(memory.has(0x13fffc000, 0x4000));
    XCTAssertFalse(memory.has(0x140000000, 0x4000));
    XCTAssertTrue(memory.setKernels(Args(0x40000000, 0x80000000).bytes, 4096), @"more than there is");
    XCTAssertFalse(memory.has(0xc0000000, 0x4000));
}

- (void)testOtherArguments
{
    for (const Args &args : { Args(0x40000000, 0x80000000, 3), Args(0x40000000, 0x80000000, 2, 1), Args(0x40000000, 0), Args(0, 0x80000000), Args(0x40000000, 0x3c0004000), Args(0x40000000, ~0ull - 0xfff),
             Args(0x400000000, 0x4000), Args(0x40000800, 0x80000000), Args(0x40000000, 0x80000800) }) {
        PhysicalMemory memory = ofAPi();
        XCTAssertFalse(memory.setKernels(args.bytes, 0));
        XCTAssertFalse(memory.has(0x40000000, 0x4000));
    }
    PhysicalMemory memory = ofAPi();
    XCTAssertFalse(memory.setKernels(nullptr, 0));
    XCTAssertFalse(memory.has(0x40000000, 0x4000));
}

- (void)testWithoutLowMemory
{
    const uint8_t zeros[16] = {}, wrong[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
    for (const PhysicalMemory memory : { ofAPi(), with(nullptr, 16), with(zeros, 16), with(wrong, 8), given(0x200000, 0), given(0x200000, 0x3a000000),
             given(0x3a000000, 0x4000), given(0x200000, ~0ull), given(~0ull, 2) }) {
        XCTAssertTrue(memory.has(0x40000000, 0x4000));
        XCTAssertTrue(memory.has(0x3ffffc000, 0x4000));
        XCTAssertFalse(memory.has(0x3ffffc000, 0x4001));
        XCTAssertFalse(memory.has(0x3fffc000, 0x4000), @"the firmware's");
        XCTAssertFalse(memory.has(0x3fffc000, 0x8000));
        XCTAssertFalse(memory.has(0x3f400000, 0x4000), @"its picture");
        XCTAssertFalse(memory.has(0x200000, 0x4000));
        XCTAssertFalse(memory.has(0, 0x4000));
        XCTAssertFalse(memory.has(0x107c580000, 0x4000), @"a device");
        XCTAssertFalse(memory.has(~0ull - 0x3fff, 0x4000));
        XCTAssertFalse(memory.has(0x40000000, 0));
    }
}

- (void)testWithLowMemory
{
    const PhysicalMemory memory = given(0x200000, 0x39e00000);
    XCTAssertTrue(memory.has(0x200000, 0x4000));
    XCTAssertTrue(memory.has(0x39ffc000, 0x4000));
    XCTAssertFalse(memory.has(0x39ffc000, 0x4001));
    XCTAssertFalse(memory.has(0x1fc000, 0x4000));
    XCTAssertFalse(memory.has(0x1fc000, 0x8000));
    XCTAssertFalse(memory.has(0x3a000000, 0x4000));
    XCTAssertTrue(memory.has(0x40000000, 0x4000));
}

@end
