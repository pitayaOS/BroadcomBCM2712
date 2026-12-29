//
//  Clock.hpp
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The decoder's clock, the firmware's number 11: on, and at one of the two rates that were recorded under Linux. For both kexts
//  (BroadcomBCM2712IOMMU, BroadcomBCM2712HEVC): each asks by itself before it touches a register, as nobody has tried an access with this clock
//  off. No kernel in here, so that a test can answer in the firmware's place.
//
//  The questions go to the Raspberry Pi's firmware through its mailbox. In the recordings (tag, words):
//
//      0x38001  {11, 1, 0}        on; answered with the same words. Linux was never seen to switch it off, so there is no way to here. We send it
//                                 without the third word, as the firmware's public description has it and as the kernel lets it pass. Whether it
//                                 worked, the state and the rate that are read back have to say
//      0x38002  {11, rate, 0}     the rate: 500,000,000 between films and 910,000,000 while one plays; answered with the same words
//      0x30002  {11, 0, 0}        asks for the rate; answered {11, rate, 0}
//
//  In no recording, but in the firmware's public description. What is said of the answers was seen on a Raspberry Pi 5,
//  without any driver for the decoder:
//
//      0x30001  {11, 0}           the state: bit 0 on, bit 1 no such clock. After "on" alone it stayed 0 (400 questions in 682 ms); the first one after
//                                 a rate was set said 1. So it is asked last
//      0x30047  {11, 0}           the rate as measured. The state says what was asked for and not whether the clock ticks: clock 9 says 1 and measures
//                                 0. So this has to be more than 0. It is NOT to be held against the rate that was set: the answer was {0, 910011776}
//                                 with 500 MHz set, and before "on" too, and {0, 500004288} only after a quiet minute. It says "ticks", never "ticks at
//                                 the rate asked for"
//
//  Every answer has to be about clock 11 and to say what was asked for; then it is read back. If anything is otherwise the clock counts as off,
//  and nothing may be touched.
//
#pragma once
#include <stdint.h>

namespace BCM2712Clock {

/// Whoever carries a question to the firmware. The answer comes in the same words. False: none came, or it was refused
struct Firmware {
    virtual bool ask(uint32_t tag, uint32_t *words, uint32_t count) = 0;
};

/// One question as it was answered, for the log
struct Said {
    uint32_t tag, words[3];
    bool came;
};

enum : uint32_t { kNumber = 11, kSlow = 500000000, kFast = 910000000 };

class Clock
{
public:
    explicit Clock(Firmware &firmware) : fFirmware(firmware) {}

    /// Switched on, and at the slow rate. Before the first access
    bool begin()
    {
        fRate = 0;
        fCount = 0;
        uint32_t words[2] = { kNumber, 1 };
        if (!ask(0x38001, words, 2) || words[0] != kNumber || words[1] != 1) return false;
        if (!set(kSlow)) return false;
        if (isOn() && ticks()) return true;
        fRate = 0;
        return false;
    }
    /// One of the two rates. Only after begin()
    bool rate(uint32_t wanted)
    {
        if (wanted != kSlow && wanted != kFast) return false;
        if (!fRate) return false;
        if (fRate == wanted) return true;
        fCount = 0;
        return set(wanted);
    }
    /// The rate that was read back last; 0: not known to be on
    uint32_t rate() const { return fRate; }
    /// The questions of the last begin() or rate() that asked any, in their order; nullptr behind the last one
    const Said *said(uint32_t number) const { return number < fCount ? &fSaid[number] : nullptr; }

private:
    Firmware &fFirmware;
    uint32_t fRate = 0, fCount = 0;
    Said fSaid[5] = {};                             // begin() has five questions, and rate() two

    bool ask(uint32_t tag, uint32_t *words, uint32_t count)
    {
        const bool came = fFirmware.ask(tag, words, count);
        if (fCount < 5) fSaid[fCount++] = { tag, { words[0], words[1], count > 2 ? words[2] : 0 }, came };
        return came;
    }
    bool isOn()
    {
        uint32_t words[2] = { kNumber, 0 };
        return ask(0x30001, words, 2) && words[0] == kNumber && words[1] == 1;
    }
    bool ticks()
    {
        uint32_t words[2] = { kNumber, 0 };
        return ask(0x30047, words, 2) && (words[0] == 0 || words[0] == kNumber) && words[1] != 0;
    }
    /// If this fails the rate before may be the one that still holds, and nobody knows: begin() has to come again
    bool set(uint32_t wanted)
    {
        fRate = 0;
        uint32_t words[3] = { kNumber, wanted, 0 };
        if (!ask(0x38002, words, 3) || words[0] != kNumber || words[1] != wanted) return false;
        uint32_t back[3] = { kNumber, 0, 0 };
        if (!ask(0x30002, back, 3) || back[0] != kNumber || back[1] != wanted) return false;
        fRate = wanted;
        return true;
    }
};

} // namespace BCM2712Clock
