//
//  DecoderLayout.hpp
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The table of the decoder's IOMMU block (0x10_0000_5100). It was read once, on a Raspberry Pi 5 under Linux: the
//  entries of buffers whose addresses were known, 532 of them.
//
//      What                                                    From where
//      An entry has 4 bytes                                    Read
//      The physical page's number from bit 0 on                Read
//      That number has 28 bits                                 21 bits were seen in use, and bits 21 to 27 were 0 in every entry. That they belong to
//                                                              the number is taken from the table of the display's block, which has the same form
//      Bits 28 and 29 are set in every entry that maps         Read
//      0 maps nothing                                          Read
//      The table's place is told in units of 4096 bytes        Read
//      An upper entry for each 4 MiB, with bit 28 set          Read, in two upper entries
//      Bits 30 and 31 stay 0, so no pieces (Layout::pieces)    They were 0 in every entry. In the display's table they give the size of a piece;
//                                                              whether they do here is not known, as no buffer lay in one piece of more than 16 KiB
//      An upper entry for every address of 36 bits             Our own decision
//      `caught`                                                Our own decision. Linux leaves the entries of free addresses 0; here they lead to a
//                                                              page of our own (Block.hpp), by an entry like any other that maps
//
#pragma once
#include "Block.hpp"

namespace BroadcomBCM2712IOMMU {

inline Layout decoderLayout() {
    Layout layout;
    layout.bytes = 4, layout.shift = 0, layout.bits = 28, layout.set = 0x30000000, layout.nothing = 0, layout.unit = 12;
    layout.cover = 36, layout.split = 22, layout.upper = 0x10000000;
    layout.caught = true;
    return layout;
}

}
