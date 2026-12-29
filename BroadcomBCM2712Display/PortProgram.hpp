//
//  PortProgram.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Switching one of the BCM2712's HDMI ports on and off, as a list of steps: what is written in which order, what is waited for. Whoever runs it has the registers; here are none.
//
//  Order, places and waits are those of our own recording on a Pi with a D0 chip, at both ports, but for one wait, kTold. Which of the waits the
//  hardware needs is not known, so all are kept. Names of single bits are guesses from when they change.
//
//  Two steps have no numbers here, kOutput and kStrength: the electrical settings of the output. PortRunner.hpp has them, and says where they come from.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef PortProgram_hpp
#define PortProgram_hpp

#include "PortWords.hpp"

namespace Display {

struct PortStep {
    enum Kind : uint8_t {
        kWrite,                 ///< `value` to the place
        kChange,                ///< The place's bits of `mask` become those of `value`, the others stay
        kUntil,                 ///< Until the place's bits of `mask` are those of `value`; `most` microseconds, then the switching has failed
        kWait,                  ///< At least `value` microseconds
        kClock,                 ///< The firmware is asked for `value` Hz of its HDMI clock
        kTellMonitor,           ///< The monitor is told over its data line whether the signal is scrambled: `value`, 1 or 0
        kOutput, kStrength,     ///< The two groups of settings that have no numbers here
    };
    enum Block : uint8_t { kNone, kPort, kValve, kUnit, kColours, kShared };                ///< hdmi, the valve, hvs, dvp, hd
    Kind kind;
    Block block;
    uint16_t offset;
    uint32_t value, mask, most;
};

/// The one port's own places in the blocks that both share
struct PortPlace {
    uint32_t number;
    constexpr uint16_t unit(uint32_t offset) const { return static_cast<uint16_t>(offset + 0x40 * number); }            // hvs +0x100 or +0x140
    constexpr uint16_t matrix(uint32_t offset) const { return static_cast<uint16_t>(offset + 0x80 * number); }          // dvp +0x100 or +0x180
    constexpr uint16_t shared() const { return static_cast<uint16_t>(0x44 + 4 * number); }                              // hd +0x44 or +0x48
    constexpr uint32_t hold() const { return 8u << number; }                                                            // dvp +0x8, bit 3 or 4
};

struct PortMode {
    Timing timing;
    Form form;
    bool isLimited;
    uint8_t code, vendorCode;                   ///< As PortPacket::picture() and vendor() want them
    PortPacket::Shape shape;

    constexpr uint32_t rate() const { return portRate(timing.clock, form); }
    /// What CTA-861 and HDMI 1.4b say of a timing. One with a short code has colours in the limited range, but for 640 x 480; one without is a computer's, in the full range. Each code is there
    /// for two shapes, of which the first is taken: 4:3 for the small ones, 16:9 for the others. HDMI 1.4's four modes are named in the vendor packet and not in the picture's
    static constexpr PortMode of(const Timing &timing, Form form)
    {
        PortMode m = { timing, form, false, 0, 0, PortPacket::kUnknown };
        for (const TimingOfCodes &row : Tables::kShortCodes) {
            if (!row.timing.isSameAs(timing)) {
                continue;
            }
            const uint8_t code = row.codes[0];
            m.isLimited = code != 1;
            m.code = code;
            for (uint8_t i = 0; i < 4; i++) {
                if (code == Tables::kCodesOfHDMI[i]) {
                    m.vendorCode = i + 1;
                    m.code = 0;
                }
            }
            m.shape = timing.h.active <= 720 ? PortPacket::k4to3 : timing.h.active * 9 == timing.v.active * 16 ? PortPacket::k16to9 : PortPacket::kUnknown;
            break;
        }
        return m;
    }
    /// The fastest is 4K at 60: what the kernel lets through for the firmware's clock ends 1 % above
    constexpr bool isPossible() const { return PortTiming::fits(timing) && portCanSend(form) && rate() >= kSlowestRate && rate() <= 594 * MHz && timing.h.active <= 4096 && timing.v.active <= 4096; }
};

class PortProgram
{
public:
    static constexpr uint32_t kMost = 128;
    PortStep steps[kMost] = {};
    uint32_t count = 0;                         ///< Never over kMost: the longest one is a test's

    /// `isScrambled`: the signal that ends. A picture's time is waited for, so that the picture unit is not stopped in the middle of one
    static constexpr PortProgram off(PortPlace at, bool isScrambledNow)
    {
        PortProgram p;
        p.change(PortStep::kValve, 0x4, 0, 1);
        p.wait(20'000);
        p.write(PortStep::kPort, 0x4c4, 0x10000);
        p.change(PortStep::kShared, at.shared(), 1 << 23, 1 << 23);
        p.change(PortStep::kShared, at.shared(), 1 << 18, 1 << 23 | 1 << 18);
        p.wait(1'000);
        p.change(PortStep::kValve, 0x0, 0, 1);
        p.change(PortStep::kValve, 0x0, 2, 2);
        p.change(PortStep::kUnit, at.unit(0x100), 1u << 30, 1u << 30);
        p.change(PortStep::kUnit, at.unit(0x100), 0, 3u << 30);
        p.change(PortStep::kShared, at.shared(), 0, 0);
        p.signalOff();
        if (isScrambledNow) {
            p.tell(false);
            p.change(PortStep::kPort, Port::kScramble, 0, 1);
        }
        p.write(PortStep::kPort, 0x4c4, 0);
        p.change(PortStep::kColours, 0x8, at.hold(), at.hold());
        return p;
    }

    /// `list`: where the picture's list begins, in words from the picture unit's list memory. mode.isPossible() is asked before
    static constexpr PortProgram on(PortPlace at, const PortMode &mode, uint32_t list)
    {
        PortProgram p;
        const Timing &t = mode.timing;
        const uint32_t rate = mode.rate(), size = static_cast<uint32_t>(t.h.active - 1) << 16 | static_cast<uint32_t>(t.v.active - 1);
        // the picture unit
        p.write(PortStep::kUnit, at.unit(0x108), 0);
        p.write(PortStep::kUnit, at.unit(0x10c), 0xfff00000);
        p.write(PortStep::kUnit, at.unit(0x110), list);
        p.write(PortStep::kUnit, at.unit(0x100), 1u << 30);
        p.change(PortStep::kUnit, at.unit(0x104), 0, 0);
        p.write(PortStep::kUnit, at.unit(0x100), 1u << 31 | size);
        // the port, still silent
        p.clock(blockClock(rate));
        p.change(PortStep::kColours, 0x8, 0, at.hold());
        p.write(PortStep::kShared, 0x0, 0);
        p.change(PortStep::kPort, 0xbc, 2, 2);
        p.write(PortStep::kPort, 0x4c4, 0x10000);
        if (isScrambled(rate)) {
            p.tell(true);
            p.change(PortStep::kPort, Port::kScramble, 1, 1);
            p.wait(kTold);
        }
        // the signal
        const PortClock clock = PortClock::forRate(rate);
        p.signalOff();
        p.settings(PortStep::kOutput);
        p.write(PortStep::kPort, 0xd00, 0x7f);
        p.write(PortStep::kPort, Port::kOscillator, clock.oscillator);
        p.write(PortStep::kPort, Port::kDivider, clock.divider);
        p.write(PortStep::kPort, 0xd44, 0);
        p.write(PortStep::kPort, 0xd28, 9);
        p.settings(PortStep::kStrength);
        p.write(PortStep::kPort, 0xd04, 0x1cf);
        p.write(PortStep::kPort, 0xe94, 1);
        p.change(PortStep::kPort, 0xe90, 0, 1);
        p.change(PortStep::kPort, 0xe90, 1, 1);
        // the timings
        const PortTiming timing = PortTiming::of(t);
        p.change(PortStep::kPort, 0x4e8, 1 << 5, 1 << 5);
        p.write(PortStep::kPort, Port::kSize, timing.size);
        p.write(PortStep::kPort, Port::kLine, timing.line);
        p.write(PortStep::kPort, Port::kField0, timing.field);
        p.write(PortStep::kPort, Port::kField1, timing.field);
        p.write(PortStep::kPort, Port::kBack0, timing.back0);
        p.write(PortStep::kPort, Port::kBack1, timing.back1);
        p.write(PortStep::kPort, Port::kDepth, depthWord(mode.form));
        p.write(PortStep::kPort, Port::kDepthPacket, depthPacketWord(mode.form));
        p.write(PortStep::kPort, 0x594, 0x80000003);
        p.write(PortStep::kPort, 0x514, 0);
        p.write(PortStep::kPort, 0xbc, 0);
        p.write(PortStep::kValve, 0x0, 0x177000);
        p.write(PortStep::kValve, 0x0, 0x177002);
        p.write(PortStep::kValve, Valve::kLineBack, timing.valveLineBack);
        p.write(PortStep::kValve, Valve::kLineFront, timing.valveLineFront);
        p.write(PortStep::kValve, 0x4, 0x20000002);
        p.write(PortStep::kValve, 0x8, 0);
        p.write(PortStep::kValve, Valve::kFieldBack, timing.valveFieldBack);
        p.write(PortStep::kValve, Valve::kFieldFront, timing.valveFieldFront);
        p.write(PortStep::kValve, 0x34, 0x20);
        p.write(PortStep::kValve, 0x94, 0x111);
        p.write(PortStep::kValve, 0x0, 0x177002);
        p.write(PortStep::kValve, 0x0, 0x177001);
        // the colours
        const PortColours colours = mode.form == k422 ? PortColours::bt709() : PortColours::rgb(mode.isLimited);
        for (uint32_t i = 0; i < 6; i++) {
            p.write(PortStep::kColours, at.matrix(0x104 + 4 * i), colours.words[i]);
        }
        p.write(PortStep::kPort, Port::kChannels, colours.channels);
        p.write(PortStep::kPort, Port::kChannelOrder, colours.order);
        p.write(PortStep::kColours, at.matrix(0x12c), colours.extra);
        p.write(PortStep::kColours, at.matrix(0x100), colours.control);
        // the picture runs
        const uint32_t signs = (t.v.isPositive ? 0 : 1u << 28) | (t.h.isPositive ? 0 : 1u << 27);
        p.write(PortStep::kPort, 0x47c, 1);
        p.change(PortStep::kValve, 0x4, 1, 1);
        p.change(PortStep::kShared, at.shared(), 3u << 30 | 1 << 29 | 1 << 23 | 1 << 18 | 1 << 16 | signs, 3u << 30 | 1 << 29 | 3 << 27 | 1 << 23 | 1 << 18 | 1 << 16);
        p.change(PortStep::kShared, at.shared(), 0, 1 << 29 | 1 << 23 | 1 << 18);
        p.change(PortStep::kPort, 0x4e8, 0, 1 << 5);
        p.packet(2, Port::kPicturePacket, PortPacket::picture(mode.code, mode.shape, mode.form, mode.isLimited));
        p.packet(3, Port::kSourcePacket, PortPacket::source());
        p.packet(1, Port::kVendorPacket, PortPacket::vendor(mode.vendorCode));
        p.write(PortStep::kPort, 0x47c, 0x4001);
        p.write(PortStep::kPort, 0x47c, 0x4041);
        p.wait(1'100);
        p.write(PortStep::kPort, 0x47c, 0x4001);
        p.write(PortStep::kPort, 0x47c, 0x4041);
        return p;
    }

private:
    static constexpr uint32_t kPacketTime = 100'000;                ///< Some pictures: a packet is let go of between two
    static constexpr uint32_t kTold = 1'000;                        ///< Not of the recording: HDMI 2.0 wants at least 1 ms and at most 100 between the word about the clock and the signal (as TI's engineers give it for their SN65DP159)

    constexpr void add(const PortStep &step)
    {
        if (count < kMost) {
            steps[count] = step;
        }
        count++;
    }
    constexpr void write(PortStep::Block block, uint32_t offset, uint32_t value) { add({ PortStep::kWrite, block, static_cast<uint16_t>(offset), value, 0, 0 }); }
    constexpr void change(PortStep::Block block, uint32_t offset, uint32_t value, uint32_t mask) { add({ PortStep::kChange, block, static_cast<uint16_t>(offset), value, mask, 0 }); }
    constexpr void until(PortStep::Block block, uint32_t offset, uint32_t value, uint32_t mask, uint32_t most) { add({ PortStep::kUntil, block, static_cast<uint16_t>(offset), value, mask, most }); }
    constexpr void wait(uint32_t microseconds) { add({ PortStep::kWait, PortStep::kNone, 0, microseconds, 0, 0 }); }
    constexpr void clock(uint32_t hertz) { add({ PortStep::kClock, PortStep::kNone, 0, hertz, 0, 0 }); }
    constexpr void tell(bool scrambled) { add({ PortStep::kTellMonitor, PortStep::kNone, 0, scrambled ? 1u : 0u, 0, 0 }); }
    constexpr void settings(PortStep::Kind kind) { add({ kind, PortStep::kNone, 0, 0, 0, 0 }); }
    constexpr void signalOff()
    {
        write(PortStep::kPort, 0xd00, 0);
        write(PortStep::kPort, 0xd04, 0);
        write(PortStep::kPort, 0xd28, 0x10);
    }
    /// Off, until the port has let go of it; the nine words; on, until the port has taken it
    constexpr void packet(uint32_t number, uint32_t offset, const PortPacket &packet)
    {
        change(PortStep::kPort, 0x4c4, 0, 1u << number);
        until(PortStep::kPort, 0x4cc, 0, 1u << number, kPacketTime);
        for (uint32_t i = 0; i < 9; i++) {
            write(PortStep::kPort, offset + 4 * i, packet.words[i]);
        }
        change(PortStep::kPort, 0x4c4, 1u << number, 1u << number);
        until(PortStep::kPort, 0x4cc, 1u << number, 1u << number, kPacketTime);
    }
};

} // namespace Display

#endif /* PortProgram_hpp */
