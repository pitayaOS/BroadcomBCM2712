// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
#include "Painting.hpp"

namespace swapparts {

Paint Painting::ask(bool hasPicture, bool pictureNew, bool pointerNew, bool screenLost) {
    Paint paint;
    if (text_ && !hasPicture) return paint; // the console writes into the same memory
    paint.draw = pictureNew || pointerNew || screenLost;
    if (paint.draw && hasPicture && !hadPicture_) {
        paint.firstPicture = true;
        hadPicture_ = true;
        text_ = false;
    }
    return paint;
}

} // namespace swapparts
