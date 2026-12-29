//
//  Registers.hpp
//  What is written to the BCM2712's HEVC decoder outside of the list, for the two steps of a picture, and how large the buffers are that the hardware fills besides the picture.
//  Made from the parser's numbers of a frame (Layout.h) and the buffers' addresses. There is no public document of these registers that we know of. Everything here was learned by
//  recording what Linux wrote to the decoder of a Raspberry Pi 5 and what it read, for films whose headers we know; there is no other source. Linux's driver was not read.
//  No memory is asked for, so that it can be tried in an ordinary process.
//
//  Registers have no names here, only their places: a+0x54 is the one at 0x54 in the decoder's first range, b+0x0 the first in its second range.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "Layout.h"

namespace BroadcomBCM2712HEVC {

struct Write { uint32_t place, value; };

/// A picture's size as the buffers need it
struct Shape {
    uint32_t width, height, block, deep;                // in luma samples; the side of the largest coding block; 1 above 8 bits

    static Shape of(const int32_t *words) {
        using namespace hevc;
        return {uint32_t(words[Picture::pic_width_in_luma_samples]), uint32_t(words[Picture::pic_height_in_luma_samples]), 1u << uint32_t(words[Picture::CtbLog2SizeY]),
                uint32_t(words[Picture::bit_depth_luma_minus8] > 0)};
    }
    uint32_t rows() const { return (height + block - 1) / block; }                                 // of largest coding blocks
    uint32_t strips() const { return (width + (deep ? 95 : 127)) / (deep ? 96 : 128); }            // of 128 bytes' width: 128 samples of 8 bits, 96 above (Strips.hpp)
    uint64_t lumaBytes() const { return uint64_t(strips()) * 128 * height; }                       // what the hardware writes of the picture
    uint64_t chromaBytes() const { return uint64_t(strips()) * 64 * height; }
    uint32_t motionRow() const { return strips() * (deep ? 96 : 128) / 64; }                       // a+0x803c: the width in whole strips, by 64 samples. Above 8 bits recorded with one film only
    /// The buffer that keeps a picture's motion for later ones: as large as in the recordings of Linux, which is more than the hardware was seen to write
    uint64_t motionBytes() const { return uint64_t(motionRow()) * 64 * ((height + 63) / 64 * 64) / 16; }
};

/// The two buffers that the first step fills and the second reads, with the sizes that they had in the recordings of Linux: in units of 64 bytes, numbers of the
/// series 2, 3, 4, 6, 8, 12, 16 ... A film has three pairs, and picture n uses pair n % 3. Each row of largest blocks has an equal part of each buffer; the registers hold a
/// part's size. The hardware says after a try which of the two was too small (a+0x38, bit 4 the first, bit 3 the second); that one gets the series' next number, or the size
/// that a buffer of its kind has reached in this film already, if that is more. These sizes are Linux's choice; what the hardware needs is only that no row's part gets full.
class StepOneBuffers {
public:
    static uint32_t above(uint64_t x) {                                                             // the series' first number above x
        uint64_t power = 2;
        while (power * 2 <= x) power *= 2;                                                          // the largest power of two up to x, 2 at least
        uint64_t next = x < 2 ? 2 : x < power + power / 2 ? power + power / 2 : power * 2;
        return next > 0xffffffff ? 0xffffffff : uint32_t(next);
    }
    void begin(const Shape &shape) {
        uint32_t first = above(uint64_t(shape.strips()) * (shape.deep ? 96 : 128) * shape.height / 256);
        for (auto &pair : fSize) { pair[0] = first; pair[1] = 4 * first; }
        fReached[0] = first;
        fReached[1] = 4 * first;
        fRows = shape.rows();
    }
    uint32_t size(uint32_t pair, uint32_t kind) const { return fSize[pair % 3][kind & 1]; }        // in units of 64 bytes
    uint64_t bytes(uint32_t pair, uint32_t kind) const { return (uint64_t(size(pair, kind)) * 64 + 4095) & ~uint64_t(4095); }
    uint32_t part(uint32_t pair, uint32_t kind) const { return fRows ? size(pair, kind) / fRows : 0; }  // a+0x54 and a+0x5c
    /// After a try: `answer` is what was read at a+0x38. True if a buffer has a new size: it is to be made anew, and the step started again with the same list.
    bool grow(uint32_t pair, uint32_t answer) {
        bool grown = false;
        for (uint32_t kind = 0; kind < 2; kind++)
            if (answer >> (4 - kind) & 1) {
                uint32_t &size = fSize[pair % 3][kind], next = above(size);
                size = next > fReached[kind] ? next : fReached[kind];
                fReached[kind] = size;
                grown = true;
            }
        return grown;
    }

private:
    uint32_t fSize[3][2] = {}, fReached[2] = {}, fRows = 0;
};

/// The first step's registers but the last: the two buffers with a row's part of each, and the number of the list's pairs. Then the list is written to memory, and
/// the write of its address >> 6 at a+0x6c starts the step. All addresses are the decoder's, multiples of 64.
inline size_t stepOne(const StepOneBuffers &buffers, uint32_t pair, uint64_t first, uint64_t second, uint32_t pairs, Write out[5]) {
    out[0] = {0x50, uint32_t(first >> 6)};
    out[1] = {0x54, buffers.part(pair, 0)};
    out[2] = {0x58, uint32_t(second >> 6)};
    out[3] = {0x5c, buffers.part(pair, 1)};
    out[4] = {0x70, pairs};
    return 5;
}

/// After the first step's interrupt: a+0x74 is the number of the list's pairs if the try was enough, else the pair at which the hardware stopped, and a+0x38 says
/// in bits 3 and 4 which buffer was too small.
inline bool enough(uint32_t read74, uint32_t read38, uint32_t pairs) { return read74 == pairs && (read38 >> 3 & 3) == 0; }

/// The buffers of the second step
struct Second {
    uint64_t first, second;                             // the first step's two
    uint32_t firstPart, secondPart;                     // as written at a+0x54 and a+0x5c for the try that was enough
    uint64_t luma, chroma;                              // the picture's, in strips
    struct { uint64_t luma, chroma; } reference[16];    // the pictures it is made from, in the order of the groups that the list's entries name
    uint32_t references;
    uint64_t motion;                                    // where this picture's motion is kept for later ones; used only if the picture keeps it
    uint64_t earlier;                                   // the same of the picture whose motion the slices use (ColPic); 0 if there is none
};

/// True if later pictures may take their motion from this one (a+0x8014 bit 15): the sequence allows it, and the picture is not one that nothing refers to
/// (a sub-layer non-reference picture of the highest sub-layer, H.265 7.4.2.2)
inline bool keepsMotion(const int32_t *words) {
    using namespace hevc;
    int32_t type = words[Picture::nal_unit_type];
    return words[Picture::sps_temporal_mvp_enabled_flag] && !(type < 16 && type % 2 == 0 && words[Picture::TemporalId] == words[Picture::sps_max_sub_layers_minus1]);
}

/// The second step's registers, in the order in which they are written; the last one, the rows of largest blocks at a+0x8010, starts it. 80 writes.
inline size_t stepTwo(const int32_t *words, const Second &b, Write out[80]) {
    using namespace hevc;
    Shape shape = Shape::of(words);
    size_t n = 0;
    auto put = [&](uint32_t place, uint32_t value) { out[n++] = {place, value}; };
    put(0x8000, uint32_t(b.first >> 6));
    put(0x8004, b.firstPart);
    put(0x8008, uint32_t(b.second >> 6));
    put(0x800c, b.secondPart);
    put(0x8018, uint32_t(b.luma >> 6));
    put(0x801c, 2 * shape.height);
    put(0x8020, uint32_t(b.chroma >> 6));
    put(0x8024, shape.height);
    for (uint32_t i = 0; i < 16; i++) {                 // a group behind the last one repeats it; without references the picture itself stands in all
        uint32_t k = i < b.references ? i : b.references - 1;
        put(0x9000 + 16 * i, uint32_t((b.references ? b.reference[k].luma : b.luma) >> 6));
        put(0x9004 + 16 * i, 2 * shape.height);
        put(0x9008 + 16 * i, uint32_t((b.references ? b.reference[k].chroma : b.chroma) >> 6));
        put(0x900c + 16 * i, shape.height);
    }
    bool keeps = keepsMotion(words), uses = words[Picture::slice_temporal_mvp_enabled_flag] != 0;
    put(0x8014, (uint32_t(words[Picture::bit_depth_luma_minus8]) + 8 & 15)
              | (uint32_t(words[Picture::bit_depth_chroma_minus8]) + 8 & 15) << 4
              | uint32_t(words[Picture::bit_depth_luma_minus8] > 0) << 8
              | uint32_t(words[Picture::bit_depth_chroma_minus8] > 0) << 9
              | (uint32_t(words[Picture::CtbLog2SizeY]) & 7) << 10
              | uint32_t(words[Picture::constrained_intra_pred_flag] != 0) << 13
              | uint32_t(words[Picture::strong_intra_smoothing_enabled_flag] != 0) << 14
              | uint32_t(keeps) << 15
              | (uint32_t(words[Picture::log2_parallel_merge_level_minus2]) + 2 & 7) << 16
              | uint32_t(uses) << 19
              | uint32_t(words[Picture::pcm_loop_filter_disabled_flag] != 0) << 20
              | (uint32_t(words[Picture::pps_cb_qp_offset]) & 31) << 21
              | (uint32_t(words[Picture::pps_cr_qp_offset]) & 31) << 26);
    put(0x802c, shape.width | shape.height << 16);
    put(0x8040, uint32_t(words[Picture::PicOrderCntVal]));
    uint32_t row = words[Picture::sps_temporal_mvp_enabled_flag] ? shape.motionRow() : 0;
    put(0x803c, row);
    put(0x8038, uses ? uint32_t(b.earlier >> 6) : 0);
    put(0x8034, row);
    put(0x8030, keeps ? uint32_t(b.motion >> 6) : 0);
    put(0x8010, shape.rows());
    return n;
}

}  // namespace BroadcomBCM2712HEVC
