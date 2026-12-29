//
//  Limits.swift
//  All limits in one place: which films this driver takes, and how much of anything the parser takes. The numbers of the levels are from H.265 (V9), tables A.8 and A.9, and A.4.2.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

/// "Ours" are the films that this driver takes: Main, Main 10 and Main Still Picture, 4:2:0, and within these limits. Any other is refused, so that macOS's own decoder plays it.
/// These limits are our decisions. They do not say what the hardware can do
enum Ours {
    static let width = 4096, height = 2160
    static let depths = [8, 10]                     // of luma, in bits. The colours must have the same, as macOS has no kind of surface for unequal ones
    static let level = 186                          // general_level_idc: 30 times the level, so 6.2. Films of a size that we take can say a high level: we have seen 6.1
}

/// Sizes of the fixed structures, and limits on the work that one input can cause
enum Most {
    static let references = 16                      // MaxDpbSize is never more, A.4.2
    static let active = 15                          // num_ref_idx_l0_active_minus1 is 0 to 14
    static let candidates = 64                      // num_short_term_ref_pic_sets
    static let longTermCandidates = 32              // num_long_term_ref_pics_sps
    static let subLayers = 7
    static let tileColumns = 20, tileRows = 22      // level 6.2
    static let slices = 600                         // slice segments of a picture, level 6.2
    static let entryPoints = 440                    // of a picture: at most one for each tile (20 x 22) or row of blocks (at most 135)

    static let setBytes = 4096                      // of a parameter set as it comes. Those of usual films have below 200, with all scaling lists about 1000. Only one that is made to be long needs more
    static let headerBytes = 4096                   // of a slice, looked at for its header. The longest one that is possible has 440 entry points of 4 bytes, 256 bytes of extension, and below 1 KB of all else
    static let plainHeaderBytes = 1024              // the same for a header without entry points and extension: 16 references of up to 100 bits each, lists and 24 weights, below 600 bytes
    static let units = 2048                         // of a frame. 600 slices, the parameter sets, and messages (SEI) before and after them
    static let sets = 96                            // parameter sets in a frame or a record: each number once (16, 16 and 64). The time that one input can cost goes mostly into these, if they are as long as they can be
    static let frameBytes = 1 << 28                 // so that each place in a frame fits into a number of 32 bits
    static let recordBytes = 1 << 20                // of the film's record (hvcC)
}

/// The limits of a level, tables A.8 and A.9
struct Level {
    var idc: Int
    var MaxLumaPs: Int
    var MaxTileRows: Int, MaxTileCols: Int

    static let all = [
        Level(idc: 30, MaxLumaPs: 36_864, MaxTileRows: 1, MaxTileCols: 1), Level(idc: 60, MaxLumaPs: 122_880, MaxTileRows: 1, MaxTileCols: 1),
        Level(idc: 63, MaxLumaPs: 245_760, MaxTileRows: 1, MaxTileCols: 1), Level(idc: 90, MaxLumaPs: 552_960, MaxTileRows: 2, MaxTileCols: 2),
        Level(idc: 93, MaxLumaPs: 983_040, MaxTileRows: 3, MaxTileCols: 3), Level(idc: 123, MaxLumaPs: 2_228_224, MaxTileRows: 5, MaxTileCols: 5),
        Level(idc: 156, MaxLumaPs: 8_912_896, MaxTileRows: 11, MaxTileCols: 10), Level(idc: 186, MaxLumaPs: 35_651_584, MaxTileRows: 22, MaxTileCols: 20),
    ]

    /// Levels with the same limits are one entry, and a number between two levels counts as the higher one (A.2)
    static func limits(_ general_level_idc: Int) -> Level? { all.first { general_level_idc <= $0.idc } }

    /// (A-2), with maxDpbPicBuf 6 as in Main and Main 10
    func MaxDpbSize(_ samples: Int) -> Int {
        if samples <= MaxLumaPs >> 2 { return 16 }
        if samples <= MaxLumaPs >> 1 { return 12 }
        if samples <= (3 * MaxLumaPs) >> 2 { return 8 }
        return 6
    }
}
