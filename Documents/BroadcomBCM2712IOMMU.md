# BroadcomBCM2712IOMMU

The memory unit (IOMMU) of the Raspberry Pi 5's hardware video decoder for macOS: an IOKit driver in C++. The decoder uses addresses of its own, and this block translates each into a place in memory. Linux sets the block up when it starts. Under macOS nobody does, so this kext does it.

It exists for [BroadcomBCM2712HEVC](BroadcomBCM2712HEVC.md). By itself it is of no use. **Like that driver it is a preview.** What it offers other kexts is small: an address for the decoder for these pages of memory, and to take it back.

**It touches the decoder's block only,** at 0x10_0000_5100. The chip has two more of the kind, the display's at 0x5200 and the cameras' at 0x5280. The driver refuses a node with any other place than its own.

## What works

- The decoder reaches the memory of its films, and gets no other from the driver.
- The driver sees and counts what the decoder writes outside of it, as far as that is possible, see "How it works".
- It works on boards with a C1 or a D0 chip, with any watchdog driver that has the guard.

## What does not work today

- **A C0 chip** is not tried. The driver treats it like a C1. On every chip it goes on only if the block's first two answers are the known ones.
- **Sleep** is experimental: the Pi keeps its power, so the block keeps its tables, and the decoder goes on with them after the wake. Tried on a D0 with macOS 27.3.1. Hibernation is not supported, as the tables are lost there.
- **Whether the block stops an access** to an address that nobody mapped is not known.

## When the block is touched

**No boot argument is needed.** With its node in the device tree the driver works by itself. While macOS starts it reads the device tree, waits for the watchdog's guard, and touches no register. The block starts when BroadcomBCM2712HEVC asks for it, after macOS is up and that driver's helper has come. If nobody asks, the block is never touched.

## What it does to security

The decoder reads and writes memory by itself, beside the processor. This driver decides which: only pages that BroadcomBCM2712HEVC names, and only as long as a film needs them. No program can call it, only another kext. As it is not known whether the block stops other accesses, each free address leads to a page that belongs to nobody. A decoder that goes astray writes there, and the count `words written outside of any mapping` tells it.

## What you need

- The node `DeviceTree/iommu.dtsi` under `arm-io`. The tree in [pitayaOS/DeviceTrees](https://github.com/pitayaOS/DeviceTrees) has it already: add it only to a tree that has none, never twice. For a simulator add `no-hardware`.
- [`BroadcomBCM2712Watchdog`](BroadcomBCM2712Watchdog.md) in the same collection: without its guard no register is touched. It works with `wdt=-1`, too.
- The kernel's function `bcm2712-firmware` with the tags of the decoder's clock, see [BroadcomBCM2712HEVC](BroadcomBCM2712HEVC.md), "What you need".
- A Raspberry Pi 5, with a C1 or a D0 chip. The device tree has to say which one it is: `pin-layout` in the node `gpio` is `c0` for a C0 or C1 and `d0` for a D0, see [BroadcomBCM2712GPIO](BroadcomBCM2712GPIO.md).

No boot argument is needed. These are for switching the driver off, for tests and for the log:

| Boot argument | What it does |
|---|---|
| `iommu=off` | The driver does not start, and no film is decoded by the chip. `hevc=off` is enough to switch both drivers off |
| `iommu=decoder` | The driver works also if the device tree does not name the chip. For tests |
| `iommu=map` | For a simulator: all that comes before the first access to a register, and no access |
| `log-iommu=<n>` | 1 only errors and basic lines, 2 more detail, the usual, 3 also a short wait after each line of the block's start, so that the last one on the serial port names an access that never came back. `pilog=<n>` is the same for every driver that prints through `PiLog/` |

## What the log and the registry say

While macOS starts the driver says `waits for the watchdog's guard` and then `the decoder's block is not touched before the decoder's driver asks for it`. When the decoder begins it says `the decoder's block: started, device addresses from 0x...`. Other lines:

| Line | What it means |
|---|---|
| `the device tree does not say which step of the chip this is ...` | `pin-layout` in the node `gpio` is missing, or is neither `d0` nor `c0` |
| `the boot argument is none that is known: ...` | There is another word behind `iommu=` than those above |
| `the decoder's clock is not known to be on: ...` | The kernel's function is missing, or does not let the clock's tags through |
| `no guard: the block is left alone` | The watchdog's driver has no guard, or did not give it |
| `the decoder's block: not started` | No memory for the table, or the block did not answer as in the recordings |
| `A DEVICE WROTE OUTSIDE OF ITS MEMORY: ...` | See the next table. Please report it |

`ioreg -rc BroadcomBCM2712IOMMUDriver -d 1 -w 0` has these. The first three are there once the block has started:

| Property | What |
|---|---|
| `words written outside of any mapping` | **Has to be 0.** If it is not, the decoder has written where nobody gave it memory. Do not go on with hardware decoding then |
| `words in the page that the start names` | Should be 0. What that page is for we do not know, so the driver keeps it free and looks at it |
| `looks and stores that the kernel did not make` | Has to be 0, or the two above say nothing |
| `pages mapped since the start` | Of 4 KiB |
| `of these in the low memory`, `pages of low memory that the tree names` | How much was used of the memory that a loader can name in `/chosen/low-memory`. 0 without that |

## How it works

**The table** has two levels, with entries of 4 bytes. An upper entry stands for 4 MiB and names a page of 1,024 lower ones, and each of those names a page of 4 KiB. 0 means "nothing". This form was read under Linux, in the memory of a Pi.

These are our own decisions, not Linux's:

- **A free address leads to a page of the driver's own, not to nothing.** We do not know whether the block stops an access to an address without an entry. So a decoder that goes astray writes into that page and not into somebody's memory, and the driver sees and counts it. It does not see what the decoder reads, nor what it writes into another mapping.
- That page answers for addresses of up to 36 bits. What the block does with longer ones we do not know.
- 16 KiB stay free above each mapping, so that a write past its end is seen as well.
- All of the table is one piece of memory, made at the start. Mapping never needs more, and so cannot fail half way.
- 768 MiB of addresses can be handed out. Linux was seen to use addresses in all of them, with at most 273 MiB mapped at once. Whether the block serves more we do not know.
- A block that does not give the expected answer in 64 reads is not used again, and what is mapped stays mapped until the next start of macOS. In the recordings the first read was always right.

**For another kext:** `callPlatformFunction()` on this service, with `BroadcomBCM2712IOMMUBegin` once, which starts the block, and then with `BroadcomBCM2712IOMMUMap` and `BroadcomBCM2712IOMMUUnmap`. [BroadcomBCM2712IOMMU.hpp](../BroadcomBCM2712IOMMU/BroadcomBCM2712IOMMU.hpp) is the whole contract. No kext has to link against this one.

## Known limits

- The block is started once for each start of macOS. If that fails it is not tried again before the next. Whether it bears a second start without a restart of the Pi is not known, and nothing here needs one.
- What most of the values of the start mean is not known, see below.
- Which bits of the table the block needs is not known, only which ones Linux writes.

## Build and test

`Tools/build.sh IOMMU` builds the kext, `Tools/build.sh test IOMMU` runs the unit tests on the Mac. `Block.hpp` is the core, without any kernel header; `BroadcomBCM2712IOMMU.cpp` is the kext. `DecoderLayout.hpp` has the table's form. `Choice.hpp` finds out which chip this is, and whether a boot argument is set. `Clock.hpp` and `Power.hpp`, the clock and the guard, are for BroadcomBCM2712HEVC as well, as `Choice.hpp` is.

## Sources

| What | From |
|---|---|
| The accesses, their order, and the answers | **Our recordings** of what Linux wrote to the block and read from it on a Raspberry Pi 5. Linux's driver was not read. There is no code of others here |
| 9 values that the start writes, and 3 that it reads, in `RecordedValues.hpp` | The same recordings, taken over as they were. What they mean is not known. In two of them the table's place is added |
| The table's form | Read in the memory of a Raspberry Pi 5 under Linux |
| Place and size of the registers | The Pi 5's device tree, as its firmware hands it to a kernel, read as a description of the board |
| The clock | The recordings, and the wiki of Raspberry Pi's firmware |
| The kernel's calls | Apple's published headers |

See [CREDITS](../CREDITS.md).
