//
//  Ages.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  How long commands take, by kind, and why one that is old has not ended. No kernel dependencies, for the unit tests.
//
//  With one drive single commands take 0.4 to 1 second, with another none was seen over 50 ms. These numbers are to say which kind it is, and whether the
//  drive is slow or its answer is not taken. Nothing is done about it here.
//

#ifndef Ages_hpp
#define Ages_hpp

#include <stdint.h>

namespace NVMe {

/// No data: a flush, as a rule. Write: also a trim, whose list goes to the drive. Admin: all that goes to the administrator's queue, which has numbers of its own for commands; up to 1.0.0d10 a log page counted as a read
enum class Kind : uint8_t { noData, read, write, admin, count };

/// `queue`: the number of the queue that the command goes to. `bytes`: of its data
constexpr Kind kindOf(uint16_t queue, uint64_t bytes, bool toMemory)
{
    return queue == 0 ? Kind::admin : bytes == 0 ? Kind::noData : toMemory ? Kind::read : Kind::write;
}

/// Counts of the commands that have ended. The last bin has all from 1100 ms on.
struct Ages {
    static constexpr uint32_t kLimits[] = { 1, 10, 50, 100, 300, 600, 900, 1100 };                      ///< Milliseconds; each bin ends below its limit
    static constexpr uint32_t kKinds = static_cast<uint32_t>(Kind::count), kBins = sizeof(kLimits) / sizeof(kLimits[0]) + 1;
    uint64_t ended[kKinds][kBins];
    uint64_t longest[kKinds];                                   ///< Nanoseconds

    void add(Kind kind, uint64_t nanoseconds)
    {
        const uint32_t k = static_cast<uint32_t>(kind);
        uint32_t bin = 0;
        while (bin < kBins - 1 && nanoseconds >= kLimits[bin] * 1000000ull) {
            bin++;
        }
        ended[k][bin]++;
        longest[k] = nanoseconds > longest[k] ? nanoseconds : longest[k];
    }
};

/// Why the oldest command has not ended
enum class Held : uint8_t {
    driveSilent,                                                ///< Its registers do not answer
    notAnswered,                                                ///< The drive has nothing to say: it is still at work, or lost the command
    notDelivered,                                               ///< It asks for an interrupt, and Apple's filter has not run
    notTaken,                                                   ///< The drive is masked: the filter has run, and the work loop has not taken the answers. Also when Apple's driver has given up waiting (CommandTimeout): from then on it takes none
    count
};

constexpr uint64_t kOld = 50 * 1000000ull;                      ///< Nanoseconds. From here on it is worth two reads over the link

/// `Drive` has  uint32_t identity(), uint16_t status()  of its configuration space, and  uint32_t mask()  the NVMe register INTMS, which gives the mask when read.
/// Nothing more is read from a drive that is silent: each read would take a quarter of a second.
template <class Drive>
Held look(Drive &drive)
{
    if (drive.identity() == 0xffffffff) {
        return Held::driveSilent;
    }
    const uint32_t mask = drive.mask();
    if (mask == 0xffffffff) {
        return Held::driveSilent;
    }
    if ((mask & 1) != 0) {
        return Held::notTaken;
    }
    return (drive.status() & 1 << 3) != 0 ? Held::notDelivered : Held::notAnswered;
}

constexpr uint32_t kLooks = 20;                                 ///< With 5 ms between them: together longer than the 38 ms for which Apple's handler was seen to keep the drive masked

/// One look does not do while other commands come and go: the drive is masked, or asks for its interrupt, for the answer to one of those. Only what lasts holds up the
/// oldest command; if it changes, answers are being taken, and this command's is not among them. `count`: the command has ended meanwhile, and nothing is known.
/// `Drive` also has  void rest(), 5 ms, and  bool stillOpen()  for the command.
template <class Drive>
Held whyHeld(Drive &drive)
{
    const Held first = look(drive);
    for (uint32_t i = 1; i < kLooks && (first == Held::notDelivered || first == Held::notTaken); i++) {
        drive.rest();
        if (!drive.stillOpen()) {
            return Held::count;
        }
        const Held now = look(drive);
        if (now != first) {
            return now == Held::driveSilent ? now : Held::notAnswered;
        }
    }
    return first;
}

} // namespace NVMe

#endif /* Ages_hpp */
