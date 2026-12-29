// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// The registers of the BCM2712's hardware watchdog. Where the numbers and the order come from: Documents/BroadcomBCM2712Watchdog.md, "Sources", and CREDITS.md.

#pragma once

#include <stdint.h>

/// `Registers` has: uint32_t read(uint32_t offset) const; void write(uint32_t offset, uint32_t value) const;   offsets in the PM block, 32 bits
/// Nothing here waits. `run` and `stop` read a register and write it back: nobody else may change the two registers in between.
template <class Registers> struct WatchdogHardware {
private:
    static constexpr uint32_t kControl     = 0x1c;
    static constexpr uint32_t kStatus      = 0x20;
    static constexpr uint32_t kCounter     = 0x24;

    static constexpr uint32_t kPassword    = 0x5a000000;    // a write without it does not count
    static constexpr uint32_t kValue       = 0x00ffffff;
    static constexpr uint32_t kAtEnd       = 0x00000030;    // in kControl: what happens when the counter ends. 0: nothing
    static constexpr uint32_t kRestartAll  = 0x00000020;
    static constexpr uint32_t kTicks       = 0x000fffff;    // in kCounter
    static constexpr uint32_t kTicksASecond = 65536;
    static constexpr uint32_t kFewestTicks = 10;

    /// Changes the bits of `mask` and leaves the others as `old` has them.
    static void change(const Registers &registers, uint32_t offset, uint32_t old, uint32_t mask, uint32_t bits)
    {
        registers.write(offset, kPassword | (old & kValue & ~mask) | bits);
    }

public:
    /// ms: the longest time that the counter can hold
    static constexpr uint32_t kLongest = kTicks * 1000 / kTicksASecond;

    /// The counter runs, and the board restarts at its end.
    static bool isOn(const Registers &registers)
    {
        return (registers.read(kControl) & kAtEnd) == kRestartAll;
    }

    /// ms until the board restarts, rounded down; 0 if it is off
    static uint32_t left(const Registers &registers)
    {
        return isOn(registers) ? (registers.read(kCounter) & kTicks) * 1000 / kTicksASecond : 0;
    }

    /// From now on so long, never shorter; also while it runs. More than kLongest counts as kLongest, 0 as the shortest time that there is.
    static void run(const Registers &registers, uint32_t milliseconds)
    {
        const uint32_t time = milliseconds < kLongest ? milliseconds : kLongest;
        const uint32_t ticks = time != 0 ? (time * kTicksASecond + 999) / 1000 : kFewestTicks;

        // Both are read first, so that the two writes follow each other closely. The counter comes first: what it held before may be next to nothing.
        const uint32_t control = registers.read(kControl);
        const uint32_t counter = registers.read(kCounter);
        change(registers, kCounter, counter, kTicks, ticks);
        // Also if it is on already: whether the counter takes its new value without this is not known. It never says "off" in between.
        change(registers, kControl, control, kAtEnd, kRestartAll);
    }

    /// Off: the board does not restart by it. The counter is left alone; its end means nothing now.
    static void stop(const Registers &registers)
    {
        change(registers, kControl, registers.read(kControl), kAtEnd, 0);
    }

    /// The word that says what restarted the board last, as it is. Never written: the firmware reads it at the next start.
    static uint32_t resetStatus(const Registers &registers)
    {
        return registers.read(kStatus);
    }
};
