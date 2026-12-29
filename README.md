# BroadcomBCM2712

macOS drivers (IOKit kernel extensions, C++) for what is in the BCM2712, the Raspberry Pi 5's processor.

**This is a first version.** These drivers run on Raspberry Pis every day, the PCI Express and NVMe drivers in these versions since 28 December 2026. New are the watchdog, which has been on two Pis since that day, and the script that makes a kernel collection: see their pages. **The video decoder is a preview:** this version of it has run on one Pi since 29 December 2026, builds before it on two. The project is not finished, and it was written for a few boards. Each driver's page says what works and what nobody has tried.

**Two dangers:**

1. **These drivers can lose data.** The NVMe driver writes to the drive that macOS runs from. Keep a copy of whatever you need. **Never put BroadcomBCM2712PCIe into a kernel collection without BroadcomBCM2712NVMe:** Apple's own NVMe driver would take the drive, and data on it can be damaged.
2. **A Pi may not start any more.** The kexts are part of the kernel collection, so an error in one comes again at every start, and macOS cannot take it out. Before each change keep the collection, the device tree and the boot arguments that worked last where another computer can write them, and try once that the Pi starts from them.

| Kext | What it drives | Document |
|---|---|---|
| `BroadcomBCM2712PCIe` | The external PCI Express lane, for an NVMe drive. Sets the controller up from any state | [BroadcomBCM2712PCIe](Documents/BroadcomBCM2712PCIe.md) |
| `BroadcomBCM2712NVMe` | The NVMe drive: Apple's own driver, with care for the processor's caches, which PCI Express does not see on this chip | [BroadcomBCM2712NVMe](Documents/BroadcomBCM2712NVMe.md) |
| `NVMeStubs` | Nothing: it stands in for five functions that Apple's NVMe family links to and the Pi's kernel does not have | [KernelCollection](Documents/KernelCollection.md) |
| `BroadcomBCM2712Watchdog` | The hardware watchdog, for Apple's own. **macOS does not stay up without it** | [BroadcomBCM2712Watchdog](Documents/BroadcomBCM2712Watchdog.md) |
| `BroadcomBCM2712GPIO` | The pins and power lines of the Wi-Fi and Bluetooth chip, for the drivers of both | [BroadcomBCM2712GPIO](Documents/BroadcomBCM2712GPIO.md) |
| `BroadcomBCM2712UART` | The serial port to the Bluetooth chip | [BroadcomBCM2712UART](Documents/BroadcomBCM2712UART.md) |
| `BroadcomBCM2712Mailbox` | Lets apps read the board's state from its firmware: temperature, throttling, clocks, voltages | [BroadcomBCM2712Mailbox](Documents/BroadcomBCM2712Mailbox.md) |
| `BroadcomBCM2712Clocks` | Shows the processor's clocks, and with a boot argument keeps it at its full one | [BroadcomBCM2712Clocks](Documents/BroadcomBCM2712Clocks.md) |
| `BroadcomBCM2712HEVC` | **Preview.** The hardware decoder for HEVC (H.265) films, for programs that decode through macOS's VideoToolbox. It has a helper process, `HEVCHelper` | [BroadcomBCM2712HEVC](Documents/BroadcomBCM2712HEVC.md) |
| `BroadcomBCM2712IOMMU` | **Preview.** The decoder's memory unit | [BroadcomBCM2712IOMMU](Documents/BroadcomBCM2712IOMMU.md) |

BroadcomBCM2712NVMe needs BroadcomBCM2712PCIe and NVMeStubs, and BroadcomBCM2712UART needs BroadcomBCM2712GPIO once it is opened. BroadcomBCM2712HEVC needs BroadcomBCM2712IOMMU, BroadcomBCM2712Watchdog and its helper. No kext links to another. BroadcomBCM2712NVMe takes every NVMe drive by its PCI class; each of the others matches on its node's `compatible`. What one needs from another it asks that one for.

"C1" and "D0" on the pages are versions (steppings) of the BCM2712. Both are in Raspberry Pi 5 boards; [BroadcomBCM2712GPIO](Documents/BroadcomBCM2712GPIO.md) says how to tell them apart. The pages say with which one something was tried.

**Not here:** the display and sound at the HDMI ports, the SD card, video decoding in hardware for anything but HEVC, and the green status light.

## Other drivers for the same board

| Project | For |
|---|---|
| [RP1](https://github.com/pitayaOS/RP1) | The Raspberry Pi 5's I/O chip: USB, Ethernet, the fan, the 40-pin header |
| [InfineonCYW43455](https://github.com/pitayaOS/InfineonCYW43455) | Wi-Fi and Bluetooth. Without it `BroadcomBCM2712GPIO` and `BroadcomBCM2712UART` have nothing to do |

## What you need

- A Raspberry Pi 5 that already starts macOS 26.5 (25F71). The PCI Express, NVMe and watchdog drivers are built on classes of Apple's as they are in this one version, the video decoder on messages of VideoToolbox, and they do not check it themselves: do not update macOS on the Pi.
- The [XNU kernel for the Raspberry Pi 5](https://github.com/pitayaOS/xnu), and with it a loader that starts it, and a [device tree](https://github.com/pitayaOS/DeviceTrees). **The loader is not public yet**, and without it nothing here can run on a Pi. What the drivers want from the kernel beyond Apple's own is on their pages. The kexts are built for arm64e, as Apple's are, and have instructions for pointer authentication that the Pi's processor lacks: that kernel replaces them.
- The kexts in that system's kernel collection, and in its device tree the nodes from `DeviceTree/`. The node `firmware`, for BroadcomBCM2712Mailbox and BroadcomBCM2712Clocks, is in `raspberrypi/bcm2712.dtsi` of [pitayaOS/DeviceTrees](https://github.com/pitayaOS/DeviceTrees).
- To build: a Mac with an Xcode that opens a `project.xcproj`; built here with Xcode 27.3 on macOS 27.2, which is also the oldest that the unit tests are set to. The kexts are set to 26.6 as the oldest; in a kernel collection macOS 26.5 takes them all the same, and that is how they run.

## Bringing them onto a Pi

`Tools/collection.sh` makes a kernel collection with these drivers, see [KernelCollection](Documents/KernelCollection.md). This is not yet a guide for a first installation: a whole macOS needs many more of Apple's kexts, and how the collection is handed over depends on your loader. The kexts' identifiers are `io.xcr.` and the kext's name. `BroadcomBCM2712Watchdog` belongs in from the first start on, together with Apple's `com.apple.driver.watchdog` ([why](Documents/BroadcomBCM2712Watchdog.md)). Then go one step at a time, with a start after each:

1. `BroadcomBCM2712Mailbox`, which only reads.
2. `BroadcomBCM2712Clocks`, first without its boot argument.
3. `BroadcomBCM2712GPIO`, with the right `pin-layout`, then `BroadcomBCM2712UART`.
4. `BroadcomBCM2712PCIe` **and** `BroadcomBCM2712NVMe` together, first with `look-only` in the node, on a macOS that starts from somewhere else; then without it, with a drive that holds nothing you need.
5. `BroadcomBCM2712IOMMU` **and** `BroadcomBCM2712HEVC` together, after their helper is installed. They do nothing without boot arguments, see [BroadcomBCM2712HEVC](Documents/BroadcomBCM2712HEVC.md).

## The log

Each line begins with the kext's name.

| Boot argument | What it does |
|---|---|
| `bcm2712-log=1` | More detail from some of the drivers, see their pages |
| `log-watchdog=1` | BroadcomBCM2712Watchdog prints only errors and the basic lines. `2` is the usual, `3` has more. `pilog=1` is the same for every driver that prints through `PiLog/`; here those are BroadcomBCM2712Watchdog, BroadcomBCM2712HEVC and BroadcomBCM2712IOMMU |
| `log-hevc=1`, `log-iommu=1` | The same for BroadcomBCM2712HEVC and BroadcomBCM2712IOMMU |
| `serial=0x13` | Apple's own: detail goes only to the system's log, not to the serial port |

## Layout

| Folder | What |
|---|---|
| `BroadcomBCM2712*/`, `NVMeStubs/` | One folder for each kext, with its `Info.plist` |
| `HEVCHelper/` | The video decoder's helper process, in Swift, and its launchd file |
| `PiLog/` | The header with which BroadcomBCM2712Watchdog, BroadcomBCM2712HEVC and BroadcomBCM2712IOMMU print to the log |
| `Tests/<driver>/` | Unit tests, which run on the Mac |
| `DeviceTree/` | The nodes for PCIe, GPIO, UART, the watchdog, the video decoder and its memory unit |
| `Tools/` | `build.sh`, `collection.sh`, checks that run during a build, the script that writes `IONVMeController.hpp`, and `HEVC/install.sh`, which installs the video decoder's helper on a Pi |
| `Documents/` | One page for each driver, and [KernelCollection](Documents/KernelCollection.md) |

## Build

Open `BroadcomBCM2712.xcodeproj`. The scheme All BCM2712 Drivers builds every kext and runs every unit test; each driver also has its own. From the shell:

```sh
Tools/build.sh                  # every kext and the helper, into build/xcode/Build/Products/Release
Tools/build.sh PCIe             # one driver: Clocks, GPIO, HEVC, IOMMU, Mailbox, NVMe, PCIe, UART or Watchdog
Tools/build.sh test             # every unit test; or of one driver: test PCIe
```

A good build ends with BUILD SUCCEEDED, a good test with TEST SUCCEEDED and 0 failures in each line. The whole output is in `build/`.

**Do not load these kexts on the Mac.** BroadcomBCM2712NVMe would take any NVMe drive on PCI Express there. The unit tests need no kext.

**Not public yet:** the repository `Shared`, which belongs beside this one. The checks of the last build phase need it; without it the kexts and the unit tests build all the same, with a warning in place of the checks: whether a kext has instructions that the Pi's processor lacks, and whether our classes still fit Apple's. The tests of the kexts in QEMU need it too, and are not here yet.

## Licence

Apache 2.0, see [LICENSE](LICENSE). [CREDITS](CREDITS.md) says whose work this builds on.

H.265, which BroadcomBCM2712HEVC decodes, is covered by patents of others. This licence gives no right to those.

Raspberry Pi is a trademark of Raspberry Pi Ltd. This project is not affiliated with or endorsed by Raspberry Pi Ltd.
