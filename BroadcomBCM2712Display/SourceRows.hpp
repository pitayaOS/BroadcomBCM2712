// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// Reads the rows of a picture of WindowServer's, cell by cell, in the form that the screen has.
// It allocates nothing, takes no lock, calls nothing and remembers nothing.
//

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "PixelAccess.hpp"
#include "PixelForms.hpp"

namespace screen {

// Every page and the whole source are gone through once in this many drawings, a few rows
// each time, so that no mistake stays. It is a prime number: a driver that uses the second
// view in, say, every other drawing still has every row checked against it.
constexpr uint32_t kMendingTurns = 59;

constexpr uint32_t mendingBegin(uint32_t turn, uint32_t height)
{
    return static_cast<uint32_t>(uint64_t(turn) * height / kMendingTurns);
}

class SourceRows {
public:
    static constexpr uint32_t kCellWords = kCellPixels / 2;

    // Everything that reading the rows of one drawing needs.
    struct Reader {
        uintptr_t address;
        uint64_t rowBytes;
        uint32_t pixels; // of a row, both in the source and in the page
        bool anyAddress; // pairs may be read at any address
    };

    static constexpr uint32_t pixelBytes(uint32_t format)
    {
        return format == kFormatBGRA ? 4 : format == kFormatRGhA ? 8 : 0;
    }

    // Reads the part of a row that is in the source and in the page, and gives it on cell by
    // cell. What the source does not have of the last cell is black.
    template <uint32_t kFormat, typename Sink>
    __attribute__((noinline)) static void readRow(const Reader &reader, uint32_t y, Sink sink)
    {
        constexpr bool kIsPlain = kFormat == kFormatBGRA;
        constexpr uint32_t kEach = kIsPlain ? 4 : 8;
        constexpr uint32_t kWords = kCellPixels * kEach / 8;
        uintptr_t from = reader.address + y * reader.rowBytes;
        const uint32_t wholeCells = reader.pixels / kCellPixels;
        for (uint32_t cell = 0; cell < wholeCells; ++cell, from += kWords * 8) {
            uint64_t raw[kWords] __attribute__((uninitialized));
            readCell<kWords>(from, reader.anyAddress, raw);
            if constexpr (kIsPlain) {
                sink(cell, raw);
            } else {
                uint64_t words[kCellWords] __attribute__((uninitialized));
                fromHalves(raw, words);
                sink(cell, words);
            }
        }
        const uint32_t left = reader.pixels % kCellPixels;
        if (left != 0) {
            uint64_t raw[kWords] = {};
            uint64_t words[kCellWords] = {};
            readBytes(from, raw, left * kEach);
            if constexpr (kIsPlain) {
                __builtin_memcpy(words, raw, sizeof words);
            } else {
                fromHalves(raw, words);
            }
            for (uint32_t i = left; i < kCellPixels; ++i) {
                const uint32_t shift = i % 2 * 32;
                words[i / 2] = (words[i / 2] & ~(uint64_t(0xffffffff) << shift)) | uint64_t(kBlack) << shift;
            }
            sink(wholeCells, words);
        }
    }

private:
    // The loops over the words of a cell are the ones that count for speed. They are written
    // out by the compiler even where it is told to make small code, and arrays that are filled
    // right away are kept from being cleared first.

    // One whole cell of a source at an address.
    template <uint32_t kWords> __attribute__((always_inline)) static void readCell(uintptr_t from, bool anyAddress, uint64_t *raw)
    {
        if (anyAddress || (from & 15) == 0) {
#pragma clang loop unroll(full)
            for (uint32_t i = 0; i < kWords; i += 2) {
                access::read16(from + i * 8, raw[i], raw[i + 1]);
            }
        } else {
            readBytes(from, raw, kWords * 8);
        }
    }

    static void fromHalves(const uint64_t *raw, uint64_t *words)
    {
        for (uint32_t i = 0; i < kCellWords; ++i) {
            const uint32_t first = wordFromHalves(raw[2 * i]);
            // Neighbouring pixels are often the same.
            const uint32_t second = raw[2 * i + 1] == raw[2 * i] ? first : wordFromHalves(raw[2 * i + 1]);
            words[i] = first | uint64_t(second) << 32;
        }
    }
};

} // namespace screen
