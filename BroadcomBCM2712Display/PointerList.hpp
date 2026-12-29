//
//  PointerList.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The pointer as a layer of its own: a second group of nine words in the picture unit's list, right behind the picture's (PictureList.hpp), so that it lies on top. A move is another list, and no picture is touched.
//  From our own recording on a Pi with a D0 chip: all lists with a pointer have this form, also at the four edges.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef PointerList_hpp
#define PointerList_hpp

#include <stdint.h>
#include "PictureList.hpp"
#include "RecordedPointer.hpp"

namespace Display {

/// An image over the picture, its top left corner at x, y, which may be outside. BGRA, multiplied by its alpha. Width 0: none
struct PointerLayer {
    uint64_t address = 0;
    uint32_t width = 0, height = 0, rowBytes = 0;
    int32_t x = 0, y = 0;
};

struct PointerList {
    static constexpr uint32_t kWords = 9, kMost = 128;      ///< Dots each way: all that macOS has, and what a port keeps room for in the unit's buffer

    uint32_t words[kWords];
    bool isThere;                                           ///< Else no dot of it is on the picture

    static constexpr bool isPossible(const PointerLayer &layer)
    {
        return layer.width != 0 && layer.width <= kMost && layer.height <= kMost && PictureList::isPossible(layer.address, layer.width, layer.height, layer.rowBytes);
    }
    /// The unit knows no place outside of the picture: what is there is cut away. The upper three bytes of the sixth word are 0 here, as PictureList's
    static constexpr PointerList of(const PointerLayer &layer, uint32_t width, uint32_t height)
    {
        const int64_t left = layer.x < 0 ? 0 : layer.x, top = layer.y < 0 ? 0 : layer.y;
        const int64_t farX = static_cast<int64_t>(layer.x) + layer.width, farY = static_cast<int64_t>(layer.y) + layer.height;
        const int64_t right = farX < width ? farX : width, bottom = farY < height ? farY : height;
        if (!isPossible(layer) || left >= right || top >= bottom) {
            return { {}, false };
        }
        const uint64_t address = layer.address + static_cast<uint64_t>(top - layer.y) * layer.rowBytes + static_cast<uint64_t>(left - layer.x) * 4;
        return { {
            1u << 30 | kWords << 24 | Recorded::kPointerForm | PictureList::kXRGB8,
            static_cast<uint32_t>(top) << 16 | static_cast<uint32_t>(left),
            Recorded::kOwnAlpha | 0xfff0,
            static_cast<uint32_t>(bottom - top - 1) << 16 | static_cast<uint32_t>(right - left - 1),
            PictureList::kNotes,
            static_cast<uint32_t>(address >> 32),
            static_cast<uint32_t>(address),
            layer.rowBytes,
            0x80000000,
        }, true };
    }
};

} // namespace Display

#endif /* PointerList_hpp */
