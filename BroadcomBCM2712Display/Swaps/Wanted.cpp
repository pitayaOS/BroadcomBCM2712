// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
#include "Wanted.hpp"

namespace swapparts {

Picture pictureOf(const Swap &swap) {
    Picture picture;
    picture.surface = swap.surface[0];
    picture.kind = picture.surface != nullptr ? PictureKind::There : PictureKind::TakenAway;
    picture.source = swap.source[0];
    picture.place = swap.place[0];
    return picture;
}

// All pointers that cover nothing are the same: none.
Pointer pointerOf(const Swap &swap) {
    Pointer pointer;
    if (swap.surface[1] == nullptr || swap.place[1].width == 0 || swap.place[1].height == 0) return pointer;
    pointer.surface = swap.surface[1];
    pointer.source = swap.source[1];
    pointer.place = swap.place[1];
    return pointer;
}

// The new one is held before the old one is let go of: they may be the same.
void Wanted::hold(Surface *&slot, Surface *now) {
    Surface *const before = slot;
    if (now != nullptr) side_->retain(now);
    slot = now;
    if (before != nullptr) side_->release(before);
}

void Wanted::take(const Swap &swap, uint32_t counts) {
    const uint32_t layers = swap.changes & counts;
    if ((layers & kPictureBit) != 0) {
        Picture brought = pictureOf(swap);
        hold(picture_.surface, brought.surface);
        picture_ = brought;
    }
    if ((layers & kPointerBit) != 0) {
        Pointer brought = pointerOf(swap);
        hold(pointer_.surface, brought.surface);
        pointer_ = brought;
    }
}

void Wanted::noPicture(PictureKind why) {
    hold(picture_.surface, nullptr);
    picture_ = Picture();
    if (why == PictureKind::TakenAway) picture_.kind = why;
}

void Wanted::noPointer() {
    hold(pointer_.surface, nullptr);
    pointer_ = Pointer();
}

void Wanted::forget() {
    noPicture(PictureKind::NoneYet);
    noPointer();
}

uint32_t Wanted::references(const Surface *surface) const {
    if (surface == nullptr) return 0;
    return (picture_.surface == surface ? 1u : 0u) + (pointer_.surface == surface ? 1u : 0u);
}

} // namespace swapparts
