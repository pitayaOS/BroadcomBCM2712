// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// What a display writes into Apple's object about itself, and what macOS wants
// of it: power, the size of the picture, dots per inch. Needs no kernel header.
//
// Rests on these facts of IOMobileFramebufferLegacy (macOS 26.5, 26.7.5
// and 27.3.1):
// - start() clears the byte 0x8c, then calls start_hardware(), and registers
//   the service before it returns, so programs may call from then on;
// - do_power_state_change_action_gated() writes PowerFromSystem and
//   PowerFromPrograms and calls the hook for power, with the gate closed;
// - swap_submit() and get_display_size() read width and height without the gate.
#pragma once

#include "ApplePlaces.hpp"
#include "DisplayNumbers.hpp"

namespace frame {

class AppleState {
public:
    // `apple` is Apple's object, whose fields are read and written.
    explicit AppleState(void *apple) : apple_(apple) {}
    AppleState(const AppleState &) = delete;

    // With the gate closed, from start_hardware(): the display begins awake.
    void startHardware()
    {
        apple::display::PowerFromSystem::write(apple_, 1);
        apple::display::PowerFromPrograms::write(apple_, 1);
        apple::display::ControllerPower::write(apple_, 1);
        apple::display::PanelPower::write(apple_, 1);
        apple::display::PowerRequestsTaken::write(apple_, 1);
        hardware_ = true;
    }

    // With the gate closed. Before startHardware() the words say nothing.
    bool wantsDark() const
    {
        return hardware_
            && (!apple::display::PowerFromSystem::read(apple_) || !apple::display::PowerFromPrograms::read(apple_));
    }

    // With the gate closed. 0 x 0 without a monitor.
    void setSize(uint32_t width, uint32_t height, uint32_t widthOfImage)
    {
        apple::display::Size::write(apple_, uint64_t(height) << 32 | width);
        __atomic_store_n(&dots_, dotsPerInch(width, widthOfImage), __ATOMIC_RELEASE);
    }

    uint32_t dotPitch(uint32_t *dots) const
    {
        // One number, written whenever mode or monitor change: no gate is needed to
        // read it, and it never mixes two states.
        const uint32_t now = __atomic_load_n(&dots_, __ATOMIC_ACQUIRE);
        if (!dots)
            return kBadArgument;
        if (!now)
            return kNoDots;
        *dots = now;
        return kSuccess;
    }

private:
    void *const apple_;
    bool hardware_ = false;     // startHardware() has run
    uint32_t dots_ = 0;         // dots per inch, 0 if there are none
};

} // namespace frame
