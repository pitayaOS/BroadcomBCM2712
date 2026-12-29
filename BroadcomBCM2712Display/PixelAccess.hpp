// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// The only place that touches the memory of pages and of WindowServer's pictures.
//
// Such memory can be of a type in which an access must lie at a multiple of its own size;
// anything else is a panic. A compiler may join or split ordinary loads and stores, so each
// access here is one instruction written out by hand. Everywhere else these addresses are
// plain numbers, which cannot be read or written by accident.

#pragma once

#include <stddef.h>
#include <stdint.h>

// A test can define this to be told of each access right before it happens.
#ifndef SCREEN_WATCH_ACCESS
#define SCREEN_WATCH_ACCESS(isWrite, address, bytes) ((void)0)
#endif

namespace screen {

namespace access {

struct Pair {
    uint64_t first;
    uint64_t second;
};

inline uint8_t read1(uintptr_t from)
{
    uint32_t value;
    SCREEN_WATCH_ACCESS(false, from, 1);
    __asm__ volatile("ldrb %w0, %1" : "=r"(value) : "Q"(*reinterpret_cast<const uint8_t *>(from)));
    return static_cast<uint8_t>(value);
}

inline uint16_t read2(uintptr_t from)
{
    uint32_t value;
    SCREEN_WATCH_ACCESS(false, from, 2);
    __asm__ volatile("ldrh %w0, %1" : "=r"(value) : "Q"(*reinterpret_cast<const uint16_t *>(from)));
    return static_cast<uint16_t>(value);
}

inline uint32_t read4(uintptr_t from)
{
    uint32_t value;
    SCREEN_WATCH_ACCESS(false, from, 4);
    __asm__ volatile("ldr %w0, %1" : "=r"(value) : "Q"(*reinterpret_cast<const uint32_t *>(from)));
    return value;
}

inline uint64_t read8(uintptr_t from)
{
    uint64_t value;
    SCREEN_WATCH_ACCESS(false, from, 8);
    __asm__ volatile("ldr %x0, %1" : "=r"(value) : "Q"(*reinterpret_cast<const uint64_t *>(from)));
    return value;
}

inline void read16(uintptr_t from, uint64_t &first, uint64_t &second)
{
    uint64_t a, b;
    SCREEN_WATCH_ACCESS(false, from, 16);
    __asm__ volatile("ldp %x0, %x1, %2" : "=r"(a), "=r"(b) : "Q"(*reinterpret_cast<const Pair *>(from)));
    first = a;
    second = b;
}

inline void write4(uintptr_t to, uint32_t value)
{
    SCREEN_WATCH_ACCESS(true, to, 4);
    __asm__ volatile("str %w1, %0" : "=Q"(*reinterpret_cast<uint32_t *>(to)) : "r"(value));
}

inline void write8(uintptr_t to, uint64_t value)
{
    SCREEN_WATCH_ACCESS(true, to, 8);
    __asm__ volatile("str %x1, %0" : "=Q"(*reinterpret_cast<uint64_t *>(to)) : "r"(value));
}

inline void write16(uintptr_t to, uint64_t first, uint64_t second)
{
    SCREEN_WATCH_ACCESS(true, to, 16);
    __asm__ volatile("stp %x1, %x2, %0" : "=Q"(*reinterpret_cast<Pair *>(to)) : "r"(first), "r"(second));
}

} // namespace access

// Two loads and stores for ordinary memory of ours, at any address.
inline uint64_t loadPlain8(const void *from)
{
    uint64_t value;
    __builtin_memcpy(&value, from, sizeof value);
    return value;
}

inline uint32_t loadPlain4(const void *from)
{
    uint32_t value;
    __builtin_memcpy(&value, from, sizeof value);
    return value;
}

inline void readStep(uintptr_t from, uint8_t *to, uint64_t step)
{
    if (step == 8) {
        const uint64_t value = access::read8(from);
        __builtin_memcpy(to, &value, 8);
    } else if (step == 4) {
        const uint32_t value = access::read4(from);
        __builtin_memcpy(to, &value, 4);
    } else if (step == 2) {
        const uint16_t value = access::read2(from);
        __builtin_memcpy(to, &value, 2);
    } else {
        *to = access::read1(from);
    }
}

// Reads bytes that begin and end anywhere, each once, with aligned accesses only.
// Pairs are used at multiples of 16 and nowhere else.
inline void readBytes(uintptr_t from, void *into, uint64_t bytes)
{
    uint8_t *to = static_cast<uint8_t *>(into);
    while (bytes != 0 && (from & 15) != 0) {
        uint64_t step = from & (~from + 1); // the largest power of two that divides the address
        while (step > bytes) {
            step >>= 1;
        }
        readStep(from, to, step);
        from += step;
        to += step;
        bytes -= step;
    }
    for (; bytes >= 16; from += 16, to += 16, bytes -= 16) {
        uint64_t pair[2];
        access::read16(from, pair[0], pair[1]);
        __builtin_memcpy(to, pair, 16);
    }
    for (uint64_t step = 8; step != 0; step >>= 1) {
        if ((bytes & step) != 0) {
            readStep(from, to, step);
            from += step;
            to += step;
        }
    }
}

// Writes a run of pixels. `to` is a multiple of 4; pairs are used at multiples of 16 only.
inline void writePixels(uintptr_t to, const uint32_t *from, uint64_t pixels)
{
    if (pixels != 0 && (to & 4) != 0) {
        access::write4(to, loadPlain4(from));
        to += 4;
        from += 1;
        pixels -= 1;
    }
    if (pixels >= 2 && (to & 8) != 0) {
        access::write8(to, loadPlain8(from));
        to += 8;
        from += 2;
        pixels -= 2;
    }
#pragma clang loop unroll_count(4)
    for (; pixels >= 4; to += 16, from += 4, pixels -= 4) {
        access::write16(to, loadPlain8(from), loadPlain8(from + 2));
    }
    if (pixels >= 2) {
        access::write8(to, loadPlain8(from));
        to += 8;
        from += 2;
        pixels -= 2;
    }
    if (pixels != 0) {
        access::write4(to, loadPlain4(from));
    }
}

} // namespace screen
