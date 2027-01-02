//
//  Rest.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  When and how deeply the drive rests while it has nothing to do (NVMe's autonomous power state transitions, feature 0x0c). No kernel dependencies, for the unit tests.
//
//  A drive has power states. In some it does no work, and it says of each how long it takes to go in and to come back. A table, which the host may set, says for each state after how much
//  rest the drive goes into which other. Without a table a drive may rest by its own firmware's will, and deeper: the first read after a second can then take 96 ms, where it takes
//  1.6 ms with a table. A maker may leave the table off, and Apple's driver sets none.
//
//  So this makes one, out of the drive's own words: from each state to the next deeper one from which it comes back in time, one after the other. A drive that has no such state, or no table, is
//  left as it is: "off" is no safe answer, it can be the slowest.
//

#ifndef Rest_hpp
#define Rest_hpp

#include <stdint.h>

namespace NVMe {

constexpr uint32_t kPowerStates = 32;                   ///< As many entries as the table has
constexpr uint32_t kRestTableSize = kPowerStates * 8;   ///< In bytes
constexpr uint8_t kRestFeature = 0x0c;
constexpr uint32_t kUsualRest = 5000;                   ///< So many microseconds the way back may take, and the way in, if nobody says another number
constexpr uint32_t kMakersRest = 0;                     ///< As the maker wants it: no table of ours
constexpr uint32_t kRestTimes = 20;                     ///< A rest begins after so many times the way in and back: it costs at most a twentieth of the time that passes
constexpr uint32_t kShortestRest = 100;                 ///< Milliseconds

struct PowerState {
    uint32_t in, back;                                  ///< Microseconds; 0 is "not said" in the standard
    bool rests;                                         ///< The drive does no work in it
};

struct PowerStates {
    PowerState state[kPowerStates];
    uint32_t count;                                     ///< 0: nothing known
    bool goesByItself;                                  ///< The drive has the feature
};

/// From the 4096 bytes with which the drive describes itself (Identify Controller)
inline PowerStates powerStates(const uint8_t *identify)
{
    const auto number = [identify](uint32_t at) {
        return identify[at] | static_cast<uint32_t>(identify[at + 1]) << 8 | static_cast<uint32_t>(identify[at + 2]) << 16 | static_cast<uint32_t>(identify[at + 3]) << 24;
    };
    PowerStates all = { };
    all.goesByItself = (identify[265] & 1) != 0;
    all.count = identify[263] < kPowerStates ? identify[263] + 1u : kPowerStates;
    for (uint32_t i = 0; i < all.count; i++) {
        const uint32_t at = 2048 + 32 * i;
        all.state[i] = { number(at + 4), number(at + 8), (identify[at + 3] & 2) != 0 };
    }
    return all;
}

/// An entry of the table: the state it leads to, 0 for none, and after how many milliseconds
constexpr uint32_t restState(uint64_t entry) { return static_cast<uint32_t>(entry >> 3 & 0x1f); }
constexpr uint32_t restAfter(uint64_t entry) { return static_cast<uint32_t>(entry >> 8 & 0xffffff); }

/// A state that says neither time is not trusted
constexpr bool backInTime(const PowerState &state, uint32_t limit)
{
    return state.rests && (state.in != 0 || state.back != 0) && state.in <= limit && state.back <= limit;
}

/// Makes `table`. Returns how many entries lead anywhere; with none the drive is to be left alone.
inline uint32_t restTable(const PowerStates &all, uint32_t limit, uint64_t *table)
{
    uint32_t entries = 0, next = 0;                     // from the deepest state up
    for (uint32_t i = kPowerStates; i-- > 0;) {
        table[i] = 0;
        if (i >= all.count) {
            continue;
        }
        if (next != 0) {
            const uint64_t ways = (static_cast<uint64_t>(all.state[next].in) + all.state[next].back) * kRestTimes;
            uint64_t after = (ways + 999) / 1000;
            after = after < kShortestRest ? kShortestRest : after > 0xffffff ? 0xffffff : after;
            table[i] = after << 8 | next << 3;
            entries++;
        }
        if (backInTime(all.state[i], limit)) {
            next = i;
        }
    }
    return entries;
}

/// Whether the drive is asked for its maker's table. After a sleep it may still have ours, which must not pass for its maker's
constexpr bool asksForMakers(bool isReset, bool knows) { return isReset && !knows; }

/// Whether a table is sent to the drive: ours, or the maker's where ours was. After a sleep `was` still says what was so before it, and the drive may have forgotten it or not: it is right either way
constexpr bool writesTable(bool ours, bool was) { return ours || was; }

/// Asked at each beat. True once: when commands were under way for over a second with our table, and none is any more. A standstill of the whole machine is not the drive's doing. Nor is `changes`, a sleep of the computer: to be
/// made ready anew may take a drive seconds. What was seen before it stays.
struct RestDoubt {
    bool doubts;

    bool look(bool ours, bool late, bool stood, bool changes = false)
    {
        if (!ours || changes) {                         // also for a moment within a reset, which a slow command can bring on: so what was seen stays
            return false;
        }
        if (late) {
            doubts = doubts || !stood;
            return false;
        }
        const bool was = doubts;
        doubts = false;
        return was;
    }
};

} // namespace NVMe

#endif /* Rest_hpp */
