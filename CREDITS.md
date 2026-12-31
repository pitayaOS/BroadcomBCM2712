# Credits

What the drivers know about the hardware comes from the documents and sources below, and from measurements on Raspberry Pis. Facts were taken, in two cases an order of steps (EDK2 for PCI Express; FreeBSD and NetBSD for the watchdog) and in one a way to measure (FreeBSD). Each driver's page in `Documents/` says which fact is from where, under "Sources". The order for the video decoder, its memory unit, the display's ports and their sound is from our own recordings.

## Hardware

| Source | Licence | For |
|---|---|---|
| [EDK2's port to the Raspberry Pi 5](https://github.com/worproject/edk2-platforms/tree/8e1779b538bcc1e6dc68d7df625394f933651d7a/Silicon/Broadcom/Bcm27xx): `Bcm2712Pcie.h`, `Bcm2712PciHostBridge.c`, `Bcm2712PciSegmentLib/PciSegmentLib.c` | BSD-2-Clause-Patent, [below](#edk2) | The PCI Express controller: its registers, and the order in which it is set up |
| The same repository: `Platform/RaspberryPi/Include/IndustryStandard/RpiMbox.h` | BSD-2-Clause-Patent, Copyright (c) 2019-2020 Pete Batard; 2017-2020 Andrei Warkentin; 2016 Linaro Limited | The firmware's tag for the board's revision |
| [raspberrypi/utils](https://github.com/raspberrypi/utils): `pinctrl/gpiochip_bcm2712.c`, `vcgencmd` | BSD-3-Clause, Copyright (c) 2023, Raspberry Pi Ltd. | Functions, numbers and places of the pins; the firmware's tag for texts |
| [OpenBSD](https://www.openbsd.org): `bcmstbgpio.c`, `bcmstbpinctrl.c` | ISC, Copyright (c) 2025 Mark Kettenis | The GPIO block; places and numbers of functions, to compare |
| OpenBSD: `ns16550reg.h`; [FreeBSD](https://www.freebsd.org): `ns16550.h` | BSD-3-Clause, Copyright (c) 1991 The Regents of the University of California | The serial port's registers and bits |
| OpenBSD: `comreg.h` | BSD, Copyright (c) 1997 - 1998, Jason Downs; Copyright (c) 1991 The Regents of the University of California | The bit for automatic flow control |
| FreeBSD: `uart_dev_ns8250.c` | BSD-2-Clause, Copyright (c) 2003 Marcel Moolenaar | How a FIFO is measured in loopback; the byte that is read when none waits |
| FreeBSD: `bcm2835_wdog.c` | BSD-2-Clause, Copyright (c) 2012 Alexander Rybalko | The watchdog's registers and the order of its two writes |
| [NetBSD](https://www.netbsd.org): `bcm2835_pmwdog.c` | BSD-2-Clause, Copyright (c) 2012, 2016 The NetBSD Foundation, Inc. | The same |
| [EDK2](https://github.com/tianocore/edk2-platforms): `Bcm2836.h` | BSD-2-Clause-Patent, Copyright (c) 2019, ARM Limited; 2017, Andrei Warkentin; 2016, Linaro Limited | The same, to compare |
| Linux: the binding `brcm,bcm7271-uart.yaml` | GPL-2.0-only OR BSD-2-Clause, used under BSD-2-Clause | That this port is based on an 8250 |
| OpenBSD, `sys/dev/sdmmc`: `sdhcreg.h`, `sdhc.c`, `sdmmcreg.h`, `sdmmc_mem.c` | ISC, Copyright (c) 2006 Uwe Stuehler | The SD host's registers, the card's commands and answers |
| FreeBSD 14.2, `sys/dev/sdhci` and `sys/dev/mmc`: `sdhci.c`, `sdhci.h`, `mmc.c`, `mmcreg.h`, `mmc_subr.c`, `mmcsd.c` | BSD-2-Clause, Copyright (c) 2008 Alexander Motin; 2017 Marius Strobl; 2006 Bernd Walter; 2006 M. Warner Losh | The same; the modes at 1.8 V, and how the host is tuned to them |
| EDK2: `SdMmcPciHci.c`, `SdMmcPciHci.h`, `SdDevice.c`; `MmcIdentification.c`, `MmcBlockIo.c` | BSD-2-Clause-Patent, Copyright (c) 2015-2020, Intel Corporation; 2018-2019, NVIDIA Corporation; 2011-2020, ARM Limited | The same, to compare; that each block of the tuning has to be read |
| EDK2's port to the Raspberry Pi 5: `BrcmStbSdhciDxe.h`, `BrcmStbSdhciDxe.c`, `Bcm2712.h`, `Bcm2712GpioLib.c`, `Peripherals.c` | BSD-2-Clause-Patent, Copyright (c) 2023, Mario Bălănică | Where the SD host and the slot's pins are, and what is Broadcom's own there |
| Apple's IOStorageFamily and xnu, as published | APSL 2.0, read for facts | What macOS asks of a disk's driver, and in which order |
| The Raspberry Pi 5's device tree, as its firmware hands it to a kernel | read as a description of the board | Addresses, interrupts, clocks, pulls |
| Raspberry Pi: the [documentation of its computers](https://www.raspberrypi.com/documentation/computers/), the firmware's wiki, "Mailbox property interface" | documents | Clocks, throttling, the firmware's tags, the bootloader's settings |
| [HM](https://vcgit.hhi.fraunhofer.de/jvet/HM), the reference software of H.265: `ContextModel.cpp`, `TDecSbac.cpp`, `TDecCAVLC.cpp`, `ContextTables.h` | BSD-3-Clause, Copyright (c) 2010-2026, ITU/ISO/IEC | How the context variables start, and the 462 start values, to compare |
| The standard ITU-T H.265, version 9 of September 2023 | document | How a film's headers are read; the start values and scaling lists that the video decoder is given |
| Our own recordings of what Linux wrote to the video decoder, its memory unit, the display's registers and the firmware's mailbox on a Raspberry Pi 5, and what it read there | facts, seen from outside. Linux's drivers were not read | All else that is known of the decoder, its memory unit, the display and its sound, also the order of the accesses |
| VESA's EDID, DMT, DisplayID and E-DDC; CTA-861; HDMI 1.3a, 1.4b and 2.0; the I2C specification; ITU-R BT.709; IEC 61966-2-1 | documents | A monitor's modes and its data line; the packets to it, scrambling, colours; N and CTS for sound |
| [libdisplay-info](https://gitlab.freedesktop.org/emersion/libdisplay-info) and [edid-decode](https://git.linuxtv.org/v4l-utils.git) | MIT | How they read the timings of DisplayID |
| IEC 60958; Raspberry Pi's data sheet of the BCM2711, "DMA4" | documents | The frames of sound; the DMA channel that brings them to the port |
| The PCI Express Base Specification; the NVMe standard; Texas Instruments' data sheet of the TL16C750E | documents | The link and its errors; the drive's rest; CTS in loopback |

| File | Follows |
|---|---|
| `BroadcomBCM2712PCIe/Controller.hpp` | EDK2: registers, and the order of `PcieInitRc()` |
| `BroadcomBCM2712PCIe/ConfigSpace.hpp` | EDK2: how configuration space is reached |
| `BroadcomBCM2712GPIO/WirelessPins.hpp` | `pinctrl`; OpenBSD |
| `BroadcomBCM2712UART/UART.hpp` | OpenBSD, FreeBSD |
| `BroadcomBCM2712SDHCI/SDHost.hpp`, `SDTypes.hpp`, `SDDriver.cpp` | OpenBSD, FreeBSD, EDK2: registers, commands, limits. No file was followed as a whole |
| `BroadcomBCM2712Watchdog/WatchdogHardware.h` | FreeBSD, NetBSD, EDK2 |
| `BroadcomBCM2712Mailbox/Mailbox.hpp` | `vcgencmd`; EDK2 |
| `BroadcomBCM2712Mailbox/BootloaderFilter.hpp` | Raspberry Pi's documentation: the bootloader's keys and the filters in brackets |
| `BroadcomBCM2712Clocks/Clocks.hpp` | the firmware's wiki; `vcgencmd`; Raspberry Pi's documentation |
| `BroadcomBCM2712Display/PortWords.hpp`, `PortProgram.hpp`, `PictureList.hpp`, `PointerList.hpp` | our recordings; HDMI and CTA-861 for the packets |
| `BroadcomBCM2712Display/Monitor.hpp`, `DataLine.hpp` | VESA, CTA-861, HDMI; libdisplay-info and edid-decode for DisplayID; I2C, and `pinctrl` for the pins |
| `BroadcomBCM2712Sound/HdmiSound.hpp`, `Frames.hpp`, `SoundDMA.hpp`, `SoundPort.hpp` | HDMI and CTA-861; IEC 60958; the data sheet of the BCM2711; our recordings |
| `BroadcomBCM2712HEVC/List.hpp`, `Registers.hpp`, `Decoder.hpp`, `Strips.hpp` | our recordings; H.265; HM for the start of the context variables in `List.hpp` |
| `BroadcomBCM2712HEVC/RecordedValues.hpp` | H.265: 462 start values, in the order that our recordings show; our recordings: 3 values of a status, as they were, whose meaning is not known |
| `BroadcomBCM2712IOMMU/Block.hpp`, `DecoderLayout.hpp` | our recordings, and the memory unit's table as it lay in the memory of a Raspberry Pi 5 |
| `BroadcomBCM2712IOMMU/RecordedValues.hpp` | our recordings: 9 values written and 3 read, as they were, whose meaning is not known |
| `BroadcomBCM2712IOMMU/Clock.hpp` | our recordings; the firmware's wiki |
| `HEVCHelper/Parser/` | H.265 |

## macOS

Apple publishes no headers for some classes that these drivers build on. Their names, the order of their methods and their sizes were read in the binaries of Apple's Kernel Debug Kits for macOS 26.5 (25F71) and 27.3.1 (26C91) and written down as declarations. Nothing of Apple's code is here.

| File | Classes | From |
|---|---|---|
| `BroadcomBCM2712NVMe/IONVMeController-26.hpp`, `IONVMeController-27.hpp` | IONVMeFamily's controller, in macOS 26 and in macOS 27 | the binaries of the Kernel Debug Kits for 26.5 and 27.3.1, by `Tools/NVMe/apple-classes.py` |
| `BroadcomBCM2712NVMe/AppleNVMeBuffer.hpp`, `AppleNVMeRequest.hpp` | IONVMeFamily's memory and commands: only what we use | the same binaries |
| `BroadcomBCM2712PCIe/IOPCIHostBridge.hpp` | IOPCIFamily's host bridge | the Kernel Debug Kit's binary; how the family works was read in Apple's published [IOPCIFamily](https://github.com/apple-oss-distributions/IOPCIFamily) (APSL) |
| `BroadcomBCM2712Watchdog/IOWatchdog.hpp` | the class in watchdog.kext | the Kernel Debug Kit's binary; the names of three methods from AppleSMC.kext's |
| `BroadcomBCM2712Display/macOS26/IOMobileFramebuffer.hpp`, `BroadcomBCM2712Display/macOS27/IOMobileFramebuffer.hpp` | the framebuffer class of IOMobileGraphicsFamily, and what it does with ours | the binaries of the Kernel Debug Kits for 26.5 and 27.3.1, by `Tools/Display/apple-classes.py` |
| `BroadcomBCM2712Display/ApplePlaces.hpp`, `AppleSurface.hpp`, `BroadcomBCM2712Display/macOS26/Places.hpp`, `ReportPlaces.hpp`, `SwapPlaces.hpp`, `BroadcomBCM2712Display/macOS27/Places.hpp`, `ReportPlaces.hpp`, `SwapPlaces.hpp` | fields in the objects of that class and of IOSurface, and IOSurface's methods: only what we use | the binaries of both and of AppleParavirtGPUIOGPUFamily |
| `NVMeStubs/NVMeStubs.c` | the names of five functions that IONVMeFamily links to | the Kernel Debug Kit's binary |
| `BroadcomBCM2712HEVC/Surface.hpp` | IOSurface in the kernel: only what we call | the Kernel Debug Kit's binary |
| `BroadcomBCM2712HEVC/Messages.h`, `Atoms.hpp`, `Video.hpp` | the messages between VideoToolbox and the host of a guest's video decoders, and the names of the two classes that it looks for | the programs of macOS 26.5, read and watched |

Both `apple-classes.py` need `../Shared`, which is not public. `Tools/hfs-root.py` follows Apple's Technical Note TN1150. How the kernel treats caches, timers and calls was read in Apple's published [XNU](https://github.com/apple-oss-distributions/xnu) (APSL), and the mark that keeps a partition from being mounted was seen in the binary of `diskarbitrationd`. Nothing was copied.

The standard's reference decoder [HM](https://vcgit.hhi.fraunhofer.de/jvet/HM) and [FFmpeg](https://ffmpeg.org) serve as programs, to check what the video decoder and its helper make of a film. FFmpeg with [x265](https://www.x265.org) also encoded the decoder's first picture, `HEVCHelper/FirstPicture.swift`, which is our own drawing, and HM says what has to come out of it. No code of any of them is here.

## EDK2

```
Copyright (c) 2024, Mario Bălănică <mariobalanica02@gmail.com>
Copyright (c) 2019, Jeremy Linton
Copyright (c) 2017, Linaro, Ltd. All rights reserved.
Copyright (c) 2007 - 2012, Intel Corporation. All rights reserved.
SPDX-License-Identifier: BSD-2-Clause-Patent

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

Subject to the terms and conditions of this license, each copyright holder
and contributor hereby grants to those receiving rights under this license
a perpetual, worldwide, non-exclusive, no-charge, royalty-free, irrevocable
(except for failure to satisfy the conditions of this license) patent
license to make, have made, use, offer to sell, sell, import, and otherwise
transfer this software, where such license applies only to those patent
claims, already acquired or hereafter acquired, licensable by such copyright
holder or contributor that are necessarily infringed by:

(a) their Contribution(s) (the licensed copyrights of copyright holders and
    non-copyrightable additions of contributors, in source or binary form)
    alone; or

(b) combination of their Contribution(s) with the work of authorship to
    which such Contribution(s) was added by such copyright holder or
    contributor, if, at the time the Contribution is added, such addition
    causes such combination to be necessarily infringed. The patent license
    shall not apply to any other combinations which include the
    Contribution.

Except as expressly stated above, no rights or licenses from any copyright
holder or contributor is granted under this license, whether expressly, by
implication, estoppel or otherwise.

DISCLAIMER

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDERS OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

## Recorded numbers

`BroadcomBCM2712Display/RecordedPointer.hpp`, `RecordedStrength.hpp` and `BroadcomBCM2712Sound/RecordedSound.hpp` hold numbers that are in no public document that we know. They come from recordings of our own Raspberry Pi 5 while its ordinary Linux was at work: of its registers, and for three of the values for sound of its memory. No source of Linux's was read for them. They stand in files of their own, so that they can be taken out; each file says what the driver does without it.

## Trademarks

Raspberry Pi is a trademark of Raspberry Pi Ltd. Broadcom is a trademark of Broadcom Inc. macOS and Mac are trademarks of Apple Inc. This project is not affiliated with or endorsed by any of them.
