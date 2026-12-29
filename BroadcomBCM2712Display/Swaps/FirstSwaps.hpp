// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Chapter 3.6: lines for the log about the first swaps of a display.
#pragma once

#include "Requests.hpp"

namespace swapparts {

struct PictureFacts {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
};

class FirstSwaps {
public:
    static constexpr uint32_t kMost = 8;       // lines, if several are asked for
    static constexpr uint32_t kLineSize = 288; // with the zero at the end
    static constexpr uint32_t kNameSize = 32;  // more of a name is cut off

    void start(bool several) { lines_ = several ? kMost : 1; }

    // Gate closed, for each swap that is taken. True: there is a line to write.
    bool taken(const Swap &, bool lit, const PictureFacts &picture, uint32_t modeWidth, uint32_t modeHeight);

    // Any thread, with the gate open. False: there is no line now. Each line is
    // given out once, without an end of line.
    bool line(char (&text)[kLineSize], const char *display);

    uint64_t count() const { return __atomic_load_n(&count_, __ATOMIC_RELAXED); }

private:
    struct Record {
        uint32_t number, changes, intent;
        bool lit, hasPicture;
        PictureFacts picture;
        uint32_t modeWidth, modeHeight;
    };

    uint64_t count_ = 0;
    uint32_t lines_ = 0;
    uint32_t kept_ = 0;  // records that are there; never written again
    uint32_t given_ = 0; // lines that were given out
    Record records_[kMost] = {};
};

} // namespace swapparts
