// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// Lays the pointer over a screen that shows the picture without it, and says where.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "PixelAccess.hpp"
#include "PixelForms.hpp"
#include "PointerBlend.h"

namespace screen {

// The screen's memory. Address and rowBytes are multiples of 4.
struct PointerScreen {
    uintptr_t address;
    uint32_t width;
    uint32_t height;
    uint64_t rowBytes;
};

// The pointer's image or the picture. All zero is "there is none".
struct PointerPixels {
    uintptr_t address;
    uint32_t width;
    uint32_t height;
    uint64_t rowBytes;
    uint32_t form;
};

// A rectangle of the screen. If nothing was drawn, all four are 0.
struct PointerPlace {
    uint32_t left;
    uint32_t top;
    uint32_t width;
    uint32_t height;

    constexpr bool isEmpty() const { return width == 0; }
};

namespace pointer {

// The pointer's pixels go through ordinary memory in pieces of at most this many, a multiple of 4.
constexpr uint32_t kPiece = 64;
static_assert(kPiece >= 4 && kPiece % 4 == 0);

// What of a length is on the screen, in one direction.
struct Visible {
    uint32_t onScreen; // the first one, counted on the screen
    uint32_t inImage;  // the same one, counted in the image
    uint32_t count;
};

constexpr Visible visible(int32_t position, uint32_t length, uint32_t screenLength)
{
    const int64_t begin = position;
    const int64_t end = begin + length;
    const int64_t from = begin > 0 ? begin : 0;
    const int64_t to = end < screenLength ? end : screenLength;
    if (from >= to) {
        return {0, 0, 0};
    }
    return {static_cast<uint32_t>(from), static_cast<uint32_t>(from - begin), static_cast<uint32_t>(to - from)};
}

constexpr uintptr_t addressOf(uintptr_t first, uint64_t rowBytes, uint32_t row, uint32_t column, uint32_t pixelBytes)
{
    return first + row * rowBytes + uint64_t(column) * pixelBytes;
}

// Both kinds of what is under the pointer give a row, and the row gives a pixel by its column.
struct KeptCopy {
    const uint32_t *pixels;
    uint32_t width;

    struct Row {
        const uint32_t *pixels;
        uint32_t operator[](uint32_t column) const { return pixels[column]; }
    };
    Row row(uint32_t y) const { return {pixels + size_t(y) * width}; }
};

struct PictureItself {
    PointerPixels picture;

    struct Row {
        uintptr_t first;
        uint32_t width; // 0 if the picture has nothing in this row
        uint32_t form;

        uint32_t operator[](uint32_t column) const
        {
            if (column >= width) {
                return kBlack;
            }
            if (form == kFormatBGRA) {
                if (first % 4 == 0) {
                    return access::read4(first + uint64_t(column) * 4);
                }
                uint32_t word;
                readBytes(first + uint64_t(column) * 4, &word, sizeof word);
                return word;
            }
            if (first % 8 == 0) {
                return wordFromHalves(access::read8(first + uint64_t(column) * 8));
            }
            uint64_t halves;
            readBytes(first + uint64_t(column) * 8, &halves, sizeof halves);
            return wordFromHalves(halves);
        }
    };
    Row row(uint32_t y) const
    {
        const bool known = picture.form == kFormatBGRA || picture.form == kFormatRGhA;
        if (picture.address == 0 || !known || y >= picture.height) {
            return {0, 0, 0};
        }
        return {addressOf(picture.address, picture.rowBytes, y, 0, 0), picture.width, picture.form};
    }
};

// The columns that were written, as "from" up to but not including "to".
struct Columns {
    uint32_t from;
    uint32_t to;
};

constexpr void include(Columns &all, uint32_t from, uint32_t to)
{
    all.from = from < all.from ? from : all.from;
    all.to = to > all.to ? to : all.to;
}

// What the screen shows after the pointer's pixel `top`, whose alpha is not 0. For alpha 255
// pointerOverPicture gives the pointer's own colours.
template <typename Row>
inline uint32_t mixed(uint32_t top, const Row &under, uint32_t column)
{
    return top >> 24 == 0xff ? top & 0x00ffffff : pointerOverPicture(top, under[column]);
}

constexpr uint64_t together(uint32_t first, uint32_t second)
{
    return first | uint64_t(second) << 32;
}

// Two pixels of which any can have alpha 0. `to` is a multiple of 8. Never a call: with -Os it
// would be one, twice for each four pixels at an edge, and a small pointer is mostly edge.
template <typename Row>
[[gnu::always_inline]] inline void drawTwo(uintptr_t to, const uint32_t *top, const Row &under, uint32_t column, Columns &written)
{
    const bool first = top[0] >> 24 != 0;
    const bool second = top[1] >> 24 != 0;
    if (first && second) {
        access::write8(to, together(mixed(top[0], under, column), mixed(top[1], under, column + 1)));
        include(written, column, column + 2);
    } else if (first) {
        access::write4(to, mixed(top[0], under, column));
        include(written, column, column + 1);
    } else if (second) {
        access::write4(to + 4, mixed(top[1], under, column + 1));
        include(written, column + 1, column + 2);
    }
}

// Four pixels. `to` is a multiple of 16. The words stay in registers until they are written:
// putting single ones into memory and fetching them back in pairs is slow.
template <typename Row>
inline void drawFour(uintptr_t to, const uint32_t *top, const Row &under, uint32_t column, Columns &written)
{
    if (top[0] >> 24 != 0 && top[1] >> 24 != 0 && top[2] >> 24 != 0 && top[3] >> 24 != 0) {
        if ((top[0] & top[1] & top[2] & top[3]) >> 24 == 0xff) {
            constexpr uint64_t kWithoutAlpha = 0x00ffffff00ffffff;
            access::write16(to, together(top[0], top[1]) & kWithoutAlpha, together(top[2], top[3]) & kWithoutAlpha);
        } else {
            const uint64_t first = together(mixed(top[0], under, column), mixed(top[1], under, column + 1));
            const uint64_t second = together(mixed(top[2], under, column + 2), mixed(top[3], under, column + 3));
            access::write16(to, first, second);
        }
        include(written, column, column + 4);
        return;
    }
    if ((top[0] | top[1] | top[2] | top[3]) >> 24 == 0) {
        return;
    }
    drawTwo(to, top, under, column, written);
    drawTwo(to + 8, top + 2, under, column + 2, written);
}

// Draws the visible part of one row. `to` and `from` are the addresses of its first pixel.
template <typename Row>
inline Columns drawRow(uintptr_t to, uintptr_t from, uint32_t column, uint32_t count, const Row &under)
{
    [[clang::uninitialized]] uint32_t pixels[kPiece];
    Columns written = {UINT32_MAX, 0};
    while (count != 0) {
        // The piece begins at the multiple of 16 before `to`. What is not of the row, there and
        // at the end, gets alpha 0, so it is neither written nor is anything read for it.
        const uint32_t before = static_cast<uint32_t>(to % 16 / 4);
        const uint32_t room = kPiece - before;
        const uint32_t now = count < room ? count : room;
        uint32_t end = before + now;
        pixels[0] = pixels[1] = pixels[2] = 0;
        readBytes(from, pixels + before, uint64_t(now) * 4);
        while (end % 4 != 0) {
            pixels[end++] = 0;
        }
        for (uint32_t at = 0; at < end; at += 4) {
            // For the first four this can run below 0 and comes back with the first real pixel.
            drawFour(to - before * 4 + at * 4, pixels + at, under, column - before + at, written);
        }
        to += now * 4;
        from += now * 4;
        column += now;
        count -= now;
    }
    return written;
}

template <typename Under>
inline PointerPlace draw(const PointerScreen &screen, const PointerPixels &image, const Visible &columns,
    const Visible &rows, const Under &under)
{
    Columns written = {UINT32_MAX, 0};
    uint32_t firstRow = 0;
    uint32_t endRow = 0;
    for (uint32_t row = 0; row < rows.count; ++row) {
        const uint32_t y = rows.onScreen + row;
        const uintptr_t to = addressOf(screen.address, screen.rowBytes, y, columns.onScreen, 4);
        const uintptr_t from = addressOf(image.address, image.rowBytes, rows.inImage + row, columns.inImage, 4);
        const Columns inRow = drawRow(to, from, columns.onScreen, columns.count, under.row(y));
        if (inRow.to != 0) {
            include(written, inRow.from, inRow.to);
            firstRow = endRow == 0 ? y : firstRow;
            endRow = y + 1;
        }
    }
    if (endRow == 0) {
        return {0, 0, 0, 0};
    }
    return {written.from, firstRow, written.to - written.from, endRow - firstRow};
}

} // namespace pointer

// Draws `image` with its top left corner at x, y. `kept` is the picture as the driver keeps it,
// in the screen's size and without gaps between the rows; only if it is null is `picture` used.
// The result is the smallest rectangle around all pixels that were written.
inline PointerPlace drawPointer(const PointerScreen &screen, const PointerPixels &image, int32_t x, int32_t y,
    const uint32_t *kept, const PointerPixels &picture)
{
    const pointer::Visible columns = pointer::visible(x, image.width, screen.width);
    const pointer::Visible rows = pointer::visible(y, image.height, screen.height);
    if (image.address == 0 || image.form != kFormatBGRA || columns.count == 0 || rows.count == 0) {
        return {0, 0, 0, 0};
    }
    if (kept != nullptr) {
        return pointer::draw(screen, image, columns, rows, pointer::KeptCopy{kept, screen.width});
    }
    return pointer::draw(screen, image, columns, rows, pointer::PictureItself{picture});
}

} // namespace screen
