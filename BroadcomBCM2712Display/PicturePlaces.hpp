// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Which of the remembered pictures makes room for a new one.

#ifndef PICTURE_PLACES_HPP
#define PICTURE_PLACES_HPP

#include <stddef.h>
#include <stdint.h>

namespace picture_places {

inline constexpr size_t kPlaces = 6;

struct Choice {
    uint32_t place;
    bool forgets;  // a picture is still there and makes room
};

// Only the order of the comings is kept and nothing is counted up, so there is
// nothing that can run over. An object of zero bytes has all places free.
class Places {
public:
    // The place for a new picture. It is taken only once came() is told.
    constexpr Choice choose() const {
        if (count_ == kPlaces) {
            return {order_[kPlaces - 1], true};
        }
        uint32_t place = 0;
        while (taken(place)) {
            ++place;
        }
        return {place, false};
    }

    // A picture, new or known, has come in this place.
    constexpr void came(size_t place) {
        if (place >= kPlaces) {
            return;
        }
        size_t position = find(place);
        if (position == count_) {
            ++count_;
        }
        for (; position > 0; --position) {
            order_[position] = order_[position - 1];
        }
        order_[0] = static_cast<uint8_t>(place);
    }

    constexpr void freed(size_t place) {
        size_t position = find(place);
        if (position == count_) {
            return;
        }
        --count_;
        for (; position < count_; ++position) {
            order_[position] = order_[position + 1];
        }
        order_[count_] = 0;
    }

    constexpr void freeAll() { *this = Places{}; }

    constexpr bool taken(size_t place) const { return find(place) != count_; }

private:
    // Where the place stands in the order, or count_ if it is free.
    constexpr size_t find(size_t place) const {
        size_t position = 0;
        while (position < count_ && order_[position] != place) {
            ++position;
        }
        return position;
    }

    uint8_t order_[kPlaces] = {};  // the taken places, the latest coming first
    uint8_t count_ = 0;            // how many are taken
};

static_assert(sizeof(Places) <= 64);

}  // namespace picture_places

#endif
