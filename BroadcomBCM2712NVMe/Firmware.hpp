//
//  Firmware.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Which partition is the Pi's firmware's own. The partition table gives it no name, so the file system's first sector has to say it
//

#ifndef Firmware_hpp
#define Firmware_hpp

#include <stdint.h>
#include <string.h>

namespace NVMe {

/// Whether these first 512 bytes are those of a FAT file system with the name FIRMWARE. FAT32 has name and kind elsewhere than the older two
static inline bool isFirmware(const uint8_t *sector)
{
    static constexpr char kName[] = "FIRMWARE   ";
    const bool fat32 = memcmp(sector + 0x52, "FAT32   ", 8) == 0 && memcmp(sector + 0x47, kName, 11) == 0;
    const bool older = memcmp(sector + 0x36, "FAT1", 4) == 0 && memcmp(sector + 0x2b, kName, 11) == 0;
    return sector[510] == 0x55 && sector[511] == 0xaa && (fat32 || older);
}

} // namespace NVMe

#endif /* Firmware_hpp */
