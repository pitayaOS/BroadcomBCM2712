// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
#include "KernelSide.hpp"

#include <IOKit/IOCommandGate.h>
#include <IOKit/IOLib.h>
#include <kern/clock.h>

#include "Offsets.hpp"

namespace swapparts {

static const IOSurface *apple(const Surface *s) { return reinterpret_cast<const IOSurface *>(s); }

void KernelSide::start(IOMobileFramebufferLegacy *display) {
    display_ = display;
    object = display;
}

// All through a pointer to the class, so by its function table: the driver may
// have a function of its own in each of these places.
Ticks KernelSide::now() { return display_->get_current_absolute_time(); }

// The class's own conversion, so that a limit of the class's is met exactly.
Ticks KernelSide::ticksOf(uint64_t nanoseconds) {
    unsigned long long ticks = 0;
    display_->ns_to_absolute_time(nanoseconds, &ticks);
    return ticks;
}

// The class answers with 32 bits, whatever width the declaration has.
int32_t KernelSide::dropObsolete() { return static_cast<int32_t>(display_->dropObsoleteSwaps_gated()); }
bool KernelSide::dropNoOp() { return static_cast<int32_t>(display_->dropNoOpSwaps_gated()) != 0; }
void KernelSide::dropAborted() { display_->dropAbortedSwaps_gated(false); }
void KernelSide::dropDummy() { display_->dropDummySwaps_gated(); }
void KernelSide::drop(Request *r, bool shown) { display_->dropSwap_gated(apple(r), shown); }
void KernelSide::completeShown() { display_->swap_complete_gated(); }

// Not virtual. State 2 is what a subclass sets that takes a swap: VM 0xf104.
void KernelSide::setTaken(Request *r) { display_->update_swap_info_state_gated(apple(r), static_cast<IOMFBSwapCompletionState>(2)); }

// As the class does it after an ending (0x20320 to 0x20364): on its gate, with
// the address of the queue's first field, and all of them.
void KernelSide::wakeSleepers() {
    auto *const bytes = reinterpret_cast<uint8_t *>(display_);
    IOCommandGate *gate = nullptr;
    __builtin_memcpy(&gate, bytes + offsets::kGate, sizeof gate);
    gate->commandWakeup(bytes + offsets::kQueueFirst, false);
}

// IOSleep() takes whole milliseconds only. This one takes a time of the clock
// that stands while the machine sleeps, so it can end late but not early. It
// needs nothing that could be refused, and lets go of no gate.
void KernelSide::sleep(Ticks length) {
    uint64_t deadline = 0;
    clock_absolutetime_interval_to_deadline(length, &deadline);
    clock_delay_until(deadline);
}

// Three loads, each of a counter that is there for as long as the surface.
ContentMark KernelSide::mark(const Surface *s) {
    ContentMark mark;
    mark.begun = apple(s)->getLockSeed();
    mark.ended = apple(s)->getUnlockSeed();
    mark.deviceEnded = apple(s)->getLastWriteFenceTime();
    return mark;
}

void KernelSide::retain(Surface *s) { apple(s)->retain(); }
void KernelSide::release(Surface *s) { apple(s)->release(); }

PictureFacts KernelSide::factsOf(const Surface *s) {
    PictureFacts facts;
    if (s == nullptr) return facts;
    facts.width = static_cast<uint32_t>(apple(s)->getWidth());
    facts.height = static_cast<uint32_t>(apple(s)->getHeight());
    facts.format = apple(s)->getPixelFormat();
    return facts;
}

void KernelSide::writeLines(FirstSwaps &swaps, const char *display) {
    char text[FirstSwaps::kLineSize];
    while (swaps.line(text, display)) IOLog("%s\n", text);
}

} // namespace swapparts
