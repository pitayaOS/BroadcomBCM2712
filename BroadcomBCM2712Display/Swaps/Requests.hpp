// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Chapter 2.1, 2.2 and 2.5, and A8: reading a request, making one the current
// one, noting a refresh. They only read and write the memory of Apple's objects.
#pragma once

#include "Basics.hpp"

namespace swapparts {

struct Swap {
    uint32_t number = 0;
    uint32_t changes = 0; // a bit for each layer
    uint32_t ready = 0;
    uint32_t intent = 0;
    bool aborted = false;
    bool ofClass = false; // the class made it itself, to clear the queue
    Ticks wanted = 0;     // 0: none
    Ticks submitted = 0;
    Ticks fromSender = 0;
    Ticks surfacesReady = 0;
    Surface *surface[kLayers] = {};
    Rect source[2]; // of the picture and of the pointer
    Rect place[2];

    bool changesPicture() const { return (changes & kPictureBit) != 0; }
    bool changesPointer() const { return (changes & kPointerBit) != 0; }
};

Swap readSwap(const Request *);
bool mayBeShown(const Request *);
bool layersReady(const Request *);

enum class Taking : uint8_t { Taken, OtherIsCurrent, NotQueued, Damaged };
Taking makeCurrent(ClassSide &, Request *);

bool noteRefresh(void *display, Ticks at, Ticks nominalPeriod);

// The class's queue. For the other pieces.
Request *currentOf(const void *display);
Request *firstOf(const void *display);
Request *nextOf(const Request *);
uint32_t numberOf(const Request *);
bool isAborted(const Request *);
Ticks wantedOf(const Request *);

} // namespace swapparts
