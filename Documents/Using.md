# Using the drivers

## Before you begin

1. **These drivers can lose data.** Keep a copy of whatever you need. **Never put BroadcomBCM2712PCIe into a kernel collection without BroadcomBCM2712NVMe:** Apple's own NVMe driver would take the drive, and data on it can be damaged.
2. **A Pi may not start any more.** The kexts are part of the kernel collection, so an error in one comes again at every start, and macOS cannot take it out. Before each change keep the collection, the device tree and the boot arguments that work where another computer can write them, and make sure that the Pi starts from them.
3. **Use the macOS version that the driver is for.** Most of the drivers are built on classes of Apple's as they are in that version, and do not check it themselves. Do not let macOS on the Pi update itself: another version needs another kernel collection.

| macOS | Drivers |
|---|---|
| 26.5 (25F71) | all |
| 26.7.5 (25G450) | all |
| 27.3.1 (26C91) | Experimental, with kexts built for it, see [macOS 27](#macos-27) |
| any other | none |

"C1" and "D0" on the pages are versions of the BCM2712. Both are in Raspberry Pi 5 boards; [BroadcomBCM2712GPIO](BroadcomBCM2712GPIO.md) says how to tell them apart. **On a C1 chip sound over HDMI and ports of the display driver's own are not supported.**

## macOS 27

**macOS 27.3.1 (26C91) is experimental, with every driver here.** "Works" on the drivers' pages is said of 26.5 and 26.7.5; for 27.3.1 the table below holds. What is different:

- **`BroadcomBCM2712Display` and `BroadcomBCM2712NVMe` are built anew for it:** `MACOS=27 Tools/build.sh`. Apple's classes under them have other sizes there. A kext for 26 does not link in a collection for 27, nor the other way round, and `Tools/collection.sh` refuses it. All other kexts are the same for both.
- **The video decoder's helper is built anew for it, too,** by the same command. The one for macOS 26 cannot run there.
- **It needs a kernel that is made for macOS 27, and more kexts of other projects,** among them [PitayaSecrets](https://github.com/pitayaOS/PitayaSecrets) and [PitayaSMC](https://github.com/pitayaOS/PitayaSMC). The kernel for 26 does not do: look on the page of [xnu](https://github.com/pitayaOS/xnu) which macOS it is for. [distribution-pitayaOS](https://github.com/pitayaOS/distribution-pitayaOS) has a list for each macOS of all that belongs together, by its build. **As long as there is none for 26C91, not all that 27.3.1 needs is public.**

| What, on 27.3.1 | State |
|---|---|
| Installing it on an NVMe drive | Experimental, D0 chip only: it runs to the end, and the installed macOS starts |
| macOS runs from the NVMe drive, with `BroadcomBCM2712PCIe` | Experimental, D0 chip only |
| The picture at an HDMI port, 3840 x 2160 at 60 Hz | Experimental, D0 chip only |
| The watchdog | Experimental, D0 chip only. It needs no boot argument |
| The processor's clocks, the mailbox | Experimental, D0 chip only |
| Sound over HDMI | Experimental, D0 chip only: what comes out of the port is right in recordings, with macOS's volume and mute. It is not tried with speakers |
| Bluetooth's serial port and pins | Experimental, D0 chip only: the port runs at 3,000,000 baud, and a Bluetooth keyboard and mouse work |
| The video decoder, with the helper built for 27 | Experimental, D0 chip only: the helper runs, and the small picture that is built into it comes out right. QuickTime Player plays 3840 x 2160 at 30 pictures a second with it. Safari decodes films with the processor there, as macOS 27 lets it use such a decoder only in a virtual machine: smooth up to 2560 x 1440 at 30 pictures a second |
| The SD card slot | Experimental, D0 chip only: a card is read, also after the Pi has slept with it in the slot. Writing is not tried |
| Everything on a Pi with a C1 chip | Not tried |
| A kernel's dump to the drive after a panic, and hibernation | Not tried |
| Erasing a whole drive for good by Apple's Sanitize command | Off, and stays off, see [the argument `nvme`](#boot-arguments) |

## What needs what

| Kext | Needs |
|---|---|
| `BroadcomBCM2712NVMe` | `BroadcomBCM2712PCIe` and `NVMeStubs`, which stands in for five functions that Apple's NVMe family links to and the Pi's kernel does not have |
| `BroadcomBCM2712UART` | `BroadcomBCM2712GPIO` |
| `BroadcomBCM2712HEVC` | `BroadcomBCM2712IOMMU`, `BroadcomBCM2712Watchdog`, and its helper |
| `BroadcomBCM2712Sound` | for sound over HDMI: `BroadcomBCM2712Display` with its own ports, and `BroadcomBCM2712Watchdog` |
| `BroadcomBCM2712Display` | for monitors that come and go: `BroadcomBCM2712Watchdog` |
| every one of them | its node in the device tree, but for the NVMe driver and `NVMeStubs`. [DeviceTrees](https://github.com/pitayaOS/DeviceTrees) has the nodes of all drivers. `vram`, memory for the display's pictures, is switched on only in its `rpi5-macos.dts`, see [Display](BroadcomBCM2712Display.md#the-nodes). `DeviceTree/` here has most of them, for a tree of your own; `firmware`, for Mailbox, Clocks, Display and the video decoder, is only in `raspberrypi/bcm2712.dtsi` there. Look first, and add none twice |

What a driver wants from the kernel beyond Apple's own is on its page. The kexts are built for arm64e, as Apple's are, and have instructions for pointer authentication that the Pi's processor lacks: the [XNU for the Raspberry Pi 5](https://github.com/pitayaOS/xnu) replaces them.

## Adding them

[KernelCollection](KernelCollection.md) says how `Tools/collection.sh` makes the collection. `BroadcomBCM2712Watchdog` belongs in from the first start on, together with Apple's `com.apple.driver.watchdog`: macOS does not stay up without it. **[planckBoot](https://github.com/pitayaOS/planckBoot) starts macOS from an NVMe drive only.** So with it `BroadcomBCM2712PCIe` and `BroadcomBCM2712NVMe`, always both, belong in from the first start, too: begin with a drive that holds nothing you need.

**For a first installation put in `BroadcomBCM2712Display` and the kexts of [RP1](https://github.com/pitayaOS/RP1) at once, too,** all but `RP1Test`: Recovery needs a picture, a keyboard and a network. Plug the monitor into HDMI 0, the port beside the USB-C plug: a start with one at HDMI 1 alone is experimental.

With a macOS that runs go one step at a time. For each, make `macos.img` anew, copy it to the partition `FIRMWARE`, and start:

1. `BroadcomBCM2712Mailbox`, which by itself only reads.
2. `BroadcomBCM2712Clocks`. Have a working fan or cooler first: the full clocks are on by themselves. The Pi's fan turns only with `RP1` and `RP1Fan`.
3. `BroadcomBCM2712GPIO`, then `BroadcomBCM2712UART`. planckBoot puts the right `pin-layout` into the tree of DeviceTrees; in a tree of your own write `c0` or `d0`.
4. `BroadcomBCM2712Display`. It needs no boot argument. Keep a way to go back to the collection before without a screen. Then `BroadcomBCM2712Sound`. For a D0 chip macOS's tree has to have [`sound`](BroadcomBCM2712Sound.md#the-node) and, only with planckBoot, [`vram`](BroadcomBCM2712Display.md#the-nodes).
5. `BroadcomBCM2712IOMMU` and `BroadcomBCM2712HEVC` together, after their helper is installed. They need no boot argument: the decoder is touched only when macOS is up and the helper has come. [BroadcomBCM2712HEVC](BroadcomBCM2712HEVC.md) says how to look first.
6. `BroadcomBCM2712SDHCI`, if you want to use the SD card slot. **With `cards = "all"` in its node macOS can change and erase every card in the slot,** also one with a boot loader or a Linux; without it cards are only read. [BroadcomBCM2712SDHCI](BroadcomBCM2712SDHCI.md) says more.

## Boot arguments

**You need to type none.** What a driver can do on your board is on by itself. planckBoot gives some, and these concern the drivers here; the others are in its `pack.py`:

| Argument | What it does |
|---|---|
| `hevc=decoder`, `iommu=decoder` | Nothing that the drivers do not do by themselves, if the device tree names the chip, see [HEVC](BroadcomBCM2712HEVC.md) |
| `amfi_get_out_of_my_way=1`, `amfi_allow_any_signature=1` | macOS does not check programs' signatures, see "Security". The installed macOS does not get these two if `pack.py` is given a list of trusted programs, `--trust-cache=<file>` |
| `bcm2712-full-clocks=1` | Nothing that the driver does not do by itself, see [Clocks](BroadcomBCM2712Clocks.md) |
| `wdt=-1`, `-wdt-no-iokit`, only for Recovery and while an update installs itself | The watchdog is off there: a kernel that hangs stays as it is until you pull the plug. In macOS itself the board restarts by itself then. If your loader gives the two to macOS as well, leave out both `wdt=-1` and `-wdt-no-iokit`: the second alone has macOS watched, too, and a healthy system may panic. The first also switches off some of the kernel's own time limits, see [Watchdog](BroadcomBCM2712Watchdog.md) |
| `bcm2712-display-dark=0`, only for Recovery | The last picture stays when macOS switches the display off, see [Display](BroadcomBCM2712Display.md#boot-arguments) |

The arguments on the drivers' pages are for switching something off, for the log, or for tests. The ones that somebody may want:

| Argument | What for | What it does |
|---|---|---|
| `bcm2712-full-clocks=0` | Switching off | The processor's clocks stay as the firmware has them, see [Clocks](BroadcomBCM2712Clocks.md) |
| `bcm2712-display-modes=0` | Switching off | The firmware's picture stays, and the HDMI ports are left alone, see [Display](BroadcomBCM2712Display.md) |
| `hevc=off` | Switching off | The video decoder is left alone, see [HEVC](BroadcomBCM2712HEVC.md) |
| `bcm2712-nvme-external=1` | Switching off | The drive counts as an external one, see [NVMe](BroadcomBCM2712NVMe.md#boot-arguments) |
| `-wdt-no-iokit`, without `wdt=-1` | Tests | The watchdog watches not only the kernel but macOS, too, see [Watchdog](BroadcomBCM2712Watchdog.md#boot-arguments) |

**Never give Apple's own argument `nvme` a number with the bit `0x8000` in it.** In macOS 27 that allows programs with the right to it to erase the whole NVMe drive for good, with the drive's Sanitize command. Without the argument Apple's driver refuses, and these drivers leave it so.

planckBoot puts arguments into `macos.img` when `pack.py` makes it: `--add-macos="..."`, with the equals sign, adds some for macOS. To leave one of its own out or change it, edit `COMMON` or `STAGES` in `pack.py`, or for the two `amfi_` words use `--trust-cache`, and make `macos.img` anew. Keep the one that works.

## What does not work

- Sleep of the system.
- Films in other formats than HEVC in hardware, and the green status light: there is no driver for them here.
- macOS on an SD card. The card slot is for cards beside a macOS on an NVMe drive.
- What a single driver cannot do is on its page.

## The log

Each line begins with the kext's name. These boot arguments are for looking for a fault:

| Boot argument | What it does |
|---|---|
| `bcm2712-log=1` | More detail from some of the drivers, see their pages |
| `log-watchdog`, `log-hevc`, `log-iommu` | How much these three print: `1` errors and the basic lines, `2` more detail, the usual |
| `pilog` | The same for all that print through `PiLog/` |
| `serial=0x13` | Apple's own: detail goes only to the system's log, not to the serial port |

## Security

- **The kexts run in the kernel, with all its rights.** An error in one can hang or panic macOS, or damage data.
- **They are signed ad hoc, not with an Apple developer's certificate.** `Tools/collection.sh` makes the collection with `kmutil`'s checks of kexts and their approval switched off (`-z`). So it does not check who made a kext: put in only those that you have built yourself or trust.
- **A Pi that runs these drivers has less protection than a Mac.** planckBoot switches off macOS's check of program signatures, unless its `pack.py` is given a list of trusted programs (`--trust-cache`), and there is no secure boot. The trees in DeviceTrees switch System Integrity Protection off. See the pages of [planckBoot](https://github.com/pitayaOS/planckBoot/blob/main/Using.md#security) and [DeviceTrees](https://github.com/pitayaOS/DeviceTrees#security).
- `BroadcomBCM2712Mailbox` lets any program of any user read the board's state, but not one in the App Sandbox. It asks for no serial number and no MAC address. The only thing that it can change is the flag that the next start reads `tryboot.txt`, and that for root alone. The bootloader's settings can hold such things: of them it gives out only harmless keys with a number as they are, and `hidden` in place of the rest, see [Mailbox](BroadcomBCM2712Mailbox.md#the-bootloaders-settings). The whole text of them goes to root alone: do not pass on what a program that runs as root shows of it.
- `BroadcomBCM2712Display` puts the monitor's serial number into the I/O Registry, as Apple's drivers do. Look before you pass on the output of `ioreg`.
- `BroadcomBCM2712HEVC` lets every program reach more of the kernel than without it: [what it does to security](BroadcomBCM2712HEVC.md#what-it-does-to-security).

## Building

`BroadcomBCM2712.xcodeproj` has a scheme for each driver, and All BCM2712 Drivers for everything.

```
Tools/build.sh                  # every kext and the helper, for macOS 26.5 and 26.7.5
MACOS=27 Tools/build.sh         # the same for macOS 27.3.1, in build/xcode-27; MACOS=27 goes with each of the others, too
Tools/build.sh PCIe             # one: Clocks, Display, GPIO, HEVC, IOMMU, Mailbox, NVMe, PCIe, SDHCI, Sound, UART or Watchdog
Tools/build.sh test             # the unit tests, which run on the Mac and load no kext; or of one driver: test PCIe
```

The unit tests need macOS 27.2 or later. The build warns that there is no `../Shared`, which is not public. The kexts build without it, but two things are not checked then: whether a kext has instructions that the Pi's processor lacks, and whether the declarations of Apple's classes still fit. Both can end in a panic at the start. If you change the code or use another Xcode, keep a collection that works. The other warnings do no harm: `BUILD SUCCEEDED` is what counts.

**Do not load these kexts on a Mac.** BroadcomBCM2712NVMe would take any NVMe drive on PCI Express there.

| Folder | What |
|---|---|
| `BroadcomBCM2712*/`, `NVMeStubs/` | One folder for each kext |
| `HEVCHelper/` | The video decoder's helper process, in Swift |
| `PiLog/` | The header with which some of the drivers print to the log |
| `Tests/` | The unit tests |
| `DeviceTree/` | The nodes |
| `Tools/` | `build.sh`, `collection.sh`, `HEVC/install.sh` for the decoder's helper, `HEVC/trial.py`, which makes the decoder's first picture, and scripts that the build uses |
