//
//  PowerChange.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The sleep of the whole computer, as the drive has it, and what the loss of the drive means in it. No kernel dependencies, for the unit tests.
//
//  Before a sleep Apple's driver lets the commands end, deletes the queues and tells the drive that it is going to be shut down; after it the drive is made ready anew. If the drive is lost on the way, Apple's driver takes the disk
//  away and says that the power change is done. With the disk that macOS runs from, the computer then stands there for ever: all drivers have answered, so no time limit of the kernel's runs out, and the watchdog is content. So for
//  this disk, and only in this time, the loss ends in a restart.
//
//  The time goes from the moment when Apple's driver begins with the sleep until the first read, write or flush that the drive has done well after it. An answer to the administrator's queue proves nothing yet: the drive may
//  answer there and then not take the other queues.
//

#ifndef PowerChange_hpp
#define PowerChange_hpp

#include <stdint.h>

namespace NVMe {

enum class Way : uint8_t { none, down, up };                    ///< To sleep, and back, up to the first command that has gone well

class PowerChange {
public:
    /// Apple's driver begins with a change. `goesUp`: the drive had been asleep. Both others only count on the way down: whether macOS runs from the drive, and whether Apple's driver had given it up before, or was about to. What was
    /// lost while the computer was awake is not the sleep's doing. But who goes to sleep again before the drive has shown that it is back is still in the same change
    void begin(bool goesUp, bool runsMacOS, bool isLost)
    {
        if (!goesUp) {
            _isNeeded = _isNeeded || (runsMacOS && !isLost);
        }
        _way = goesUp ? Way::up : Way::down;
    }
    /// A command has ended. `isAdmins`: it was in the administrator's queue
    void ended(bool isAdmins, bool isGood)
    {
        if (_way == Way::up && !isAdmins && isGood) {           // on the way down the last ones of the time before come to their ends
            _way = Way::none;
            _isNeeded = false;
        }
    }
    bool isUnderWay() const { return _way != Way::none; }
    /// Asked when Apple's driver gives the drive up. Not `none`: macOS cannot go on, and this is where the drive was lost
    Way lostOnTheWay() const { return _isNeeded ? _way : Way::none; }

private:
    Way _way = Way::none;
    bool _isNeeded = false;
};

/// Whether a disk is the one that the root file system was mounted from: "/dev/disk3s1s1" there, and "disk3s1s1" here
constexpr bool isMountedFrom(const char *mounted, const char *disk)
{
    for (const char *folder = "/dev/"; *folder != 0; folder++, mounted++) {
        if (*mounted != *folder) {
            return false;
        }
    }
    for (; *disk != 0 && *mounted == *disk; mounted++, disk++) {
    }
    return *disk == 0 && *mounted == 0 && mounted[-1] != '/';
}

} // namespace NVMe

#endif /* PowerChange_hpp */
