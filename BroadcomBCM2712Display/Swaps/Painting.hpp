// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Chapter 3.4: whether the screen is touched, and when the kernel's text ends.
#pragma once

#include <stdint.h>

namespace swapparts {

struct Paint {
    bool draw = false;
    bool firstPicture = false; // said once in the life of a display, before anything is drawn
};

// All with the gate closed.
class Painting {
public:
    void start(bool kernelText) { text_ = kernelText; }

    // Before each drawing. hasPicture: one is wanted. screenLost: the screen
    // has not been painted since it lost what was on it.
    Paint ask(bool hasPicture, bool pictureNew, bool pointerNew, bool screenLost);

    bool isTextThere() const { return text_; }
    bool hadPicture() const { return hadPicture_; }

private:
    bool text_ = false;
    bool hadPicture_ = false;
};

} // namespace swapparts
