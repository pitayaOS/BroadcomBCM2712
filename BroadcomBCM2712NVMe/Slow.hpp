//
//  Slow.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The last reads, and commands to the administrator's queue, that took long, and what else the drive had to do meanwhile. No kernel dependencies, for the unit tests.
//
//  On one of our Pis 150 to 180 reads of a start take 0.9 to 1.0 s, the longest 999.71 ms in two starts (2026-12-26), and Ages.hpp can't say whether they come in one bunch or one by one, in a queue behind others
//  or alone, after a rest or at work, and at which places. This says it. It only counts and reads the clock; no drive is asked.
//

#ifndef Slow_hpp
#define Slow_hpp

#include <stdint.h>
#include "Ages.hpp"
#include "Rest.hpp"

namespace NVMe {

constexpr uint64_t kSlow = 10 * 1000000ull;                     ///< Nanoseconds, from which on a read is kept

/// What the drive had to do when a command began
struct Around {
    uint32_t open[static_cast<uint32_t>(Kind::count)];          ///< Under way then, without the command itself
    uint64_t ended;                                             ///< All that had ended by then
    uint64_t idle;                                              ///< Nanoseconds since the last one ended, if none was under way; else 0
};

struct SlowRead {
    uint64_t at, took;                                          ///< Nanoseconds: when it ended, on the clock that the caller uses, and how long it was under way
    uint64_t bytes, block;                                      ///< The block means nothing with the administrator's: there it is the command's words 10 and 11
    Kind kind;
    uint8_t command;                                            ///< Its number: 2 is a read, and in the administrator's queue a log page
    uint64_t passed;                                            ///< So many others ended while it waited
    Around around;
};

class Slow {
public:
    static constexpr uint32_t kKept = 16;

    Around begin(Kind kind, uint64_t now)
    {
        Around around = { };
        uint32_t all = 0;
        for (uint32_t k = 0; k < static_cast<uint32_t>(Kind::count); k++) {
            around.open[k] = _open[k];
            all += _open[k];
        }
        around.ended = _ended;
        around.idle = all == 0 && _last != 0 && now > _last ? now - _last : 0;
        _open[static_cast<uint32_t>(kind)]++;
        return around;
    }
    /// True if it was slow, and is kept
    bool end(Kind kind, const Around &around, uint64_t now, uint64_t took, uint64_t bytes, uint64_t block, uint8_t command)
    {
        uint32_t &open = _open[static_cast<uint32_t>(kind)];
        open -= open != 0;
        const uint64_t passed = _ended - around.ended;
        _ended++;
        _last = now;
        if ((kind != Kind::read && kind != Kind::admin) || took < kSlow) {
            return false;
        }
        _reads[_count++ % kKept] = { now, took, bytes, block, kind, command, passed, around };
        return true;
    }
    uint64_t count() const { return _count; }                   ///< All since the start
    uint32_t kept() const { return _count < kKept ? static_cast<uint32_t>(_count) : kKept; }
    /// 0 is the oldest that is kept
    const SlowRead &operator[](uint32_t i) const { return _reads[(_count - kept() + i) % kKept]; }

private:
    SlowRead _reads[kKept];
    uint64_t _count, _ended, _last;
    uint32_t _open[static_cast<uint32_t>(Kind::count)];
};

/// The state that a drive with this table has gone into by itself after `idle` nanoseconds without work, begun in state 0. Reckoned: a drive tells its state only when it is asked, and that wakes some
inline uint32_t restsIn(const uint64_t *table, uint32_t entries, uint64_t idle)
{
    uint32_t state = 0;
    uint64_t left = idle / 1000000;
    for (uint32_t i = 0; i < entries && state < entries; i++) {                 // so many steps at most, whatever the table says
        const uint32_t next = restState(table[state]), after = restAfter(table[state]);
        if (next == 0 || after > left) {
            break;
        }
        left -= after;
        state = next;
    }
    return state;
}

} // namespace NVMe

#endif /* Slow_hpp */
