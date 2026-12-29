# BroadcomBCM2712Watchdog

The Raspberry Pi 5's hardware watchdog for macOS: an IOKit driver in C++. It restarts the board when the kernel hangs.

**macOS needs this kext, and in the simulator it was enough by itself.** `watchdogd`, a program of macOS, looks for a watchdog at the start. If there is none it crashes in the first minute. The kernel holds it for indispensable: it writes down the program's memory, and when that is done, after some ten minutes in the simulator, it panics on purpose: `watchdogd[<number>] exited`. With this kext in the collection that does not happen.

**If `watchdogd` or a missing check-in panics on your machine, `wdt=-1` is the way out.** With this boot argument the watchdog stays off. `watchdogd` finds this driver, hears that nothing is to be watched, and ends without an error. The price: a kernel that hangs stays as it is, and a part of macOS that hangs is not noticed.

| What we have seen | With the watchdog on | With `wdt=-1` |
|---|---|---|
| The drivers of this project and Apple's, in the simulator, with an earlier version of this driver | 30 minutes, no panic | 30 minutes, no panic |
| The same without this kext | Panic after some ten minutes, three times of three | |
| Pis, with this version | One Pi, 20 minutes, no panic; with `-wdt-no-iokit` and a display driver | One Pi, more than half an hour, no panic |
| Other collections of ours, in the simulator, idle, with an older driver in this one's place | Panics after 7 to 16 minutes, as a part of macOS did not check in | 30 minutes, no panic |
| Pis, with that older driver | One Pi, about 40 starts in three days, no panic by it; with `-wdt-no-iokit` and a display driver | Two Pis, every day |

The logic is Apple's: `watchdog.kext`, which comes into the kernel collection with this one. This kext adds the hardware.

## With the watchdog on

Without `wdt=-1` the driver switches it on:

- Every 4 seconds it asks Apple's class whether `watchdogd` still checks in. If it has not for 90 seconds, that class panics. Before the first time it waits for 10 minutes, and during a shutdown longer, too.
- Then it sets the hardware's counter back to its longest time, about 16 seconds. When the whole kernel hangs nobody does so, and the board restarts.
- It takes the boot stage that `watchdogd` leaves once macOS is up. Without a place for it `watchdogd` crashes. On a Pi nobody reads it.

**`watchdogd` then also watches macOS itself,** among others WindowServer, configd and logd. One that does not answer in time is ended, and if that does not help the kernel panics, on a Pi as on a Mac. Why it came to that with some collections and not with others we do not know. We think that a slow machine makes it more likely.

## The guard, for other drivers

Who touches hardware that may never answer hangs on the bus, and no code gets him out of there. So another kext can arm the watchdog around such a touch: `callPlatformFunction("bcm2712-guard", ...)` on this service, with a time of up to 15 seconds, and once more with 0 to take it back. While somebody has it nobody sets the counter back, this driver neither. If the thread hangs the board restarts. It works with `wdt=-1`, too: then the watchdog runs only for these moments. [GuardCalls.h](../BroadcomBCM2712Watchdog/GuardCalls.h) is the whole contract: take a copy.

Root can try it on a Pi: with the property `GuardTest`, a number of milliseconds, the guard is armed and not taken back. **The board then restarts, as if the plug were pulled.**

## Boot arguments

| Argument | What it does |
|---|---|
| `wdt=-1` | The watchdog stays off. A kernel that hangs stays as it is, and a part of macOS that hangs is not noticed |
| `-wdt-no-iokit` | `watchdogd` does not mind how long the drivers take at the start. Without it, it panics if they have not come to rest after 60 seconds: "Timeout waiting for IOKit to quiesce in 60s". A Pi has panicked by this once, with an older collection. If you see that text, use it |

Both are Apple's own.

- **To read a panic, use a serial line.** The kernel restarts the board by itself once its report is written, also with `wdt=-1`.
- **A kernel that a debug probe halts is a hang, too.** Use `wdt=-1` for work with a probe.

## What works

On 28 December 2026 this version, 1.0.0d4, ran on two Pis:

| What | How it was tried |
|---|---|
| macOS with the watchdog on | On a Pi with a C1 chip, for 20 minutes, with `-wdt-no-iokit`: `watchdogd` ran, no panic, and the counter never had less than 12.1 of its 16 seconds left |
| The board restarts when nobody sets the counter back | On the same Pi, at the end: `GuardTest` with 5000, and it restarted by itself some seconds later |
| macOS with `wdt=-1` | On a Pi with a D0 chip: no panic. Other drivers of ours took and gave back the guard all the time, some four times a second, and it never ran out |
| macOS with the watchdog on, on a D0 chip | Not tried |
| `watchdogd` is stopped: the kernel panics about 90 seconds after its last check-in | Whole macOS in the simulator (QEMU), without the registers, with the version before |
| With `wdt=-1` `watchdogd` ends without an error, and is not started again | The same |
| The guard: right and wrong calls, four threads at once, a time that runs out | In the simulator, where the driver says `RAN OUT` in place of a restart |
| The kernel hangs, and the board restarts | On a Pi with a C1 chip, without macOS and with an earlier version: 16.0 seconds after the only core in use was halted |

## What you need

- A kernel collection with this kext and Apple's `com.apple.driver.watchdog`. `Tools/collection.sh` puts in both.
- The node `DeviceTree/wdt.dtsi` under `arm-io`. `no-hardware` in it is for a simulator only.
- **No other driver for the same node.** Only one of the two starts, and it may be the other one. If the log has neither of the lines below, look for that.

The log has `BCM2712 watchdog, started`, or `BCM2712 watchdog, not switched on (boot-arg wdt=-1)`. While it is on, `ioreg -rc BroadcomBCM2712Watchdog` has `LeastTimeLeft`, the shortest time in milliseconds that was ever left on the counter. About 12,000 is right.

## Known limits

- Built for macOS 26.5 (25F71) only: Apple publishes no header for its class. A build compares ours with the Kernel Debug Kit, if the checks are there (README, "Not public yet").
- If only one of the four cores hangs, the driver may go on on another, and the hardware does not restart the board.
- `ResetStatus` in the registry is what the block says about the last restart. The Pi's firmware clears it before a kernel starts, so it is 0 as a rule.
- `wdt=-1` does not stop a watchdog that the firmware has left on. The log says at the start whether it was on.
- The registers are also those by which the Pi restarts. The driver writes two of them, and in those only the watchdog's own bits.

## Build and test

`Tools/build.sh Watchdog` builds the kext, `Tools/build.sh test Watchdog` runs the unit tests on the Mac. `WatchdogHardware.h` has the registers, without any kernel header; `BroadcomBCM2712Watchdog.cpp` is the kext; `IOWatchdog.hpp` declares Apple's class. `GuardCalls.h` is for other drivers.

## Sources

| What | From | Licence |
|---|---|---|
| Address | The Pi 5's device tree, as its firmware hands it to a kernel | Only facts, read as a description of the board |
| Registers, bits, ticks, the order of the two writes | FreeBSD's `bcm2835_wdog.c`, NetBSD's `bcm2835_pmwdog.c`, EDK2's `Bcm2836.h`. They are for older chips of this line; the BCM2712's block answers like them, but its counter runs some 5 percent slower: about 12.18 seconds were left after 4, with two versions of this driver | BSD, see [CREDITS](../CREDITS.md) |
| Apple's class | The binaries of the Kernel Debug Kit for macOS 26.5: `watchdog.kext`, and `AppleSMC.kext` for the names of three methods | Names, order and sizes only |
| What `watchdogd` and Apple's class do | Read in the programs of macOS 26.5, and seen | |
