// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// What all the pieces share: the words, and what they need from outside.
// CALLS.md describes every call. A zeroed object of any class here is a valid
// fresh one, and none asks the kernel for anything.
#pragma once

#include <stdint.h>

namespace swapparts {

using Ticks = uint64_t; // units of the class's clock

struct Surface; // an IOSurface
struct Request; // an IOMFBSwapIORequest

constexpr uint32_t kLayers = 4;
constexpr uint32_t kPictureBit = 1;
constexpr uint32_t kPointerBit = 2;

struct Rect {
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    friend bool operator==(const Rect &, const Rect &) = default;
};

// The three counters of a surface that show a writing which was announced.
// `begun` and `ended` apart do not mean that somebody is writing: some writings
// raise `begun` alone, and then the two stay apart for good.
struct ContentMark {
    uint32_t begun = 0;
    uint32_t ended = 0;
    uint64_t deviceEnded = 0;
    friend bool operator==(const ContentMark &, const ContentMark &) = default;
};

// Both of the same surface, which has lived from the one to the other. None of
// the counters ever goes back, so whoever has begun or ended in between is seen.
// Whoever holds a lock at both is seen by the first mark after his end.
inline bool writtenBetween(const ContentMark &a, const ContentMark &b) { return !(a == b); }

// Apple's class as the pieces need it. All with the gate closed.
class ClassSide {
public:
    void *object = nullptr; // the display object; its fields are read by Offsets.hpp

    virtual Ticks now() = 0;
    virtual Ticks ticksOf(uint64_t nanoseconds) = 0;
    virtual int32_t dropObsolete() = 0;
    virtual bool dropNoOp() = 0;
    virtual void dropAborted() = 0;
    virtual void dropDummy() = 0;
    virtual void drop(Request *, bool shown) = 0;
    virtual void setTaken(Request *) = 0;
    virtual void completeShown() = 0;
    virtual void wakeSleepers() = 0;
    virtual void sleep(Ticks length) = 0; // never shorter; the gate stays closed

protected:
    ~ClassSide() = default;
};

// Any thread, gate open or closed.
class SurfaceSide {
public:
    virtual ContentMark mark(const Surface *) = 0;
    virtual void retain(Surface *) = 0;
    virtual void release(Surface *) = 0;

protected:
    ~SurfaceSide() = default;
};

} // namespace swapparts
