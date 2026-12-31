// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Where the fields lie that Apple's framebuffer classes do not offer by a
// method, and the only way to read and write them. Needs no kernel header. The
// places themselves are those of the macOS for which the driver is built, 26.5
// and 26.7.5 or 27.3.1: macOS26/Places.hpp or macOS27/Places.hpp.
#pragma once

#include <stdint.h>

#include "AppleSystem.hpp"

namespace frame::apple {

// One field, or a row of equal ones that lie `Step` bytes apart. An access is
// a single load or store, as if the field were a member.
template <class T, unsigned Offset, unsigned Step = 0>
struct ReadOnlyField {
    using Type = T;
    static constexpr unsigned offset = Offset;
    static constexpr unsigned step = Step;
    static constexpr bool aligned = Offset % alignof(T) == 0 && Step % alignof(T) == 0;

    static T read(const void *object, unsigned index = 0)
    {
        const unsigned char *at = static_cast<const unsigned char *>(object) + Offset + index * Step;
        if constexpr (aligned && sizeof(T) <= 8) {
            typedef T __attribute__((may_alias)) Aliased;
            return __atomic_load_n(reinterpret_cast<const Aliased *>(at), __ATOMIC_RELAXED);
        } else {
            T value;
            __builtin_memcpy(&value, at, sizeof value);
            return value;
        }
    }
};

template <class T, unsigned Offset, unsigned Step = 0>
struct Field : ReadOnlyField<T, Offset, Step> {
    static void write(void *object, T value, unsigned index = 0)
    {
        unsigned char *at = static_cast<unsigned char *>(object) + Offset + index * Step;
        if constexpr (Field::aligned && sizeof(T) <= 8) {
            typedef T __attribute__((may_alias)) Aliased;
            __atomic_store_n(reinterpret_cast<Aliased *>(at), value, __ATOMIC_RELAXED);
        } else {
            __builtin_memcpy(at, &value, sizeof value);
        }
    }
};

struct Rectangle {
    uint32_t x, y, width, height;
};

} // namespace frame::apple

#include APPLE_PLACES

namespace frame::apple {

// IOMobileFramebufferLegacy
namespace display {
// Width and height together, width in the low half. They share one aligned
// piece of 8 bytes, so nobody sees the width of one mode with the height of another.
using Size = Field<uint64_t, Width::offset>;
static_assert(Size::aligned && Height::offset == Width::offset + 4);
}

// IOMFBSwapIORequest
namespace swap {
constexpr unsigned kLayers = 4;
static_assert(!LayerPlace::aligned);
}

} // namespace frame::apple
