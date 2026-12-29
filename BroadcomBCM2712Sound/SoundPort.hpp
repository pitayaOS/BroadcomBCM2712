//
//  SoundPort.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What one of the BCM2712's HDMI ports is told to begin and to end with sound, as the display's list of steps (PortProgram.hpp). Whoever runs it has the registers; here are none. The DMA is not in it:
//  it begins after start() and has to stand still before stop().
//
//  Places and order: from a recording of what a Pi's own Linux writes (RecordedSound.hpp says how). N, CTS, the divider and the packet are calculated, the rest stands in
//  RecordedSound.hpp.
//

#ifndef SoundPort_hpp
#define SoundPort_hpp

#include "HdmiSound.hpp"
#include "RecordedSound.hpp"
#include "../BroadcomBCM2712Display/PortProgram.hpp"

namespace Sound {

class SoundPort
{
public:
    using Step = Display::PortStep;
    static constexpr uint32_t kMost = 32;
    static constexpr uint32_t kSoundClock = 108'000'000;        ///< Hz. What the port's sound divides to get its rate
    Step steps[kMost] = {};
    uint32_t count = 0;                                         ///< Never over kMost: the longest one is a test's

    /// 108 MHz / rate with 8 bits of fraction, rounded. Whole for 48 kHz; for 44.1 kHz 4 parts in ten million beside it
    static constexpr uint32_t divider(uint32_t rate) { return static_cast<uint32_t>((static_cast<uint64_t>(kSoundClock) * 256 + rate / 2) / rate); }

    /// 0 for a rate whose word is not known: it cannot be played
    static constexpr uint32_t format(uint32_t rate) { return rate == 48'000 ? Recorded::kFormat : rate == 44'100 ? Recorded::kFormat44 : 0; }

    /// Empty if the rate cannot be played or the clock is none. `number`: the port. `clock`: ClockPacket::of() the mode that is shown
    static constexpr SoundPort start(uint32_t number, uint32_t rate, const ClockPacket &clock, const SoundPacket &packet)
    {
        SoundPort p;
        if (number > 1 || format(rate) == 0 || clock.n == 0 || clock.cts == 0) {
            return p;
        }
        p.write(Step::kShared, control(number), Recorded::kReset);
        p.write(Step::kShared, control(number) + 0x10, divider(rate));
        p.write(Step::kShared, control(number), Recorded::kReset);
        p.write(Step::kShared, control(number), Recorded::kRun);
        p.write(Step::kShared, control(number) + 0x8, format(rate));
        p.write(Step::kShared, control(number) + 0x4, Recorded::kLevels);
        p.write(Step::kPort, 0x4a8, Recorded::kPortFormat);
        p.write(Step::kPort, 0x4a4, Recorded::kPortOrder);
        p.write(Step::kPort, 0x4c0, Recorded::kPortPacket);
        p.clocks(clock);
        p.send(packet);
        return p;
    }

    /// After a change of mode, which switches all packets off and brings another clock. The sound itself runs on
    static constexpr SoundPort again(const ClockPacket &clock, const SoundPacket &packet)
    {
        SoundPort p;
        if (clock.n == 0 || clock.cts == 0) {
            return p;
        }
        p.clocks(clock);
        p.send(packet);
        return p;
    }

    static constexpr SoundPort stop(uint32_t number)
    {
        SoundPort p;
        if (number > 1) {
            return p;
        }
        p.write(Step::kShared, control(number), Recorded::kEnd);
        p.change(Step::kPort, 0x4c4, 0, Recorded::kInfoPacket);
        for (const uint32_t value : Recorded::kAfter) {
            p.write(Step::kShared, control(number), value);
        }
        return p;
    }

    /// In the shared block: where the DMA writes the words. Nothing here touches it
    static constexpr uint32_t entrance(uint32_t number) { return control(number) + 0xc; }

private:
    static constexpr uint32_t control(uint32_t number) { return 0x10 + 0x20 * number; }        ///< hd.

    constexpr void add(const Step &step)
    {
        if (count < kMost) {
            steps[count] = step;
        }
        count++;
    }
    constexpr void write(Step::Block block, uint32_t offset, uint32_t value) { add({ Step::kWrite, block, static_cast<uint16_t>(offset), value, 0, 0 }); }
    constexpr void change(Step::Block block, uint32_t offset, uint32_t value, uint32_t mask) { add({ Step::kChange, block, static_cast<uint16_t>(offset), value, mask, 0 }); }
    constexpr void until(uint32_t value) { add({ Step::kUntil, Step::kPort, 0x4cc, value, Recorded::kInfoPacket, 100'000 }); }          // microseconds, some pictures
    constexpr void clocks(const ClockPacket &clock)
    {
        write(Step::kPort, 0x4d0, Recorded::kClockPacket | clock.n);
        write(Step::kPort, 0x4d4, clock.cts);
        write(Step::kPort, 0x4d8, clock.cts);
    }
    constexpr void send(const SoundPacket &packet)
    {
        change(Step::kPort, 0x4c4, 0, Recorded::kInfoPacket);
        until(0);
        const Display::PortPacket words = Display::PortPacket::of(SoundPacket::kType, SoundPacket::kVersion, SoundPacket::kLength, packet.data);
        for (uint32_t i = 0; i < 9; i++) {
            write(Step::kPort, 0x2890 + 4 * i, words.words[i]);
        }
        change(Step::kPort, 0x4c4, Recorded::kInfoPacket, Recorded::kInfoPacket);
        until(Recorded::kInfoPacket);
    }
};

} // namespace Sound

#endif /* SoundPort_hpp */
