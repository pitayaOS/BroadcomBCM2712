//
//  PhysicalMemory.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Which physical addresses the kernel has in its own view of memory. ml_static_ptovirt() stops macOS for any other, so the driver asks here first.
//  On a BCM2712 the kernel's memory begins at 1 GiB and ends below 16 GiB, and where exactly the boot arguments say: memory that the loader keeps for a device behind it is memory, too, and the kernel has no
//  view of it: a picture in the region of a node /vram lies there, for example. From 0x3a000000 to 1 GiB everything is the firmware's, the picture of the start too; above 16 GiB there are only devices. What lies
//  below 0x3a000000 is the kernel's only if the loader has given it (boot argument lowmem=1): /chosen/low-memory, 16 bytes, start and length.
//

#ifndef PhysicalMemory_hpp
#define PhysicalMemory_hpp

#include <stddef.h>
#include <stdint.h>

namespace Display {

struct PhysicalMemory {
    static constexpr uint64_t kFirst = 0x4000'0000, kEnd = 0x4'0000'0000, kFirmwares = 0x3a00'0000;
    static constexpr size_t kLineAt = 108;                                  ///< Of the command line in the boot arguments, which is all that arm64 exports of them
    uint64_t first = 0, end = 0;                                            ///< The kernel's own. Until setKernels() has found it there is none, and nothing is asked for
    uint64_t low = 0, lowEnd = 0;

    static constexpr uint64_t number(const uint8_t *bytes, size_t size)
    {
        uint64_t n = 0;
        for (size_t i = 0; i < size; i++) {
            n |= static_cast<uint64_t>(bytes[i]) << 8 * i;
        }
        return n;
    }
    /// `args`: XNU's boot arguments for arm64, revision 2 and version 2; the memory's start is at 16 and its size at 24. `most`: the argument maxmem in MiB, which makes the kernel take less, or 0. False if this
    /// is not what is there, or no memory of a BCM2712
    constexpr bool setKernels(const uint8_t *args, uint32_t most)
    {
        first = end = 0;
        if (args == nullptr || number(args, 2) != 2 || number(args + 2, 2) != 2) {
            return false;
        }
        const uint64_t start = number(args + 16, 8), size = number(args + 24, 8), limit = static_cast<uint64_t>(most) << 20;
        if (start < kFirst || start >= kEnd || size == 0 || size > kEnd - start || (start | size) % 4096 != 0) {
            return false;
        }
        first = start;
        end = start + (limit != 0 && limit < size ? limit : size);
        return true;
    }
    /// Null, another size, or a piece that cannot be: there is none
    constexpr void setLow(const uint8_t *property, size_t size)
    {
        low = lowEnd = 0;
        if (property == nullptr || size != 16) {
            return;
        }
        const uint64_t start = number(property, 8), length = number(property + 8, 8);
        if (length != 0 && start < kFirmwares && length <= kFirmwares - start) {
            low = start;
            lowEnd = start + length;
        }
    }
    constexpr bool has(uint64_t address, uint64_t size) const
    {
        return size != 0 && address + size > address && ((address >= first && address + size <= end) || (address >= low && address + size <= lowEnd));
    }
};

} // namespace Display

#endif /* PhysicalMemory_hpp */
