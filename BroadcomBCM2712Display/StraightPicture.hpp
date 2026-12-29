//
//  StraightPicture.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  WindowServer's picture shown from where it lies, without a copy: which one can be, and if not, why. Only at a port of the driver's own, with a queue and with
//  the pointer as a layer; the way with copies stays whole, and every picture that does not fit goes by it.
//
//  What the picture unit needs: one piece of memory (macOS makes pictures so in the region of a node /vram, and only while there is room), dots of the one form that our lists have, plain rows, the size
//  that is lit, and memory that no cache holds back, as the unit sees none.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef StraightPicture_hpp
#define StraightPicture_hpp

#include <stdint.h>

namespace Display {

enum class Way : uint32_t { straight, switchedOff, format, size, pieces, cached, pointer, port, givenUp, kWays };

/// For the registry: how many pictures went each way
static constexpr const char *nameOf(Way way)
{
    switch (way) {
    case Way::straight: return "Pictures Shown Straight";
    case Way::switchedOff: return "Pictures Copied: Switched Off";
    case Way::format: return "Pictures Copied: Another Format";
    case Way::size: return "Pictures Copied: Another Size";
    case Way::pieces: return "Pictures Copied: In Pieces";
    case Way::cached: return "Pictures Copied: Memory in Caches";
    case Way::pointer: return "Pictures Copied: Pointer Not a Layer";
    case Way::port: return "Pictures Copied: Port Does Not Take It";
    case Way::givenUp: return "Pictures Copied: Swap Given Up";
    case Way::kWays: break;
    }
    return "?";
}

/// A picture of WindowServer's
struct StraightPicture {
    uint64_t address = 0;                       ///< Where it begins, if it is one piece of memory, else 0
    uint32_t width = 0, height = 0, rowBytes = 0, format = 0, memoryType = 0;

    static constexpr uint32_t kFormat = 'BGRA';
    static constexpr uint32_t kWriteBack = 0xff;        ///< memoryType() of memory that caches may hold back

    /// What can be said without the port. The first reason of several is the one that nothing can be done about
    constexpr Way way(uint32_t litWidth, uint32_t litHeight) const
    {
        if (format != kFormat) {
            return Way::format;
        }
        if (width != litWidth || height != litHeight) {
            return Way::size;
        }
        if (address == 0) {
            return Way::pieces;
        }
        return memoryType == kWriteBack ? Way::cached : Way::straight;
    }

    /// For a test: some of its rows, others with each `turn`, so that a picture that somebody draws in while it is shown is noticed sooner or later. Reads 32 rows; `bytes` is where the picture is mapped
    static constexpr uint32_t kRows = 32;
    uint64_t sum(const uint8_t *bytes, uint32_t turn) const
    {
        const uint32_t step = height / kRows + 1;
        uint64_t sum = 0xcbf29ce484222325;
        for (uint32_t y = turn % step; y < height; y += step) {
            const auto *row = reinterpret_cast<const volatile uint32_t *>(bytes + static_cast<uint64_t>(y) * rowBytes);
            for (uint32_t x = 0; x < width; x++) {
                sum = (sum ^ row[x]) * 0x100000001b3;
            }
        }
        return sum;
    }
};

} // namespace Display

#endif /* StraightPicture_hpp */
