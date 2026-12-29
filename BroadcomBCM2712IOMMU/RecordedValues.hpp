//
//  RecordedValues.hpp
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Values that were recorded while Linux started the decoder's IOMMU block of a Raspberry Pi 5: nine that it wrote, and three that it read. They
//  were the same at both recorded starts, on one board with one kernel. No document explains them. Which of them the block needs is not known.
//
#pragma once
#include "Block.hpp"

namespace BroadcomBCM2712IOMMU {

/// Linux's accesses in their order, see Step: written (1) or read (0), at the cache unit (1) or the block (0), the place, the value, and whether
/// the number that says where the table is has to be added (1). That number is not here: it was another one at each start
const Step kStart[] = {
{0, 0, 0x38, 0x20804774, 0},
{1, 0, 0x00, 0x0810100c, 0},
{0, 0, 0x24, 0x80003ffc, 0},
{1, 0, 0x24, 0x00003ffc, 0},
{1, 0, 0x14, 0x800000af, 0},
{1, 0, 0x1c, 0x00000000, 0},
{1, 0, 0x20, 0x800000a0, 0},
{1, 0, 0x04, 0x00000000, 1},
{1, 0, 0x30, 0x8000000e, 1},
{1, 1, 0x00, 0x00000003, 0},
{0, 1, 0x00, 0x80000001, 0},
{1, 0, 0x00, 0x04090803, 0},
};
const size_t kStartSteps = sizeof kStart / sizeof kStart[0];

}  // namespace BroadcomBCM2712IOMMU
