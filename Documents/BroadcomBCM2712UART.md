# BroadcomBCM2712UART

The serial port between the BCM2712 and the Raspberry Pi 5's Bluetooth chip, for macOS: an IOKit driver in C++. It moves bytes at 3,000,000 baud, with flow control in hardware.

It is for the Bluetooth driver in [InfineonCYW43455](https://github.com/pitayaOS/InfineonCYW43455), a project of its own, which calls it by name. **It makes no serial port in `/dev`,** and it has nothing to do with the Pi's debug connector or with the UARTs on the 40-pin header.

It needs [BroadcomBCM2712GPIO](BroadcomBCM2712GPIO.md), which gives it the pins. Without that kext it starts, but open fails after 5 seconds.

## What works

| What | State |
|---|---|
| Bluetooth on, 3,000,000 baud, C1 and D0 chip | Works |
| A Bluetooth keyboard, Low Energy and Classic | Works with a D0 chip. With a C1 chip experimental |
| RTS held off while the Bluetooth chip wakes | Works |
| Much traffic, as with sound and files | Experimental. Light traffic works |
| Flow control in hardware | The UART has it: at the pins of a D0 chip, under Linux, it stops and starts the bytes both ways, at 115,200 and 3,000,000 baud. With this driver under load it is experimental |
| Calls that the Bluetooth driver does not use, and wrong calls | Experimental |
| What the driver does about lost bytes, framing errors, breaks, and an interrupt that never ends | Experimental |
| Rates other than 115,200 and 3,000,000 | Experimental |
| A Bluetooth driver reads the port while the machine sleeps, to wake it | Works with a D0 chip: a keyboard and a mouse wake the Pi. With a C1 chip experimental. It needs a kernel with sleep; see [In sleep](#in-sleep) |
| The port after a hibernation | Experimental: the Bluetooth driver has to close and open it |

## What you need

- A kernel collection with this kext and BroadcomBCM2712GPIO.
- Both nodes under `arm-io`: `DeviceTree/uarta.dtsi` and `DeviceTree/gpio.dtsi`, the second with the right `pin-layout`. The tree in [DeviceTrees](https://github.com/pitayaOS/DeviceTrees) has both already: add them only to a tree that has none, never twice.
- In `uarta`, `interrupt-parent` must be the phandle of the interrupt controller (GIC) in your tree.

| Property of `uarta` | Meaning |
|---|---|
| `compatible` | `brcm,bcm7271-uart` |
| `registers` | Physical address and length, 8 bytes each |
| `interrupts` | One interrupt, a level: INTID 308 (SPI 276) of the interrupt controller, the GIC; INTID = SPI + 32. Then `0x1 0x80 0x0` |
| `clock-frequency` | 96,000,000 |
| `reg-shift`, `reg-io-width`, `emulated` | For a simulator only. Leave them out on a Pi |

No boot argument is needed; `bcm2712-log=1` is for the log and adds a line with the registers as the driver found them.

**Look at the log after the first start.** "ready" is followed by what the driver measured. On a Pi that is FIFOs of 32 and 32 bytes, and a clock of about 96 MHz. "NOT STARTED" comes with the reason if the UART is not as wanted; with a wrong node another line from `BroadcomBCM2712UART:` says what is missing. `ioreg -rc BroadcomBCM2712UART` has the same as `Clock`, `ReceiveFIFO`, `SendFIFO`, `FlowControl` and `HoldRTS`, and `Rate` while the port is open.

## The calls

For other kexts, through `callPlatformFunction()` on the service `BroadcomBCM2712UART`. [UARTCalls.hpp](../BroadcomBCM2712UART/UARTCalls.hpp) is the whole contract and needs no kernel header: take a copy.

| Call | Arguments | What it does |
|---|---|---|
| `kUARTOpen` | rate, callback, context | For one client at a time. The pins become the UART's, and RTS is on |
| `kUARTClose` | | No callback comes once it has returned. The pins go back to what they were |
| `kUARTRate` | rate | Waits until all is sent, at most 500 ms |
| `kUARTSend` | bytes, length, `uint32_t *` taken | Never waits. The queue holds 4096 bytes |
| `kUARTReceive` | buffer, room, `uint32_t *` count | Never waits. The queue holds 16384 bytes |
| `kUARTFlush` | 1 received, 2 to send, 3 both | Empties queue and FIFO |
| `kUARTHold` | 1 or 0 | 1 turns RTS off until 0, close or open |
| `kUARTState` | `UARTState *` | Counters of bytes and errors, what still waits, and CTS |
| `kUARTQuiet` | 1 or 0 | 1: no interrupt and no callback for what comes, until 0, close or open. Waits until all is sent, at most 500 ms |
| `kUARTLook` | buffer, room, `uint32_t *` count | Only while quiet: what has come, at most 64 bytes. With interrupts off, and never waits |

- Always 8 data bits, no parity, one stop bit, with RTS and CTS. A rate has to be right within 2 percent; 3,000,000 is exact, 115,200 is 0.2 percent off.
- The callback says what has happened: bytes have come, there is room again, all is sent, bytes were lost, or the UART has failed. It runs on a thread and may call the driver, but not open or close.
- Open, close, rate and quiet may sleep. Always pass `false` for `waitForFunction`.
- **The Pi's Bluetooth chip wants RTS off while its power comes on.** With RTS on it answers a reset and then nothing else. So: open, hold, switch the power on, wait, let go. The power line is GPIO 29, through BroadcomBCM2712GPIO.

## In sleep

A Bluetooth keyboard can only wake the Pi if somebody reads what it sends. In sleep the kernel calls the drivers' own checks every 30 ms, on one core and with interrupts off. The UART and the Bluetooth chip keep their power, their clock and their rate. This driver lets the Bluetooth driver's check read the port; what the bytes mean, and whether they wake the Pi, is that driver's part. By itself this driver wakes nothing.

1. Before the sleep the Bluetooth driver waits until all is sent and calls `kUARTQuiet` with 1. From then on the UART gives no interrupt, whatever else is called.
2. Its check calls `kUARTLook`, with the name as an `OSSymbol` made before. First comes what was in the queue, then what is in the FIFO, in order.
3. After the sleep it calls `kUARTQuiet` with 0. `kUARTReceived` is told if anything waits, and `kUARTReceive` goes on behind the last byte that `kUARTLook` gave.

- Nothing is lost meanwhile: the UART switches RTS off when its FIFO is half full, and the chip keeps the rest.
- **A longer packet comes in pieces.** About 17 bytes are in the FIFO when the chip stops. The next ones come once `kUARTLook` has emptied it: within microseconds, or for the next check.
- What is given to be sent while it is quiet waits in the queue until it is over.
- A hibernation takes the UART's settings away. Close and open again: open sets all of them, whatever was there.
- An older version of this driver answers `kIOReturnUnsupported` to both calls.

## How it works

The UART is an 8250 with FIFOs, eight registers and some additions of Broadcom's, which the driver does not use.

**Bytes move in the interrupt itself.** At 3,000,000 baud half a FIFO is full after 53 microseconds, and a thread may take longer to run. If the client does not take what has come, the queue fills, then the FIFO, and then the UART itself switches RTS off and the chip stops sending.

**The driver examines the UART before it starts.** For some 60 ms it sends bytes to itself in loopback, with nothing on the pins. It does not start on a UART with which it would lose bytes or stand still:

| It wants to see | Otherwise |
|---|---|
| Bytes come back as they were sent | No UART there, or its clock stands still |
| CTS follows RTS | This is not wired like an 8250 |
| The interrupt for more bytes comes when the FIFO is empty, not before | It could write into a FIFO that is not empty |
| The bytes take as long as the node's clock says, within 3 percent | Every rate would be wrong |
| The bit for automatic flow control can be set and cleared | Bytes would be lost at a high rate |

**An interrupt that never ends** would keep a processor busy for ever. After 32 looks without progress, 1000 interrupts without a cause or 1000 breaks in a row, the driver silences the UART and tells the client, which can close and open again.

## Known limits

- Loopback does not show whether automatic flow control really works, only that its bit is there. If it did not, `overruns` in `kUARTState` would count up, and the log would have a line at the close.
- Some 8250s report waiting bytes when there are none, until one is read. After 16 looks the driver reads one. A real byte that arrives at that very moment would be lost. Whether this UART ever does so is not known.

## Build and test

`Tools/build.sh UART GPIO` builds both kexts, `Tools/build.sh test UART` runs the unit tests on the Mac. `UART.hpp` has the registers, the queues and the examination, without any kernel header; `BroadcomBCM2712UART.cpp` is the kext; `Tests/UART/UARTModel.hpp` is the model.

## Sources

| What | From | Licence |
|---|---|---|
| Address, interrupt, clock, pins | The Pi 5's device tree, as its firmware hands it to a kernel | Only facts, read as a description of the board |
| "Based on the basic 8250 UART" | The binding `brcm,bcm7271-uart.yaml` in Linux | GPL-2.0-only OR BSD-2-Clause, taken under BSD-2-Clause |
| Registers and bits | `ns16550.h` in FreeBSD, `ns16550reg.h` in OpenBSD | BSD-3-Clause |
| The bit for automatic flow control | `comreg.h` in OpenBSD | BSD, see [CREDITS](../CREDITS.md) |
| Measuring a FIFO in loopback; the byte that is read when none waits | `uart_dev_ns8250.c` in FreeBSD | BSD-2-Clause |
| CTS in loopback is RTS as it was written | Texas Instruments' data sheet of the TL16C750E; measured on a Pi | Document |
| Depth of the FIFOs, flow control at the pins, RTS while the chip wakes | Our measurements | |
