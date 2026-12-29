//
//  RecordedStrength.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Nine numbers that say how strongly an HDMI port drives its signal at the fast data rates. They are not calculated: they were recorded on our own Raspberry Pi 5, one with a D0 chip, on 2026-12-24, from the port's
//  registers while its ordinary Linux was at work and we changed its modes, 250 times. No source of Linux's was read, and no public document that we know names them.
//
//  They stand alone in this file so that they can be taken out. Without them (NO_RECORDED_STRENGTH) the driver has no mode that is faster than those for which the firmware leaves its own strength in the port, up to
//  202.5 MHz. For the slow rates it uses what the firmware leaves in any case.
//

#ifndef RecordedStrength_hpp
#define RecordedStrength_hpp

#include <stdint.h>

namespace Display {

struct RecordedStrength {
    static constexpr uint32_t kPlaces = 5;                      ///< In the order of PortSettings::kStrengthPlaces: +0xd08, +0xd0c, +0xd10, +0xd14, +0xd54

    uint32_t least, most;                                       ///< The data rates for which they were recorded, in Hz
    uint32_t words[kPlaces];
    uint32_t firmwares;                                         ///< A bit for each place where the slow rates have the same number: there the firmware's own is taken

    /// Null if nothing was recorded for this rate
    static constexpr const RecordedStrength *of(uint32_t rate);
};

inline constexpr RecordedStrength kRecordedStrengths[] = {
    { 241'000'000, 297'000'000, { 0xc0870000, 0xc0870000, 0xc0870000, 0xc0870800, 0 }, 1u << 4 },          // 2560 x 1440 at 60, 3840 x 2160 at 30
    { 346'000'000, 594'000'000, { 0x848f8700, 0x848f8700, 0x848f8700, 0x849f8f00, 0x00000003 }, 0 },          // 3840 x 2160 at 50 and 60
};

constexpr const RecordedStrength *RecordedStrength::of([[maybe_unused]] uint32_t rate)
{
#ifndef NO_RECORDED_STRENGTH
    for (const RecordedStrength &one : kRecordedStrengths) {
        if (rate >= one.least && rate <= one.most) {
            return &one;
        }
    }
#endif
    return nullptr;
}

} // namespace Display

#endif /* RecordedStrength_hpp */
