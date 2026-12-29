//
//  InventedLayouts.hpp
//  IOMMUTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Layouts of the table for the tests. "decoder" is no invention: it is the table of the decoder's block, as Linux makes it on a Raspberry Pi 5
//  (DecoderLayout.hpp). "caught" is the same as the kext uses it, with every free address on a page of its own (Layout::caught).
//
//  All others are INVENTED, and none is a guess at a real one: so that the driver is tried with entries of both sizes, with the page's number at the bottom and
//  higher up, with and without other bits, with an entry for "nothing" that is not 0, with one level and with two, and with pieces of several sizes and in
//  several bits.
//
#pragma once
#include <string>
#include "../../BroadcomBCM2712IOMMU/Block.hpp"

namespace BroadcomBCM2712IOMMU {

struct NamedLayout {
    const char *name;
    uint32_t bytes, shift, bits;
    uint64_t set, nothing;
    uint32_t unit, cover, split;
    uint64_t upper;
    Piece pieces[kPieces];
    bool caught;

    Layout layout() const {
        Layout layout;
        layout.bytes = bytes, layout.shift = shift, layout.bits = bits, layout.set = set, layout.nothing = nothing, layout.unit = unit;
        layout.cover = cover, layout.split = split, layout.upper = upper, layout.caught = caught;
        for (uint32_t k = 0; k < kPieces; k++) layout.pieces[k] = pieces[k];
        return layout;
    }
};

constexpr NamedLayout kLayouts[] = {
    {"four", 4, 0, 28, 0x80000000, 0, 14, 0, 0, 0, {}, false},
    {"eight", 8, 12, 36, 0x3, 0, 12, 0, 0, 0, {}, false},
    {"filled", 4, 2, 24, 0x1, 0xffc, 14, 0, 0, 0, {}, false},
    {"bare", 4, 0, 28, 0, 0, 12, 0, 0, 0, {}, false},
    {"decoder", 4, 0, 28, 0x30000000, 0, 12, 36, 22, 0x10000000, {}, false},
    {"pieces", 4, 0, 28, 0x10000000, 0, 12, 36, 22, 0x20000000, {{512, 0x80000000}, {128, 0x40000000}, {8, 0x20000000}}, false},
    {"wide", 8, 12, 36, 0x5, 0x8, 14, 38, 21, 0x700, {{512, 0x1000000000000}, {}, {32, 0x40}}, false},
    {"high", 4, 8, 24, 0x2, 0x1, 12, 37, 22, 0x81, {{2048, 0x10}, {64, 0x20}, {4, 0x30}}, false},
    {"caught", 4, 0, 28, 0x30000000, 0, 12, 36, 22, 0x10000000, {}, true},
    {"netted", 8, 12, 36, 0x5, 0, 14, 38, 21, 0x700, {{512, 0x1000000000000}, {}, {32, 0x40}}, true},
};

/// By its name; a layout that is not known() if there is none of that name
inline Layout layoutNamed(const std::string &name) {
    for (const NamedLayout &one : kLayouts) if (one.name == name) return one.layout();
    return Layout();
}

}
