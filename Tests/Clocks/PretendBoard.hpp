//
//  PretendBoard.hpp
//  BroadcomBCM2712Clocks
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  A Raspberry Pi 5's firmware as far as its clocks go: for the unit tests, in a pretended time.
//
//  From the documentation: the rates; the turbo of the first 60 s, which ends earlier if a system sets a rate; what the tags mean; that a set rate may be limited and the answer says to what; that
//  low voltage slows ARM and the GPU, and heat between 80 and 85 C only ARM. From a Pi under macOS: 2400 and 910 MHz at first, 1500 and 500 later, and that a measurement has odd
//  Hz: 30464, 16128 and 19456 for ARM, 7424, 7584 and 4288 for core.
//  From another (the raw words of five answers under Linux, 0x00030047 for both clocks, 0x00030002, 0x00030004, 0x00030007): an answer repeats the clock's number, except a measurement's,
//  which has 0 there.
//
//  Assumed, and so each with a switch: that the core clock follows ARM's (coreFollows; on a Pi it did), that a new rate is there at once (late), that the turbo's end leaves a rate
//  alone that was set before (endTakesBack), whether it is named (namesTurbosEnd), which bit slows which clock (slowsArm, slowsCore), and all that takes a rate back without a word.
//

#ifndef PretendBoard_hpp
#define PretendBoard_hpp

#include <stdint.h>
#include <string.h>

struct PretendBoard {
    enum { kArm = 0, kCore = 1 };

    // As a test wants it. Rates in Hz, times in microseconds since the board's start
    uint32_t smallest[2] = { 1500000000, 500000000 }, largest[2] = { 2400000000, 910000000 };
    uint64_t turboEnds = 60000000;
    bool setEndsTurbo = true;
    bool endTakesBack = false;                  ///< The turbo's end sets both clocks to the smallest rate, whatever was asked for before
    bool namesTurbosEnd = true;                 ///< Whether the short question for ARM's rate shows that the turbo has ended
    bool coreFollows = true;                    ///< The core clock goes up with ARM's
    uint64_t late = 0;                          ///< So long until a rate that was set is there
    uint32_t ceiling = 0;                       ///< ARM never runs faster, without a word about it
    uint32_t clamps = 0;                        ///< No clock is set higher, and the answer says so
    uint32_t takesBack = 0;                     ///< So many requests it undoes after a second
    uint32_t slows = 0;                         ///< Bits 0 to 3 of get_throttled
    uint32_t slowsArm = 0xf, slowsCore = 0x5;   ///< Which of them slow the clock down
    uint32_t temperature = 51600;
    uint32_t refuses = 0, refusesFor = 0;       ///< A tag, and the clock for which (0: any)
    uint32_t measures[2] = { 0, 0 };            ///< In place of the true rate
    static constexpr uint32_t kRepeated = ~0u;
    uint32_t measuredAs = 0;                    ///< The first word of a measurement's answer; kRepeated: the clock's number
    uint32_t misnames = 0;                      ///< A tag whose answer has 0 in place of the clock's number, though it should repeat it
    const char *says = nullptr;                 ///< In place of throttled=...
    uint32_t code = 0;                          ///< The result code beside it

    // What it has seen
    uint32_t changes = 0;                       ///< Tags that change something: 0x0003800x
    uint32_t wrong = 0;                         ///< Tags, counts, clocks and rates that nobody may send
    uint32_t slowed = 0;                        ///< Bits 16 to 19

    uint32_t set[2] = { 1500000000, 500000000 };
    uint32_t before = 1500000000;               ///< ARM's rate until `there`
    uint64_t there = 0;
    uint64_t undoAt = 0;

    bool hasTurbo(uint64_t now) const { return now < turboEnds; }
    /// Without what slows it down
    uint32_t wished(uint64_t now)
    {
        if (endTakesBack && !hasTurbo(now)) {
            endTakesBack = false;
            set[kArm] = smallest[kArm];
            set[kCore] = smallest[kCore];
        }
        if (undoAt != 0 && now >= undoAt) {
            undoAt = 0;
            set[kArm] = smallest[kArm];
        }
        const uint32_t rate = hasTurbo(now) ? largest[kArm] : now < there ? before : set[kArm];
        return ceiling != 0 && rate > ceiling ? ceiling : rate;
    }
    uint32_t arm(uint64_t now)
    {
        const uint32_t rate = wished(now);
        return (slows & slowsArm) != 0 && rate > smallest[kArm] ? smallest[kArm] : rate;
    }
    uint32_t core(uint64_t now)
    {
        const bool follows = coreFollows && wished(now) == largest[kArm] && largest[kArm] != smallest[kArm];
        const uint32_t rate = hasTurbo(now) || follows ? largest[kCore] : set[kCore];
        return (slows & slowsCore) != 0 && rate > smallest[kCore] ? smallest[kCore] : rate;
    }

    /// False: refused
    bool answer(uint32_t tag, uint32_t *words, uint32_t count, uint64_t now)
    {
        changes += (tag & 0xff000) == 0x38000;
        slowed |= slows;
        if (tag == 0x00030080) {
            const char *const text = reinterpret_cast<const char *>(words + 1);
            bool right = count == 58 && words[0] == 0 && strncmp(text, "get_throttled", 57 * 4) == 0;
            for (uint32_t i = 13; right && i < 57 * 4; i++) {
                right = text[i] == 0;           // nothing of the kernel's memory goes to the firmware
            }
            if (!right) {
                wrong++;
                return false;
            }
            if (refuses == tag) {
                return false;
            }
            words[0] = code;
            memset(words + 1, 0xee, 57 * 4);    // what is after the answer's end is anything
            char *to = reinterpret_cast<char *>(words + 1);
            if (says != nullptr) {
                strlcpy(to, says, 57 * 4);
                return true;
            }
            uint32_t value = slowed << 16 | slows;
            to += strlcpy(to, "throttled=0x", 57 * 4);
            for (int shift = 28, any = 0; shift >= 0; shift -= 4) {
                const uint32_t digit = value >> shift & 0xf;
                any |= digit != 0 || shift == 0;
                if (any) {
                    *to++ = "0123456789abcdef"[digit];
                }
            }
            *to = 0;
            return true;
        }
        if (tag == 0x00030006 && count == 2 && words[0] == 0) {
            words[1] = temperature;
            return refuses != tag;
        }
        const bool sets = tag == 0x00038002;
        if (!(tag == 0x00030002 || tag == 0x00030004 || tag == 0x00030007 || tag == 0x00030047 || sets) || count != (sets ? 3 : 2) || (words[0] != 3 && words[0] != 4)) {
            wrong++;
            return false;
        }
        if (refuses == tag && (refusesFor == 0 || refusesFor == words[0])) {
            return false;
        }
        const int clock = words[0] == 3 ? kArm : kCore;
        const uint32_t rate = clock == kArm ? arm(now) : core(now);
        switch (tag) {
        case 0x00030002: words[1] = hasTurbo(now) || (!namesTurbosEnd && set[clock] == smallest[clock]) ? largest[clock] : set[clock]; break;
        case 0x00030004: words[1] = largest[clock]; break;
        case 0x00030007: words[1] = smallest[clock]; break;
        case 0x00030047: words[1] = measures[clock] != 0 ? measures[clock] : rate + (clock == kArm ? 30464 : 7424); words[0] = measuredAs == kRepeated ? words[0] : measuredAs; break;
        default:
            wrong += (words[1] != largest[clock] && words[1] != smallest[clock]) || words[2] != 0;
            words[1] = clamps != 0 && words[1] > clamps ? clamps : words[1];
            if (clock == kArm) {
                before = rate;
                there = now + late;
                turboEnds = setEndsTurbo ? 0 : turboEnds;
                undoAt = takesBack != 0 && words[1] != smallest[clock] ? now + 1000000 : 0;
                takesBack -= undoAt != 0;
            }
            set[clock] = words[1];
        }
        words[0] = misnames == tag ? 0 : words[0];
        return true;
    }
};

#endif /* PretendBoard_hpp */
