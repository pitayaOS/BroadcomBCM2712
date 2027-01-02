# BroadcomBCM2712SDHCI

The SD card slot of the Raspberry Pi 5 for macOS: an IOKit driver in C++. A macOS that runs from an NVMe drive reads and writes the card in the slot.

**This is a preview.** Read "What does not work today" before you rely on it, and keep a copy of what matters to you.

## What works

- **Cards as on any Mac.** The card shows as an external disk. macOS formats it, reads it and writes to it, and it can be ejected in the Finder.
- **A write counts as done only when the card says that it has stored it.** If anything about a write is unclear, the driver reads it back and compares it with what macOS gave.
- **Cards that come and go.** A card that is put in while macOS runs shows by itself, and one that was ejected can be put in again. **This is experimental:** if a card does not show, it does after a restart. Eject a card before you take it out.
- **Cards that fail.** A card that is slow is waited for. One that stops taking writes stays readable. One that no longer answers, or that is pulled out, is given up after some seconds, and every request ends with an error.
- **The Pi sleeps with a card in the slot.** A card that stays in is the same disk after the wake, and a program that was using it goes on. **This works for reading, on a D0, with a kernel that sleeps. With a card that macOS may write to, and on a C0 or C1, it is experimental.** A card that was out of the slot during the sleep counts as pulled out, also if it is the same one and is back: it may have been changed elsewhere. It shows as a new disk, and what macOS had not written yet is missing. So eject a card before you take it out of a Pi that sleeps.

## What does not work today

- **Writing on a board with a C0 or C1 chip.** The driver only reads there, whatever the node says. [BroadcomBCM2712GPIO](BroadcomBCM2712GPIO.md) says how to tell the chips apart.
- **macOS on a card.** Installing it there and starting from it are not supported yet.
- **Cards of 2 GB and less** are not supported.
- **The card's fastest modes, SDR50 and SDR104,** are off.

## How fast it is

| Chip | Mode | Reading in order |
|---|---|---|
| D0 | DDR50: 1.8 V, 50 MHz, two bits a clock on each line | 43 MiB a second |
| C0, C1 | High speed: 3.3 V, 50 MHz | 22 MiB a second |

These are speeds of the driver itself. With files, on a D0 with a fast card, macOS reads some 40 MiB a second and writes 20 to 30; with many small files, and with other cards, less. If the faster mode does not work with a card, the driver takes a slower one by itself.

## What you need

- **The kext in the kernel collection.** `Tools/collection.sh` leaves it out unless you name it: `--kext build/xcode/Build/Products/Release/BroadcomBCM2712SDHCI.kext`, see [KernelCollection](KernelCollection.md).
- **The node in the device tree,** `DeviceTree/sdhci.dtsi`, under `arm-io`, with `cards` as you want it, see below.
- **The chip's step in the device tree:** `pin-layout` in the node `gpio`, see [BroadcomBCM2712GPIO](BroadcomBCM2712GPIO.md). Without it the driver treats every chip as a C0 or C1.

No boot argument is needed.

## Which card is written to

**The node's property `cards` decides, and without it no card is ever written to:**

| `cards` | Which card shows | Which is written to |
|---|---|---|
| Missing, or any other text | Every card | None. For macOS it is write-protected |
| `"all"` | Every card | Every card, on a D0. None on a C0 or C1 |

**With `"all"`, on a D0, macOS can change and erase every card in the slot, also one that the Pi is started from, with a boot loader or a Linux on it.** That one shows as an internal disk, so it is easily taken for the Pi's own drive.

- macOS does not change a Linux partition by itself. But it cannot read one, and may ask what to do: **choose Ignore, not Initialize,** which would erase the card.
- Such a card also has a small FAT partition, from which the Pi starts. macOS shows it and may put hidden files on it, as every Mac does.

`modes` in the node chooses other speeds than the driver does: 4 bytes, one bit for each mode, `<0x3>` for 3.3 V only. The boot argument `sd-modes=<n>` does the same, for tests.

## What the log says

`/usr/bin/log show --last boot --style compact --predicate 'eventMessage BEGINSWITH "BroadcomBCM2712SDHCI"'`, for an administrator and without `sudo`. After a good start:

- `found: ...`: in which state the slot was before the driver touched it.
- `modes 0x0b, ...`: which modes it tries, and why.
- `<name> <revision>, <n> MiB, <mode> at <n> MHz, not the card that the Pi was started from, writable`
- `nothing is written to any card: ...`: on a C0 or C1.
- `1Ch after the first read of several blocks: ..., which is the card's answer to the host's CMD12`: the host keeps the card's answers as the driver needs them. If it does not, no write counts, on purpose.

| Line | What it means |
|---|---|
| `no disk: ...` | What stands behind it is the reason. `no card` is an empty slot |
| `given up: ...` | A mode did not work, at which step, and what the host said then. The driver takes a slower one |
| `the card is ejected: all is stored, and it can be taken out` | As it says |
| `the slot: the host says ..., its switch says ...` | A card has come or gone, as the slot's two witnesses see it. One of them is enough |
| `the card was taken out while nothing was read or written` | It was not ejected before. Whatever macOS had not written yet is missing |
| `read of ...`, `write of ...` | A request ended with an error. A few that a later try made good are not told |
| `the card was silent for ... ms and is back` | It answered again within ten seconds. Nothing is lost |
| `too many failures on the lines in ...` | The driver goes to a slower mode with this card until it is put in again, or macOS starts anew |
| `the card takes no more writes. It can still be read` | It is worn out, or broken. Copy what is on it |
| `the card is GONE: ...` | It was pulled out amid reading or writing, or answers no more. It is not used any more until it is put in again |

`Wakes` and `Same Card After Wake` in the registry count how often the Pi woke with a card, and how often that card had never been out. A wake at which all is well has no line in the log.

The card's number is in the registry, as with every drive, and in no line of the log.

## When the power goes

What macOS was told is stored lies on the card. What macOS was writing at that moment may be missing, and its file system is made for that. **What the card itself does to older data when its power goes amid a write, no driver can promise.** Eject the card before you take it out, and end macOS properly before you take the power away.

## What it does to security

A card is read by the kernel, as every disk is. Nothing on it is encrypted by this driver. A card can be taken out and read elsewhere by anybody who has it.

## Build and test

`Tools/build.sh SDHCI` builds the kext, `Tools/build.sh test SDHCI` runs the tests on the Mac.

| File | What |
|---|---|
| `SDHost.hpp`, `SDTypes.hpp` | The host and the card, without anything of the kernel's: finding a card, its modes, reading and writing, and what is done when something fails. A boot loader can use them as they are |
| `BroadcomBCM2712SDHCI.cpp`, `.hpp` | The disk for macOS: its requests, one thread, the end of the system |
| `SDDriver.cpp`, `.hpp` | The host's registers, the slot's pins, the memory for its DMA |
| `Tools/SDHCI/test/` | The tests with a model of host and card (`sd-card-host/tests/run.sh old`, `fast`, `driver`) and with a stand-in for the kernel (`sd-card/tests/run.sh address`, `thread`) |
| `Tools/SDHCI/card-use.sh` | For a Pi: uses the card as a person does, in ExFAT and APFS, and says at each step whether it was right. **It erases the card** |
| `Tools/SDHCI/card-read.pl`, `card-write.pl` | For a real card: read it in two systems and compare; write a pattern to a range and check it. The second destroys what is in the range |

## Sources

**No driver of Linux's or U-Boot's was read, nor the SD Association's specifications.** What the card and the host want is from the drivers of OpenBSD and FreeBSD and from EDK2, with the license of each; what is the Pi's own from EDK2 for the Raspberry Pi 5, the Pi's device tree, and what was measured on a Pi. No code of theirs is here. [CREDITS](../CREDITS.md) names the files and their licences.
