//
//  Loudness.hpp
//
//  Copyright 2026-2027 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  macOS's volume and mute for a sound card that has none of its own: what each sample is multiplied by, and how a change is spread over some frames so that nothing clicks.
//  The same file is in BroadcomBCM2712Sound and in RP1Sound. Without floating point, which a kext does not have; the table is reckoned by the compiler.
//

#ifndef Loudness_hpp
#define Loudness_hpp

#include <stdint.h>

namespace Sound {

inline constexpr int32_t kLoudnessSteps = 64;

/// What a sample is multiplied by at each step of the volume, 16 bits after the point
struct LoudnessTable {
    uint32_t factors[kLoudnessSteps + 1];
    constexpr LoudnessTable() : factors {}
    {
        double size = 1;
        for (int32_t step = kLoudnessSteps; step > 0; step--) {
            factors[step] = static_cast<uint32_t>(size * 65536 + 0.5);
            size *= 0.91727593538977948;                        // 10 to the power of (-0.75 / 20)
        }
    }
};
inline constexpr LoudnessTable kLoudnessTable {};

class Loudness
{
public:
    static constexpr int32_t kSteps = kLoudnessSteps;           ///< macOS's volume goes from 0, which is silence, to this, the full level
    static constexpr int32_t kQuietest = -48;                   ///< dB, of step 0 as macOS is told. Each step is three quarters of a dB
    static constexpr uint32_t kFull = 1u << 16;                 ///< The factor at the full level
    static constexpr uint32_t kSlope = 64;                      ///< A change goes by so much with each frame: from nothing to full in 1,024 frames, 21 ms, so that nothing clicks

    /// The factor of a step. What lies outside goes to the next one inside
    static constexpr uint32_t factor(int32_t step) { return step <= 0 ? 0 : kLoudnessTable.factors[step < kSteps ? step : kSteps]; }

    /// One frame on the way to `wanted`
    static constexpr uint32_t nearer(uint32_t is, uint32_t wanted)
    {
        return is < wanted ? (wanted - is > kSlope ? is + kSlope : wanted) : (is - wanted > kSlope ? is - kSlope : wanted);
    }
    /// Where nearer() is after so many frames
    static constexpr uint32_t after(uint32_t is, uint32_t wanted, uint32_t frames)
    {
        const uint64_t way = static_cast<uint64_t>(kSlope) * frames;
        return is < wanted ? (wanted - is > way ? is + static_cast<uint32_t>(way) : wanted) : (is - wanted > way ? is - static_cast<uint32_t>(way) : wanted);
    }
};

} // namespace Sound

#endif /* Loudness_hpp */
