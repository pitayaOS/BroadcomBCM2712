// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// The pointer over the picture: one value each, in general registers only. No state, and no memory is touched.

#pragma once

#include <stdint.h>

/// Both pixels are 0xAARRGGBB, the pointer's colours multiplied by its alpha. The top byte of `picture` can be anything, that of the result is 0.
/// Each colour is the nearest whole number to pointer + picture * (255 - alpha) / 255, at most 255. With alpha 0 it is the picture's.
[[gnu::always_inline]] constexpr uint32_t pointerOverPicture(uint32_t pointer, uint32_t picture)
{
    // Most of a pointer's image is empty or solid. The calculation below is right for a solid pixel too, but not for an empty one that has colours.
    const uint32_t alpha = pointer >> 24;
    if (alpha == 0) {
        return picture & 0xffffff;
    }
    if (alpha == 255) {
        return pointer & 0xffffff;
    }

    // The colours side by side with 16 bits for each, from the top: green, red, blue. 255 * 255 + 128 fits, so none reaches the next one.
    constexpr uint64_t each = 0x000100010001;
    constexpr uint64_t colors = each * 0xff;
    const auto spread = [](uint32_t pixel) { return (pixel & 0xff00ffull) | (pixel & 0xff00ull) << 24; };

    // x / 255 to the nearest is (y + y / 256) / 256 with y = x + 128, for every x up to 255 * 255.
    const uint64_t y = spread(picture) * (255 - alpha) + each * 128;
    const uint64_t under = ((y + ((y >> 8) & colors)) >> 8) & colors;
    const uint64_t sum = spread(pointer) + under;
    // A sum above 255 has bit 8 set; it becomes 255.
    const uint64_t result = sum | ((sum >> 8) & each) * 0xff;
    return static_cast<uint32_t>((result & 0xff00ff) | ((result >> 24) & 0xff00));
}
