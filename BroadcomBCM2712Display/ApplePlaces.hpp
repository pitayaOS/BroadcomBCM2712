// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Where the fields lie that Apple's framebuffer classes do not offer by a
// method, and the only way to read and write them. Needs no kernel header.
//
// Rests on the machine code of IOMobileGraphicsFamily (F), of
// AppleParavirtGPUIOGPUFamily (P) and of IOSurface (S) in macOS 26.5 and
// 26.7.5. Behind each place stands the function whose instruction shows it;
// a script of ours finds that instruction again and takes the numbers from here.
#pragma once

#include <stdint.h>

namespace frame::apple {

// One field, or a row of equal ones that lie `Step` bytes apart. An access is
// a single load or store, as if the field were a member.
template <class T, unsigned Offset, unsigned Step = 0>
struct ReadOnlyField {
    using Type = T;
    static constexpr unsigned offset = Offset;
    static constexpr unsigned step = Step;
    static constexpr bool aligned = Offset % alignof(T) == 0 && Step % alignof(T) == 0;

    static T read(const void *object, unsigned index = 0)
    {
        const unsigned char *at = static_cast<const unsigned char *>(object) + Offset + index * Step;
        if constexpr (aligned && sizeof(T) <= 8) {
            typedef T __attribute__((may_alias)) Aliased;
            return __atomic_load_n(reinterpret_cast<const Aliased *>(at), __ATOMIC_RELAXED);
        } else {
            T value;
            __builtin_memcpy(&value, at, sizeof value);
            return value;
        }
    }
};

template <class T, unsigned Offset, unsigned Step = 0>
struct Field : ReadOnlyField<T, Offset, Step> {
    static void write(void *object, T value, unsigned index = 0)
    {
        unsigned char *at = static_cast<unsigned char *>(object) + Offset + index * Step;
        if constexpr (Field::aligned && sizeof(T) <= 8) {
            typedef T __attribute__((may_alias)) Aliased;
            __atomic_store_n(reinterpret_cast<Aliased *>(at), value, __ATOMIC_RELAXED);
        } else {
            __builtin_memcpy(at, &value, sizeof value);
        }
    }
};

struct Rectangle {
    uint32_t x, y, width, height;
};

// IOMobileFramebufferLegacy
namespace display {
using PowerRequestsTaken = Field<uint8_t, 0x8c>;       // F IOMobileFramebufferUserClient::request_power_change
using LastBlankTime      = Field<uint64_t, 0x108>;     // F note_vbl_ISR
using CurrentSwap        = Field<void *, 0x1790>;      // F swap_complete_gated(bool)
using FirstWaitingSwap   = Field<void *, 0x1798>;      // F start
using QueueEnd           = Field<void *, 0x17a0>;      // F start
using CommandGate        = ReadOnlyField<void *, 0x1858>; // F init
using DefaultPicture     = ReadOnlyField<void *, 0x1868>; // F create_default_fb_surface
using IdlePicture        = ReadOnlyField<void *, 0x18b0>; // F surface_complete
using Width              = Field<uint32_t, 0x1900>;    // F display_width
using Height             = Field<uint32_t, 0x1904>;    // F display_height
using PowerFromSystem    = Field<uint32_t, 0x191c>;    // F do_power_state_change_action_gated
using PowerFromPrograms  = Field<uint32_t, 0x1920>;    // F do_power_state_change_action_gated
using ControllerPower    = Field<uint32_t, 0x1924>;    // F swap_complete_gated(bool)
using PanelPower         = Field<uint32_t, 0x1928>;    // P start_hardware
using PlugState          = ReadOnlyField<uint32_t, 0x1ad8>; // F set_hotPlug_state_gated
using ReportsKept        = ReadOnlyField<uint16_t, 0x1af6>; // P notify_swap_done_gated

// Width and height together, width in the low half. They share one aligned
// piece of 8 bytes, so nobody sees the width of one mode with the height of another.
using Size = Field<uint64_t, Width::offset>;
static_assert(Size::aligned && Height::offset == Width::offset + 4);
}

// IOMFBSwapIORequest
namespace swap {
using LayerPlace    = ReadOnlyField<Rectangle, 0x51, 16>; // F swap_submit
using WantedTime    = ReadOnlyField<uint64_t, 0x2f0>;  // F swap_submit
using SenderTime    = ReadOnlyField<uint64_t, 0x300>;  // F swap_complete_gated(bool)
using Flags         = Field<uint32_t, 0x330>;          // F dropSwap_gated
using Number        = ReadOnlyField<uint32_t, 0x334>;  // F swap_start_gated
using ChangedLayers = Field<uint32_t, 0x338>;          // F swap_complete_gated(bool)
using Status        = Field<uint32_t, 0x34c>;          // F swap_complete_gated(bool)
using Aborted       = Field<uint8_t, 0x57a>;           // F abort_swap_gated
using Surface       = Field<void *, 0xac0, 8>;         // F swap_complete_gated(bool)
using Next          = Field<void *, 0xc78>;            // F swap_start_gated
using Link          = Field<void *, 0xc80>;            // F swap_start_gated
constexpr unsigned kLayers = 4;
static_assert(!LayerPlace::aligned);
}

// IOMFBNotifyRequest
namespace listener {
using AsyncReference = ReadOnlyField<uint64_t, 0x18, 8>; // F add_notification_gated
using Mask           = Field<uint32_t, 0x78>;          // P set_notify_tag_mask_gated
using LastTime       = Field<uint64_t, 0x80>;          // P do_swap_info_notify_gated
}

// IOSurface
namespace surface {
using MakerProcess = ReadOnlyField<int32_t, 0x3dc>;    // S init
}

} // namespace frame::apple
