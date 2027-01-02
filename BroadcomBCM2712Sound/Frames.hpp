//
//  Frames.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Two channels of samples as the words that the DMA takes to the port: IEC 60958's frames, left before right, 32 bits each. The ring's first frame begins a block of 192, and the ring holds whole
//  blocks, so a frame's place in the ring says all but the sample.
//

#ifndef Frames_hpp
#define Frames_hpp

#include "HdmiSound.hpp"
#include "RecordedSound.hpp"

namespace Sound {

/// A float of macOS's, given as its 32 bits, times `factor`, as 16 bits, rounded once: 1 and all above it are the largest, what is no number is silence. Without floating point, which a kext does not have.
/// `factor`: of the volume, 16 bits after the point, as in Loudness.hpp; at most 1, and without a word it is 1
constexpr int32_t sample16(uint32_t bits, uint32_t factor = 1u << 16)
{
    const uint32_t exponent = bits >> 23 & 0xff, fraction = bits & 0x7fffff;
    if (exponent == 0xff && fraction != 0) {
        return 0;
    }
    uint64_t size = static_cast<uint64_t>(0x7fff) * factor;
    uint32_t shift = 16;
    if (exponent < 127) {                                   // 1.fraction, 24 bits, times 2 to the power of (exponent - 150)
        size *= 0x800000u | fraction;                       // 15, 17 and 24 bits
        shift += 150 - exponent;
    }
    const int32_t rounded = shift > 56 ? 0 : static_cast<int32_t>((size + (1ull << (shift - 1))) >> shift);
    return bits >> 31 != 0 ? -rounded : rounded;
}

class Frames
{
public:
    static constexpr uint32_t kBytes = 8;                       ///< Of one frame in memory

    constexpr Frames(uint32_t rate, uint32_t bits) : _status { ChannelStatus::of(rate, bits, 1), ChannelStatus::of(rate, bits, 2) } { }

    /// `ear`: 0 left, 1 right. `sample`: 24 bits, for 16 the lowest eight are 0
    constexpr uint32_t word(uint32_t frame, uint32_t ear, int32_t sample) const
    {
        const uint32_t mark = ear != 0 ? Recorded::kRight : frame % ChannelStatus::kFrames == 0 ? Recorded::kBlock : Recorded::kLeft;
        return subframe(sample, _status[ear].bit(frame)) | mark;                    // the marks do not count for the parity
    }

    /// `count` frames from `frame` on, over the ring's end if need be. `samples`: left and right in turn
    constexpr void fill(uint32_t *ring, uint32_t frame, const int32_t *samples, uint32_t count) const
    {
        for (uint32_t i = 0; i < count; i++, frame = frame + 1 < Ring::kFrames ? frame + 1 : 0) {
            ring[2 * frame] = word(frame, 0, samples[2 * i]);
            ring[2 * frame + 1] = word(frame, 1, samples[2 * i + 1]);
        }
    }

    /// Silence is no zeros: a frame without its marks is none. What has been played is made silent, so that nothing old is heard again
    constexpr void silence(uint32_t *ring, uint32_t frame, uint32_t count) const
    {
        for (uint32_t i = 0; i < count; i++, frame = frame + 1 < Ring::kFrames ? frame + 1 : 0) {
            ring[2 * frame] = word(frame, 0, 0);
            ring[2 * frame + 1] = word(frame, 1, 0);
        }
    }

private:
    ChannelStatus _status[2];
};

} // namespace Sound

#endif /* Frames_hpp */
