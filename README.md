# BroadcomBCM2712

macOS drivers for the BCM2712, the processor of the Raspberry Pi 5. They are IOKit kernel extensions in C++.

| Kext | What it does |
|---|---|
| [`BroadcomBCM2712PCIe`](Documents/BroadcomBCM2712PCIe.md) | The PCI Express lane for an NVMe drive |
| [`BroadcomBCM2712NVMe`](Documents/BroadcomBCM2712NVMe.md), with `NVMeStubs` | The NVMe drive |
| [`BroadcomBCM2712Display`](Documents/BroadcomBCM2712Display.md) | The two HDMI ports |
| [`BroadcomBCM2712Sound`](Documents/BroadcomBCM2712Sound.md) | Sound over HDMI, and an output that plays nothing where there is none |
| [`BroadcomBCM2712HEVC`](Documents/BroadcomBCM2712HEVC.md), with [`BroadcomBCM2712IOMMU`](Documents/BroadcomBCM2712IOMMU.md) | The hardware decoder for HEVC (H.265) films. A preview |
| [`BroadcomBCM2712Watchdog`](Documents/BroadcomBCM2712Watchdog.md) | The hardware watchdog, which macOS needs |
| [`BroadcomBCM2712SDHCI`](Documents/BroadcomBCM2712SDHCI.md) | The SD card slot, for cards beside a macOS on an NVMe drive. A preview |
| [`BroadcomBCM2712GPIO`](Documents/BroadcomBCM2712GPIO.md) | The pins and power lines of the Wi-Fi and Bluetooth chip, and the power button in sleep |
| [`BroadcomBCM2712UART`](Documents/BroadcomBCM2712UART.md) | The serial port to the Bluetooth chip |
| [`BroadcomBCM2712Mailbox`](Documents/BroadcomBCM2712Mailbox.md) | Temperature, throttling, clocks, voltages and the bootloader's settings, for apps |
| [`BroadcomBCM2712Clocks`](Documents/BroadcomBCM2712Clocks.md) | The processor at its full clock |

Each driver's page says what it needs, how to set it up, and what does not work.

## What you need

- a Raspberry Pi 5 with macOS 26.7.5 (25G450), 26.5 (25F71) or, experimental, 27.3.1 (26C91). **Other versions can panic or lose data,** and so can one of these with the kexts of another: do not update macOS on the Pi by itself. [Using](Documents/Using.md#macos-27) says what is known of 27.3.1
- [planckBoot](https://github.com/pitayaOS/planckBoot), which starts macOS, with the NVMe drive and the flash chip that it asks for, [XNU for the Raspberry Pi 5](https://github.com/pitayaOS/xnu) and its [device trees](https://github.com/pitayaOS/DeviceTrees)
- a working fan or cooler on the Pi: `BroadcomBCM2712Clocks` keeps the processor at its full clock, by itself. Without one, leave that kext out. **In macOS only the kexts `RP1` and `RP1Fan` of [RP1](https://github.com/pitayaOS/RP1) turn the Pi's fan:** put both in
- to build: a Mac with Xcode 27.3, and Apple's Kernel Debug Kit of the macOS on the Pi

Drivers for the rest of the board: [RP1](https://github.com/pitayaOS/RP1) (USB, Ethernet), [BroadcomV3D71](https://github.com/pitayaOS/BroadcomV3D71) (graphics), [InfineonCYW43455](https://github.com/pitayaOS/InfineonCYW43455) (Wi-Fi, Bluetooth).

Nothing of Apple's is in this repository.

## Building and installing

```
Tools/build.sh
```

makes every kext for macOS 26.5 and 26.7.5, in `build/xcode/Build/Products/Release`; `MACOS=27 Tools/build.sh` those for 27.3.1, in `build/xcode-27/Build/Products/Release`. They go into the Pi's kernel collection. [pitayaOS-Installer](https://github.com/pitayaOS/pitayaOS-Installer), an app, does all of it for you for macOS 26.7.5, from the sources to a macOS on the Pi. By hand, [`Tools/collection.sh`](Documents/KernelCollection.md) makes a collection: with `--macos` for a whole macOS. [Using](Documents/Using.md) has the order in which to add the drivers, and the tests. **No boot arguments are needed.**

**Keep a copy of your data and of a kernel collection that works.** The NVMe driver writes to the drive that macOS runs from, and a Pi with a faulty collection does not start. **Never use `BroadcomBCM2712PCIe` without `BroadcomBCM2712NVMe`:** Apple's own driver would take the drive, and data on it can be damaged. Do not load the kexts on a Mac.

## Security

The kexts run in the kernel with all its rights. They are not signed by Apple, so a Pi that uses them runs with several of macOS's protections switched off. [Using](Documents/Using.md#security) says which.

## Licence

Apache-2.0, see [LICENSE](LICENSE), [NOTICE](NOTICE) and [CREDITS.md](CREDITS.md). H.265 is covered by patents of others; this licence gives no right to those. This project is not affiliated with or endorsed by Apple Inc., Broadcom Inc. or Raspberry Pi Ltd. macOS, Mac and Xcode are trademarks of Apple Inc. Raspberry Pi is a trademark of Raspberry Pi Ltd.
