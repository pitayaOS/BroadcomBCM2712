// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Chapter 3.2: what the swaps have left behind, and is wanted on the screen.
#pragma once

#include "Requests.hpp"

namespace swapparts {

enum class PictureKind : uint8_t { NoneYet, TakenAway, There };

struct Picture {
    PictureKind kind = PictureKind::NoneYet;
    Surface *surface = nullptr; // only if There
    Rect source;
    Rect place;
};

struct Pointer {
    Surface *surface = nullptr; // null: no pointer
    Rect source;
    Rect place;
};

// What a swap brings in these two layers, as if it changed both.
Picture pictureOf(const Swap &);
Pointer pointerOf(const Swap &);

// All with the gate closed.
class Wanted {
public:
    void start(SurfaceSide &side) { side_ = &side; }

    // `counts`: the layers that are to count, of those that the swap changes.
    // The swap must still hold its surfaces.
    void take(const Swap &, uint32_t counts = kPictureBit | kPointerBit);
    void noPicture(PictureKind why);
    void noPointer();
    void forget();

    const Picture &picture() const { return picture_; }
    const Pointer &pointer() const { return pointer_; }
    uint32_t references(const Surface *) const;

private:
    void hold(Surface *&slot, Surface *now);

    SurfaceSide *side_ = nullptr;
    Picture picture_;
    Pointer pointer_;
};

} // namespace swapparts
