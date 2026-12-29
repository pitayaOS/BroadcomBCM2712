//
//  Shared.hpp
//  BroadcomBCM2712HEVC
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Memory that a program has as well: aligned pieces of at most eight bytes, and each byte is read once, as the program may change it meanwhile.
//
//  put() copies our bytes into such memory, fetch() copies from it. load() and store() are the single pieces of both.
//
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace BroadcomBCM2712HEVC {

struct Shared {
    template <typename T> static T load(const void *from) {
        return *static_cast<const volatile T *>(from);
    }
    template <typename T> static void store(void *to, T value) {
        *static_cast<volatile T *>(to) = value;
    }
    static bool whole(const void *at) { return (reinterpret_cast<uintptr_t>(at) & 7) == 0; }

    /// Our bytes into shared memory
    static void put(void *shared, const void *ours, size_t n) {
        uint8_t *to = static_cast<uint8_t *>(shared);
        const uint8_t *from = static_cast<const uint8_t *>(ours);
        for (; n && !whole(to); n--) store<uint8_t>(to++, *from++);
        for (; n >= 8; n -= 8, to += 8, from += 8) {
            uint64_t eight;
            __builtin_memcpy(&eight, from, sizeof eight);
            store<uint64_t>(to, eight);
        }
        for (; n; n--) store<uint8_t>(to++, *from++);
    }
    /// Shared bytes into our memory, each read once
    static void fetch(void *ours, const void *shared, size_t n) {
        uint8_t *to = static_cast<uint8_t *>(ours);
        const uint8_t *from = static_cast<const uint8_t *>(shared);
        for (; n && !whole(from); n--) *to++ = load<uint8_t>(from++);
        for (; n >= 8; n -= 8, to += 8, from += 8) {
            const uint64_t eight = load<uint64_t>(from);
            __builtin_memcpy(to, &eight, sizeof eight);
        }
        for (; n; n--) *to++ = load<uint8_t>(from++);
    }
};

}  // namespace BroadcomBCM2712HEVC
