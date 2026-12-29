//
//  Order.hpp
//  BroadcomBCM2712HEVC
//
//  Which of the jobs that wait the decoder's thread takes next. No IOKit and no lock, so that it can be tried in an ordinary process; the caller holds its lock.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  A film's start goes before any frame: VideoToolbox waits 1.1 s for its answer, and no frame of that film is here yet. But after some starts a frame has its turn, or a program that
//  starts films without an end would keep the others from theirs. A start that nobody waits for any more takes no time, so it takes no turn either, up to a bound, for the same reason.
//  Starts keep their order among each other, and so do frames.
//
#pragma once
#include <stdint.h>

namespace BroadcomBCM2712HEVC {

class Order {
public:
    enum : uint32_t { kStarts = 4, kDropped = 512 };    // both our own choice

    /// Of `count` jobs, oldest first, the place of the next one; `count` if none can be done now. isStart(i): a start, else a frame. can(i): it can be done now; a start always can
    template <class IsStart, class Can> uint32_t next(uint32_t count, IsStart isStart, Can can) {
        const bool startsFirst = fStarts < kStarts;
        uint32_t place = count;
        for (uint32_t i = 0; i < count; i++) {
            if (!can(i)) continue;
            if (place == count) place = i;              // the oldest at all, if there is none of the kind whose turn it is
            if (isStart(i) != startsFirst) continue;
            place = i;
            break;
        }
        if (place == count) return count;
        if (isStart(place)) fStarts++;
        else fStarts = fDropped = 0;
        return place;
    }
    /// The start that was taken last is one that nobody waits for
    void dropped() {
        if (!fStarts || fDropped >= kDropped) return;
        fStarts--;
        fDropped++;
    }

private:
    uint32_t fStarts = 0, fDropped = 0;                 // since the last frame
};

}  // namespace BroadcomBCM2712HEVC
