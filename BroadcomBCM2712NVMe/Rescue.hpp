//
//  Rescue.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The last look before Apple's driver gives the disk up. No kernel dependencies, for the unit tests.
//
//  Apple's driver looks every 25 s for a command whose time is over. If it finds one, it takes no more answers, and 4 s later the disk is gone until the next start.
//  It does not ask whether the drive has answered. When a processor, or the whole machine, stands still for long enough, that look can come before the answers are
//  taken: then the disk is lost although the drive has answered. That has happened.
//
//  So when a command's time is over, Apple's own handler first takes the answers that are there. If this command's is among them, all goes on. If not, the drive is
//  given up as before, with one exception: right after a standstill it gets a little more time, as it may have stood still, too, or only the clock has jumped.
//

#ifndef Rescue_hpp
#define Rescue_hpp

#include <stdint.h>

namespace NVMe {

constexpr uint64_t kMillisecond = 1000000ull;                   ///< All times here are nanoseconds of the same clock
constexpr uint64_t kLateBeat = 4000 * kMillisecond;             ///< The driver's beat comes 2 s after the one before. From here on something stood still
constexpr uint64_t kMoreTime = 10000 * kMillisecond;            ///< What a drive gets after a standstill, and never more

/// Whether the driver's beat comes
struct Pulse {
    uint64_t asked = 0;                                         ///< When the next beat was asked for. 0: none is, or one is under way
    uint64_t over = 0, length = 0;                              ///< When the last standstill was seen to be over, and how long no beat had come then
    uint64_t late = 0, longest = 0;                             ///< Beats that came late, and after how long at most

    /// How long no beat has come, if that is longer than it should be; otherwise 0
    uint64_t standstill(uint64_t now) const { return asked != 0 && now > asked && now - asked > kLateBeat ? now - asked : 0; }
    /// The same, and it is remembered
    uint64_t look(uint64_t now)
    {
        const uint64_t passed = standstill(now);
        if (passed != 0) {
            over = now;
            length = passed;
        }
        return passed;
    }
    /// A beat begins. Not 0 if it is late
    uint64_t begin(uint64_t now)
    {
        const uint64_t passed = look(now);
        if (passed != 0) {
            late++;
            longest = passed > longest ? passed : longest;
        }
        asked = 0;
        return passed;
    }
    void ask(uint64_t now) { asked = now; }
};

/// How much more time the drive gets: 0 if it is to be given up now. `over`: when the last standstill was over, 0 if there was none. `since`: when a command that
/// is still open was first found too old, 0 if that is only now. So neither a command nor a standstill gets more than kMoreTime, however many follow one another.
constexpr uint64_t moreTime(uint64_t now, uint64_t over, uint64_t since)
{
    if (over == 0) {
        return 0;
    }
    const uint64_t until = (since != 0 && since < over ? since : over) + kMoreTime;
    return until > now ? until - now : 0;
}

enum class Verdict : uint8_t {
    answered,
    wait,
    giveUp,
    gone                                                        ///< Apple's driver has given the disk up during the look and ended every command, this one too: it must not be touched any more
};

struct Look {
    Verdict verdict;
    uint64_t more;                                              ///< Only with `wait`: for so long
};

/// `Drive` is any type with
///   bool failed()              the drive says that it cannot go on (CSTS.CFS)
///   void takeAnswers()         Apple's handler, which ends each command that has an answer
///   bool gone()                Apple's driver has given the disk up, now or before: its handler does that by itself at an answer with an error when CSTS.CFS is set
///   bool ended()               this command has ended, whatever came of it
///   uint64_t now(), uint64_t standstillOver(uint64_t now), uint64_t waitingSince()     as moreTime() needs them
/// The slow question goes first, so that nothing lies between the answers and the verdict: an answer that comes meanwhile is taken, too.
template <class Drive>
Look lastLook(Drive &drive)
{
    const bool failed = drive.failed();
    drive.takeAnswers();
    if (drive.gone()) {
        return { drive.ended() ? Verdict::gone : Verdict::giveUp, 0 };
    }
    if (drive.ended()) {
        return { Verdict::answered, 0 };
    }
    const uint64_t now = drive.now();
    const uint64_t more = failed ? 0 : moreTime(now, drive.standstillOver(now), drive.waitingSince());
    return { more != 0 ? Verdict::wait : Verdict::giveUp, more };
}

} // namespace NVMe

#endif /* Rescue_hpp */
