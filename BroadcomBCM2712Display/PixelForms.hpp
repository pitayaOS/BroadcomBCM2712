// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// What a pixel of WindowServer's becomes on the screen: a 32-bit word 0xAARRGGBB.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace screen {

constexpr uint32_t kLargestSide = 4096;
constexpr uint32_t kCellPixels = 16; // 64 bytes of a page: one line of the processor's caches

constexpr bool isPossibleSize(uint64_t width, uint64_t height)
{
    return width >= 1 && width <= kLargestSide && height >= 1 && height <= kLargestSide;
}

constexpr uint32_t cellsIn(uint32_t width)
{
    return (width + kCellPixels - 1) / kCellPixels;
}

constexpr uint32_t kFormatBGRA = 0x42475241; // 'BGRA': the same word, taken over unchanged
constexpr uint32_t kFormatRGhA = 0x52476841; // 'RGhA': four half floats, red first

// The one word for black. The top byte is that of an opaque pixel of WindowServer's, so that
// its black over ours is nothing new.
constexpr uint32_t kBlack = 0xff000000;
constexpr uint64_t kTwoBlack = 0xff000000ff000000;

// A half float as an 8-bit colour: 1 and more is 255, 0 and less is 0, between them the
// nearest whole number to value x 255, the upper one in the middle. What is not a number
// counts as infinity of its sign.
constexpr uint32_t colourFromHalf(uint32_t half)
{
    if ((half & 0x8000) != 0) {
        return 0;
    }
    if (half >= 0x3c00) {
        return 255;
    }
    // The value is (1024 + fraction) / 2^(25 - exponent). The tiniest numbers have no leading
    // 1024; adding it all the same still leaves them far below one half.
    const uint32_t shift = 25 - (half >> 10);
    const uint32_t scaled = ((half & 0x3ff) | 0x400) * 255;
    return (scaled + (1u << (shift - 1))) >> shift;
}

// The colours of all half floats from 0 to 1, since calculating them takes longer than reading
// the picture.
struct ColourTable {
    static constexpr uint32_t kLast = 0x3c00;
    uint8_t colour[kLast + 1];

    constexpr ColourTable()
        : colour()
    {
        for (uint32_t half = 0; half <= kLast; ++half) {
            colour[half] = static_cast<uint8_t>(colourFromHalf(half));
        }
    }
};
inline constexpr ColourTable kColours;

// One 'RGhA' pixel, as its eight bytes lie in memory. Its alpha is not used.
constexpr uint32_t wordFromHalves(uint64_t pixel)
{
    const uint32_t red = pixel & 0xffff;
    const uint32_t green = (pixel >> 16) & 0xffff;
    const uint32_t blue = (pixel >> 32) & 0xffff;
    // Adding 0x7fff - kLast to a colour sets its top bit if it is above kLast, and what is
    // negative has it already. A sum that runs over into the next colour comes from such a one.
    const uint64_t above = pixel + 0x43ff43ff43ff;
    if (((pixel | above) & 0x800080008000) == 0) {
        return kBlack | uint32_t(kColours.colour[red]) << 16 | uint32_t(kColours.colour[green]) << 8
            | kColours.colour[blue];
    }
    return kBlack | colourFromHalf(red) << 16 | colourFromHalf(green) << 8 | colourFromHalf(blue);
}

} // namespace screen
