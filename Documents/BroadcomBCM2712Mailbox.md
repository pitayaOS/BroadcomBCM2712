# BroadcomBCM2712Mailbox

Lets apps on macOS read the state of a Raspberry Pi 5 from its firmware: temperature, throttling, clocks, voltages, the power chip's readings, the firmware's version. The answers are those of the `vcgencmd` command under Linux. An IOKit driver in C++ with a small interface in plain C.

Until 27 December 2026 this kext was called `BCM2712Mailbox`. On a Pi it has run under that name only; the code is the same. Take the old one out of the collection before you put this one in: both would match the same node. Apps look for the class `BroadcomBCM2712Mailbox`; [MailboxCalls.h](../BroadcomBCM2712Mailbox/MailboxCalls.h) has the old name, too.

It only reads. It changes nothing on the board, and it gives out no serial number, no MAC address and no OTP.

**It needs a function in the kernel** (below, "What it needs"). Without that function it does not start.

## What works

| What | How far it was tried |
|---|---|
| All 21 requests | On a Pi with a C1 chip: every one answered, the same in form and value as `vcgencmd` under Linux just before |
| Kept answers, many callers at once, limits of time | Unit tests and the simulator |
| Apps that are killed in the middle of a call, wrong calls, the driver ending under load | Only in the simulator |
| A firmware that is slow, silent, or refuses | Unit tests and the simulator. Not seen on a Pi |
| What the power supply can give (`supply-milliamps`) | Only in the simulator |
| Sleep | Not tried |

The simulator is macOS in QEMU, with a small kext that plays the kernel's function and the firmware. Those tests are not public yet; the 23 unit tests are.

## What it needs

**1. The node.** A node of the device tree with `compatible = "raspberrypi,bcm2712-firmware"`, usually named `firmware`. It is in `raspberrypi/bcm2712.dtsi` of [pitayaOS/DeviceTrees](https://github.com/pitayaOS/DeviceTrees); the kernel's own mailbox code uses it too. The driver itself reads one property of it, which may be missing:

| Property | Meaning |
|---|---|
| `supply-milliamps` | 32 bits, in the processor's byte order: what the power supply can give. For a loader that knows it. Without it apps get 0, "not known" |

**2. The kernel's function.** The driver never touches the mailbox's registers. It calls `callPlatformFunction()` with the name `bcm2712-firmware` on its provider, and IOKit passes the call up to the platform expert. Apple's kernel has no such function. [pitayaOS/xnu](https://github.com/pitayaOS/xnu) has it, and lets all of this driver's questions through. The arguments:

| Argument | Meaning |
|---|---|
| 1 | The tag of one property message |
| 2 | Its 32-bit words. The answer comes back in the same place |
| 3 | How many words, up to 58 |
| 4 | Not used |

It must send one message at a time for all callers, may sleep, and must return: `kIOReturnSuccess`, `kIOReturnTimeout` (no answer), `kIOReturnBusy` (an older answer is still missing), or another error for a refusal. This driver uses the tags 0x00030080 (a text) and 0x00010002 (the board's revision). A kernel that filters what may be sent has to let these and the texts below through.

At its start the driver asks for the firmware's version. The log then says `started: board ..., firmware ...`. If it says `the firmware answers no texts: not started`, the kernel probably has no such function.

## For apps

[MailboxCalls.h](../BroadcomBCM2712Mailbox/MailboxCalls.h) is the whole contract, to be copied into the app's project. Any user may call, but not an app in the App Sandbox. There are three calls: the contract's version, one request by its number, and the board's revision with the supply's current.

| Requests | What the firmware is asked | An answer |
|---|---|---|
| `kMailboxTemperature` | `measure_temp` | `temp=40.6'C` |
| `kMailboxThrottled` | `get_throttled` | `throttled=0x0` |
| `kMailboxClockArm` and 11 more | `measure_clock arm`, ... | `frequency(0)=2400027136` |
| `kMailboxVoltsCore` and 3 more | `measure_volts core`, ... | `volt=0.8658V` |
| `kMailboxPowerChip` | `pmic_read_adc`, channel by channel | 26 lines such as `EXT5V_V volt(24)=5.13890000V` |
| `kMailboxFirmwareVersion` | `version` | three lines |
| `kMailboxUsbMaxCurrent` | `get_config usb_max_current_enable` | `usb_max_current_enable=1` |

The text comes back as the firmware wrote it, without a zero at the end. The app takes the numbers out.

```c
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include "MailboxCalls.h"

int main(void)      // clang temperature.c -framework IOKit
{
    io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(kMailboxService));
    io_connect_t connection = IO_OBJECT_NULL;
    if (service == IO_OBJECT_NULL || IOServiceOpen(service, mach_task_self(), 0, &connection) != KERN_SUCCESS)
        return 1;                                       // no driver
    uint64_t request = kMailboxTemperature, out[2];     // out: the firmware's result code, the age in ms
    uint32_t count = 2;
    char text[kMailboxTextLimit];
    size_t length = sizeof(text);
    kern_return_t result = IOConnectCallMethod(connection, kMailboxRead, &request, 1, NULL, 0, out, &count, text, &length);
    if (result == KERN_SUCCESS && (int32_t)out[0] == 0)
        printf("%.*s, %llu ms old\n", (int)length, text, out[1]);
    IOServiceClose(connection);
    IOObjectRelease(service);
    return result != KERN_SUCCESS;
}
```

**Call from a thread that may wait,** not from the one that draws. A call takes some milliseconds as a rule, and about six seconds at the longest. `IOServiceClose()` waits for calls that still run. With an error there is no text, never an old one.

## How it works

All callers in the kernel share one mailbox, so the driver keeps its part small:

- **Answers are kept** for 500 ms, the power chip's table for 1000 ms. Within that time everybody gets the same one, with its age.
- **One question at a time,** and after each a rest of three times as long as it took. So others get their turn at the mailbox.
- **First come, first served.** A call whose question cannot be put within five seconds gets `kIOReturnTimeout`.
- **After a question without an answer** nothing is asked for five seconds.

On a Pi most questions took 1 to 5 ms, a clock that runs about 11 ms, and the whole table 280 ms. `ioreg -rc BroadcomBCM2712Mailbox` shows how many questions there were, how many had no answer, and how long they took.

## Known limits

- **How much processor time a question costs is up to the kernel.** With one that waits for the answer on the processor, a clock's rate cost 10 ms and the power chip's table 41 ms on a Pi. A kernel that sleeps meanwhile should do better; that was measured only in the simulator.
- If the firmware is silent when macOS starts, there is no service until the next start.
- A text that the firmware itself cuts to 227 characters is not recognised as cut. The power chip's table is asked for by channel for that reason; the other answers are far shorter.

## Build and test

```sh
Tools/build.sh Mailbox          # the kext
Tools/build.sh test Mailbox     # the unit tests
```

`Mailbox.hpp` has the logic and knows nothing of the kernel; `BroadcomBCM2712Mailbox.cpp` is the driver and its connections to apps.

## Sources

| What | From |
|---|---|
| The tag for texts, and how a text is packed | The source of `vcgencmd` in Raspberry Pi's `utils` (BSD-3-Clause) |
| The tag for the board's revision | `RpiMbox.h` in worproject/edk2-platforms (BSD-2-Clause-Patent) |
| The form of the answers, the power chip's channels and their order | The output of `vcgencmd` on a Pi 5 under Linux |
| How a call goes up to the platform expert, how a connection ends | Apple's XNU: `IOService.cpp`, `IOUserClient.cpp` |
| The times for which answers are kept, the rests, the limits | Our choice |
