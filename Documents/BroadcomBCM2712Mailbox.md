# BroadcomBCM2712Mailbox

Lets apps on macOS read the state of a Raspberry Pi 5 from its firmware: temperature, throttling, clocks, voltages, the power chip's readings, the firmware's version, and some of the settings it started with. The answers are those of the `vcgencmd` command under Linux. An IOKit driver in C++ with a small interface in plain C.

It only reads, but for one flag that root alone can set: that the next start reads `tryboot.txt` ([below](#the-flag-for-one-start-for-root)). It changes nothing else on the board, and it asks for no serial number, no MAC address and no OTP. The bootloader's settings can hold such things: of them it gives out only what it knows to be harmless, and the whole text to root alone ([below](#the-bootloaders-settings)).

**It needs a function in the kernel** (below, "What it needs"). Without that function it does not start.

## What works

| What | State |
|---|---|
| Temperature, throttling, clocks, voltages, the power chip, the version, the USB current: C1 chip | Works. The answers have the form and the values of `vcgencmd` under Linux |
| The bootloader's settings and version, filtered, and five settings of config.txt: C1 chip | Works. The firmware answers all seven questions, and the bootloader's settings are the same as under Linux. The board has nothing in them that the filter hides: hiding runs in a simulator only |
| All of these, D0 chip | Experimental |
| The bootloader's settings and version unfiltered, for root alone | Experimental: runs in a simulator only |
| The flag for one start, for root alone: D0 chip | Works: the next start reads `tryboot.txt`, and the one after it `config.txt` again. It needs a kernel that lets its two tags through |
| The flag for one start, for root alone: C1 chip | Experimental |
| Many callers at once | Experimental |
| Apps that are killed in the middle of a call, wrong calls, the driver ending under load | Experimental |
| A firmware that is slow, silent, or refuses | Experimental |
| What the power supply can give (`supply-milliamps`) | Experimental |
| Sleep | Not supported yet |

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

It must send one message at a time for all callers, may sleep, and must return: `kIOReturnSuccess`, `kIOReturnTimeout` (no answer), `kIOReturnBusy` (an older answer is still missing), or another error for a refusal. This driver uses the tags 0x00030080 (a text) and 0x00010002 (the board's revision). A kernel that filters what may be sent has to let these and the texts below through; without one of the texts only that request fails.

The flag for one start has two tags of its own, 0x00030064 to read it and 0x00038064 to set it, one word each. The word of the second is 0 or 1, that of the first is 0xa5a5a5a5: if it comes back, the firmware has given no value. A kernel that does not let both through gives an error, and `kMailboxTryboot` gives `kIOReturnUnsupported`; everything else works without them.

At its start the driver asks for the firmware's version. The log then says `started: board ..., firmware ...`. If it says `the firmware answers no texts: not started`, the kernel probably has no such function.

There are no boot arguments.

## For apps

[MailboxCalls.h](../BroadcomBCM2712Mailbox/MailboxCalls.h) is the whole contract, to be copied into the app's project. Any user may call, but not an app in the App Sandbox. There are six calls: the contract's version with the number of requests, one request by its number (`kMailboxRead`), the same with flags that say whether the answer is whole (`kMailboxReadWhole`), the bootloader's settings and version unfiltered, for root alone (`kMailboxReadOpen`), the board's revision with the supply's current, and the flag for one start, for root alone (`kMailboxTryboot`).

| Requests | What the firmware is asked | An answer |
|---|---|---|
| `kMailboxTemperature` | `measure_temp` | `temp=40.6'C` |
| `kMailboxThrottled` | `get_throttled` | `throttled=0x0` |
| `kMailboxClockArm` and 11 more | `measure_clock arm`, ... | `frequency(0)=2400027136` |
| `kMailboxVoltsCore` and 3 more | `measure_volts core`, ... | `volt=0.8658V` |
| `kMailboxPowerChip` | `pmic_read_adc`, channel by channel | 26 lines such as `EXT5V_V volt(24)=5.13890000V` |
| `kMailboxFirmwareVersion` | `version` | three lines |
| `kMailboxUsbMaxCurrent` | `get_config usb_max_current_enable` | `usb_max_current_enable=1` |
| `kMailboxBootloaderConfig` | `bootloader_config` | the settings that the bootloader had at the last start, a line each, filtered |
| `kMailboxBootloaderVersion` | `bootloader_version` | its date, version and build time, a line each, filtered |
| `kMailboxConfigArmFreq` | `get_config arm_freq` | `arm_freq=2400` |
| `kMailboxConfigV3dFreq` | `get_config v3d_freq` | `v3d_freq=960` |
| `kMailboxConfigOverVoltageDelta` | `get_config over_voltage_delta` | `over_voltage_delta=0` |
| `kMailboxConfigTempLimit` | `get_config temp_limit` | `temp_limit=85` |
| `kMailboxConfigForceTurbo` | `get_config force_turbo` | `force_turbo=0` |

But for the bootloader's two, the text comes back as the firmware wrote it, without a zero and without newlines at the end. The app takes the numbers out. The bootloader's version has the form that the filter expects: on a C1 board nothing of it is hidden.

A driver may know fewer requests than the header. `kMailboxInterface` says how many it has.

### Whole answers

A message of the firmware's has room for 227 characters, and the firmware cuts what is longer. Nobody can tell an answer of exactly 227 from one that was cut. So:

- `kMailboxRead` gives `kIOReturnUnsupported` for such an answer.
- `kMailboxReadWhole` gives it with the flag `kMailboxPerhapsCut`, without its last line if that has no end.

`kMailboxReadOpen` does as `kMailboxReadWhole` does.

The power chip's table is asked for by channel, so it is not cut. A channel that could not be read is missing in it, without a flag.

### The bootloader's settings

They can hold MAC and IP addresses, names of servers and a serial number, and any program may ask. So the driver filters them before it keeps an answer. This is what every program gets:

| Line | What comes out |
|---|---|
| A harmless key with a number, such as `BOOT_ORDER=0xf461` | the line |
| Any other key or value, such as `TFTP_IP=...` | `TFTP_IP=hidden` |
| `[all]`, `[none]`, `[tryboot]`, `[config.txt]`, a model such as `[pi5]`, `[gpio8=0]` | the line |
| Any other filter, such as one by serial number, and any other line that begins with `[` | `[hidden]` |
| An empty line | the empty line |
| A comment: a line whose first character is `#` | `#hidden` |
| Everything else, and so perhaps a setting | `hidden` |
| After `[config.txt]` | only the keys, as `arm_freq=hidden`; filters, comments and empty lines as above |

[BootloaderFilter.hpp](../BroadcomBCM2712Mailbox/BootloaderFilter.hpp) has the list of the 35 harmless keys. `kMailboxReadWhole` says with the flag `kMailboxSomethingHidden` that a line is not as the firmware gave it, also if it is only a comment. An empty line sets no flag. In the bootloader's version, which has no comments, every line of another form gives `hidden`. **With either flag, or with a result code other than 0, the text is no base for a change of the settings:** they are written as a whole, and what is hidden or cut would be lost. The driver itself never writes them.

### The open text, for root

`kMailboxReadOpen` gives the bootloader's settings and version as the firmware has them, with the same three numbers as `kMailboxReadWhole`. The flag for "hidden" is never set there. All other requests give `kIOReturnBadArgument`.

**Look at the result code first.** Only with 0 is the text the settings or the version. With another it is the firmware's error, and the flags are 0 all the same.

- **Only a program whose effective user is root gets it.** The driver looks at that with every call, not when the connection is opened. So a program that gives up its rights loses this call, also on a connection that it has opened as root. Whoever is not root gets `kIOReturnNotPrivileged`, and the firmware is not asked.
- **The driver does not keep it.** Each call asks the firmware anew, and the driver's memory for the text is wiped before the call ends. What the other calls give comes from the filtered answer alone.
- **A program that reads it must not print it into a log,** nor put it into a report or a file that others can read: there may be addresses and a serial number in it.

### The flag for one start, for root

With this flag of the firmware's (`tryboot`) the next start reads `tryboot.txt` in place of `config.txt`. The firmware clears it before it starts anything, so the start after that is an ordinary one. An update can try a new version once that way.

`kMailboxTryboot` takes one number and gives one, all the flags as the firmware has them after the call. The flag is bit 0.

| Number | What it does |
|---|---|
| 0 | Takes the flag away |
| 1 | Sets it |
| 2 | Only reads |

- **Only a program whose effective user is root may,** also to read. As with `kMailboxReadOpen` the driver looks at that with every call.
- The driver reads first, writes only if the flag is not as wanted, and reads back. What it gives is what it has read, never what was asked for. No other question to the firmware from this driver comes between.
- If any other bit is on, 0 and 1 write nothing and give `kIOReturnNotPermitted`. 2 gives all bits.
- **`kIOReturnTimeout` means that it is not known** whether the flag is set: the firmware may still do it. Ask with 2 after five seconds.
- `kIOReturnUnsupported` means that the firmware, or the kernel, does not take the question. It never means 0.
- `kIOReturnIOError` means that the flags are not what was written.
- The driver keeps nothing of it, and never does it by itself.

### An example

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

Most questions take 1 to 5 ms, a clock that runs about 11 ms, and the whole table 280 ms. `ioreg -rc BroadcomBCM2712Mailbox` shows how many questions there were, how many had no answer, and how long they took.

## Known limits

- **How much processor time a question costs is up to the kernel.** With one that waits for the answer on the processor, a clock's rate costs 10 ms and the power chip's table 41 ms. A kernel that sleeps meanwhile should do better.
- If the firmware is silent when macOS starts, there is no service until the next start.
- Of settings of the bootloader's with 227 characters or more, only the first lines can be read.
- The driver wipes its own memory only. The kernel's buffers through which every message and every answer goes are the kernel's; programs cannot read them.
- The filter goes by form. A number of up to 32 bits behind a harmless key goes out whatever it means, and so does the name of any key made of A to Z, 0 to 9 and `_`. After `[config.txt]` that is so for names with small letters, too: `cGFzc3dvcmQ=`, a word in Base64 on a line of its own, gives `cGFzc3dvcmQ=hidden`.

## Build and test

```sh
Tools/build.sh Mailbox          # the kext
Tools/build.sh test Mailbox     # the unit tests
```

`Mailbox.hpp` has the logic and `BootloaderFilter.hpp` the filter; both know nothing of the kernel. `BroadcomBCM2712Mailbox.cpp` is the driver and its connections to apps.

## Sources

| What | From |
|---|---|
| The tag for texts, and how a text is packed | The source of `vcgencmd` in Raspberry Pi's `utils` (BSD-3-Clause) |
| The tag for the board's revision | `RpiMbox.h` in worproject/edk2-platforms (BSD-2-Clause-Patent) |
| The bootloader's keys and the filters in brackets | Raspberry Pi's documentation of the bootloader and of `config.txt` |
| The flag for one start and its two tags | Raspberry Pi's documentation of `tryboot` and its forum |
| Which keys are harmless | Our choice |
| The form of the answers, the power chip's channels and their order | The output of `vcgencmd` on a Pi 5 under Linux |
| How a call goes up to the platform expert, how a connection ends | Apple's XNU: `IOService.cpp`, `IOUserClient.cpp` |
| The times for which answers are kept, the rests, the limits | Our choice |
