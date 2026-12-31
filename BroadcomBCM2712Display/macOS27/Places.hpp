// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Where the fields lie in Apple's objects in macOS 27.3.1 (26C91), and in
// no other. Only for ApplePlaces.hpp, which says what a Field is.
//
// Rests on the machine code of IOMobileGraphicsFamily (F), of
// AppleParavirtGPUIOGPUFamily (P) and of IOSurface (S). Behind each place stands
// the function whose instruction shows it; a script of ours finds that instruction,
// and for most places one in a second function, and takes the numbers from here.
#pragma once

namespace frame::apple {

// IOMobileFramebufferLegacy
namespace display {
constexpr unsigned kBytes = 0x23a0;                    // F its MetaClass's constructor
using PowerRequestsTaken = Field<uint8_t, 0x8c>;       // F IOMobileFramebufferUserClient::request_power_change
using LastBlankTime      = Field<uint64_t, 0x108>;     // F note_vbl_ISR
using CurrentSwap        = Field<void *, 0x2000>;      // F swap_complete_gated(bool)
using FirstWaitingSwap   = Field<void *, 0x2008>;      // F start
using QueueEnd           = Field<void *, 0x2010>;      // F start
using CommandGate        = ReadOnlyField<void *, 0x2108>; // F init
using DefaultPicture     = ReadOnlyField<void *, 0x2118>; // F create_default_fb_surface
using IdlePicture        = ReadOnlyField<void *, 0x2160>; // F surface_complete
using Width              = Field<uint32_t, 0x21b0>;    // F display_width
using Height             = Field<uint32_t, 0x21b4>;    // F display_height
using PowerFromSystem    = Field<uint32_t, 0x21cc>;    // F do_power_state_change_action_gated
using PowerFromPrograms  = Field<uint32_t, 0x21d0>;    // F do_power_state_change_action_gated
using ControllerPower    = Field<uint32_t, 0x21d4>;    // F swap_complete_gated(bool)
using PanelPower         = Field<uint32_t, 0x21d8>;    // P start_hardware
using PlugState          = ReadOnlyField<uint32_t, 0x2380>; // F set_hotPlug_state_gated
using ReportsKept        = ReadOnlyField<uint16_t, 0x239a>; // P notify_swap_done_gated
}

// IOMFBSwapIORequest
namespace swap {
constexpr unsigned kBytes = 0xfd8;                     // F its MetaClass's constructor
using LayerPlace    = ReadOnlyField<Rectangle, 0x51, 16>; // F swap_submit
using WantedTime    = ReadOnlyField<uint64_t, 0x430>;  // F swap_submit
using SenderTime    = ReadOnlyField<uint64_t, 0x440>;  // F swap_complete_gated(bool)
using Flags         = Field<uint32_t, 0x470>;          // F dropSwap_gated
using Number        = ReadOnlyField<uint32_t, 0x474>;  // F swap_start_gated
using ChangedLayers = Field<uint32_t, 0x478>;          // F swap_complete_gated(bool)
using Status        = Field<uint32_t, 0x48c>;          // F swap_complete_gated(bool)
using Aborted       = Field<uint8_t, 0x6ca>;           // F abort_swap_gated
using Surface       = Field<void *, 0xd08, 8>;         // F swap_complete_gated(bool)
using Next          = Field<void *, 0xfc8>;            // F swap_start_gated
using Link          = Field<void *, 0xfd0>;            // F swap_start_gated
}

// IOMFBNotifyRequest
namespace listener {
using AsyncReference = ReadOnlyField<uint64_t, 0x18, 8>; // F add_notification_gated
using Mask           = Field<uint32_t, 0x78>;          // P set_notify_tag_mask_gated
using LastTime       = Field<uint64_t, 0x80>;          // P do_swap_info_notify_gated
}

// IOSurface
namespace surface {
using MakerProcess = ReadOnlyField<int32_t, 0x3ec>;    // S init
}

} // namespace frame::apple
