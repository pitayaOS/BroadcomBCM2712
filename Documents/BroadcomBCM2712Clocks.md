# BroadcomBCM2712Clocks

Keeps the processor of a Raspberry Pi 5 at its full clock under macOS: 2400 MHz instead of 1500. An IOKit driver in C++.

**Why it is needed:** the firmware runs the board at full speed for up to a minute after the start. Then it goes down to the lowest rates and stays there until the system asks for more, and macOS never asks. This driver does.

**It does so by itself, from the first start on.** No boot argument is needed; `bcm2712-full-clocks=0` switches it off. **So have a working fan or cooler on the board before you add this kext.** **In macOS only the kexts `RP1` and `RP1Fan` of [RP1](https://github.com/pitayaOS/RP1) turn the Pi's fan.** The driver also needs a function in the kernel, see "What it needs".

## What works

| What | State |
|---|---|
| Showing clocks, temperature and throttling | Works |
| Full clocks, 2400 MHz for the processor and 910 MHz for the core clock | Works with a C1 and with a D0 chip |
| Asking again when the clock has fallen; holding back during heat or low voltage; giving up after four tries | Experimental |
| Asking for the core clock by itself, if it does not follow | Experimental. As a rule it follows |
| A firmware that is silent or refuses | Experimental |
| Giving the clocks back when the driver ends | Experimental |
| Hours of full load, or the GPU and all cores busy at once | Experimental: how hot the board gets then is not known |
| Overclocking | Experimental, see "Boot arguments" |
| Sleep | Not supported yet |

**What it brings,** measured on a board with a D0 chip and a fan:

| | Without | With |
|---|---|---|
| Processor and core clock | 1500 and 500 MHz | 2400 and 910 MHz |
| A fixed calculation on one core | 600 ms | 375 ms |
| One access anywhere in 64 MiB | 134 ns | 111 ns |
| Hottest in five minutes of load on four cores | 51.6 degrees | 57.6 degrees |
| At rest | 40.0 to 41.7 degrees | 41.7 to 42.8 degrees |

In this measurement the firmware reports no throttling in either. With another cooler, in a case or under longer load it may. The clock stays up at rest, too. That takes more power; how much is not known. **If the board gets too hot or its voltage too low, the firmware slows it down by itself,** and the driver then waits: see "How it works".

## What it needs

**1. The node.** A node of the device tree with `compatible = "raspberrypi,bcm2712-firmware"`, usually named `firmware`. It is in `raspberrypi/bcm2712.dtsi` of [pitayaOS/DeviceTrees](https://github.com/pitayaOS/DeviceTrees). [BroadcomBCM2712Mailbox](BroadcomBCM2712Mailbox.md) uses the same node. The two run side by side, in either order, and neither needs the other.

**2. The kernel's function.** The driver asks the firmware through `callPlatformFunction("bcm2712-firmware")`, which the kernel's platform expert has to offer. Apple's kernel does not; [pitayaOS/xnu](https://github.com/pitayaOS/xnu) does, and lets all of this driver's questions through. [BroadcomBCM2712Mailbox](BroadcomBCM2712Mailbox.md) says how it is called. **Without it this driver starts but can do nothing:** the log says `no question reaches the firmware, the kernel may lack bcm2712-firmware: nothing is asked for`, `State` is `nothing asked: no question reaches the firmware`, and all rates stay 0. These are the tags; a kernel that filters has to let them through:

| Tag | What |
|---|---|
| 0x00030002, 0x00030004, 0x00030007 | A clock's rate, its largest, its smallest |
| 0x00030047 | A clock, measured |
| 0x00030006 | The temperature |
| 0x00030080 | A text, here only `get_throttled` |
| 0x00038002 | **Set a clock's rate.** The only one that changes something. Never sent with `bcm2712-full-clocks=0` |

## Boot arguments

None is needed. These are for switching off and for the log:

| Argument | What for | What |
|---|---|---|
| `bcm2712-full-clocks=0` | Switching off | The driver reads and shows the clocks, and changes nothing. `bcm2712-full-clocks=1` is the same as no argument |
| `bcm2712-log=1` | The log | A line for each measurement. Other drivers of this project know the argument, too |

Nothing is stored: start with the 0, and the board is as without the driver. There is no way for an app to set a clock.

**If you overclock:** this is experimental. The driver asks for the largest rate that the firmware names, whatever that is, up to 4000 MHz. So it should ask for a higher `arm_freq` in `config.txt` as well.

## Does it work?

`ioreg -rd1 -c BroadcomBCM2712Clocks`, a minute or two after the start. Rates are in Hz, and 0 is "not known".

| Property | What |
|---|---|
| `State` | `full clocks` is what you want. `only reads`: it is switched off by the boot argument. Others say why nothing is asked, for example `slowed down by the firmware` or `the firmware does not answer` |
| `ARM Last Measured (Hz)`, `Core Last Measured (Hz)` | What the clocks really run at. Also `Largest`, `Smallest` and `Last Asked` |
| `Temperature (1/1000 C)` | From the last measurement |
| `Throttled Now`, `Throttled Since the Start` | Bits: 1 low voltage, 2 the processor's rate limited, 4 throttled, 8 soft limit of the temperature |
| `Requests`, `Requests Again`, `Slowdowns` | On a good board 1, 0 and 0 |

The log has a line at the start, one for each request, and one when the firmware begins or ends to slow the board down.

## How it works

**The request.** The driver reads the processor's largest and smallest rate from the firmware and asks for exactly the largest. The firmware raises the voltage and the other clocks as it does by itself; the driver never asks for a voltage. Then it measures. If the core clock has not followed after some seconds, that is asked for as well. If the rates make no sense, or the firmware does not say whether it slows the board down, nothing is asked for.

**Looking after it.** Every 15 seconds the driver asks two short questions: is the board slowed down, and has the rate changed? It measures the clocks when an answer has changed, and otherwise after pauses that grow to five minutes. That is about 0.025 % of one core.

**Heat and low voltage are the firmware's business.** While it slows the board down, nothing is asked for, nor for a minute after. If the trouble comes back, that minute grows to 16. The firmware's own protection stays in force all the time.

**A clock that falls without such a reason** is asked for again after 15, 30, 60 and 120 seconds. If that does not help, it is left alone until the next start.

**The end.** If the driver is ended, it asks for the smallest rates again. At a restart macOS ends no drivers; the reset brings the firmware's own rates back.

## Build and test

```sh
Tools/build.sh Clocks           # the kext
Tools/build.sh test Clocks      # the unit tests
```

`Clocks.hpp` has the rules and knows nothing of the kernel; `BroadcomBCM2712Clocks.cpp` has the timer, the registry and the boot arguments; `Tests/Clocks/PretendBoard.hpp` is the model of the firmware.

## Sources

| What | From |
|---|---|
| The tags, their words, the clocks' numbers | The wiki of Raspberry Pi's `firmware` repository, "Mailbox property interface" |
| 2400 and 910 MHz, 1500 and 500 MHz, the minute at full speed after the start | Raspberry Pi's documentation, `config.txt` |
| The bits of `get_throttled` | Raspberry Pi's documentation, `vcgencmd` |
| The tag for texts | The source of `vcgencmd` in Raspberry Pi's `utils` (BSD-3-Clause), see [BroadcomBCM2712Mailbox](BroadcomBCM2712Mailbox.md) |
| A measurement's answer has 0 where others repeat the clock's number | The answers of a Pi 5's firmware |
| How two drivers share a node | Apple's XNU: `IOService.cpp` |
| The pauses, the number of tries | Our choice |
