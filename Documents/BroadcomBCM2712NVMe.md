# BroadcomBCM2712NVMe

An NVMe drive on the Raspberry Pi 5 for macOS: an IOKit driver in C++. It is a subclass of `IONVMeController`, Apple's own driver for any NVMe drive, which does nearly all of the work. Apple's code is used where it is, in IONVMeFamily, and not copied.

**Why Apple's driver alone is not enough:** it counts on it that a drive sees the processors' caches. On the Pi 5's PCI Express lane it does not, so data can be damaged without an error. This driver adds the care for the memory, and a few smaller things.

It needs [BroadcomBCM2712PCIe](BroadcomBCM2712PCIe.md). Read the warnings there first.

**If this kext is missing from the kernel collection, Apple's driver takes the drive, and data can be damaged.** So never put BroadcomBCM2712PCIe into a collection without this one, and look after the first start whether `BroadcomBCM2712NVMe` is there (`ioreg -rc BroadcomBCM2712NVMe`). `Tools/collection.sh` refuses a collection without this kext. If this driver is there but refuses the drive, a second class of it, `BroadcomBCM2712NVMeRefused`, holds the drive, so that IOKit does not offer it to Apple's `GenericNVMeSSD`. The disk is then missing, and the log says "THE DRIVE AT ... IS NOT USED"; the lines before say why.

**There is no write lock.** macOS writes to what it mounts. Do not try this with a drive whose data you have nowhere else.

## What works

| What | State |
|---|---|
| Reading and writing, macOS runs from the drive | Works on a Pi 5 with a C1 or a D0 chip. Known to work: Samsung 990 PRO, Samsung 970 EVO Plus, Sandisk Optimus GX 7100M |
| The drive counts as an internal one | Works with a D0 chip. With a C1 chip experimental |
| The FAT partition with the Pi's start files, if its name is `FIRMWARE`, is not mounted by itself | Works with a D0 chip. With a C1 chip experimental |
| The driver sets how deeply an idle drive sleeps ("The drive's rest", below) | Works with a D0 chip and the Sandisk drive. With others experimental |
| Commands that end with an error, a drive that stops answering | Experimental |
| The disk is kept if the drive has answered late ("The last look", below) | Experimental |
| The link sleeps when idle | Experimental, and off by default. No gain is known |
| Sleep of the system ("A sleep of the computer", below) | Works, with a kernel that sleeps |
| The computer restarts if it loses macOS's own drive in a sleep | Experimental |
| Pulling the drive out, updates of the drive's firmware | Not supported yet |

## What you need

- **macOS 26.5 (25F71), 26.7.5 (25G450) or, experimental, 27.3.1 (26C91), and no other.** Apple publishes no headers for these classes. The ones here fit these versions, and the driver also uses a few places inside Apple's objects. 27.3.1 needs a kext of its own: `MACOS=27 Tools/build.sh NVMe` builds it. On 27.3.1 a dump to the drive after a panic, and hibernation, are not tried. **It does not check the version:** with another one macOS may panic, or data may be damaged. Do not update macOS on the Pi with this kext in its collection.
- **The node of BroadcomBCM2712PCIe.** This driver has none of its own: it takes every NVMe drive (PCI class 01 08 02), before Apple's `GenericNVMeSSD`.
- **A kernel collection with IONVMeFamily and `NVMeStubs`.** [Tools/collection.sh](KernelCollection.md) makes one. IONVMeFamily links to five functions of Apple's own kernel: `nvme_ppl_get_desc`, `pmap_iommu_alloc_contiguous_pages`, `pmap_iommu_init`, `pmap_iommu_ioctl` and `pmap_iommu_map`. Only its drivers for the SSDs in Apple's chips call them. [pitayaOS/xnu](https://github.com/pitayaOS/xnu) does not have them; the small kext `NVMeStubs` stands in for them ([what that means](KernelCollection.md#nvmestubs)).

## Boot arguments

None is needed. These are for switching something off, for tests, and for the log:

| Argument | What for | What it does |
|---|---|---|
| `bcm2712-nvme-external=1` | Switching off | The drive counts as an external one, as with Apple's driver, and macOS mounts FIRMWARE by itself |
| `bcm2712-firmware-mounts=1` | Switching off | The FIRMWARE partition gets no mark: macOS mounts FIRMWARE by itself; the drive stays internal |
| `bcm2712-drive-rest=0` | Switching off; other numbers for tests | The drive rests as its maker wants it. Another number: the limit in microseconds, 5000 without the argument |
| `bcm2712-link-sleep=2` | Tests | The link may sleep (L1). `link-sleep = <2>;` in the PCIe node does the same; the argument goes first |
| `bcm2712-log=1` | The log | More lines in the log |

**On macOS 27 never give Apple's argument `nvme` the bit `0x8000`:** it allows a program to erase the whole drive for good, see [Using](Using.md#boot-arguments).

## How it works

**The memory.**

| Memory | What is done |
|---|---|
| Queues and lists of pages, which both sides use all the time | They are not cached |
| Data of a command | Cleaned from the caches before the drive gets the command. If the drive has written to it, flushed again before the caller hears of the end |

If the driver finds that Apple's code would use cached lists after all, it does not start. See the warning at the top for what comes then.

**The last look.** Apple's driver gives a command 25 seconds. If one is older, it takes no more answers, and 4 seconds later the disk is gone until the next start. It does not ask whether the drive has answered. After a standstill of some 40 seconds, for example when a debugger stops a core, a disk can be lost that way although the drive has answered. The cause of a standstill is not always known. So this driver first lets Apple's own handler take the answers that are there. If the command is among them, the disk stays. If not, it is given up as by Apple's driver alone, or up to 10 seconds later after a standstill of the machine. While the [watchdog](BroadcomBCM2712Watchdog.md) is on, it can restart the board some 16 seconds into such a standstill, before this look.

**An internal drive.** Apple's driver calls a drive on this lane external: macOS shows an orange icon and offers to eject it. This one says "Internal". macOS would then mount the FAT partition with the Pi's start files at every start, so a FAT partition with the name `FIRMWARE` on this drive gets a mark against that, if its type in the GPT is Microsoft Basic Data. As root, `diskutil mount` still mounts it (experimental). **If that partition has another name, the driver does not recognise it, and macOS mounts it at every start:** rename it to `FIRMWARE`.

**For macOS's installer** the drive is marked as the Mac's own storage (`EmbeddedDeviceTypeRoot` at its namespace), or the installer does not find the recovery container on it. `bcm2712-nvme-external=1` leaves the mark out. The installer also waits until the driver says how the drive is: `AppleNANDStatus` in the registry is `Ready` once the drive has come up, or `Error` with the reason in `AppleNANDFailureData`, which ends the installation. **Never start macOS with its root on the recovery partition itself** (type `52637672-7900-11AA-AA11-00306543ECAC`): with this mark the kernel panics. A recovery system runs from a disk in memory (`rd=md0`), and no `boot-uuid` may name that partition.

**A drive that is given up** may not touch memory any more. Apple's driver gives the memory of all open commands back, but does not stop the drive; one that goes on later would read and write memory that is somebody else's by then. So its right to do so is taken away first, at the drive, or at the port above it if the drive is silent. The log says `the drive is given up, and may not touch memory any more`. On a healthy Pi that line never comes. With `STILL TOUCH` or `IT COULD NOT BE KEPT OUT OF THE MEMORY` in it, restart at once. **This protection is experimental.**

**A sleep of the computer.** Apple's driver lets the last commands end, tells the drive that it is going to be shut down, and makes it ready anew at the wake. If it loses the drive on the way, it takes the disk away, and the sleep or the wake goes on. Without the disk that macOS runs from, the computer would then stand there until somebody pulls the plug. So for that disk, and only from the beginning of the sleep until the first read, write or flush that goes well after it, the driver takes the drive's right to touch memory away and **makes the kernel panic on purpose, so that the board restarts**. The panic says `the drive did not come back from sleep`, or `the drive stopped answering while the computer went to sleep`. A drive that is only slow does not cause it: a command has at least 25 seconds, the way into the shutdown 25, and getting ready as long as the drive itself says that it needs. After the wake the drive has 2 seconds to answer at all; the PCI Express standard gives it one.

Another drive, one that macOS does not run from, never restarts the computer: its disk is gone, as when it is lost while the computer is awake. That loss is not changed by this, for macOS's own disk neither. Which disk it is, the driver finds out at each sleep, from what is mounted at `/`.

**The drive's rest.** A drive can be given a table that says when it rests and how deeply. Apple's driver gives none, and some drives then rest too deeply. This driver makes a table out of the drive's own list of states, and uses only those that take at most 5 ms in and 5 ms back. With the Sandisk drive a read after 0.3 seconds of rest takes 0.4 ms in place of 78. The drive never stores the table. If commands take over a second with it, the maker's table comes back until the next start; what takes long around a sleep of the computer does not count. The drive is asked for its maker's table once, at the start, so a drive that keeps this driver's over a sleep causes no mix-up. An administrator's program can set the property `Drive Rest`, in microseconds; 0 is the maker's table. That, too, holds until the next start.

| File, in `BroadcomBCM2712NVMe/` | What |
|---|---|
| `BroadcomBCM2712NVMe.cpp` | The IOKit driver: the methods of Apple's class that it overrides, registry, log |
| `Care.hpp` | What to do to the memory, and when |
| `Rescue.hpp` | Whether the disk is given up because of an old command |
| `Rest.hpp`, `Sleep.hpp` | The drive's rest; the link's sleep |
| `PowerChange.hpp` | When the loss of the drive around a sleep of the computer ends in a restart |
| `Ages.hpp`, `Firmware.hpp` | How long commands take; which partition is FIRMWARE |
| `IONVMeController.hpp`, `AppleNVMe*.hpp` | Declarations of Apple's classes. The first chooses between `IONVMeController-26.hpp` and `IONVMeController-27.hpp`, which are generated: do not edit those two |

The files in the rows from `Care.hpp` to `Firmware.hpp` have no kernel dependencies, for the unit tests.

## What to look at

`ioreg -rd1 -c BroadcomBCM2712NVMe` shows these. The numbers are at most about 2 seconds old.

| Property | What |
|---|---|
| `Counts` | Commands with data begun (`Cleaned`) and ended. If a command's number is used twice, its data cannot be cared for: **macOS then panics on purpose**, so that nothing wrong is written (`command ... begins a second time`). `Wrong` counts ends with a number that cannot be. `At Risk`: data to be read shared a cache line with something else, and one of the two may be damaged. **Both must be 0. If not, stop using the drive, and compare your data with your copy.** `Rescues`: a disk that Apple's driver would have given up. `Late Beats`: the driver looks at its commands every 2 seconds, a beat; these found one over a second old |
| `Ages` | How many commands took how long, and the longest |
| `Drive's Rest` | The drive's states, its maker's table and the one in use |
| `Link Sleep` | Only if it was asked for |
| `macOS Runs From It` | Only once the computer has slept: whether the loss of this drive in a sleep restarts the computer |

The log has a line at the start and one for the drive's rest. After that it speaks only of what is wrong, for example a line with `beat:` while a command is under way for over a second.

```sh
Tools/build.sh NVMe             # the kext
Tools/build.sh test NVMe        # the unit tests, on a Mac
```

The unit tests run the care for the memory against a model of a cache. Real damage by caches shows only on a Pi.

## Known limits

- With the Samsung 970 EVO Plus, 150 to 180 reads of a start take about a second each under macOS. Under Linux the same drive has none over 8.3 ms. The cause is not known.
- An answer that comes after the last look is lost, and the disk with it.
- If macOS's own disk is lost while the computer is awake, the computer stays as it is, without its disk. Somebody has to restart it.
- Errors of the medium go to the caller. Apple's driver does not try again.

## Sources

| What | From | Licence |
|---|---|---|
| How Apple's driver works; names, order and sizes of its classes | IONVMeFamily in Apple's Kernel Debug Kits for 26.5 and 27.3.1, as seen in the binaries. The headers hold declarations only, see [CREDITS](../CREDITS.md) | - |
| How the kernel treats caches, copies, timers and sleep | Apple's XNU, read; nothing copied | APSL |
| Power states and the table for the drive's rest | The NVMe standard, and what the drives say of themselves | - |
| The link's sleep | The PCI Express standard; `IOPCIDevice::setASPMState` is Apple's public call | - |
| The mark against mounting (`autodiskmount`) | As seen in the binary of macOS's `diskarbitrationd` | - |
