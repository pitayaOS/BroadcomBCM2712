// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
#include "Seen.hpp"

namespace swapparts {

template <typename T> static T load(const T &from) {
    T value;
    __atomic_load(&from, &value, __ATOMIC_RELAXED);
    return value;
}

template <typename T> static void store(T &to, T value) { __atomic_store(&to, &value, __ATOMIC_RELAXED); }

bool Seen::ask(const Surface *wanted, const Shape *shape) const {
    const uint32_t turn = __atomic_load_n(&turn_, __ATOMIC_ACQUIRE);
    if ((turn & 1) != 0) return true;

    const Known known = load(known_);
    bool yes = true;
    if (wanted == nullptr) {
        yes = known == Known::Failed || known == Known::Content;
    } else if (known == Known::Content && load(surface_) == wanted) {
        // It cannot be another one at the same address: this holds a reference.
        ContentMark mark;
        mark.begun = load(mark_.begun);
        mark.ended = load(mark_.ended);
        mark.deviceEnded = load(mark_.deviceEnded);
        yes = writtenBetween(mark, side_->mark(wanted));
        if (shape != nullptr) {
            uint32_t words[kWords];
            __builtin_memcpy(words, shape, sizeof words);
            for (uint32_t i = 0; i < kWords; ++i) yes = yes || load(shape_[i]) != words[i];
        }
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return yes || __atomic_load_n(&turn_, __ATOMIC_RELAXED) != turn;
}

void Seen::begin(Surface *surface, const Shape &shape) {
    if (!isReading()) __atomic_fetch_add(&turn_, 1, __ATOMIC_RELAXED);
    reading_ = surface;
    readingShape_ = shape;
    readingMark_ = surface != nullptr ? side_->mark(surface) : ContentMark();
    // The counters are read before anything of the picture is.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

// Never reports a reference that it does not hold: a surface that is still in
// use would look free then.
void Seen::become(Known known, Surface *surface) {
    static_assert(sizeof(Shape) == sizeof shape_);
    Surface *const before = surface_;
    if (!isReading()) __atomic_fetch_add(&turn_, 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    if (surface != nullptr && surface != before) side_->retain(surface);
    store(known_, known);
    store(surface_, surface);
    store(mark_.begun, readingMark_.begun);
    store(mark_.ended, readingMark_.ended);
    store(mark_.deviceEnded, readingMark_.deviceEnded);
    uint32_t words[kWords];
    __builtin_memcpy(words, &readingShape_, sizeof words);
    for (uint32_t i = 0; i < kWords; ++i) store(shape_[i], words[i]);
    reading_ = nullptr;
    __atomic_fetch_add(&turn_, 1, __ATOMIC_RELEASE);
    if (before != nullptr && before != surface) side_->release(before);
}

void Seen::succeeded() {
    if (isReading()) become(reading_ != nullptr ? Known::Content : Known::Empty, reading_);
}

void Seen::failed() {
    if (isReading()) become(Known::Failed, nullptr);
}

void Seen::abandoned() {
    if (!isReading()) return;
    reading_ = nullptr;
    __atomic_fetch_add(&turn_, 1, __ATOMIC_RELEASE);
}

void Seen::forget() { become(Known::Nothing, nullptr); }

uint32_t Seen::references(const Surface *surface) const { return surface != nullptr && load(surface_) == surface ? 1 : 0; }

PointerNews PointerSeen::news(const Pointer &wanted) const {
    if (needsImage(wanted)) return PointerNews::Image;
    if (wanted.surface == nullptr) return PointerNews::Nothing;
    const bool known = __atomic_load_n(&placeKnown_, __ATOMIC_ACQUIRE) != 0;
    return known && load(place_) == packed(wanted.place.x, wanted.place.y) ? PointerNews::Nothing : PointerNews::Moved;
}

void PointerSeen::placed(int32_t x, int32_t y) {
    store(place_, packed(x, y));
    __atomic_store_n(&placeKnown_, 1u, __ATOMIC_RELEASE);
}

void PointerSeen::forget() {
    image_.forget();
    __atomic_store_n(&placeKnown_, 0u, __ATOMIC_RELEASE);
}

bool wouldChange(const Swap &swap, const Wanted &wanted, const KeptUp &kept) {
    if (swap.changesPicture()) {
        const Picture brought = pictureOf(swap);
        // A first empty picture is news, too: black is right from then on.
        if (brought.kind != wanted.picture().kind || brought.surface != wanted.picture().surface) return true;
        for (uint32_t i = 0; i < kept.pictureCount; ++i) {
            if (kept.pictures[i]->needs(brought.surface)) return true;
        }
    }
    if (swap.changesPointer()) {
        const Pointer brought = pointerOf(swap);
        const Pointer &now = wanted.pointer();
        if (brought.surface != now.surface || !(brought.source == now.source) || !(brought.place == now.place)) return true;
        for (uint32_t i = 0; i < kept.pointerCount; ++i) {
            if (kept.pointers[i]->needsImage(brought)) return true;
        }
    }
    return false;
}

} // namespace swapparts
