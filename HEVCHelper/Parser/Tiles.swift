//
//  Tiles.swift
//  Where the tiles of a picture are, H.265, 6.5.1. The standard makes tables of all blocks. Here what is needed of them is computed for single blocks.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

struct Tiles {
    var columns = 1, rows = 1
    var colBd: [21 of Int] = .init(repeating: 0), rowBd: [23 of Int] = .init(repeating: 0)      // where each begins, in blocks (CTBs); the last one is the picture's edge

    init() {}

    init(_ sps: SPS, _ pps: PPS) throws(Refusal) {
        let width = sps.PicWidthInCtbsY, height = sps.PicHeightInCtbsY
        columns = pps.num_tile_columns_minus1 + 1
        rows = pps.num_tile_rows_minus1 + 1
        guard columns <= width else { throw Refusal(.outOfRange, .num_tile_columns_minus1, columns - 1) }
        guard rows <= height else { throw Refusal(.outOfRange, .num_tile_rows_minus1, rows - 1) }
        for i in 0..<columns { colBd[i + 1] = pps.uniform_spacing_flag ? (i + 1) * width / columns : i == columns - 1 ? width : colBd[i] + pps.column_width_minus1[i] + 1 }
        for j in 0..<rows { rowBd[j + 1] = pps.uniform_spacing_flag ? (j + 1) * height / rows : j == rows - 1 ? height : rowBd[j] + pps.row_height_minus1[j] + 1 }
        guard colBd[columns - 1] < width else { throw Refusal(.outOfRange, .column_width_minus1, colBd[columns - 1]) }
        guard rowBd[rows - 1] < height else { throw Refusal(.outOfRange, .row_height_minus1, rowBd[rows - 1]) }
    }

    /// For a block: the number of its tile, its place in the tile scan of the picture (CtbAddrRsToTs), and whether it is the first one of its tile
    func find(_ ctbAddrRs: Int) -> (TileId: Int, CtbAddrInTs: Int, first: Bool) {
        let width = colBd[columns]
        let tbX = ctbAddrRs % width, tbY = ctbAddrRs / width
        var tileX = 0, tileY = 0
        while tileX < columns - 1 && tbX >= colBd[tileX + 1] { tileX += 1 }
        while tileY < rows - 1 && tbY >= rowBd[tileY + 1] { tileY += 1 }
        let left = colBd[tileX], top = rowBd[tileY]
        let before = top * width + left * (rowBd[tileY + 1] - top)                  // blocks of all tiles before this one
        return (tileY * columns + tileX, before + (tbY - top) * (colBd[tileX + 1] - left) + tbX - left, tbX == left && tbY == top)
    }
}
