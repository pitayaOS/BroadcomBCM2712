//
//  PictureUnit.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The BCM2712's picture unit (hvs) as PictureFlip wants it, and memory that it can read.
//

#ifndef PictureUnit_hpp
#define PictureUnit_hpp

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>

struct PictureUnit {
    IOMemoryMap *map;
    volatile uint32_t *word(uint32_t offset) const { return reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress() + offset); }
    uint32_t read(uint32_t offset) const { return *word(offset); }
    void write(uint32_t offset, uint32_t value) const { *word(offset) = value; }
    void barrier() const { asm volatile("dsb sy" : : : "memory"); }
    uint64_t microseconds() const
    {
        uint64_t now;
        clock_get_uptime(&now);
        absolutetime_to_nanoseconds(now, &now);
        return now / 1000;
    }
};

/// A picture of our own. The zeros of a new one are its picture unit's, too
struct OwnPicture {
    IOBufferMemoryDescriptor *memory;
    IOMemoryMap *map;                               ///< The kernel's own view of it, memory's, is written once and never again: it may be a cached one

    uint32_t *pixels() const { return reinterpret_cast<uint32_t *>(map->getVirtualAddress()); }
    /// Its address for the picture unit, or 0. In one piece, as the unit reads it by its physical address; below 40 bits, all that a list can name
    uint64_t allocate(IOByteCount bytes);
    void release();
};

#endif /* PictureUnit_hpp */
