//
//  PortWords.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What one of the BCM2712's HDMI ports must be told for a mode: the values, computed from the timing and the form of the colours. Not yet the order, the waits or the switching on and off.
//
//  | Value | From |
//  |---|---|
//  | Places and layout of the timings, the clock and the switches | Own recording on a Pi with a D0 chip |
//  | Colours | ITU-R BT.709, and CTA-861 for the limited range |
//  | Packets | CTA-861 (AVI) and HDMI 1.4b (its vendor packet) |
//  | Scrambling over 340 MHz | HDMI 2.0 |
//
//  Left out on purpose: the settings of the output's electrical part and the strength of the signal (hdmi +0xd08 to +0xd1c, +0xd54 to +0xd80). PortRunner.hpp has them.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef PortWords_hpp
#define PortWords_hpp

#include <stdint.h>
#include "Monitor.hpp"

namespace Display {

/// Offsets in the port's own block (0x107c701000 or 0x107c706000)
namespace Port {
enum : uint32_t { kChannels = 0xf0, kChannelOrder = 0xf4, kSize = 0x4ec, kLine = 0x4f0, kField0 = 0x4f4, kBack0 = 0x4f8, kField1 = 0x500, kBack1 = 0x504, kDepth = 0x58c, kDepthPacket = 0x598,
    kScramble = 0x5e4, kDivider = 0xd2c, kOscillator = 0x1018, kVendorPacket = 0x2824, kPicturePacket = 0x2848, kSourcePacket = 0x286c };
}
/// Offsets in the port's valve (0x107c410000 or 0x107c411000)
namespace Valve {
enum : uint32_t { kLineBack = 0xc, kLineFront = 0x10, kFieldBack = 0x14, kFieldFront = 0x18 };
}

/// The cable's clock: characters a second in the form in which this port sends. 4:2:2 has the rate of 8 bits
constexpr uint32_t portRate(uint32_t clock, Form form) { return static_cast<uint32_t>(form == kRGB10 ? static_cast<uint64_t>(clock) * 5 / 4 : clock); }
constexpr bool portCanSend(Form form) { return form == kRGB8 || form == kRGB10 || form == k422; }

struct PortClock {
    uint32_t divider, oscillator;               ///< The words at kDivider and kOscillator

    static constexpr uint64_t kReference = 54'000'000, kFastest = 5'000'000'000, kSlowest = 4'000'000'000;

    /// The largest divider that keeps the oscillator at 5 GHz or less, one more if that is under 4 GHz. Our own choice: at 148.5 MHz it is not Linux's
    static constexpr uint32_t dividerFor(uint32_t rate)
    {
        const uint32_t most = static_cast<uint32_t>(kFastest / (5ull * rate));
        return most != 0 && 5ull * rate * most >= kSlowest ? most : most + 1;
    }
    /// The oscillator over 54 MHz, with 22 bits after the point
    static constexpr PortClock with(uint32_t rate, uint32_t divider)
    {
        const uint64_t steps = ((5ull * rate * divider) << 22) / kReference;
        return { 0x400 | divider, 0x80000000 | static_cast<uint32_t>(steps) };
    }
    static constexpr PortClock forRate(uint32_t rate) { return with(rate, dividerFor(rate)); }
};

/// What the firmware is asked for as the rate of its HDMI clock (13), before the port's own is set
constexpr uint32_t blockClock(uint32_t rate)
{
    const uint32_t wanted = static_cast<uint32_t>(static_cast<uint64_t>(rate) * 101 / 100);
    return wanted > 120 * MHz ? wanted : 120 * MHz;
}

struct PortTiming {
    uint32_t size, line, field, back0, back1;                               ///< hdmi: kSize, kLine, kField0 and kField1, kBack0, kBack1
    uint32_t valveLineBack, valveLineFront, valveFieldBack, valveFieldFront;

    static constexpr PortTiming of(const Timing &t)
    {
        const uint32_t signs = (t.v.isPositive ? 0x8000u : 0) | (t.h.isPositive ? 0x4000u : 0), lineBack = static_cast<uint32_t>(t.h.back) << 16 | t.h.sync;
        return { static_cast<uint32_t>(t.h.front) << 16 | signs | t.h.active, lineBack, static_cast<uint32_t>(t.v.sync) << 24 | static_cast<uint32_t>(t.v.front) << 16 | t.v.active, t.v.back,
            t.h.total() / 2 << 16 | t.v.back, lineBack, static_cast<uint32_t>(t.h.front) << 16 | t.h.active, static_cast<uint32_t>(t.v.back) << 16 | t.v.sync,
            static_cast<uint32_t>(t.v.front) << 16 | t.v.active };
    }
    /// Every part has its bits. The size's word has 14 for the width, as the signs are above
    static constexpr bool fits(const Timing &t)
    {
        return t.h.active < 0x4000 && t.h.total() / 2 < 0x10000 && t.v.front < 0x100 && t.v.sync < 0x100 && t.h.total() % 2 == 0;
    }
};

/// The matrix between the picture and the cable, at dvp +0x100 or +0x180: a word that switches it on, six with two numbers each, and one apart
struct PortColours {
    uint32_t control, words[6], extra;
    uint32_t channels, order;                   ///< hdmi: kChannels, kChannelOrder

    static constexpr int32_t kOne = 8192;       ///< Of the factors; the offsets have 64 for a step of 8 bits

    static constexpr PortColours packed(const int32_t (&f)[3][3], const int32_t (&offset)[3], bool isYCbCr)
    {
        PortColours c = { isYCbCr ? 0x7fu : 0x7u, {}, isYCbCr ? 0x80u : 0, isYCbCr ? 0x8u : 0, isYCbCr ? 0x543210u : 0x354021u };
        for (int row = 0; row < 3; row++) {
            c.words[2 * row] = static_cast<uint32_t>(f[row][1]) << 16 | (static_cast<uint32_t>(f[row][0]) & 0xffff);
            c.words[2 * row + 1] = static_cast<uint32_t>(offset[row]) << 16 | (static_cast<uint32_t>(f[row][2]) & 0xffff);
        }
        return c;
    }
    static constexpr int32_t round(int64_t value, int64_t by) { return static_cast<int32_t>((value >= 0 ? value + by / 2 : value - by / 2) / by); }

    /// `bits`: of the picture's colours, whose largest number becomes the standard's white
    static constexpr PortColours rgb(bool isLimited, int bits = 8)
    {
        const int32_t factor = isLimited ? round(static_cast<int64_t>(kOne) * (219 << (bits - 8)), (1 << bits) - 1) : kOne, offset = isLimited ? 16 * 64 : 0;
        return packed({ { factor, 0, 0 }, { 0, factor, 0 }, { 0, 0, factor } }, { offset, offset, offset }, false);
    }
    /// BT.709 in the limited range: Y 16 to 235, Cb and Cr 16 to 240 around 128
    static constexpr PortColours bt709(int bits = 10)
    {
        constexpr int64_t red = 2126, blue = 722, green = 10000 - red - blue;                                                        // in ten thousandths
        const int64_t most = (1 << bits) - 1, luma = static_cast<int64_t>(kOne) * (219 << (bits - 8)), chroma = static_cast<int64_t>(kOne) * (224 << (bits - 8));
        const int32_t f[3][3] = {
            { round(red * luma, 10000 * most), round(green * luma, 10000 * most), round(blue * luma, 10000 * most) },
            { round(-red * chroma, 2 * (10000 - blue) * most), round(-green * chroma, 2 * (10000 - blue) * most), round(chroma, 2 * most) },
            { round(chroma, 2 * most), round(-green * chroma, 2 * (10000 - red) * most), round(-blue * chroma, 2 * (10000 - red) * most) },
        };
        return packed(f, { 16 * 64, 128 * 64, 128 * 64 }, true);
    }
};

/// A packet as the port wants it: the header's three bytes in the first word, then four and three bytes in turn
struct PortPacket {
    uint32_t words[9];

    static constexpr PortPacket of(uint8_t type, uint8_t version, uint8_t length, const uint8_t *data)      // data: `length` bytes, without the checksum
    {
        uint8_t bytes[28] = {};
        uint32_t sum = type + version + length;
        for (uint32_t i = 0; i < length && i < 27; i++) {
            bytes[i + 1] = data[i];
            sum += data[i];
        }
        bytes[0] = static_cast<uint8_t>(0x100 - (sum & 0xff));
        PortPacket p = { { static_cast<uint32_t>(length) << 16 | static_cast<uint32_t>(version) << 8 | type } };
        for (uint32_t i = 0; i < 28; i++) {
            const uint32_t group = i / 7, at = i % 7;
            p.words[1 + 2 * group + (at >= 4)] |= static_cast<uint32_t>(bytes[i]) << 8 * (at >= 4 ? at - 4 : at);
        }
        return p;
    }

    enum Shape : uint8_t { kUnknown = 0, k4to3 = 1, k16to9 = 2 };

    /// CTA-861's AVI packet. code: the mode's short code; 0 for a mode without one and for HDMI 1.4's four, which stand in the vendor packet
    static constexpr PortPacket picture(uint8_t code, Shape shape, Form form, bool isLimited)
    {
        const uint8_t data[13] = { static_cast<uint8_t>((form == k422 ? 1 : 0) << 5 | 1 << 4 | 2), static_cast<uint8_t>(shape << 4 | 8), static_cast<uint8_t>((isLimited ? 1 : 2) << 2), code,
            static_cast<uint8_t>(form == k422 || isLimited ? 0 : 1 << 6) };
        return of(0x82, 2, 13, data);
    }
    /// CTA-861's packet that names the source: 8 characters for who made it, 16 for what it is
    static constexpr PortPacket source()
    {
        constexpr char name[] = "BCM2712\0Raspberry Pi 5\0";                       // 8 and 14 characters, the rest zeros
        uint8_t data[25] = {};
        for (uint32_t i = 0; i < 24 && i < sizeof(name) - 1; i++) {
            data[i] = static_cast<uint8_t>(name[i]);
        }
        data[24] = 9;                                                               // a computer
        return of(0x83, 1, 25, data);
    }
    /// HDMI 1.4b's vendor packet. code: 1 to 4 for its 4K modes, else 0
    static constexpr PortPacket vendor(uint8_t code)
    {
        const uint8_t data[5] = { 0x03, 0x0c, 0x00, static_cast<uint8_t>(code != 0 ? 1 << 5 : 0), code };
        return of(0x81, 1, code != 0 ? 5 : 4, data);
    }
};

constexpr uint32_t depthWord(Form form) { return form == kRGB10 ? 0x205 : 0x200; }
constexpr uint32_t depthPacketWord(Form form) { return form == kRGB10 ? 0x510 : 0x10; }
constexpr bool isScrambled(uint32_t rate) { return rate > kScrambleAbove; }

} // namespace Display

#endif /* PortWords_hpp */
