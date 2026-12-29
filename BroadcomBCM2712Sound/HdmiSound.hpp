//
//  HdmiSound.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The rules of sound over HDMI, without hardware: from HDMI 1.3a (5.3, 7, 8.2.2), CTA-861's packet and data blocks, and IEC 60958's frame. That the words in memory are these frames is known from a look at
//  them in a Pi's memory while its Linux plays. No floating point here.
//

#ifndef HdmiSound_hpp
#define HdmiSound_hpp

#include <stdint.h>

namespace Sound {

/// CTA-861's order of the rates, by bit
inline constexpr uint32_t kRates[] = { 32'000, 44'100, 48'000, 88'200, 96'000, 176'400, 192'000 };
inline constexpr uint32_t kRateCount = sizeof(kRates) / sizeof(*kRates);

constexpr int rateIndex(uint32_t rate)
{
    for (uint32_t i = 0; i < kRateCount; i++) {
        if (kRates[i] == rate) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

/// The clock that a port runs at, for ClockPacket::of(), out of what is read back from its words: that is some Hz beside the true one. All usual clocks are whole tens of kHz, or 1000/1001 of such
struct PortRate {
    uint64_t hz = 0;                        ///< 0: not known
    bool isSlow = false;
    static constexpr PortRate of(uint32_t read)
    {
        for (uint32_t i = 0; i < 2; i++) {
            const bool isSlow = i == 1;
            const uint64_t whole = isSlow ? (read * 1'001ull + 500) / 1'000 : read, near = (whole + 5'000) / 10'000 * 10'000, apart = whole > near ? whole - near : near - whole;
            if (apart * 500'000 <= whole) {            // two millionths
                return { near, isSlow };
            }
        }
        return { read, false };
    }
};

/// How the monitor's side gets the sound's clock back: 128 x rate = clock x N / CTS. `clock` is that of the characters: for RGB with 10 bits 1.25 times the pixels', and never the quarter that goes over the wire
/// above 340 MHz
struct ClockPacket {
    static constexpr uint32_t kMost = (1u << 20) - 1;               ///< Both have 20 bits
    uint32_t n = 0, cts = 0;
    bool isWhole = false;                                           ///< Else CTS is rounded, and whoever sends it has to alternate or to count

    /// Hz is that of the mode with a whole rate; isSlow: 1000/1001 of it, as with 59.94 pictures a second
    static constexpr ClockPacket of(uint64_t hz, bool isSlow, uint32_t rate)
    {
        const uint32_t usual = usualN(rate);
        if (usual == 0 || hz < 25'000'000 || hz > 1'200'000'000) {
            return { };
        }
        const uint64_t above = isSlow ? hz * 1'000 : hz, below = (isSlow ? 1'001ull : 1ull) * 128 * rate;       // CTS = N x above / below
        const uint32_t least = (128 * rate + 1'499) / 1'500, most = 128 * rate / 300;
        for (uint32_t apart = 0; apart <= most; apart++) {          // the nearest to the usual one that makes CTS whole; HDMI's own tables come out
            const uint32_t both[] = { usual + apart, usual - apart };
            for (const uint32_t n : both) {
                if (n >= least && n <= most && above * n % below == 0 && above * n / below <= kMost) {
                    return { n, static_cast<uint32_t>(above * n / below), true };
                }
            }
        }
        return { usual, static_cast<uint32_t>((above * usual + below / 2) / below), false };
    }

    /// HDMI 1.3a, 7.2.3: the row "Other"
    static constexpr uint32_t usualN(uint32_t rate)
    {
        switch (rate) {
            case 32'000: return 4'096;
            case 44'100: case 88'200: case 176'400: return 6'272 * (rate / 44'100);
            case 48'000: case 96'000: case 192'000: return 6'144 * (rate / 48'000);
            default: return 0;
        }
    }
};

/// IEC 60958's 192 bits of each channel that say what the sound is, one with each frame
struct ChannelStatus {
    static constexpr uint32_t kFrames = 192;
    uint8_t bytes[kFrames / 8] = {};

    /// PCM for the home, free to copy. channel: from 1. bits: 16 or 24
    static constexpr ChannelStatus of(uint32_t rate, uint32_t bits, uint32_t channel)
    {
        ChannelStatus s;
        constexpr uint8_t codes[kRateCount] = { 3, 0, 2, 8, 10, 12, 14 };
        const int index = rateIndex(rate);
        s.bytes[0] = 1 << 2;
        s.bytes[2] = static_cast<uint8_t>((channel & 15) << 4);
        s.bytes[3] = index < 0 ? 1 : codes[index];                  // 1: not said
        s.bytes[4] = bits == 16 ? 2 : bits == 24 ? 11 : 0;
        return s;
    }
    constexpr bool bit(uint32_t frame) const { return (bytes[frame % kFrames / 8] >> frame % 8 & 1) != 0; }
};

/// One channel's word of a frame: 0 to 3 the place of the preamble (left zero here: Frames adds the marks), 4 to 27 the sample, 28 not valid, 29 the user's bit, 30 the
/// status, 31 even parity over 4 to 31
constexpr uint32_t subframe(int32_t sample24, bool status)
{
    uint32_t word = (static_cast<uint32_t>(sample24) & 0xffffff) << 4 | (status ? 1u << 30 : 0u);
    uint32_t odd = word;
    for (uint32_t shift = 16; shift != 0; shift /= 2) {
        odd ^= odd >> shift;
    }
    return word | (odd & 1) << 31;
}

/// CTA-861's packet of the sound: its data for PortPacket::of(0x84, 1, 10, data). Kind, rate and width stay zero, as HDMI wants: the stream says them itself. loudspeakers: CTA's code, 0 for two
struct SoundPacket {
    static constexpr uint8_t kType = 0x84, kVersion = 1, kLength = 10;
    uint8_t data[kLength] = {};
    static constexpr SoundPacket of(uint32_t channels, uint8_t loudspeakers)
    {
        SoundPacket p;
        p.data[0] = static_cast<uint8_t>(channels - 1);
        p.data[3] = loudspeakers;
        return p;
    }
};

/// What the monitor plays, from the blocks of its EDID. Only PCM counts
struct Monitor {
    uint8_t channels = 0;               ///< 0: no sound. The most of all formats
    uint8_t rates = 0, widths = 0;      ///< Of that with the most channels that has the rate: see plays(). These two: of two channels. Widths: bit 0 to 2 for 16, 20 and 24 bits
    uint8_t loudspeakers = 0;           ///< CTA's block 4, first byte; 0 if there is none
    uint8_t formats[15][3] = {};
    uint8_t count = 0;

    /// From the whole EDID. Blocks with a wrong sum do not count
    static constexpr Monitor of(const uint8_t *edid, uint32_t bytes)
    {
        Monitor m;
        for (uint32_t block = 128; block + 128 <= bytes; block += 128) {
            const uint8_t *b = edid + block;
            uint32_t sum = 0;
            for (uint32_t i = 0; i < 128; i++) {
                sum += b[i];
            }
            if (b[0] != 2 || b[1] < 3 || (sum & 0xff) != 0) {               // not CTA's, or older than its data blocks
                continue;
            }
            if ((b[3] & 0x40) != 0) {
                m.basic();
            }
            const uint32_t end = b[2] < 127 ? b[2] : 127;
            for (uint32_t at = 4; at < end && at + 1 + (b[at] & 31) <= end; at += 1 + (b[at] & 31)) {
                if (b[at] >> 5 == 1) {
                    m.soundBlock(b + at + 1, b[at] & 31);
                } else if (b[at] >> 5 == 4) {
                    m.loudspeakerBlock(b + at + 1, b[at] & 31);
                }
            }
        }
        return m;
    }

    /// Two channels with 16 bits at 32, 44.1 and 48 kHz: any monitor with the CTA block's bit for sound
    constexpr void basic() { add(2, 7, 1); }

    /// Tag 1: three bytes for each format. A byte or two at the end are not one
    constexpr void soundBlock(const uint8_t *data, uint32_t length)
    {
        for (uint32_t at = 0; at + 3 <= length; at += 3) {
            if ((data[at] >> 3 & 15) == 1) {
                add((data[at] & 7u) + 1u, data[at + 1] & 0x7f, data[at + 2] & 7);
            }
        }
    }
    /// Tag 4
    constexpr void loudspeakerBlock(const uint8_t *data, uint32_t length) { loudspeakers = length >= 1 ? data[0] : loudspeakers; }

    /// 20 bits are not asked for: whoever takes 24 takes them
    constexpr bool plays(uint32_t wanted, uint32_t rate, uint32_t bits) const
    {
        const int index = rateIndex(rate);
        const uint32_t width = bits == 16 ? 1 : bits == 24 ? 4 : 0;
        for (uint32_t i = 0; i < count && index >= 0; i++) {
            if (wanted >= 1 && wanted <= formats[i][0] && (formats[i][1] >> index & 1) != 0 && (formats[i][2] & width) != 0) {
                return true;
            }
        }
        return false;
    }

private:
    constexpr void add(uint32_t most, uint32_t rateBits, uint32_t widthBits)
    {
        if (count == 15 || rateBits == 0 || widthBits == 0) {
            return;
        }
        formats[count][0] = static_cast<uint8_t>(most);
        formats[count][1] = static_cast<uint8_t>(rateBits);
        formats[count++][2] = static_cast<uint8_t>(widthBits);
        channels = most > channels ? static_cast<uint8_t>(most) : channels;
        rates |= rateBits;
        widths |= widthBits;
    }
};

/// The ring that the DMA goes round in, and when it was at its begin: what macOS wants to know at each turn
struct Ring {
    static constexpr uint32_t kFrames = 15'360;                     ///< 320 ms at 48 kHz; 80 whole blocks of status, so that a turn does not break one
    static_assert(kFrames % ChannelStatus::kFrames == 0, "whole blocks");

    /// `now`: the counter, read together with the DMA's place, `frame` past the begin. So an interrupt that comes late does no harm
    static constexpr uint64_t begin(uint64_t now, uint32_t frame, uint32_t rate, uint32_t ticksPerSecond)
    {
        return now - (static_cast<uint64_t>(frame) * ticksPerSecond + rate / 2) / rate;
    }
    /// Frames that the DMA has gone on since; both within one turn
    static constexpr uint32_t since(uint32_t before, uint32_t now) { return now >= before ? now - before : now + kFrames - before; }
};

} // namespace Sound

#endif /* HdmiSound_hpp */
