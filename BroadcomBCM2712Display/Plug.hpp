//
//  Plug.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What a port says of its plug, and a few small sums. Nothing here depends on the kernel.
//

#ifndef Plug_hpp
#define Plug_hpp

#include <stdint.h>
#include "FixedMode.hpp"
#include "Monitor.hpp"

namespace Display {

struct Plug {
    static constexpr uint32_t kMostBytes = 512;

    bool isIn;
    uint32_t count;                     ///< How many pluggings so far, this one included, so that an out and in between two looks is noticed
    bool isFixed;                       ///< The port shows one timing, `fixed`, whatever the monitor says
    Timing fixed;
    uint32_t bytes;                     ///< Of the EDID; 0 if there is none
    uint8_t edid[kMostBytes];

    constexpr uint32_t size() const { return bytes < kMostBytes ? bytes : kMostBytes; }
    /// Both are in. Not so if the EDID is another one though nobody has pulled anything: a monitor with a switch, or one whose EDID could not be read at first
    bool isSameAs(const Plug &other) const
    {
        return count == other.count && isFixed == other.isFixed && size() == other.size() && __builtin_memcmp(edid, other.edid, size()) == 0;
    }
};

/// What macOS is told of a screen that keeps the firmware's signal: FixedMode.hpp. For a size without a mode all is 0, and no port shows that
constexpr Timing keptTiming(uint32_t width, uint32_t height)
{
    const fixed_mode::Mode mode = fixed_mode::modeFor(width, height).mode;
    const auto axis = [](const fixed_mode::Direction &way) { return Axis { way.visible, way.front, way.pulse, way.back, way.positive }; };
    return { axis(mode.horizontal), axis(mode.vertical), static_cast<uint32_t>(mode.pixelClock), mode.rate };
}
static_assert(keptTiming(1920, 1080).h == Axis { 1920, 88, 44, 148, true } && keptTiming(1920, 1080).v == Axis { 1080, 4, 5, 36, true } && keptTiming(1920, 1080).clock == 0 && keptTiming(1920, 1080).rate == 60 << 16);        // macOS knows existing screens by these

/// The number that PortState knows a mode by. Another form of colour is another mode, too: the port has to be lit anew for it
constexpr uint32_t modeNumber(Form form, uint32_t timingID) { return static_cast<uint32_t>(form) << 16 | (timingID & 0xffff); }
constexpr Form formOf(uint32_t number) { return static_cast<Form>(number >> 16); }
constexpr uint32_t timingOf(uint32_t number) { return number & 0xffff; }

/// How long a picture stays, in nanoseconds, from pictures a second with 16 bits after the point. As at 60 Hz if nobody knows
constexpr uint32_t pictureTime(uint32_t rate)
{
    rate = rate >> 16 != 0 ? rate : 60 << 16;
    return static_cast<uint32_t>((1000000000ull * 65536 + rate / 2) / rate);
}

}  // namespace Display

#endif /* Plug_hpp */
