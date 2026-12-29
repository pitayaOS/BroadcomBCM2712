//
//  Strips.hpp
//  How a picture lies in the two buffers that the BCM2712's HEVC decoder writes: in strips of 128 bytes' width, each as tall as the picture, one after the other.
//  Seen in the recordings, with pictures of 8 and 10 bits. Between this and rows of samples, both ways: out of the strips for a program's surface, which is not laid
//  out so; into them only for tests, this kext does not need it. No memory is asked for; the caller says how large each side is.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  A plane here is rows of samples side by side: luma, or the two colour planes in turn (Cb, Cr, Cb ...), which is how the decoder has them and how a surface of two
//  planes has them too. `across` is the samples in a row (for colour: both planes' together), `down` the rows.
//  8 bits: a sample is a byte, 128 in a strip's row. Above: three samples in a word of 32 bits, lower byte first, at bits 0:9, 10:19, 20:29; 96 in a strip's row.
//
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "Shared.hpp"

namespace BroadcomBCM2712HEVC {

struct Strips {
    uint32_t across, down;                              // of the plane, in samples and rows
    bool deep;                                          // above 8 bits

    uint32_t inRow() const { return deep ? 96 : 128; }                                              // samples of one strip's row
    uint32_t count() const { return (across + inRow() - 1) / inRow(); }
    uint64_t strip() const { return uint64_t(down) * 128; }                                        // bytes from one strip to the next
    uint64_t bytes() const { return count() * strip(); }                                           // what the decoder writes of the plane

    /// Out of the strips into rows of bytes (8 bits). `row`: bytes from one row to the next in `to`. False if a side is too small.
    bool out(const uint8_t *from, size_t fromBytes, uint8_t *to, size_t toBytes, size_t row) const {
        return out(from, fromBytes, 0, 0, across, down, to, toBytes, row);
    }
    /// The same for a part of the plane, as a film shows less than it codes: `wide` samples from `left` on, `tall` rows from `top` on.
    bool out(const uint8_t *from, size_t fromBytes, uint32_t left, uint32_t top, uint32_t wide, uint32_t tall, uint8_t *to, size_t toBytes, size_t row) const {
        if (deep || !inside(left, top, wide, tall) || fromBytes < bytes() || row < wide || (tall && toBytes < row * (tall - 1) + wide)) return false;
        for (uint32_t s = left / 128; wide && tall && s <= (left + wide - 1) / 128; s++) {
            uint32_t x0 = s * 128 > left ? s * 128 : left, x1 = (s + 1) * 128 < left + wide ? (s + 1) * 128 : left + wide;
            for (uint32_t y = 0; y < tall; y++) Shared::put(to + row * y + (x0 - left), from + s * strip() + uint64_t(top + y) * 128 + (x0 - s * 128), x1 - x0);
        }
        return true;
    }
    /// The other way: rows of bytes into strips. What a strip's row has beyond the picture's width becomes 0.
    bool in(const uint8_t *from, size_t fromBytes, size_t row, uint8_t *to, size_t toBytes) const {
        if (deep || toBytes < bytes() || row < across || (down && fromBytes < row * (down - 1) + across)) return false;
        for (uint32_t s = 0; s < count(); s++) {
            uint32_t x = s * 128, n = across - x < 128 ? across - x : 128;
            for (uint32_t y = 0; y < down; y++) {
                uint8_t *at = to + s * strip() + uint64_t(y) * 128;
                copy(at, from + row * y + x, n);
                for (uint32_t k = n; k < 128; k++) at[k] = 0;
            }
        }
        return true;
    }
    /// Out of the strips into rows of 16-bit samples (above 8 bits), each shifted left by `shift` (6 for a surface that has its 10 bits at the top). `row` in samples.
    bool out(const uint8_t *from, size_t fromBytes, uint16_t *to, size_t toSamples, size_t row, uint32_t shift) const {
        return out(from, fromBytes, 0, 0, across, down, to, toSamples, row, shift);
    }
    /// The same for a part of the plane
    bool out(const uint8_t *from, size_t fromBytes, uint32_t left, uint32_t top, uint32_t wide, uint32_t tall, uint16_t *to, size_t toSamples, size_t row,
             uint32_t shift) const {
        if (!deep || shift > 6 || !inside(left, top, wide, tall) || fromBytes < bytes() || row < wide || (tall && toSamples < row * (tall - 1) + wide)) return false;
        for (uint32_t s = left / 96; wide && tall && s <= (left + wide - 1) / 96; s++) {
            uint32_t x0 = s * 96 > left ? s * 96 : left, x1 = (s + 1) * 96 < left + wide ? (s + 1) * 96 : left + wide;
            for (uint32_t y = 0; y < tall; y++) line(from + s * strip() + uint64_t(top + y) * 128, x0 - s * 96, x1 - s * 96, to + row * y + (x0 - left), shift);
        }
        return true;
    }
    /// The other way. Bits 30 and 31 of a word, and samples beyond the picture's width, become 0.
    bool in(const uint16_t *from, size_t fromSamples, size_t row, uint32_t shift, uint8_t *to, size_t toBytes) const {
        if (!deep || shift > 6 || toBytes < bytes() || row < across || (down && fromSamples < row * (down - 1) + across)) return false;
        for (uint32_t s = 0; s < count(); s++) {
            uint32_t x = s * 96, n = across - x < 96 ? across - x : 96;
            for (uint32_t y = 0; y < down; y++) {
                uint8_t *at = to + s * strip() + uint64_t(y) * 128;
                const uint16_t *line = from + row * y + x;
                for (uint32_t w = 0; w < 32; w++) {
                    uint32_t value = 0;
                    for (uint32_t k = 0; k < 3; k++)
                        if (3 * w + k < n) value |= uint32_t(line[3 * w + k] >> shift & 0x3ff) << (10 * k);
                    at[4 * w] = uint8_t(value);
                    at[4 * w + 1] = uint8_t(value >> 8);
                    at[4 * w + 2] = uint8_t(value >> 16);
                    at[4 * w + 3] = uint8_t(value >> 24);
                }
            }
        }
        return true;
    }

private:
    /// Samples `first` to `last` (not itself) of a strip's row above 8 bits. Twelve samples at once where there are twelve: four words in, three of 64 bits out
    static void line(const uint8_t *from, uint32_t first, uint32_t last, uint16_t *to, uint32_t shift) {
        uint32_t k = first;
        for (; k < last && k % 3; k++) Shared::store<uint16_t>(to++, one(from, k, shift));
        if (last - k >= 12 && !Shared::whole(to)) {
            alignas(8) uint16_t piece[96];
            const uint32_t many = (last - k) / 12 * 12;
            for (uint32_t n = 0; n < many; n += 12) {
                uint64_t three[3];
                twelve(from + (k + n) / 3 * 4, shift, three);
                __builtin_memcpy(piece + n, three, sizeof three);
            }
            Shared::put(to, piece, 2 * many);
            k += many, to += many;
        }
        for (; last - k >= 12; k += 12, to += 12) {
            uint64_t three[3];
            twelve(from + k / 3 * 4, shift, three);
            for (uint32_t n = 0; n < 3; n++) Shared::store<uint64_t>(to + 4 * n, three[n]);
        }
        for (; k < last; k++) Shared::store<uint16_t>(to++, one(from, k, shift));
    }
    static uint16_t one(const uint8_t *from, uint32_t k, uint32_t shift) { return uint16_t((word(from + k / 3 * 4) >> (10 * (k % 3)) & 0x3ff) << shift); }
    static void twelve(const uint8_t *from, uint32_t shift, uint64_t (&three)[3]) {
        uint64_t two[2];
        __builtin_memcpy(two, from, sizeof two);
        const uint64_t a = apart(two[0]), b = apart(two[0] >> 32), c = apart(two[1]), d = apart(two[1] >> 32);
        three[0] = (a | b << 48) << shift;              // no sample reaches into its neighbour: it has 10 bits of 16, and the shift is 6 at most
        three[1] = (b >> 16 | c << 32) << shift;
        three[2] = (c >> 32 | d << 16) << shift;
    }
    /// A word's three samples, each in 16 bits
    static uint64_t apart(uint64_t word) { return (word & 0x3ff) | (word >> 10 & 0x3ff) << 16 | (word >> 20 & 0x3ff) << 32; }
    bool inside(uint32_t left, uint32_t top, uint32_t wide, uint32_t tall) const { return left <= across && wide <= across - left && top <= down && tall <= down - top; }
    static void copy(uint8_t *to, const uint8_t *from, uint32_t n) { __builtin_memcpy(to, from, n); }
    static uint32_t word(const uint8_t *at) { return uint32_t(at[0]) | uint32_t(at[1]) << 8 | uint32_t(at[2]) << 16 | uint32_t(at[3]) << 24; }
};

}  // namespace BroadcomBCM2712HEVC
