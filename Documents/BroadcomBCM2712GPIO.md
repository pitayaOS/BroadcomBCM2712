# BroadcomBCM2712GPIO

The pins between the BCM2712 and the Raspberry Pi 5's Wi-Fi and Bluetooth chip, for macOS: GPIO 24 to 35 of the processor, with the chip's two power lines. An IOKit driver in C++.

It does nothing by itself. Two other drivers call it: [InfineonCYW43455](https://github.com/pitayaOS/InfineonCYW43455), a project of its own, for Wi-Fi and Bluetooth, and [BroadcomBCM2712UART](BroadcomBCM2712UART.md) for the serial port to the Bluetooth half. If you use neither, you do not need it.

**Why a driver of its own:** the pins of Wi-Fi and of Bluetooth are bits of the same registers. Two drivers that each read, change and write them could undo each other's work. So one driver owns them, with a lock.

The 40 pins of the board's header are not here: they belong to RP1, the Pi's I/O chip.

## What works

| What | How it was tried |
|---|---|
| Wi-Fi's pins and power line, C1 chip | On a Pi: two starts, joined its network in both, once for more than two hours. Little was sent, so a heavy load is not tried with this version |
| Wi-Fi's pins, D0 chip | Unit tests. Read on a Pi with a D0 chip, under Linux, the registers held the values of the table below. This driver has not set them there yet |
| Bluetooth's pins and power line, C1 and D0 chip | On a Pi, both: the chip starts and runs at 3,000,000 baud, and macOS has Bluetooth on. No device was connected with this version |
| All twelve pins, from every state to every state: no other bit changes, no wrong level on the way | Unit tests, against a model of the registers |
| Every call and every error, four threads at once | In the simulator (QEMU). Those tests are not public yet |
| No node, or a wrong name in `pin-layout` | In the simulator: there is no service, and the caller's wait ends at its time limit |
| C0 chip | Not tried. The driver treats it as a C1 |
| Sleep | Not there: the driver has no power management |

## What you need

- A kernel collection with this kext, and with the drivers that call it.
- The node `DeviceTree/gpio.dtsi`, under `arm-io`.
- **The right `pin-layout` in that node:** `c0` for a C0 or C1 chip, `d0` for a D0. The loader has to put in what fits the board. The driver cannot check it, and with the wrong one it changes the functions and pulls of other pins of the board. The Pi's own device tree says which it is: the pin controller at 0x7d504100 has the `compatible` `brcm,bcm2712d0-pinctrl` on a D0, and `brcm,bcm2712-pinctrl` or `brcm,bcm2712c0-pinctrl` on the others. The file here has a `?`, with which the driver does not start.

| Property | Meaning |
|---|---|
| `compatible` | `brcm,bcm2712-gpio` |
| `pin-layout` | `c0` or `d0`. With anything else the driver does not start |
| `registers` | For the reader only: the driver has both addresses itself |
| `no-hardware` | For a simulator without these registers: the driver uses memory in their place. Never on a Pi |

There are no boot arguments.

## The calls

For other kexts. Find the service `BroadcomBCM2712GPIO` with `waitForMatchingService()` and a time limit, then use `callPlatformFunction()` on it. Call from a thread only, as the lock may sleep.

| Call | Arguments | What it does |
|---|---|---|
| `bcm2712-gpio-output` | line, level (0 or 1) | The line drives this level |
| `bcm2712-pin` | pin, function, pull | Function `gpio`, `sdio` or `uart`; pull `none`, `up` or `down` |
| `bcm2712-pin` | pin, `orig`, `nullptr` | Puts this pin back to what it was when the driver started |

Numbers go in cast to `void *`, names as `const char *`.

| Error | Meaning |
|---|---|
| `kIOReturnNotPermitted` | Not one of the lines 24 to 35 |
| `kIOReturnUnsupported` | The pin does not have this function |
| `kIOReturnBadArgument` | A level, function or pull that does not exist |

- **Pass `false` for `waitForFunction`.** With `true`, IOKit waits for ever for a call whose name is misspelled.
- **Set the level first, then make the pin a GPIO.** `gpio` shows at once what the GPIO block has for the line.
- **`orig` on a power line can switch the chip on,** if the line was high when the driver started. To leave the chip off, drive 28 or 29 low and leave it so.
- The driver cannot see who calls. It does not keep one caller from the other's pins, and waiting times are the caller's business.

`ioreg -rc BroadcomBCM2712GPIO` shows `GPIO24` to `GPIO35`: function and pull of each, and of a GPIO also direction and level, as read back after the last call.

## How it works

A pin has a function and a pull in the pin controller (0x10_7d50_4100), and a level and a direction in the GPIO block (0x10_7d50_8500). At its start the driver reads and remembers all of them for its twelve pins, and writes nothing. Each call takes the lock, changes the fields of one pin, and reads everything back for the registry.

The order of the writes keeps the line quiet. A pull is there before the function changes, and a level before the line becomes an output. So a power line goes straight from what it was to what it shall be.

A D0 chip has fewer pins than a C1. The fields have moved, and some functions have other numbers. `0x0c:16` is register 0x0c from bit 16:

| Pin | Use, pull | C0/C1: function | at | pull at | D0: function | at | pull at |
|---|---|---|---|---|---|---|---|
| 24 | Bluetooth RTS, none | 3 | 0x0c:0 | 0x24:2 | 4 | 0x08:0 | 0x14:12 |
| 25 | Bluetooth CTS, up | 4 | 0x0c:4 | 0x24:4 | 4 | 0x08:4 | 0x14:14 |
| 26 | Bluetooth TXD, none | 4 | 0x0c:8 | 0x24:6 | 4 | 0x08:8 | 0x14:16 |
| 27 | Bluetooth RXD, up | 4 | 0x0c:12 | 0x24:8 | 4 | 0x08:12 | 0x14:18 |
| 28 | Wi-Fi's power | 0 | 0x0c:16 | 0x24:10 | 0 | 0x08:16 | 0x14:20 |
| 29 | Bluetooth's power | 0 | 0x0c:20 | 0x24:12 | 0 | 0x08:20 | 0x14:22 |
| 30 | SDIO clock, none | 4 | 0x0c:24 | 0x24:14 | 1 | 0x08:24 | 0x14:24 |
| 31 | SDIO command, up | 4 | 0x0c:28 | 0x24:16 | 1 | 0x08:28 | 0x14:26 |
| 32 | SDIO data 0, up | 4 | 0x10:0 | 0x24:18 | 1 | 0x0c:0 | 0x14:28 |
| 33 | SDIO data 1, up | 3 | 0x10:4 | 0x24:20 | 1 | 0x0c:4 | 0x18:0 |
| 34 | SDIO data 2, up | 4 | 0x10:8 | 0x24:22 | 1 | 0x0c:8 | 0x18:2 |
| 35 | SDIO data 3, up | 3 | 0x10:12 | 0x24:24 | 1 | 0x0c:12 | 0x18:4 |

Function 0 is GPIO. A pull is 0 for none, 1 for down, 2 for up.

## Build and test

`Tools/build.sh GPIO` builds the kext, `Tools/build.sh test GPIO` runs the unit tests on the Mac. `WirelessPins.hpp` has the places and the order of the writes, without any kernel header; `BroadcomBCM2712GPIO.cpp` is the service.

## Sources

| What | From | Licence |
|---|---|---|
| Places and numbers of functions and pulls, C0/C1 and D0 | `pinctrl` in Raspberry Pi's `utils` | BSD-3-Clause |
| The GPIO block's data and direction registers | `bcmstbgpio.c` in OpenBSD; its `bcmstbpinctrl.c`, to compare the places | ISC |
| Which pull each of Bluetooth's pins has | The Pi 5's device tree, as its firmware hands it to a kernel | Only facts, read as a description of the board |
