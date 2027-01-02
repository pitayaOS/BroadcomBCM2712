# BroadcomBCM2712PCIe

The external PCI Express lane of the Raspberry Pi 5 for macOS: an IOKit driver in C++. It sets up the BCM2712's controller and hands the lane to Apple's own IOPCIFamily, as a subclass of its `IOPCIHostBridge`. Its use is an NVMe drive on the Pi's PCIe connector.

For a drive you also need [BroadcomBCM2712NVMe](BroadcomBCM2712NVMe.md). **Never put this kext into a kernel collection without BroadcomBCM2712NVMe:** Apple's NVMe driver would then take the drive, and data on it can be damaged, because devices on this lane do not see the processors' caches.

## Three warnings

- **The window towards devices must lie outside of the kernel's memory.** `ranges` in the node gives it an address on the bus. If the same address is also memory that the kernel uses, a drive never reaches that memory: writes fail, and reads are lost without an error. The driver compares the two at every start and does not start if they meet.
- **Only the external lane.** RP1 is behind the next controller, and with it USB, Ethernet and the fan. The driver takes the address 0x10_0011_0000 and refuses every other one before it maps anything. The property `ecam` switches this check off. It is for simulators: never put it into a Pi's tree.
- **Generation 3 is off, and is best left off if you use Wi-Fi.** See "The link's speed".

## What works

| What | State |
|---|---|
| The whole set-up, whether the firmware has used the lane before or not | Works with a C1 and with a D0 chip |
| macOS runs from an NVMe drive, at generation 2 | Works with a C1 and with a D0 chip |
| Generation 1 | Works with a C1 chip. With a D0 chip experimental |
| Generation 3, and changes between 3 and 2 while macOS runs | Works with a C1 chip, but can disturb Wi-Fi. With a D0 chip experimental |
| A link that does not come up is tried again | Experimental |
| Back to generation 2 after a failed start at 3 | Experimental |
| Back to generation 2 after too many errors | Experimental |
| A window over the kernel's memory is refused | Experimental: check `ranges` yourself, too |
| MSI and MSI-X | Not supported. Devices use the lines INTA to INTD |
| Devices other than NVMe drives, PCIe switches | Not supported yet |
| Sleep of the system: the link's errors are not counted in it | Works, with a kernel that sleeps |
| Plugging in and out while macOS runs | Not supported yet |

## What you need

- **macOS 26.5 (25F71), 26.7.5 (25G450) or, experimental, 27.3.1 (26C91), and no other.** Apple publishes no header for `IOPCIHostBridge`; the one here fits these versions, and one kext serves them all. **The driver does not check the version:** with another one macOS may panic at the start.
- **A loader that gives XNU its usual boot arguments** (revision 2, version 2). The driver reads the place of the kernel's memory there, and in `/chosen/low-memory` if the loader has given the kernel a second piece below it (start and length, 64 bits each). Without a clear answer it does not start.
- **A kernel collection in which this kext can link to IOPCIFamily's `IOPCIHostBridge`.** Apple does not offer that class to other kexts, so `kmutil` does not link it by itself. [Tools/collection.sh](KernelCollection.md) makes such a collection, and the page says how.

## The node

It is `DeviceTree/pcie1.dtsi`. The tree in [DeviceTrees](https://github.com/pitayaOS/DeviceTrees) has it already: add it only to a tree that has none, never twice. It belongs at the top of the device tree, not below `arm-io`: IOKit would apply `arm-io`'s `ranges` to every address behind the bridge. Numbers of 64 bits have their low half first.

| Property | Meaning |
|---|---|
| `compatible` | `brcm,bcm2712-pcie` |
| `registers` | The controller's address and size: 0x10_0011_0000, 0xa000 |
| `ranges` | The kind of address (0x2000000: 32 bits, not prefetchable), the address on the bus, the processors' address, the size. Here 64 MiB at 0x3c00_0000 on the bus, which processors reach at 0x18_0000_0000. **One range only:** the driver opens one window, and does not start if there are more |
| `interrupts` | INTA to INTD: INTID 251 to 254 (SPI 219 to 222) of the interrupt controller, the GIC; INTID = SPI + 32. Four cells each: the INTID, then `0x1 0x80 0x0` for a level |
| `interrupt-parent` | The GIC's `AAPL,phandle` in **your** tree; in DeviceTrees it is 2 |
| `max-link-speed` | Optional: `<1>`, `<2>` or `<3>`. Without it, 2 |
| `look-only` | Optional: logs the controller's registers, writes nothing, does not start, **so there is no drive**: only for a macOS that starts from another disk, so not with planckBoot. Good for a first try, with a serial console: if a read does not come back, the last line shows which |
| `identify-only` | Optional: lets the drive out of reset, logs its IDs, puts it back into reset, does not start, so there is no drive. It does not set the controller up: it finds a drive only if the firmware has used the lane before |
| `knows-low-memory` | Not read by the driver. It is for a kernel that asks whether the driver knows `/chosen/low-memory` before it takes that memory; the key `KnowsLowMemory` in the kext's Info.plist says the same. [DeviceTrees](https://github.com/pitayaOS/DeviceTrees) sets it; without it nothing is lost but that piece of memory |
| `link-sleep` | Optional, read by BroadcomBCM2712NVMe: `<2>` lets the link sleep, see [there](BroadcomBCM2712NVMe.md) |
| `#address-cells`, `#size-cells` | 3 and 2, for `ranges` |
| `ecam` | For a simulator only, see the warnings. Never on a Pi |

**Check `ranges` against your loader.** With [planckBoot](https://github.com/pitayaOS/planckBoot) the kernel's memory begins at 0x4300_0000, and 0x3c00_0000 to 0x3fff_ffff is the firmware's own, so the window here fits. With another loader check it. The window must also be below 4 GiB on the bus, as a drive's registers go there.

## The link's speed

At generation 3 a Samsung 990 PRO reads about 930 MB/s in order, at generation 2 about 470. The default is 2, because generation 3 can disturb Wi-Fi so much that the Pi does not join a network. Linux has the same on such a board, so it is the hardware and not this driver. Which boards are affected is not known: a board with a C1 chip can be, and one with a D0 chip need not be. On an affected board generation 2 disturbs the 2.4 GHz band, too. Generation 1 can help, but in macOS it is no full cure.

Once a second the driver counts the errors that the link corrects by itself. Above generation 2, errors in 6 of the last 60 looks bring it back to 2 until the next start, without a reset of the drive. While the computer sleeps nobody looks: from before the first driver goes to sleep until the last one is awake, since the drive must not be asked anything right after it is put to sleep or woken. The count of the last looks begins anew after it. If the link breaks down altogether, the drive is lost until the next start.

## How it works

The driver follows the order of EDK2 for the Pi 5. It puts the drive into reset, switches the PHY on and sets it for the 54 MHz clock, and sets the bus's limits. Then it opens two windows: devices reach the first 64 GiB of memory at its own addresses, and processors reach devices through `ranges`. After that the drive leaves reset, and the link has about 0.3 seconds. Nearly every register is read back, and one that keeps another value ends the try. There are three tries at generation 2, after one at 3 if that is allowed. Before the last one the PHY is switched off and on. If all fail, the drive stays in reset and the driver does not start.

From there on all is Apple's: IOPCIFamily finds the devices and gives them addresses. The driver answers its questions about configuration space and about interrupt lines.

| File, in `BroadcomBCM2712PCIe/` | What |
|---|---|
| `BroadcomBCM2712PCIe.cpp` | The IOKit driver: node, start, configuration space, interrupts, registry |
| `Controller.hpp` | The controller's registers: set-up, link, windows. No kernel dependencies |
| `ConfigSpace.hpp` | Where a device's registers are, and its interrupt line. No kernel dependencies |
| `Link.hpp` | The link in use: its errors and its speed. No kernel dependencies |
| `Pause.hpp` | That nobody looks at the link while the computer sleeps. No kernel dependencies |
| `IOPCIHostBridge.hpp` | The declaration of Apple's class |

## What to look at

A good start has the line `link up, generation 2 of 2 allowed, 1 lanes`. If there is none, the log says why. No boot argument is needed; `bcm2712-log=1` is for the log and shows every step. `ioreg -rd1 -c BroadcomBCM2712PCIe` shows `Link` (speed, lanes, failed tries, errors by kind and end) and `Watch`, the raw status words. For measurements an administrator's program can set the property `Link Speed`, from 1 to what the node allows.

```sh
Tools/build.sh PCIe             # the kext
Tools/build.sh test PCIe        # the unit tests, on a Mac
```

## Sources

| What | From | Licence |
|---|---|---|
| The controller's registers, and the order of its start | EDK2 for the Raspberry Pi 5, [worproject/edk2-platforms](https://github.com/worproject/edk2-platforms/tree/8e1779b538bcc1e6dc68d7df625394f933651d7a/Silicon/Broadcom/Bcm27xx): `Bcm2712Pcie.h`, `Bcm2712PciHostBridge.c`, `PciSegmentLib.c` | BSD-2-Clause-Patent |
| The link's registers, its errors, training it again | *PCI Express Base Specification* | - |
| How Apple's bridge classes work together | Apple's IOPCIFamily-726.0.5, read; nothing copied | APSL |
| Names, order and size of `IOPCIHostBridge` | The binaries of Apple's Kernel Debug Kits for 26.5 and 27.3.1 | - |
| Interrupt numbers; which register takes the speed | Read on a Raspberry Pi 5 | - |
