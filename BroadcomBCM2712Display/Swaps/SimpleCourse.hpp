// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Chapter 3.5: shows the waiting swaps one after the other within the call,
// without a thread or a timer.
#pragma once

#include "NextSwap.hpp"
#include "Pace.hpp"

namespace swapparts {

enum class EndsBy : uint8_t {
    Nothing, // it has brought nothing that is not on the screen already
    Refresh, // drawn; ask awaitRefresh()
    Pace,    // drawn at a port that does not say where it is, or that stands; or in the dark
};

struct Drawing {
    EndsBy endsBy = EndsBy::Pace;
    Ticks refreshBegan = 0; // the last refresh, if known; only looked at with Nothing
};

struct Refresh {
    bool came = false;
    Ticks began = 0; // 0: not known
};

// The driver's part. Both are called with the gate closed, and must not open
// it, nor end or drop a request.
class Painter {
public:
    virtual Drawing draw(const Swap &) = 0;
    // Waits until a refresh has begun since the last draw(), or since the last
    // one that this has told of, but no longer than `longest`.
    virtual Refresh awaitRefresh(Ticks longest) = 0;

protected:
    ~Painter() = default;
};

struct CourseEnd {
    uint32_t ended = 0;
    bool later = false; // call again at askAt
    Ticks askAt = 0;
    bool damaged = false; // the class's queue is; nothing has been touched
};

class SimpleCourse {
public:
    void start(ClassSide &side, NextSwap &next, Pace &pace, Painter &painter) {
        side_ = &side;
        next_ = &next;
        pace_ = &pace;
        painter_ = &painter;
    }
    CourseEnd run(Ticks period);

private:
    void show(Request *, Ticks period);

    ClassSide *side_ = nullptr;
    NextSwap *next_ = nullptr;
    Pace *pace_ = nullptr;
    Painter *painter_ = nullptr;
    bool running_ = false;
};

} // namespace swapparts
