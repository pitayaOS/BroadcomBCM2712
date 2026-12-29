// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The kernel's side of the pieces: calls Apple's class, IOSurface and the
// kernel, and decides nothing. One for each display object.
//
// SWAP_CLASS_HEADER names another header than the driver's own that declares
// IOMobileFramebufferLegacy, IOMFBSwapIORequest and IOSurface: for a check.
#pragma once

#include "FirstSwaps.hpp"
#ifndef SWAP_CLASS_HEADER
#define SWAP_CLASS_HEADER "SwapClass.hpp"
#endif
#include SWAP_CLASS_HEADER

namespace swapparts {

inline Request *part(IOMFBSwapIORequest *r) { return reinterpret_cast<Request *>(r); }
inline Surface *part(IOSurface *s) { return reinterpret_cast<Surface *>(s); }
inline IOMFBSwapIORequest *apple(Request *r) { return reinterpret_cast<IOMFBSwapIORequest *>(r); }
inline IOSurface *apple(Surface *s) { return reinterpret_cast<IOSurface *>(s); }

class KernelSide final : public ClassSide, public SurfaceSide {
public:
    void start(IOMobileFramebufferLegacy *display);

    Ticks now() override;
    Ticks ticksOf(uint64_t nanoseconds) override;
    int32_t dropObsolete() override;
    bool dropNoOp() override;
    void dropAborted() override;
    void dropDummy() override;
    void drop(Request *, bool shown) override;
    void setTaken(Request *) override;
    void completeShown() override;
    void wakeSleepers() override;
    void sleep(Ticks length) override;

    ContentMark mark(const Surface *) override;
    void retain(Surface *) override;
    void release(Surface *) override;

    static PictureFacts factsOf(const Surface *); // null: all 0
    // Gate open, on any thread that may wait for a serial port.
    static void writeLines(FirstSwaps &, const char *display);

private:
    IOMobileFramebufferLegacy *display_ = nullptr;
};

} // namespace swapparts
