//
//  ColorMatrix.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The matrix that WindowServer wants applied to every picture for a colour filter of the accessibility settings. It asks every display
//  of IOMobileFramebuffer for it, also when no filter is on, and asks again with each picture as long as it is refused.
//  The driver's own ports apply it in the HDMI part (PictureColours.hpp). On the firmware's picture only a matrix that changes nothing is taken.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef ColorMatrix_hpp
#define ColorMatrix_hpp

#include <stdint.h>

namespace Compositor {

/// What Apple calls IOMFBColorFixedMatrix. Fixed point, 32 bits after the point. Read in IOMobileFramebuffer.framework (kern_SwapSetColorMatrix)
/// and IOMobileGraphicsFamily (s_swap_set_color_matrix) of macOS 26.5; the latter is the same in 27.3.1.
struct ColorMatrix {
    int64_t before[3];              ///< Added to red, green and blue
    int64_t factors[3][3];
    int64_t after[3];

    static constexpr int64_t kOne = 1ll << 32;
};
static_assert(sizeof(ColorMatrix) == 120 && __builtin_offsetof(ColorMatrix, factors) == 24 && __builtin_offsetof(ColorMatrix, after) == 96);

/// Whether every colour stays exactly as it is. No matrix at all, a null pointer, is Apple's way to say that too.
constexpr bool changesNothing(const ColorMatrix *matrix)
{
    if (matrix == nullptr) {
        return true;
    }
    for (int row = 0; row < 3; row++) {
        for (int column = 0; column < 3; column++) {
            if (matrix->factors[row][column] != (row == column ? ColorMatrix::kOne : 0)) {
                return false;
            }
        }
        if (matrix->before[row] != 0 || matrix->after[row] != 0) {
            return false;
        }
    }
    return true;
}

/// The filter's scale, which comes after the matrix: 16 bits after the point.
constexpr bool scaleChangesNothing(int32_t scale) { return scale == 1 << 16; }

} // namespace Compositor

#endif /* ColorMatrix_hpp */
