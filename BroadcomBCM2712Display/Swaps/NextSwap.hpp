// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Chapter 3.1: which swap is next.
#pragma once

#include "Requests.hpp"

namespace swapparts {

struct Next {
    Request *request = nullptr; // still in the queue
    bool later = false;         // none now, but ask again at askAt
    Ticks askAt = 0;
};

class NextSwap {
public:
    Next next(ClassSide &);

    // Around whatever lets the class end or drop a request: while one of these
    // is open nothing is given out, as dropSwap_gated() would wipe it out.
    void enter() { ++depth_; }
    void leave() { --depth_; }
    bool isInside() const { return depth_ != 0; }

private:
    uint32_t depth_ = 0;
};

} // namespace swapparts
