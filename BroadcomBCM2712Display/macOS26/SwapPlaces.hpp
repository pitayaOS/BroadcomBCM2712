// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The places of Swaps/Offsets.hpp in macOS 26.5 and 26.7.5, and in no other.
// The addresses are those of instructions of KDK 26.5's (25F71)
// IOMobileGraphicsFamily, or of AppleParavirtGPUIOGPUFamily (VM), that use the
// field. Those that Places.hpp has, too, are taken from there, so that each
// stands once.
#pragma once

namespace swapparts::offsets {

// IOMobileFramebufferLegacy
namespace display = frame::apple::display;
constexpr uint32_t kRefreshCount32 = 0xf8;                        // note_vbl_ISR 0x27420, 32 bits
constexpr uint32_t kRefreshCount = 0x100;                         // note_vbl_ISR 0x27414, 64 bits
constexpr uint32_t kRefreshTime = display::LastBlankTime::offset; // note_vbl_ISR 0x27414, 0x27480; VM 0xca90
constexpr uint32_t kRefreshDistance = 0x110;                      // note_vbl_ISR 0x27480
constexpr uint32_t kSinceOther = 0x120;                           // note_vbl_ISR 0x2748c
constexpr uint32_t kOtherTime = 0x128;                            // note_vbl_ISR 0x27484, 0x2748c
constexpr uint32_t kCurrent = display::CurrentSwap::offset;       // dropSwap_gated 0x2aacc; VM 0xf0fc
constexpr uint32_t kQueueFirst = display::FirstWaitingSwap::offset; // dropAbortedSwaps_gated 0x2a518; VM 0xf0f8
constexpr uint32_t kQueueEnd = display::QueueEnd::offset;         // dropSwap_gated 0x2ab14; VM 0xf154
constexpr uint32_t kGate = display::CommandGate::offset;          // swap_complete_gated(bool) 0x20320
constexpr uint32_t kFirstRefresh = 0x19f8;                        // note_vbl_ISR 0x2747c, 64 bits

// IOMFBSwapIORequest
namespace swap = frame::apple::swap;
constexpr uint32_t kSource = 0x11;                                // swap_submit 0x232ac; 16 bytes for each layer, not aligned
constexpr uint32_t kPlace = swap::LayerPlace::offset;             // swap_submit 0x232d4; the same; signed x and y: VM 0xef04
constexpr uint32_t kWanted = swap::WantedTime::offset;            // swap_submit 0x22ff8; dropDummySwaps_gated 0x2ad28
constexpr uint32_t kSubmitted = 0x2f8;                            // swap_submit 0x2304c
constexpr uint32_t kFromSender = swap::SenderTime::offset;        // swap_submit 0x23000
constexpr uint32_t kSurfacesReady = 0x328;                        // swap_apply_fences_gated 0x24520
constexpr uint32_t kNumber = swap::Number::offset;                // swap_start_gated 0x22620
constexpr uint32_t kChanges = swap::ChangedLayers::offset;        // swap_submit 0x22ebc
constexpr uint32_t kReady = 0x33c;                                // swap_apply_fences_gated 0x2461c, 0x24658
constexpr uint32_t kIntent = swap::Status::offset;                // swap_submit 0x22f24
constexpr uint32_t kAborted = swap::Aborted::offset;              // swap_cancel_gated 0x1f5b0; bit 0: 0x2a530
constexpr uint32_t kSurface = swap::Surface::offset;              // swap_submit 0x23314, 0x2336c; a pointer for each layer
constexpr uint32_t kClient = 0xb50;                               // IOMFBSwapIORequest::init 0x187b4
constexpr uint32_t kNext = swap::Next::offset;                    // dropSwap_gated 0x2aad0; VM 0xf110
constexpr uint32_t kPrevious = swap::Link::offset;                // dropSwap_gated 0x2aae8; VM 0xf128

// Not the driver's: a model of Apple's class in the tests keeps these two in a request, too
constexpr uint32_t kLateness = 0x348;                             // dropObsoleteSwaps_gated 0x2a70c, 0x2a7f4
constexpr uint32_t kMayBeLate = 0x583;                            // swap_submit 0x2309c; dropObsoleteSwaps_gated 0x2a758

} // namespace swapparts::offsets
