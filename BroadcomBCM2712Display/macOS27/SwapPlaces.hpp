// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The places of Swaps/Offsets.hpp in macOS 27.3.1, and in no other.
// The addresses are those of instructions of KDK 27.3.1's (26C91)
// IOMobileGraphicsFamily, or of AppleParavirtGPUIOGPUFamily (VM), that use the
// field. Those that Places.hpp has, too, are taken from there, so that each
// stands once.
#pragma once

namespace swapparts::offsets {

// IOMobileFramebufferLegacy
namespace display = frame::apple::display;
constexpr uint32_t kRefreshCount32 = 0xf8;                        // note_vbl_ISR 0x28714, 32 bits
constexpr uint32_t kRefreshCount = 0x100;                         // note_vbl_ISR 0x28708, 64 bits
constexpr uint32_t kRefreshTime = display::LastBlankTime::offset; // note_vbl_ISR 0x28708, 0x28774; VM 0xf19c
constexpr uint32_t kRefreshDistance = 0x110;                      // note_vbl_ISR 0x28774
constexpr uint32_t kSinceOther = 0x120;                           // note_vbl_ISR 0x28780
constexpr uint32_t kOtherTime = 0x128;                            // note_vbl_ISR 0x28778, 0x28780
constexpr uint32_t kCurrent = display::CurrentSwap::offset;       // dropSwap_gated 0x2bc90; VM 0x11b50
constexpr uint32_t kQueueFirst = display::FirstWaitingSwap::offset; // dropAbortedSwaps_gated 0x2b6cc; VM 0x11b4c
constexpr uint32_t kQueueEnd = display::QueueEnd::offset;         // dropSwap_gated 0x2bcd8; VM 0x11ba8
constexpr uint32_t kGate = display::CommandGate::offset;          // swap_complete_gated(bool) 0x21490
constexpr uint32_t kFirstRefresh = 0x22b0;                        // note_vbl_ISR 0x28770, 64 bits

// IOMFBSwapIORequest
namespace swap = frame::apple::swap;
constexpr uint32_t kSource = 0x11;                                // swap_submit 0x2442c; 16 bytes for each layer, not aligned
constexpr uint32_t kPlace = swap::LayerPlace::offset;             // swap_submit 0x24450; the same; signed x and y: VM 0x11954
constexpr uint32_t kWanted = swap::WantedTime::offset;            // swap_submit 0x241a4; dropDummySwaps_gated 0x2bef4
constexpr uint32_t kSubmitted = 0x438;                            // swap_submit 0x241f8
constexpr uint32_t kFromSender = swap::SenderTime::offset;        // swap_submit 0x241ac
constexpr uint32_t kSurfacesReady = 0x468;                        // swap_apply_fences_gated 0x2561c, 0x2565c
constexpr uint32_t kNumber = swap::Number::offset;                // swap_start_gated 0x237b4
constexpr uint32_t kChanges = swap::ChangedLayers::offset;        // swap_submit 0x24054
constexpr uint32_t kReady = 0x47c;                                // swap_apply_fences_gated 0x25758, 0x2579c
constexpr uint32_t kIntent = swap::Status::offset;                // swap_submit 0x240c0
constexpr uint32_t kAborted = swap::Aborted::offset;              // swap_cancel_gated 0x206c4; bit 0: 0x2b6e4
constexpr uint32_t kSurface = swap::Surface::offset;              // swap_submit 0x24490, 0x244f4; a pointer for each layer
constexpr uint32_t kClient = 0xdd8;                               // IOMFBSwapIORequest::init 0x19a24
constexpr uint32_t kNext = swap::Next::offset;                    // dropSwap_gated 0x2bc94; VM 0x11b64
constexpr uint32_t kPrevious = swap::Link::offset;                // dropSwap_gated 0x2bcac; VM 0x11b7c

// Not the driver's: a model of Apple's class in the tests keeps these two in a request, too
constexpr uint32_t kLateness = 0x488;                             // dropObsoleteSwaps_gated 0x2b8c4, 0x2b9ac
constexpr uint32_t kMayBeLate = 0x6d3;                            // swap_submit 0x2424c; dropObsoleteSwaps_gated 0x2b910

} // namespace swapparts::offsets
