# BroadcomBCM2712IOMMU

The memory unit (IOMMU) of the Raspberry Pi 5's hardware video decoder for macOS: an IOKit driver in C++. The decoder uses addresses of its own, and this block translates each into a place in memory. Linux sets the block up when it starts. Under macOS nobody does, so this kext does it.

It exists for [BroadcomBCM2712HEVC](BroadcomBCM2712HEVC.md). By itself it is of no use. **Like that driver it is a preview.** What it offers other kexts is small: an address for the decoder for these pages of memory, and to take it back.

**It touches the decoder's block only,** at 0x10_0000_5100. The chip has two more of the kind, the display's at 0x5200 and the cameras' at 0x5280. The driver refuses a node with any other place than its own.

## What works, and how it was tried

The version's number is still 1.0.0d1, though this build is newer than the others of that number: it works with any watchdog driver that has the guard. It has run on one Pi since 29 December 2026, together with [BroadcomBCM2712HEVC](BroadcomBCM2712HEVC.md) 1.0.0d2.

| What | How it was tried |
|---|---|
| The block takes our start, and answers as it did under Linux | On two Pis, both with a D0 chip, with earlier builds |
| The decoder reaches its memory through our table | On both: all films on BroadcomBCM2712HEVC's page were decoded through it |
| Nothing is written outside of what was mapped, as far as the driver can see | On both. With the last build before this one after 42 films, 17,906 right pictures and 25 killed helpers: 0 words. Also 0 after 17 damaged films with an earlier one |
| Every access is as Linux made it | On a Mac: 314 recordings, 314,376 accesses to the block, all the same |
| Mapping and taking back at random, wrong calls, no address left, a block that answers late or never | On a Mac and in the simulator (QEMU), on a block that was invented for it |
| This build | On a Pi with a D0 chip: 132 films, 15 damaged ones and 17,892 more pictures, and 0 words written outside. In the simulator: 112 recorded films |
| A C1 or C0 chip | Not tried. The driver goes on only if the block's first two answers are those that we recorded, on a D0. If another chip answers otherwise the block is not used, and films are macOS's |
| Sleep | Not tried. The driver does nothing for it |

## What you need

- The node `DeviceTree/iommu.dtsi` under `arm-io`. The tree in [pitayaOS/DeviceTrees](https://github.com/pitayaOS/DeviceTrees) has it already: add it only to a tree that has none, never twice. For a simulator add `no-hardware`.
- [`BroadcomBCM2712Watchdog`](BroadcomBCM2712Watchdog.md) in the same collection: without its guard no register is touched. It works with `wdt=-1`, too.
- The kernel's function `bcm2712-firmware` with the tags of the decoder's clock, see [BroadcomBCM2712HEVC](BroadcomBCM2712HEVC.md), "What you need".
- The boot argument `iommu=decoder`.

| Boot argument | What it does |
|---|---|
| `iommu=decoder` | **Has to be set.** Starts the block. Without it the kext does nothing |
| `iommu=map` | For a simulator: all that comes before the first access to a register, and no access |
| `log-iommu=<n>` | 1 only errors and basic lines, 2 more detail, the usual. `pilog=<n>` is the same for every driver that prints through `PiLog/` |

## What the log and the registry say

A good start says `the decoder's block: started, device addresses from 0x...`. Other lines:

| Line | What it means |
|---|---|
| `the decoder's clock is not known to be on: ...` | The kernel's function is missing, or does not let the clock's tags through |
| `no guard: the block is left alone` | The watchdog's driver has no guard, or did not give it |
| `the decoder's block: not started` | No memory for the table, or the block did not answer as in the recordings |
| `A DEVICE WROTE OUTSIDE OF ITS MEMORY: ...` | See the next table. Please report it |

`ioreg -rc BroadcomBCM2712IOMMUDriver -d 1 -w 0` has:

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

**For another kext:** `callPlatformFunction()` with `BroadcomBCM2712IOMMUMap` and `BroadcomBCM2712IOMMUUnmap` on this service. [BroadcomBCM2712IOMMU.hpp](../BroadcomBCM2712IOMMU/BroadcomBCM2712IOMMU.hpp) is the whole contract. No kext has to link against this one.

## Known limits

- A second start of the block without switching the Pi off or restarting it was never tried. Nothing here needs one.
- What most of the values of the start mean we do not know, see below. They were the same at both recorded starts, on one board with one kernel.
- Which bits of the table the block needs is not known, only which ones Linux writes.

## Build and test

`Tools/build.sh IOMMU` builds the kext, `Tools/build.sh test IOMMU` runs the unit tests on the Mac. `Block.hpp` is the core, without any kernel header; `BroadcomBCM2712IOMMU.cpp` is the kext. `DecoderLayout.hpp` has the table's form. `Clock.hpp` and `Power.hpp`, the clock and the guard, are for BroadcomBCM2712HEVC as well.

## Sources

| What | From |
|---|---|
| The accesses, their order, and the answers | **Our recordings** of what Linux wrote to the block and read from it on a Raspberry Pi 5. Linux's driver was not read. There is no code of others here |
| 9 values that the start writes, and 3 that it reads, in `RecordedValues.hpp` | The same recordings, taken over as they were. Nobody has explained to us what they mean. In two of them the table's place is added |
| The table's form | Read in the memory of a Raspberry Pi 5 under Linux |
| Place and size of the registers | The Pi 5's device tree, as its firmware hands it to a kernel, read as a description of the board |
| The clock | The recordings, and the wiki of Raspberry Pi's firmware |
| The kernel's calls | Apple's published headers |

See [CREDITS](../CREDITS.md).
