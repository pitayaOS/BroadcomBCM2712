//
//  List.hpp
//  The list that the BCM2712's HEVC decoder reads in the first of a picture's two steps: pairs of a place and a value, made from the numbers that the parser gives for one
//  frame (Layout.h). What the list has to hold was learned by recording the lists that Linux made on a Raspberry Pi 5, for films whose headers we know, and from the H.265 standard;
//  for the start of the context variables (startStates()) its reference software HM was read as well. Linux's driver was not read. No memory is asked for, nothing is assumed about the numbers but their count, and every index is checked.
//
//  l+0x60 is the place 0x60 in the list: the first number of a pair. a+0x...: a register (Registers.hpp). Numbers such as 9.3.2.2 are the standard's sections.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "Layout.h"

namespace BroadcomBCM2712HEVC {

struct Pair { uint32_t place, value; };

/// Where a slice segment's data lies in the copy of the coded bytes that the decoder reads: its first byte, and the byte behind its unit
struct Data { uint32_t first, end; };

/// The standard's start values of its context variables (H.265, 9.3.2.2), 154 for each of the three kinds of start, in the order in which the decoder wants
/// them. That order was recorded, so the table is in RecordedValues.hpp
extern const uint8_t kStartValues[462];

enum class Refused : uint32_t { none, count, size, tiles, segments, data, full, references };

class List {
public:
    List(Pair *pairs, size_t most) : fPairs(pairs), fMost(most) {}

    /// words: the parser's numbers of one frame, `count` of them. data: one for each slice segment. address: the decoder's address of the coded bytes' first byte, a multiple of 64.
    /// groups: for each of the 16 references of the parser, which of the 16 groups of registers at decoder+0x9000 holds its picture in the second step (0 to 15).
    Refused make(const int32_t *words, size_t count, const Data *data, size_t dataCount, uint64_t address, const uint8_t *groups);
    size_t count() const { return fCount; }

private:
    struct Block { uint32_t tile, x, y; };
    struct Tile { uint32_t x0, y0, x1, y1; };

    void put(uint32_t place, uint32_t value) { if (fCount < fMost) fPairs[fCount] = {place, value}; fCount++; }
    int32_t picture(uint32_t i) const { return fWords[i]; }
    int32_t slice(uint32_t s, uint32_t i) const { return fWords[hevc::Picture::words + hevc::Slice::words * s + i]; }
    bool dependent(uint32_t s) const { return slice(s, hevc::Slice::dependent_slice_segment_flag) != 0; }
    Tile tile(uint32_t t) const;
    bool locate(uint32_t address, Block &block) const;
    void startStates(uint32_t s);
    void scalingLists();
    bool references(uint32_t s, uint32_t segment);
    void part(uint32_t s, uint32_t parent, uint32_t e, bool last, Block first, Block end, const Tile &in, bool anew);

    Pair *fPairs;
    size_t fMost, fCount = 0;
    const int32_t *fWords = nullptr;
    const uint8_t *fGroups = nullptr;
    uint32_t fAcross = 0, fDown = 0, fColumns = 0, fRows = 0;
};

inline List::Tile List::tile(uint32_t t) const {
    uint32_t i = t % fColumns, j = t / fColumns;
    return {uint32_t(picture(hevc::Picture::colBd + i)), uint32_t(picture(hevc::Picture::rowBd + j)),
            uint32_t(picture(hevc::Picture::colBd + i + 1)) - 1, uint32_t(picture(hevc::Picture::rowBd + j + 1)) - 1};
}

/// The tile in which the block with this address (in raster order, as slice_segment_address counts) lies
inline bool List::locate(uint32_t address, Block &block) const {
    if (address >= fAcross * fDown) return false;
    uint32_t x = address % fAcross, y = address / fAcross, i = 0, j = 0;
    while (i + 1 < fColumns && uint32_t(picture(hevc::Picture::colBd + i + 1)) <= x) i++;
    while (j + 1 < fRows && uint32_t(picture(hevc::Picture::rowBd + j + 1)) <= y) j++;
    block = {j * fColumns + i, x, y};
    return true;
}

/// l+0x1000 to l+0x1098: the first state of each context variable, a byte each: the state in bits 1:7, the more probable symbol in bit 0 (H.265, 9.3.2.2)
inline void List::startStates(uint32_t s) {
    using namespace hevc;
    int32_t type = slice(s, Slice::slice_type), other = slice(s, Slice::cabac_init_flag), quantiser = slice(s, Slice::SliceQpY);
    uint32_t kind = type == 2 ? 0 : type == 1 ? (other ? 2 : 1) : (other ? 1 : 2);
    quantiser = quantiser < 0 ? 0 : quantiser > 51 ? 51 : quantiser;
    for (uint32_t k = 0; k < 39; k++) {
        uint32_t word = 0;
        for (uint32_t j = 0; j < 4 && 4 * k + j < 154; j++) {
            int32_t value = kStartValues[154 * kind + 4 * k + j];
            int32_t slope = (value >> 4) * 5 - 45, offset = ((value & 15) << 3) - 16;
            int32_t state = ((slope * quantiser) >> 4) + offset;
            state = state < 1 ? 1 : state > 126 ? 126 : state;
            uint32_t byte = state >= 64 ? uint32_t(state - 64) << 1 | 1 : uint32_t(63 - state) << 1;
            word |= byte << (8 * j);
        }
        put(0x1000 + 4 * k, word);
    }
}

/// l+0x2000 to l+0x2fdc: ScalingFactor of H.265, 7.4.5, a byte each, row by row: six tables of 4x4, six of 8x8, six of 16x16, two of 32x32
inline void List::scalingLists() {
    using namespace hevc;
    uint8_t place4[16], place8[64];                                                         // 6.5.3: where (x, y) comes in the up-right diagonal scan
    for (uint32_t side = 4; side <= 8; side += 4) {
        uint32_t n = 0;
        for (uint32_t d = 0; d < 2 * side - 1; d++)
            for (uint32_t x = 0; x <= d; x++) {
                uint32_t y = d - x;
                if (x < side && y < side) (side == 4 ? place4 : place8)[y * side + x] = uint8_t(n++);
            }
    }
    auto value = [&](uint32_t size, uint32_t matrix, uint32_t i) { return uint32_t(picture(Picture::ScalingList + 384 * size + 64 * matrix + i)) & 255; };
    auto factor = [&](uint32_t size, uint32_t matrix, uint32_t x, uint32_t y) -> uint32_t {
        if (size == 0) return value(0, matrix, place4[4 * y + x]);
        if (size > 1 && x == 0 && y == 0) return uint32_t(picture(Picture::scaling_list_dc_coef + 6 * size + matrix)) & 255;
        return value(size, matrix, place8[8 * (y >> (size - 1)) + (x >> (size - 1))]);
    };
    uint32_t place = 0x2000;
    for (uint32_t size = 0; size < 4; size++)
        for (uint32_t m = 0; m < (size == 3 ? 2u : 6u); m++)
            for (uint32_t y = 0; y < 4u << size; y++)
                for (uint32_t k = 0; k < 1u << size; k++, place += 4) {
                    uint32_t matrix = size == 3 ? 3 * m : m, word = 0;
                    for (uint32_t j = 0; j < 4; j++) word |= factor(size, matrix, 4 * k + j, y) << (8 * j);
                    put(place, word);
                }
}

/// l+0x60 and the words from l+0x4000 on: the slice's two lists of reference pictures, their weights, the loop filter's settings and the slice's own colour offsets
inline bool List::references(uint32_t s, uint32_t segment) {
    using namespace hevc;
    int32_t type = slice(s, Slice::slice_type), count = picture(Picture::PicOrderCntVal);
    if (type < 0 || type > 2) return false;
    uint32_t n[2] = {type == 2 ? 0 : uint32_t(slice(s, Slice::num_ref_idx_active)), type == 0 ? uint32_t(slice(s, Slice::num_ref_idx_active + 1)) : 0};
    if (n[0] > 15 || n[1] > 15 || (type != 2 && n[0] == 0) || (type == 0 && n[1] == 0)) return false;
    bool weights = slice(s, Slice::pred_weight_table) != 0, noneLater = type != 2;
    for (uint32_t x = 0; x < 2; x++)
        for (uint32_t j = 0; j < n[x]; j++) {
            uint32_t entry = uint32_t(slice(s, Slice::RefPicList + 15 * x + j));
            if (entry >= Picture::reference_id_count || fGroups[entry] > 15) return false;
            if (picture(Picture::reference_PicOrderCntVal + entry) > count) noneLater = false;
        }
    put(0x60, segment << 8 | (3 + (weights ? 8 : 2) * (n[0] + n[1])));
    uint32_t place = 0x4000;
    auto next = [&](uint32_t value) { put(place, value); place += 4; };
    next(uint32_t(3 - type) | n[0] << 2 | n[1] << 6 | uint32_t(noneLater) << 10 | (uint32_t(slice(s, Slice::MaxNumMergeCand)) & 7) << 11
         | uint32_t(slice(s, Slice::collocated_from_l0_flag) != 0) << 14);
    for (uint32_t x = 0; x < 2; x++)
        for (uint32_t j = 0; j < n[x]; j++) {
            uint32_t entry = uint32_t(slice(s, Slice::RefPicList + 15 * x + j));
            next(fGroups[entry] | uint32_t(picture(Picture::reference_longTerm + entry) != 0) << 4 | (weights ? 3u : 0u) << 5);
            next(uint32_t(picture(Picture::reference_PicOrderCntVal + entry)) & 0xffff);       // 16 bits, also of a negative one; a+0x8040 has all 32
            if (!weights) continue;
            next((uint32_t(slice(s, Slice::luma_log2_weight_denom)) & 7) | uint32_t(slice(s, Slice::LumaWeight + 15 * x + j)) << 3);
            next(uint32_t(slice(s, Slice::luma_offset + 15 * x + j)) & 255);
            for (uint32_t c = 0; c < 2; c++) {
                next((uint32_t(slice(s, Slice::ChromaLog2WeightDenom)) & 7) | uint32_t(slice(s, Slice::ChromaWeight + 30 * x + 2 * j + c)) << 3);
                next(uint32_t(slice(s, Slice::ChromaOffset + 30 * x + 2 * j + c)) & 255);
            }
        }
    bool off = slice(s, Slice::slice_deblocking_filter_disabled_flag) != 0;                     // then without offsets, also if the picture's set has some
    next((off ? 0 : (uint32_t(slice(s, Slice::slice_beta_offset_div2)) & 15) | (uint32_t(slice(s, Slice::slice_tc_offset_div2)) & 15) << 4)
         | uint32_t(off) << 8
         | uint32_t(slice(s, Slice::slice_loop_filter_across_slices_enabled_flag) != 0) << 9
         | uint32_t(picture(Picture::tiles_enabled_flag) && picture(Picture::loop_filter_across_tiles_enabled_flag)) << 10);     // the flag as coded: 0 without tiles, where the standard infers 1
    next((uint32_t(slice(s, Slice::slice_cb_qp_offset)) & 31) | (uint32_t(slice(s, Slice::slice_cr_qp_offset)) & 31) << 5);
    return true;
}

/// One part of a slice segment: its blocks in one tile; with rows decoded apart (entropy_coding_sync), in one row of blocks of a tile.
/// first: its first block. end: its last one. in: the tile. anew: the segment begins a slice, a tile or, with rows decoded apart, a row.
inline void List::part(uint32_t s, uint32_t parent, uint32_t e, bool last, Block first, Block end, const Tile &in, bool anew) {
    using namespace hevc;
    bool sync = picture(Picture::entropy_coding_sync_enabled_flag) != 0;
    uint32_t log2 = uint32_t(picture(Picture::CtbLog2SizeY)), block = 1u << log2, row = sync ? first.y : in.y1;
    uint32_t width = uint32_t(picture(Picture::pic_width_in_luma_samples)) - block * in.x1, height = uint32_t(picture(Picture::pic_height_in_luma_samples)) - block * row;
    int32_t type = slice(parent, Slice::slice_type);
    // In a tile of two columns the row above has ended with 0x14500 for this one (below), and nothing stands between the two
    if (e > 0 && !(sync && in.x1 == in.x0 + 1 && first.y > in.y0)) put(0x68, 0x14014);
    put(0x10, in.x0 | in.y0 << 16);
    put(0x14, in.x1 | row << 16);
    if (e == 0 && !dependent(s)) put(0x64, in.x1 | row << 16);
    put(0xc, (type == 2 ? 0 : uint32_t(slice(parent, Slice::MaxNumMergeCand)) & 15)
           | (type == 2 ? 0 : uint32_t(slice(parent, Slice::num_ref_idx_active)) & 15) << 4
           | (type == 0 ? uint32_t(slice(parent, Slice::num_ref_idx_active + 1)) & 15 : 0) << 8
           | (uint32_t(type) & 3) << 12
           | uint32_t(slice(parent, Slice::slice_sao_luma_flag) != 0) << 14
           | uint32_t(slice(parent, Slice::slice_sao_chroma_flag) != 0) << 15
           | uint32_t(slice(parent, Slice::mvd_l1_zero_flag) != 0) << 16
           | (width < block ? width : block) << 17
           | (height < block ? height : block) << 24);
    if (e > 0 || anew) put(0x30, uint32_t(slice(parent, Slice::SliceQpY)) + 6 * uint32_t(picture(Picture::bit_depth_luma_minus8)));       // without a sign: the numbers may be anything
    uint32_t borders = uint32_t(in.x1 == fAcross - 1) << 17 | uint32_t(row == fDown - 1) << 18;
    if (!sync) {
        put(0x1c, 0xffff | borders);
        put(0x34, first.x | first.y << 16);
        put(0x38, (last ? 1u : 2u) | end.x << 5 | end.y << 18);
        return;
    }
    // Rows decoded apart: the row is cut behind the second block of the tile's row, where the standard keeps the states for the row below (9.3.2.2)
    uint32_t second = in.x0 + 1;
    bool goesOn = first.x <= second && second < end.x;
    put(0x1c, 1 | borders);
    put(0x34, first.x | first.y << 16);
    put(0x38, (goesOn ? 5u : last ? 1u : 2u) | (goesOn ? second : end.x) << 5 | first.y << 18);
    // If that block is the row's last, only where the tile has a row below. NOT SHOWN by any recording: a tile of two columns whose next row begins a slice of its own
    if (first.x <= second && second <= end.x && (second < in.x1 || row < in.y1)) put(0x68, 0x14500);
    if (goesOn) {
        put(0x1c, 1u << 16 | borders);
        put(0x34, (in.x0 + 2) | first.y << 16);
        put(0x38, (last ? 1u : 2u) | end.x << 5 | first.y << 18);
    }
}

inline Refused List::make(const int32_t *words, size_t count, const Data *data, size_t dataCount, uint64_t address, const uint8_t *groups) {
    using namespace hevc;
    fCount = 0;
    fWords = words;
    fGroups = groups;
    if (count < Picture::words) return Refused::count;
    uint32_t segments = uint32_t(picture(Picture::slice_segments)), points = uint32_t(picture(Picture::entry_points));
    if (segments == 0 || segments > 600 || points > 440 || count != Picture::words + size_t(Slice::words) * segments + points || dataCount != segments) return Refused::count;
    uint32_t log2 = uint32_t(picture(Picture::CtbLog2SizeY)), width = uint32_t(picture(Picture::pic_width_in_luma_samples)), height = uint32_t(picture(Picture::pic_height_in_luma_samples));
    if (log2 < 4 || log2 > 6 || width < 8 || height < 8 || width > 4096 || height > 2304) return Refused::size;
    fAcross = (width + (1u << log2) - 1) >> log2;
    fDown = (height + (1u << log2) - 1) >> log2;
    fColumns = uint32_t(picture(Picture::tile_columns));
    fRows = uint32_t(picture(Picture::tile_rows));
    if (fColumns < 1 || fColumns >= Picture::colBd_count || fRows < 1 || fRows >= Picture::rowBd_count) return Refused::tiles;
    if (picture(Picture::colBd) != 0 || uint32_t(picture(Picture::colBd + fColumns)) != fAcross || picture(Picture::rowBd) != 0 || uint32_t(picture(Picture::rowBd + fRows)) != fDown) return Refused::tiles;
    for (uint32_t i = 0; i < fColumns; i++) if (picture(Picture::colBd + i) >= picture(Picture::colBd + i + 1)) return Refused::tiles;
    for (uint32_t j = 0; j < fRows; j++) if (picture(Picture::rowBd + j) >= picture(Picture::rowBd + j + 1)) return Refused::tiles;
    if (address & 63) return Refused::data;
    bool sync = picture(Picture::entropy_coding_sync_enabled_flag) != 0;

    // Before anything is written: every segment begins behind the one before it in the order of decoding, and the first one is not a dependent one
    auto before = [](const Block &a, const Block &b) { return a.tile != b.tile ? a.tile < b.tile : a.y != b.y ? a.y < b.y : a.x < b.x; };
    Block was = {};
    for (uint32_t s = 0; s < segments; s++) {
        Block at;
        if (!locate(uint32_t(slice(s, Slice::slice_segment_address)), at)) return Refused::segments;
        if (s == 0 ? (at.x || at.y || dependent(0)) : !before(was, at)) return Refused::segments;
        if (data[s].first >= data[s].end || (s && data[s].first < data[s - 1].end)) return Refused::data;
        was = at;
    }

    uint32_t parent = 0;
    for (uint32_t s = 0; s < segments; s++) {
        if (!dependent(s)) parent = s;
        put(0x40, uint32_t((address + data[s].first) >> 6));
        put(0x44, data[s].end - data[s].first);
        put(0x48, (data[s].first & 63) | 0x80);
        put(0x48, (data[s].first & 63) | 0x40);
        // The context variables begin anew where a slice or a tile begins (9.3.1), and so does a row with rows decoded apart
        Block first, slices, next = {fColumns * fRows, 0, 0};
        locate(uint32_t(slice(s, Slice::slice_segment_address)), first);
        locate(uint32_t(slice(parent, Slice::slice_segment_address)), slices);
        if (s + 1 < segments) locate(uint32_t(slice(s + 1, Slice::slice_segment_address)), next);
        Tile begun = tile(first.tile);
        bool fresh = !dependent(s) || (first.x == begun.x0 && first.y == begun.y0), anew = fresh || (sync && first.x == begun.x0);
        if (fresh) startStates(parent);
        if (anew) put(0x68, fresh ? 0x14500 : 0x14014);
        if (!references(parent, s)) return Refused::references;
        put(0x0, ((log2 - uint32_t(picture(Picture::log2_diff_max_min_luma_coding_block_size))) & 15)
               | log2 << 4
               | (uint32_t(picture(Picture::log2_min_luma_transform_block_size_minus2)) + 2 & 15) << 8
               | (uint32_t(picture(Picture::log2_min_luma_transform_block_size_minus2)) + uint32_t(picture(Picture::log2_diff_max_min_luma_transform_block_size)) + 2 & 15) << 12
               | (uint32_t(picture(Picture::bit_depth_luma_minus8)) + 8 & 15) << 16
               | (uint32_t(picture(Picture::bit_depth_chroma_minus8)) + 8 & 15) << 20
               | (uint32_t(picture(Picture::max_transform_hierarchy_depth_intra)) & 15) << 24
               | (uint32_t(picture(Picture::max_transform_hierarchy_depth_inter)) & 15) << 28);
        put(0x4, (uint32_t(picture(Picture::pcm_sample_bit_depth_luma_minus1)) + 1 & 15)
               | (uint32_t(picture(Picture::pcm_sample_bit_depth_chroma_minus1)) + 1 & 15) << 4
               | (uint32_t(picture(Picture::log2_min_pcm_luma_coding_block_size_minus3)) + 3 & 15) << 8
               | (uint32_t(picture(Picture::log2_min_pcm_luma_coding_block_size_minus3)) + uint32_t(picture(Picture::log2_diff_max_min_pcm_luma_coding_block_size)) + 3 & 15) << 12
               | 1u << 16
               | uint32_t(picture(Picture::amp_enabled_flag) != 0) << 18
               | uint32_t(picture(Picture::pcm_enabled_flag) != 0) << 19
               | uint32_t(picture(Picture::scaling_list_enabled_flag) != 0) << 20
               | uint32_t(picture(Picture::strong_intra_smoothing_enabled_flag) != 0) << 21);
        put(0x8, ((log2 - uint32_t(picture(Picture::diff_cu_qp_delta_depth))) & 15)
               | uint32_t(picture(Picture::cu_qp_delta_enabled_flag) != 0) << 4
               | uint32_t(picture(Picture::transquant_bypass_enabled_flag) != 0) << 5
               | uint32_t(picture(Picture::transform_skip_enabled_flag) != 0) << 6
               | uint32_t(picture(Picture::sign_data_hiding_enabled_flag) != 0) << 7
               | (uint32_t(picture(Picture::pps_cb_qp_offset)) + uint32_t(slice(parent, Slice::slice_cb_qp_offset)) & 255) << 8
               | (uint32_t(picture(Picture::pps_cr_qp_offset)) + uint32_t(slice(parent, Slice::slice_cr_qp_offset)) & 255) << 16
               | uint32_t(picture(Picture::constrained_intra_pred_flag) != 0) << 24);
        if (s == 0 && picture(Picture::scaling_list_enabled_flag)) scalingLists();                  // once in a list

        put(0x18, slices.x | slices.y << 16);
        for (uint32_t e = 0;; e++) {
            Tile in = tile(first.tile);
            // The part goes to the end of its tile (with rows decoded apart: of its row in the tile), or to the block before the next segment's first, whichever comes first
            Block end = {first.tile, in.x1, sync ? first.y : in.y1}, after = {first.tile + 1, 0, 0};
            bool last;
            if (next.tile == first.tile && (next.y < end.y || (next.y == end.y && next.x <= end.x))) {
                end = next.x > in.x0 ? Block{first.tile, next.x - 1, next.y} : Block{first.tile, in.x1, next.y - 1};
                last = true;
            } else {
                if (sync && end.y < in.y1) {
                    after = {first.tile, in.x0, end.y + 1};
                } else if (after.tile < fColumns * fRows) {
                    Tile t = tile(after.tile);
                    after.x = t.x0;
                    after.y = t.y0;
                }
                last = after.tile == next.tile && after.x == next.x && after.y == next.y;
            }
            part(s, parent, e, last, first, end, in, anew);
            if (last) break;
            first = after;
        }
    }
    return fCount > fMost ? Refused::full : Refused::none;
}

}  // namespace BroadcomBCM2712HEVC
