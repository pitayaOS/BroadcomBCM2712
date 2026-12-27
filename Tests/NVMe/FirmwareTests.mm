//
//  FirmwareTests.mm
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Firmware.hpp on the Mac.
//

#import <XCTest/XCTest.h>
#include <vector>
#include "../../BroadcomBCM2712NVMe/Firmware.hpp"

@interface FirmwareTests : XCTestCase
@end

@implementation FirmwareTests

/// The first sector as macOS (newfs_msdos) and Linux (mkfs.fat) write it, and what must not be taken for it: a user's own partition would vanish from the Finder
- (void)testFirmwarePartition
{
    const auto sector = [](size_t name, const char *label, size_t kind, const char *type, bool ends = true) {
        std::vector<uint8_t> bytes(512, 0);
        memcpy(&bytes[name], label, 11);
        memcpy(&bytes[kind], type, strlen(type));
        bytes[510] = ends ? 0x55 : 0;
        bytes[511] = ends ? 0xaa : 0;
        return bytes;
    };
    XCTAssertTrue(NVMe::isFirmware(sector(0x47, "FIRMWARE   ", 0x52, "FAT32   ").data()));
    XCTAssertTrue(NVMe::isFirmware(sector(0x2b, "FIRMWARE   ", 0x36, "FAT16   ").data()));
    XCTAssertFalse(NVMe::isFirmware(sector(0x47, "FIRMWARE2  ", 0x52, "FAT32   ").data()));
    XCTAssertFalse(NVMe::isFirmware(sector(0x47, "PHOTOS     ", 0x52, "FAT32   ").data()));
    XCTAssertFalse(NVMe::isFirmware(sector(0x47, "NO NAME    ", 0x52, "FAT32   ").data()));
    XCTAssertFalse(NVMe::isFirmware(sector(0x47, "FIRMWARE   ", 0x52, "FAT32   ", false).data()));
    XCTAssertFalse(NVMe::isFirmware(sector(0x47, "FIRMWARE   ", 0x03, "EXFAT   ").data()));
    XCTAssertFalse(NVMe::isFirmware(sector(0x2b, "FIRMWARE   ", 0x52, "FAT32   ").data()));
    for (const size_t half : { 510, 511 }) {
        auto bytes = sector(0x47, "FIRMWARE   ", 0x52, "FAT32   ");
        bytes[half] ^= 0xff;
        XCTAssertFalse(NVMe::isFirmware(bytes.data()));
    }
    XCTAssertFalse(NVMe::isFirmware(sector(0x2b, "PHOTOS     ", 0x36, "FAT16   ").data()));
    XCTAssertFalse(NVMe::isFirmware(std::vector<uint8_t>(512, 0).data()));
    XCTAssertFalse(NVMe::isFirmware(std::vector<uint8_t>(512, 0xff).data()));
}

@end
