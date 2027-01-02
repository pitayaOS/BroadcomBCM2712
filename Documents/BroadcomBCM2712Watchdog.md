# BroadcomBCM2712Watchdog

The Raspberry Pi 5's hardware watchdog for macOS: an IOKit driver in C++. macOS does not stay up without one. This one also guards other drivers' risky accesses to the hardware, and can restart the board when the kernel hangs.

**macOS needs this kext.** `watchdogd`, a program of macOS, looks for a watchdog at the start. If there is none it crashes in the first minute. The kernel holds it for indispensable: it writes down the program's memory, and when that is done, after some ten minutes, it panics on purpose: `watchdogd[<number>] exited`. With this kext in the collection that does not happen.

**No boot argument is needed. The driver then watches the kernel, and only the kernel:** if that hangs, the board restarts by itself about 16 seconds later. `watchdogd` finds the driver, hears that nothing is to be watched, and ends without an error, each time that macOS starts it. A slow macOS is never restarted for being slow. A part of macOS that hangs is not noticed.

**Why macOS itself is not watched:** when it is, some kernel collections panic on a healthy, idle system. A restart that nobody needs can cost data.

**With [planckBoot](https://github.com/pitayaOS/planckBoot) the watchdog is on in macOS itself, and off in Recovery and while an update installs itself:** only those two get `wdt=-1`. There a kernel that hangs stays as it is until you pull the plug. If your loader gives the argument to macOS, too, leave out both `wdt=-1` and `-wdt-no-iokit` to have the kernel watched, as [Using](Using.md#boot-arguments) says: the second alone has macOS watched, too, and a healthy system may panic. After a panic the kernel restarts the board by itself all the same.

The logic is Apple's: `watchdog.kext`, which comes into the kernel collection with this one. This kext adds the hardware.

## What it does

- Every 4 seconds it sets the hardware's counter back to its longest time, about 16 seconds. When the whole kernel hangs nobody does so, and the board restarts. **What was not saved is lost,** as when the plug is pulled.
- **While the whole machine sleeps, the kernel sets the counter back,** every 30 milliseconds. So a board that hangs in its sleep, on its last steps into it or on its first steps out of it restarts as well, after about 16 seconds. This needs a kernel that offers it to drivers. With a kernel that sleeps and does not offer it the watchdog is off in sleep, and the log says so before each. It is also off while a hibernation writes the memory to the disk.
- It takes the boot stage that `watchdogd` leaves once macOS is up. Without a place for it `watchdogd` crashes. On a Pi nobody reads it.

By the kernel's code a machine under full load, a slow restart and a panic with its report leave enough time. A standstill does not, see "Known limits". A single driver that does not come to rest before a sleep, or does not wake after it, is no standstill, and the watchdog does not notice it. By its code the kernel ends that itself, with a panic after 35 seconds, or later if the driver has asked for more time, and the board restarts.

**A boot argument has macOS watched, too, for tests:** see below. Then the driver first asks Apple's class, every 4 seconds, whether `watchdogd` still checks in. If it has not for 90 seconds, that class panics. Before the first time it waits for 10 minutes, and during a shutdown longer, too. And `watchdogd` watches macOS itself, among others WindowServer, configd and logd. One that does not answer in time is ended, and if that does not help the kernel panics, on a Pi as on a Mac. **With some kernel collections this happens on an idle system, some 7 to 16 minutes after the start.** Why with some and not with others is not known; a slow machine probably makes it more likely. Without the argument it cannot happen.

## The guard, for other drivers

A read of hardware that never answers stops the processor core for ever, and no code can end that. So another kext can arm the watchdog around such an access: `callPlatformFunction("bcm2712-guard", ...)` on this service, with a time of up to 15 seconds, and once more with 0 to take it back. While somebody has it nobody sets the counter back, this driver neither. If the access hangs the board restarts. Once it is taken back the watchdog goes on as before. It works while the watchdog is off, too: then it runs only for these moments. [GuardCalls.h](../BroadcomBCM2712Watchdog/GuardCalls.h) is the whole contract: take a copy.

Root can try it on a Pi: with the property `GuardTest`, a number of milliseconds, the guard is armed and not taken back. **The board then restarts, as if the plug were pulled.**

## Boot arguments

None is needed. These are for tests, for switching off, and for the log:

| Argument | What for | What it does |
|---|---|---|
| `-wdt-no-iokit`, without `wdt=-1` | Tests | macOS is watched, too. `watchdogd` does not mind how long the drivers take at the start |
| `wdt=` and a number other than -1 | Tests | The number says what is watched, as Apple's class reads it: macOS only with 8 in it, the kernel always. `wdt=0` does not switch the watchdog off, `wdt=-1` does. With macOS watched it may also panic if the drivers have not come to rest after 60 seconds: "Timeout waiting for IOKit to quiesce in 60s" |
| `wdt=-1` | Switching off | The watchdog is off, whatever else is there. The kernel reads it, too, and switches off some of its own time limits; no driver can do that |
| `log-watchdog` | The log | `2` is the usual. `1` leaves out two lines: how the hardware was found at the start, and, after a sleep, how often the kernel set the counter back |

The first three are Apple's own. `wdt=-1` and `-wdt-no-iokit` together leave the watchdog off. [planckBoot](https://github.com/pitayaOS/planckBoot) gives both to Recovery and to the stage that installs an update, and neither to macOS itself.

- **To read a panic, use a serial line.** The kernel restarts the board by itself once its report is written, also while the watchdog is off.
- **A kernel that a debug probe halts is a hang, too,** and so is one that Apple's `debug=` tells to wait for a debugger after a panic, or to write a long core dump. For such work there is `wdt=-1`.

## What works

| What | State |
|---|---|
| macOS without a boot argument, so with only the kernel watched | Experimental |
| macOS watched, too, C1 chip | Works with `-wdt-no-iokit` |
| macOS watched, too, D0 chip | Experimental |
| macOS with `wdt=-1`, D0 chip | Works |
| macOS with `wdt=-1`, C1 chip | Experimental |
| The whole kernel hangs, and the board restarts | Experimental. The hardware restarts a board with a C1 chip about 16 seconds after the counter was last set back |
| The machine sleeps, and the kernel sets the counter back | Works, with a kernel that offers it |
| The machine hangs in its sleep, and the board restarts | Works with a C1 chip and such a kernel. With a D0 chip experimental |
| Shutting down leaves the board off, though nobody stops the watchdog | Experimental |
| Another driver arms the guard and takes it back | Works with a D0 chip |
| The guard runs out, and the board restarts | Works with a C1 chip. With a D0 chip experimental |
| Several drivers want the guard at once, wrong calls | Experimental |
| `watchdogd` stops: the kernel panics about 90 seconds after its last check-in | Experimental |

## What you need

- A kernel collection with this kext and Apple's `com.apple.driver.watchdog`. `Tools/collection.sh` puts in both.
- The node `DeviceTree/wdt.dtsi` under `arm-io`. The tree in [DeviceTrees](https://github.com/pitayaOS/DeviceTrees) has it already: add it only to a tree that has none, never twice. `no-hardware` in it is for a simulator only.
- **No other driver for the same node.** Only one of the two starts, and it may be the other one. If the log has none of the lines below, look for that.

The log has `BCM2712 watchdog, started for the kernel only, as no boot argument asks for more`, or `BCM2712 watchdog, started, watches macOS too (boot-arg -wdt-no-iokit)`, or `BCM2712 watchdog, started, watches macOS too (boot-arg wdt)`, or `BCM2712 watchdog, started for the kernel only, as boot-arg wdt has no 8 in it (wdt=-1 is off)`, or `BCM2712 watchdog, not switched on (boot-arg wdt=-1)`. While it is on, `ioreg -rc BroadcomBCM2712Watchdog` has `LeastTimeLeft`, the shortest time in milliseconds that was ever left on the counter. About 12,000 is right. After a sleep of the whole machine there is also `SetBackInSleep`, how often the kernel set the counter back in the last one: about 33 times for each second.

## Known limits

- For macOS 26.5 (25F71), 26.7.5 (25G450) and 27.3.1 (26C91) only: Apple publishes no header for its class, and the driver does not check the version. With another one macOS may panic. On 27.3.1 it is experimental.
- After a standstill of the kernel's timers of more than 12 to 16 seconds the watchdog restarts the board, also if they would have gone on by themselves. One core that is held up for so long can be enough. One such standstill is known, of some 40 seconds under heavy work for the GPU, with the watchdog off; its cause is not known.
- If only one of the four cores hangs, the driver may go on on another, and the hardware does not restart the board.
- `ResetStatus` in the registry is what the block says about the last restart. The Pi's firmware clears it before a kernel starts, so it is 0 as a rule.
- What hangs before the driver starts is not watched.
- With a kernel that has no sleep of the whole machine none of what is said here about sleep happens: the driver sets the counter back as ever.
- The kernel has a limited number of places for drivers that it calls in sleep. This one takes its place at the start, and asks again before each sleep if there was none. Without one it is off in that sleep, and the log says so.
- Nobody gets the guard while the machine is on its last steps into a sleep: the answer is "try again". Who has it already keeps it, and has 15 seconds from the waking on.
- If the firmware has left the watchdog on, the driver stops it at the start, before its own begins, and the log says so. This is experimental.
- The registers are also those by which the Pi restarts. The driver writes two of them, and in those only the watchdog's own bits.

## Build and test

`Tools/build.sh Watchdog` builds the kext, `Tools/build.sh test Watchdog` runs the unit tests on the Mac. `WatchdogHardware.h` has the registers, without any kernel header; `BroadcomBCM2712Watchdog.cpp` is the kext; `WatchdogChoice.h` decides what is watched; `WatchdogSleep.h` is the watchdog over a sleep; `IOWatchdog.hpp` declares Apple's class. `GuardCalls.h` is for other drivers.

## Sources

| What | From | Licence |
|---|---|---|
| Address | The Pi 5's device tree, as its firmware hands it to a kernel | Only facts, read as a description of the board |
| Registers, bits, ticks, the order of the two writes | FreeBSD's `bcm2835_wdog.c`, NetBSD's `bcm2835_pmwdog.c`, EDK2's `Bcm2836.h`. They are for older chips of this line; the BCM2712's block answers like them, but its counter runs some 5 percent slower: about 12.18 seconds are left after 4 | BSD, see [CREDITS](../CREDITS.md) |
| Apple's class | The binaries of the Kernel Debug Kit for macOS 26.5: `watchdog.kext`, and `AppleSMC.kext` for the names of three methods | Names, order and sizes only |
| What `watchdogd` and Apple's class do | Read in the programs of macOS 26.5, and observed | |
