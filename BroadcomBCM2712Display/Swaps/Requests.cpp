// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
#include "Requests.hpp"

#include "Offsets.hpp"

namespace swapparts {

static_assert(kLayers == frame::apple::swap::kLayers && sizeof(Rect) == offsets::swap::LayerPlace::step && sizeof(Surface *) == offsets::swap::Surface::step);

// Some fields are not aligned, so all are copied byte for byte.
template <typename T> static T get(const void *object, uint32_t offset) {
    T value;
    __builtin_memcpy(&value, static_cast<const uint8_t *>(object) + offset, sizeof value);
    return value;
}

template <typename T> static void put(void *object, uint32_t offset, T value) {
    __builtin_memcpy(static_cast<uint8_t *>(object) + offset, &value, sizeof value);
}

Request *currentOf(const void *display) { return get<Request *>(display, offsets::kCurrent); }
Request *firstOf(const void *display) { return get<Request *>(display, offsets::kQueueFirst); }
Request *nextOf(const Request *r) { return get<Request *>(r, offsets::kNext); }
uint32_t numberOf(const Request *r) { return get<uint32_t>(r, offsets::kNumber); }
bool isAborted(const Request *r) { return (get<uint8_t>(r, offsets::kAborted) & 1) != 0; }
Ticks wantedOf(const Request *r) { return get<Ticks>(r, offsets::kWanted); }

Swap readSwap(const Request *r) {
    Swap swap;
    swap.number = numberOf(r);
    swap.changes = get<uint32_t>(r, offsets::kChanges);
    swap.ready = get<uint32_t>(r, offsets::kReady);
    swap.intent = get<uint32_t>(r, offsets::kIntent);
    swap.aborted = isAborted(r);
    swap.ofClass = get<const void *>(r, offsets::kClient) == nullptr;
    swap.wanted = wantedOf(r);
    swap.submitted = get<Ticks>(r, offsets::kSubmitted);
    swap.fromSender = get<Ticks>(r, offsets::kFromSender);
    swap.surfacesReady = get<Ticks>(r, offsets::kSurfacesReady);
    for (uint32_t i = 0; i < kLayers; ++i) swap.surface[i] = get<Surface *>(r, offsets::kSurface + 8 * i);
    for (uint32_t i = 0; i < 2; ++i) {
        swap.source[i] = get<Rect>(r, offsets::kSource + 16 * i);
        swap.place[i] = get<Rect>(r, offsets::kPlace + 16 * i);
    }
    return swap;
}

bool mayBeShown(const Request *r) { return (get<uint32_t>(r, offsets::kIntent) & ~8u) == 0 && !isAborted(r); }

// Only the four layers have surfaces. A higher bit says that something else
// changes, and nobody would ever make that ready.
bool layersReady(const Request *r) {
    constexpr uint32_t kAll = (1u << kLayers) - 1;
    return (get<uint32_t>(r, offsets::kChanges) & ~get<uint32_t>(r, offsets::kReady) & kAll) == 0;
}

// The request is looked for before anything in it is read: it may be gone.
// All checks come before the first writing, so a refusal has changed nothing.
// The order of the writings is VM's (0xf0fc to 0xf158).
Taking makeCurrent(ClassSide &side, Request *request) {
    void *const display = side.object;
    if (currentOf(display) != nullptr) return Taking::OtherIsCurrent;

    uint8_t *place = static_cast<uint8_t *>(display) + offsets::kQueueFirst; // of the pointer to the request
    Request *at = firstOf(display);
    while (at != nullptr && at != request) {
        place = reinterpret_cast<uint8_t *>(at) + offsets::kNext;
        at = nextOf(at);
    }
    if (at == nullptr) return Taking::NotQueued;

    Request *const following = nextOf(request);
    uint8_t *const itsNext = reinterpret_cast<uint8_t *>(request) + offsets::kNext;
    if (get<uint8_t *>(request, offsets::kPrevious) != place) return Taking::Damaged;
    if (following != nullptr && get<uint8_t *>(following, offsets::kPrevious) != itsNext) return Taking::Damaged;

    put(display, offsets::kCurrent, request);
    side.setTaken(request);
    if (following != nullptr) put(following, offsets::kPrevious, place);
    else put(display, offsets::kQueueEnd, place);
    put(place, 0, following);
    return Taking::Taken;
}

// Leaves behind what note_vbl_ISR() would (0x27414 to 0x2748c), had the class's
// clock said that time.
bool noteRefresh(void *display, Ticks at, Ticks nominalPeriod) {
    const Ticks last = get<Ticks>(display, offsets::kRefreshTime);
    if (at <= last) return false;
    put(display, offsets::kRefreshCount, get<uint64_t>(display, offsets::kRefreshCount) + 1);
    put(display, offsets::kRefreshCount32, get<uint32_t>(display, offsets::kRefreshCount32) + 1);
    put<uint64_t>(display, offsets::kFirstRefresh, last == 0 ? 1 : 0);
    put<Ticks>(display, offsets::kRefreshTime, at);
    put<Ticks>(display, offsets::kRefreshDistance, last == 0 ? nominalPeriod : at - last);
    put<Ticks>(display, offsets::kSinceOther, at - get<Ticks>(display, offsets::kOtherTime));
    put<Ticks>(display, offsets::kOtherTime, at);
    return true;
}

} // namespace swapparts
