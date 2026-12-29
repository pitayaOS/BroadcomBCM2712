//
//  PictureList.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What the BCM2712's picture unit (hvs) reads for each picture: a list of words in its own memory, from +0x4000 on. This is the list for one picture that fills the screen, dot for dot.
//  From our own recording on a Pi with a D0 chip: all lists of that kind have this form.
//
//  The upper three bytes of the word with the address's high byte say where the unit keeps the picture's rows, in a buffer that all ports share. Here they are 0; PictureFlip.hpp puts each port's own place in.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef PictureList_hpp
#define PictureList_hpp

#include <stdint.h>

namespace Display {

/// Words in the list memory. What the list names is the picture's physical address
struct PictureList {
    static constexpr uint32_t kWords = 10, kEnd = 0x80000000;
    /// The unit's own notes, which it writes over these
    static constexpr uint32_t kNotes = 0xc0c0c0c0;

    enum Layout : uint32_t { kXRGB8 = 0x7, kXRGB10 = 0x10 };          ///< Four bytes a dot: XXRRGGBB, or two bits and ten each; the top is not looked at

    uint32_t words[kWords];

    /// 40 bits of address, a dot has four bytes, and rows do not overlap
    static constexpr bool isPossible(uint64_t address, uint32_t width, uint32_t height, uint32_t rowBytes)
    {
        return address >> 40 == 0 && address % 4 == 0 && width != 0 && height != 0 && width <= 4096 && height <= 4096 && rowBytes % 4 == 0 && rowBytes >= 4 * width && rowBytes < 0x10000;
    }
    static constexpr PictureList of(uint64_t address, uint32_t width, uint32_t height, uint32_t rowBytes, Layout layout)
    {
        return { {
            1u << 30 | (kWords - 1) << 24 | 0xcc000 | layout,          // used; words until the end; red first, not scaled
            0,                                                          // where on the screen: y, x
            0xfff0,                                                     // not transparent
            (height - 1) << 16 | (width - 1),
            kNotes,
            static_cast<uint32_t>(address >> 32),
            static_cast<uint32_t>(address),
            rowBytes,
            0x80000000,
            kEnd,
        } };
    }
};

} // namespace Display

#endif /* PictureList_hpp */
