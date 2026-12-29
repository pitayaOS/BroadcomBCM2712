# BroadcomBCM2712PCIe

The external PCI Express lane of the Raspberry Pi 5 for macOS: an IOKit driver in C++. It sets up the BCM2712's controller and hands the lane to Apple's own IOPCIFamily, as a subclass of its `IOPCIHostBridge`. Its use is an NVMe drive on the Pi's PCIe connector.

For a drive you also need [BroadcomBCM2712NVMe](BroadcomBCM2712NVMe.md). **Never put this kext into a kernel collection without BroadcomBCM2712NVMe:** Apple's NVMe driver would then take the drive, and data on it can be damaged, because devices on this lane do not see the processors' caches.

## Three warnings

- **The window towards devices must lie outside of the kernel's memory.** `ranges` in the node gives it an address on the bus. If the same address is also memory that the kernel uses, a drive never reaches that memory: writes fail, and reads are lost without an error. This happened to us. The driver compares the two at every start and does not start if they meet.
- **Only the external lane.** RP1 is behind the next controller, and with it USB, Ethernet and the fan. The driver takes the address 0x10_0011_0000 and refuses every other one before it maps anything. The property `ecam` switches this check off. It is for simulators: never put it into a Pi's tree.
- **Generation 3 is off, and is best left off if you use Wi-Fi.** See "The link's speed".

## What works

| What | State |
|---|---|
| The whole set-up, whether the firmware has used the lane before or not | on a Pi, with a C1 and with a D0 chip |
| macOS runs from an NVMe drive, at generation 2 | on a Pi, C1 and D0, with three different drives |
| This version, 1.0.0d8, under load | on 28 December 2026 on two Pis, C1 and D0, an hour each, together with BroadcomBCM2712NVMe 1.0.0d14: 832 GB, no error |
| Generation 1 | on a Pi with a C1 chip |
| Generation 3, and changes between 3 and 2 while macOS runs | on a Pi with a C1 chip. Not tried with a D0 |
| A link that does not come up is tried again | only by unit tests. We know of no start on a Pi that needed it |
| Back to generation 2 after a failed start at 3 | only by unit tests |
| Back to generation 2 after too many errors | only in the simulator, with errors put in |
| A window over the kernel's memory is refused | by unit tests and in the simulator |
| MSI and MSI-X | not there. Devices use the lines INTA to INTD |
| Devices other than NVMe drives, PCIe switches | not tried |
| Plugging in and out while macOS runs, sleep of the system | not tried |

## What you need

- **macOS 26.5 (25F71), and only that.** Apple publishes no header for `IOPCIHostBridge`; ours fits this version. **The driver does not check the version:** with another one macOS may panic at the start.
- **A loader that gives XNU its usual boot arguments** (revision 2, version 2). The driver reads the place of the kernel's memory there, and in `/chosen/low-memory` if the loader has given the kernel a second piece below it (start and length, 64 bits each). Without a clear answer it does not start.
- **A kernel collection in which this kext can link to IOPCIFamily's `IOPCIHostBridge`.** Apple does not offer that class to other kexts, so `kmutil` does not link it by itself. [Tools/collection.sh](KernelCollection.md) makes such a collection, and the page says how.

## The node

It is `DeviceTree/pcie1.dtsi`. It belongs at the top of the device tree, not below `arm-io`: IOKit would apply `arm-io`'s `ranges` to every address behind the bridge. Numbers of 64 bits have their low half first.

| Property | Meaning |
|---|---|
| `compatible` | `brcm,bcm2712-pcie` |
| `registers` | The controller's address and size: 0x10_0011_0000, 0xa000 |
| `ranges` | The kind of address (0x2000000: 32 bits, not prefetchable), the address on the bus, the processors' address, the size. Here 64 MiB at 0x3c00_0000 on the bus, which processors reach at 0x18_0000_0000. **One range only:** the driver opens one window, and does not start if there are more |
| `interrupts` | INTA to INTD: INTID 251 to 254 (SPI 219 to 222) of the interrupt controller, the GIC; INTID = SPI + 32. Four cells each: the INTID, then `0x1 0x80 0x0` for a level |
| `interrupt-parent` | The GIC's `AAPL,phandle` in **your** tree; 2 is ours |
| `max-link-speed` | Optional: `<1>`, `<2>` or `<3>`. Without it, 2 |
| `look-only` | Optional: logs the controller's registers, writes nothing, does not start, **so there is no drive**: only for a macOS that starts from somewhere else. Good for a first try, with a serial console: if a read does not come back, the last line shows which |
| `identify-only` | Optional: lets the drive out of reset, logs its IDs, puts it back into reset, does not start, so there is no drive. It does not set the controller up: it finds a drive only if the firmware has used the lane before |
| `knows-low-memory` | Not read by the driver. It is for a kernel that asks whether the driver knows `/chosen/low-memory` before it takes that memory; the key `KnowsLowMemory` in the kext's Info.plist says the same. [DeviceTrees](https://github.com/pitayaOS/DeviceTrees) sets it; without it nothing is lost but that piece of memory |
| `link-sleep` | Optional, read by BroadcomBCM2712NVMe: `<2>` lets the link sleep, see [there](BroadcomBCM2712NVMe.md) |
| `#address-cells`, `#size-cells` | 3 and 2, for `ranges` |
| `ecam` | For a simulator only, see the warnings. Never on a Pi |

**Check `ranges` against your loader.** Our kernel's memory begins at 0x4300_0000, and 0x3c00_0000 to 0x3fff_ffff is the firmware's own. The window must also be below 4 GiB on the bus, as a drive's registers go there.

## The link's speed

At generation 3 a Samsung 990 PRO reads about 930 MB/s in order, at generation 2 about 470. The default is still 2, because generation 3 disturbed Wi-Fi. On one Pi with a C1 chip Wi-Fi did not join at 3, and joined at the first try at 2. Under Linux the same board got no answer to pings over Wi-Fi at 3 and every answer at 2, so it is the hardware and not this driver. Another board, with a D0 chip, did not show it under Linux. Which boards do is not known. On the first board generation 2 disturbs the 2.4 GHz band, too; generation 1 helped under Linux, but was no full cure in macOS.

Once a second the driver counts the errors that the link corrects by itself. Above generation 2, errors in 6 of the last 60 looks bring it back to 2 until the next start, without a reset of the drive. If the link breaks down altogether, the drive is lost until the next start.

## How it works

The driver follows the order of EDK2 for the Pi 5. It puts the drive into reset, switches the PHY on and sets it for the 54 MHz clock, and sets the bus's limits. Then it opens two windows: devices reach the first 64 GiB of memory at its own addresses, and processors reach devices through `ranges`. After that the drive leaves reset, and the link has about 0.3 seconds. Nearly every register is read back, and one that keeps another value ends the try. There are three tries at generation 2, after one at 3 if that is allowed. Before the last one the PHY is switched off and on. If all fail, the drive stays in reset and the driver does not start.

From there on all is Apple's: IOPCIFamily finds the devices and gives them addresses. The driver answers its questions about configuration space and about interrupt lines.

| File, in `BroadcomBCM2712PCIe/` | What |
|---|---|
| `BroadcomBCM2712PCIe.cpp` | The IOKit driver: node, start, configuration space, interrupts, registry |
| `Controller.hpp` | The controller's registers: set-up, link, windows. No kernel dependencies |
| `ConfigSpace.hpp` | Where a device's registers are, and its interrupt line. No kernel dependencies |
| `Link.hpp` | The link in use: its errors and its speed. No kernel dependencies |
| `IOPCIHostBridge.hpp` | The declaration of Apple's class |

## What to look at

A good start has the line `link up, generation 2 of 2 allowed, 1 lanes`. If there is none, the log says why. The boot argument `bcm2712-log=1` logs every step. `ioreg -rd1 -c BroadcomBCM2712PCIe` shows `Link` (speed, lanes, failed tries, errors by kind and end) and `Watch`, the raw status words. For measurements an administrator's program can set the property `Link Speed`, from 1 to what the node allows.

```sh
Tools/build.sh PCIe             # the kext
Tools/build.sh test PCIe        # 42 unit tests, on a Mac
```

Our tests in the simulator (QEMU) are not public yet. Its PCIe host is another one, so they show nothing of `Controller.hpp`.

## Sources

| What | From | Licence |
|---|---|---|
| The controller's registers, and the order of its start | EDK2 for the Raspberry Pi 5, [worproject/edk2-platforms](https://github.com/worproject/edk2-platforms/tree/8e1779b538bcc1e6dc68d7df625394f933651d7a/Silicon/Broadcom/Bcm27xx): `Bcm2712Pcie.h`, `Bcm2712PciHostBridge.c`, `PciSegmentLib.c` | BSD-2-Clause-Patent |
| The link's registers, its errors, training it again | *PCI Express Base Specification* | - |
| How Apple's bridge classes work together | Apple's IOPCIFamily-726.0.5, read; nothing copied | APSL |
| Names, order and size of `IOPCIHostBridge` | The binaries of Apple's Kernel Debug Kit for 26.5 | - |
| Interrupt numbers; which register takes the speed | Read on Pis | - |
