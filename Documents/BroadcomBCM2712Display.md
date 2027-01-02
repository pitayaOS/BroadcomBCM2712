# BroadcomBCM2712Display

The two HDMI ports of the Raspberry Pi 5 for macOS: an IOKit driver in C++. macOS takes a display only from Apple's own family for the screens of iPhones and Macs, IOMobileGraphicsFamily. So this is a subclass of its class `IOMobileFramebufferLegacy`; Apple's code is used where it is, and not changed.

It works in two ways, and **decides by itself** which one it is. No boot argument is needed for either:

| Way | What it does | When |
|---|---|---|
| **The driver's own ports** | The driver sets the ports up itself: the monitor's own modes up to 3840 x 2160 at 60 Hz, monitors that come and go, pictures shown without a copy | On a D0 chip, if macOS has a driver for the graphics chip that works |
| **The firmware's picture** | The firmware switches the monitor on before macOS starts. The driver copies each of macOS's pictures into the firmware's. One size, one monitor | In all other cases, and if anything about the ports is not as expected |

One line in the log says which, and why: see "How it decides".

## What works

On a Pi with a D0 chip, with the driver's own ports and one monitor. It is at HDMI 0 where nothing else is said:

| What | State |
|---|---|
| 3840 x 2160 at 60 Hz, at HDMI 0 | Works. macOS chooses it by itself if the monitor lists it |
| 3840 x 2160 at 60 Hz, at HDMI 1 | Experimental. After the display has been dark the monitor can show "out of range" or nothing for some seconds, or macOS takes a slower mode for a while |
| Another mode while macOS runs | Works with 1920 x 1080 at 60 Hz and 3840 x 2160 at 30 and 60 Hz, also 3840 x 2160 at 60 Hz with everything drawn at twice the size |
| Pictures without a copy | Works, with a node `vram` in the device tree and a loader that keeps that memory out of the kernel's, as planckBoot does: see "The nodes" |
| The screen switched off and on again | Works, see "Known limits" |
| The screen while the whole system sleeps | Works, with a kernel that sleeps: off, and back after the wake. Experimental where macOS has not switched it off itself before, as after a start with text: see "How it works" |
| The kernel's text back on the screen once the window server has gone | Works, for root: see "How it decides" |
| A monitor pulled out and plugged in, or changed for another one | Works |
| Colour filters: greyscale, colour tint and the others of System Settings, Accessibility, Display | Works, at 3840 x 2160 at 60 Hz and at 1920 x 1080. The HDMI part of the chip applies them. Experimental with two monitors. Where they have no effect: see "Not in it" |
| Night Shift, and programs that change the colours of the whole screen, such as f.lux | Works, also after the screen was off, in another mode and after a sleep of the system. F.lux itself is not tried. Experimental with two monitors. It comes near and is not exact: whites, greys and skin are as on other Macs or close to it, but strong colours differ, pure red and green most. Of a program's own colours only plain factors for red, green and blue are taken, no curves |
| Sound over HDMI | Stereo, by a kext of its own, to which this driver lends the port: see [BroadcomBCM2712Sound](BroadcomBCM2712Sound.md) |

On a Pi with a C1 chip:

| What | State |
|---|---|
| The firmware's picture, 1920 x 1080 at 60 Hz | The only way for this chip. Treat it as experimental, and keep a way to start without this kext |
| The screen while the whole system sleeps | **The monitor stays on, and is black.** The signal never ends on this chip, so the monitor does not go into standby by itself: switch it off at its button if that matters |
| The driver's own ports | **Not supported.** The part of the chip that puts the picture together has its registers at other places there. The driver leaves the ports alone, also if a boot argument asks for them |

**Experimental,** so do not rely on it:

- two monitors at once. Each gets its own desktop;
- at HDMI 1, every mode that the driver sets itself, and monitors that go and come;
- 2560 x 1440 and the other modes that a monitor lists and the table above does not name;
- a monitor that does not show a mode that it promises, or says nothing of itself;
- a start with no monitor at HDMI 0 and one at HDMI 1.

Not every monitor can be expected to work with the driver's own modes. Whether the whole system can sleep is the kernel's business; this driver only does its part of it.

### How fast it is

A Pi with a D0 chip at 3840 x 2160 and 60 Hz, with the driver's own ports and a node `vram`, so without copies, and the desktop drawn by the GPU. The monitor gets 60 pictures a second all the time. How many of them are **new** depends on how long macOS and the GPU need to draw one:

| What moves | New pictures a second |
|---|---|
| A window of 1300 x 820 | about 39 |
| A window of 1700 x 1060 | about 30 |
| A window of 2400 x 1500 | 24 to 29 |

On a C1 chip, with copies, at 1920 x 1080, a copy of what has changed takes about 2 to 3 ms, and a whole picture 8 to 11 ms, at worst 22. When nothing changes on the desktop nothing is drawn.

## Not in it

- **Films straight to the display.** A film is drawn into the desktop's picture by the GPU, as a window is. At 3840 x 2160 that costs time.
- **4K at 120 Hz.** The largest is 3840 x 2160 at 60 Hz, or what else fits into 594 MHz.
- **More than two channels of sound.**
- 10 bits a colour, and HDR. All colours go out as RGB with 8 bits.
- HDCP, so do not expect protected films to play. CEC, a television's remote control.
- Colour profiles. The driver refuses them.
- "Invert colours" and the slider "Display contrast" of System Settings, Accessibility, Display. They have no effect.
- Colour filters, Night Shift and the colours of programs such as f.lux where the firmware's picture stays: on a C0 or C1 chip, in macOS Recovery, and in the first start behind an installation or an update. Nor at a port of the driver's own in a mode that goes out as YCbCr, which only one that the firmware has set up can be: if the display is dark while they are switched on, macOS shows them as on all the same, and only the log says that they have no effect.
- Scaling in the display: macOS draws each picture in the size of the mode.

## What you need

- **macOS 26.5 (25F71), 26.7.5 (25G450) or, experimental, 27.3.1 (26C91), and no other.** Apple publishes no headers for these classes. The declarations here fit these versions, and the driver also uses fields inside Apple's objects. 27.3.1 needs a kext of its own: `MACOS=27 Tools/build.sh Display` builds it. **It does not check the version:** with another one macOS may panic.
- **A loader that hands over the firmware's picture** in `boot_args`, `Video`: physical address, width, height, bytes a row, 32 bits a pixel. Without it the log says `the firmware has left no screen for us: ...` with the reason, and there is no display. The picture should lie inside `dram-base` and `dram-size` of `chosen`, or the kernel gives it a slower kind of memory, and it must lie outside the memory that macOS is given.
  For the driver's own ports it has to be the one that the firmware shows, not scaled, in a mode of up to 202.5 MHz, such as 1920 x 1080 at 60 Hz. [planckBoot](https://github.com/pitayaOS/planckBoot) hands over the firmware's picture as it finds it.
- **The nodes** below. For the driver's own ports the tree also has to say which chip it is.
- **A kernel with two things that Apple's does not have,** below. [pitayaOS/xnu](https://github.com/pitayaOS/xnu) has both.
- **A kernel collection** with this kext and Apple's IOMobileGraphicsFamily and IOSurface, to which it links.
- **For the driver's own ports: a driver for the graphics chip** in the kernel collection. Without one macOS draws with the processor, and the firmware's picture is the better one for that.
- **For monitors that come and go: a watchdog with a guard,** [BroadcomBCM2712Watchdog](BroadcomBCM2712Watchdog.md).
- **Memory.** Each port of the driver's own takes up to three pictures of 3840 x 2160, 100 MB together, also an empty one. If that is not to be had in one piece it takes smaller ones, and the larger modes are missing from the list.

**A graphics driver is a project of its own:** [BroadcomV3D71](https://github.com/pitayaOS/BroadcomV3D71). This driver only shows what macOS has drawn. Without a graphics driver macOS draws with the processor: the login window comes up that way too, but WindowServer takes nearly three of the four cores even at rest. With the GPU it is about 6 percent of one.

### The nodes

`DeviceTree/hdmi.dtsi` has the first two.

| Node | Where | What for |
|---|---|---|
| `screen` | directly under `arm-io`, once | The driver starts on it. It has no addresses. [pitayaOS/DeviceTrees](https://github.com/pitayaOS/DeviceTrees) has it already |
| `gpio` | under `arm-io` | Its property `pin-layout` says which chip it is, see [BroadcomBCM2712GPIO](BroadcomBCM2712GPIO.md). Without it, or with anything but `c0` and `d0`, the firmware's picture stays |
| `v3d` | under `arm-io` | The graphics chip's. The driver looks whether the kernel collection has a driver for it that offers Metal, and what that one says |
| `vram` | at the root | If it is there, macOS's pictures are shown without a copy: the memory for them. **Your loader has to keep this memory out of what it gives the kernel.** planckBoot does |
| `firmware` | under `arm-io` | The kernel's way to the firmware, see [BroadcomBCM2712Mailbox](BroadcomBCM2712Mailbox.md) |
| `wdt` | under `arm-io` | The watchdog's |

| Property of `screen` | Meaning |
|---|---|
| `compatible` | `simple-framebuffer` |
| `device_type` | `display-subsystem`. macOS counts these nodes and looks at so many displays. For a second monitor the driver adds a node itself while macOS runs |
| `recovery-scale` | For the loader, not for the driver: `1` lets planckBoot draw its mark before macOS Recovery at the normal size |
| `picture-unit`, `display-blocks`, `display-edid`, `display-edid-1`, `plug-memory` | For a simulator only: places and answers in place of the Pi's own. Leave them out on a Pi |

There is no node for the ports themselves.

**`vram` for a D0 chip with planckBoot:** [DeviceTrees](https://github.com/pitayaOS/DeviceTrees) has it switched on in `rpi5-macos.dts`, and in `rpi5.dts` and `rpi5-spi-nvram.dts` as a line to switch on; [Using.md](https://github.com/pitayaOS/DeviceTrees/blob/main/Using.md#memory-for-pictures) there says how. Never have it twice. It says `reg = <0x0 0x0 0x10000000>`. The third cell is the length, here 256 MiB: 64 MiB or more, a multiple of 16 KiB, and at most a quarter of the memory above the first GiB. [planckBoot](https://github.com/pitayaOS/planckBoot) fills in the address, the end of the memory, and gives the kernel only what is before it. On a C0 or C1 chip, or if the length is not possible, it takes the node out, and its serial line says so. Without the node every picture is copied, which is slower, most of all at 3840 x 2160.

**Never have it with a loader that does not fill in the address and keep this memory out:** two sides would write to the same place, which can damage data or stop macOS. With an address that is still 0 macOS does not start; another wrong one is not noticed.

With another loader that keeps memory out, the first two cells of `reg` are the address, low half first. For a Pi with 8 GiB, take the last 256 MiB: `<0xf0000000 0x1 0x10000000>`. Other places and other sizes of memory are experimental. A picture of 3840 x 2160 takes 33 MB. macOS has three, and three more for a moment when the mode changes. What does not fit is copied, which is right but slower.

If your loader gives macOS memory below the kernel, `low-memory` in `chosen` has to name it (address and length, 64 bits each). The driver reads it to know which memory is there.

### What it wants from the kernel

**1. The function `bcm2712-firmware`** of the platform expert; [BroadcomBCM2712Mailbox](BroadcomBCM2712Mailbox.md) says how it is called. **On a kernel without it there is only the firmware's picture.** A kernel that filters has to let these through:

| Tag | What for | If it is refused |
|---|---|---|
| 0x00030023 | What the monitor says of itself (EDID), for the numbers 2 (HDMI 0) and 7 (HDMI 1) | Only the firmware's mode; the monitor has no name |
| 0x00030047 | Clocks 13, 14 and 16, measured | The firmware's picture stays |
| 0x00038002 | **Sets the rate of clock 13,** the one of the HDMI ports, 120 to 600 MHz | Only modes that the clock is fast enough for as the firmware has left it |

**2. The export `ml_static_ptovirt`** in `com.apple.kpi.unsupported`. Apple's kernel exports it for Apple's own kexts only. The driver does without it, but then it compares pictures by reading memory that no cache holds: about 8 ms in place of 2 for 1920 x 1080. It only matters for pictures that are copied.

## How it decides

Once, at its start. The first thing in this list that is so keeps the firmware's picture; if none is, the ports are the driver's own.

| What the driver looks at | The firmware's picture stays if |
|---|---|
| `pin-layout` in the device tree, which planckBoot fills in from the Pi's own tree | it says `c0`, or nothing that the driver knows |
| The boot argument `bcm2712-display-fill` | it is `1`: whoever gives it says that macOS draws without the graphics chip |
| `osenvironment` in the tree's `chosen` | it is `recoveryos`: macOS Recovery may not have the part of a graphics driver that programs load. If it has, its picture is right as well |
| `RAMDisk` or `PiDisk` in `chosen/memory-map` | one is there: macOS runs from a disk in memory, as its installer does, for which the same is true |
| The words `-bsdmgroot-ramdisk` and `-post-upgrade` among the boot arguments | one is there: this is the start that ends an installation. Apple's loader and planckBoot give them by themselves |
| The kernel's catalogue of drivers | no driver with `MetalPluginName` and the provider `IOPlatformDevice` names a node that is in the tree |
| The chip's picture unit, if the tree says `d0` | the firmware's picture lies in it as on a C1: then tree and chip contradict each other |
| The firmware's answer for the clock of the HDMI ports | there is none |
| The graphics driver, for which it waits up to five seconds | it has not started, or its property `GPUDrawsWindowServer` is false: the chip's test has failed, or `v3dmetal` or `v3dclients` keeps the window server from it. A driver without this property is taken for a yes |
| The ports themselves | no monitor is at either, or something about them is not as expected |

The I/O Registry has the reason, too: `Why the Firmware's Picture` of `BroadcomBCM2712FirmwareScreen`.

**On a C0 or C1 chip the boot arguments for the driver's own ports count for nothing.** One line for both kinds of board does no harm there, and the log says that they are left out.

Nothing of the chip is read before the tree has said `d0`. With the driver's own ports both are used, monitors come and go, the pointer is a layer of its own, and with a node `vram` macOS's pictures are shown without a copy.

**The kernel's text stays on the screen until macOS draws.** A port of the driver's own shows the firmware's picture, in the firmware's mode, until the window server gives its first picture, and only then changes to the monitor's best mode. So whoever starts without a serial line sees a start that does not get that far, a panic included. If the monitor is pulled out before that, the text does not come back. With one monitor the text is where that is, at HDMI 0 or HDMI 1. With two monitors it is at HDMI 0, and HDMI 1 is black meanwhile. HDMI 1 alone is black, too, if its mode has another size than the kernel's screen; the log says so.

**Root can have the text back** once the window server has gone, for a login in text after FileVault's page for example. Without that its last picture stays. `Text Console Supported` of `BroadcomBCM2712Display` in the I/O Registry is true at the display that can do it: a port of the driver's own where the kernel's text was at the start, with a monitor that has the firmware's mode. A program of root's sets the property `Text Console` to true there. The screen goes dark for a moment, and comes back in the firmware's mode, empty, for what is written from then on. The next picture of a window server ends the text again. The answers:

| Answer | What it says |
|---|---|
| `kIOReturnSuccess` | The text is on the screen, or was already |
| `kIOReturnBusy` | A window server is there, and nothing is changed: ask again when it has gone |
| `kIOReturnNotReady` | The firmware, the port or the monitor is not ready just now: ask again |
| `kIOReturnUnsupported` | Not at this display |
| `kIOReturnNotPrivileged`, `kIOReturnBadArgument` | Only root may ask, and only with true |

**Without a graphics driver** macOS does not bring its own pictures up to date, so old content would come back on the screen. With the firmware's picture the driver mends that, for as long as the window server has nothing open at a graphics driver.

## Boot arguments

**None is needed.** They are there to switch something off, and for tests. Those that take away something that is on by itself:

| Argument | What it does |
|---|---|
| `bcm2712-display-modes=0` | The firmware's picture, whatever the driver would decide. **Take this one if the screen stays black** |
| `bcm2712-display-plug=0` | Monitors do not come and go. A port without a monitor at the start stays as the firmware has made it |
| `bcm2712-display-straight=0` | Every picture is copied, also with a node `vram` |
| `bcm2712-display-pointer=0` | The pointer is drawn into the picture and is no layer of its own. Then every picture is copied, too |
| `bcm2712-display-queue=0` | Whoever sends a picture waits until it is shown. Then every picture is copied, too |
| `bcm2712-display-fill=0` | With the firmware's picture and without a GPU: old content is not mended |
| `bcm2712-display-dark=0` | With the firmware's picture: when macOS switches the display off, or the system sleeps, the last picture stays. Without it the screen goes black; the signal stays on in both cases |
| `bcm2712-hdmi-sound=0` | No sound. Without it the ports of the driver's own carry sound, if [BroadcomBCM2712Sound](BroadcomBCM2712Sound.md) is there |

[Using](Using.md#boot-arguments) says how planckBoot is given boot arguments.

### For tests

Leave these out every day.

| Argument | What it does |
|---|---|
| `bcm2712-display-modes=1` | The driver's own ports also without a graphics driver, in Recovery, and if the tree does not say which chip it is. Never on a chip that is known to be another one. Without a GPU old content comes back on the screen then |
| `bcm2712-display-modes=2`, with `-plug=2` or without | The driver's own port with the firmware's mode; another one only on trial. Everything that is not asked for is off |
| `bcm2712-display-fill=1` | The firmware's picture also on a D0 chip, and old content is mended there. An installer can give it to a start of which it knows that macOS draws without the graphics chip |
| `bcm2712-display-port` | With the driver's own ports, which: `2` both, as without it; `0` HDMI 0, `1` HDMI 1. With one alone the other keeps the firmware's mode |
| `bcm2712-display-queue=1` | Pictures are copied by whoever sends them, but nobody waits until they are shown. `2`, as without it: a thread of the driver's own copies |
| `bcm2712-display-queue=3` | macOS draws while the driver copies. At 3840 x 2160 a core that copies makes the GPU more than twice as slow |
| `bcm2712-display-straight=1` | Without a node `vram` macOS's pictures lie in pieces, and nearly all are copied. `2`: only once somebody switches it on |
| `bcm2712-display-two=1`, `-both=1`, `-screens=2` | The firmware's mode with pictures in turn, with one desktop at both monitors, with two desktops. Not together with `-modes` |
| `bcm2712-display-films=1` | A film that macOS hands over is **black.** It only counts them |
| `bcm2712-display-refresh=1` | Is to tell macOS when the port begins each picture. `Swap Reports Not Delivered` and `Swap Reports Given Up` in the I/O Registry count what a program missed |
| `bcm2712-display-sums=1`, `-pace`, `-pull=1`, `-cached=0` | Measurements. `-sums` reads every picture twice, and with `-cached=0` each comparison of pictures is slow |
| `bcm2712-log=1` | More lines in the log |

## Monitors that come and go

| What happens | What the driver does |
|---|---|
| A monitor goes | macOS hears of it after one second, and its windows go to the other monitor if there is one. macOS hears nothing of a shorter gap |
| A monitor comes | The driver reads its EDID over the cable, waits until macOS has switched off the display of the last one, and then hands the new one over with its modes |
| macOS chooses another mode | The driver asks the monitor whether it has the signal. Up to 4K at 30 Hz: if not within eight seconds the mode goes off the list, and another one comes. At 4K and 50 or 60 Hz the driver first lights the port again, twice for a mode that is new to the monitor and four times for one that it has shown, and gives the mode up after 13 to 60 seconds. The firmware's mode is never taken away |
| macOS wakes the display at 4K and 50 or 60 Hz, and the monitor says nothing | It may be asleep, so the port stays dark and tries again. If it was pulled out meanwhile, or changed for another one, the driver finds that out over the cable: it asks for the EDID once a second for five seconds, and then ever more rarely, up to once a minute. Another monitor gets its picture after about eight seconds; one that was pulled out is gone for macOS after about eleven |
| A monitor forgets that a fast signal is scrambled, as it may when it wakes | The driver lights the port again at once, which tells the monitor again |
| A monitor still expects the scrambled signal of 4K at 60 Hz when the Pi starts, and shows nothing of the firmware's plain one | The driver tells the monitor at a restart and a shutdown that it ends, and asks at each start, in macOS Recovery too. If that is not enough, a port of its own begins the signal anew. After a crash or a pulled plug the screen stays black until the driver starts, unless the loader tells the monitor before |
| A mode is lost | One that this monitor has shown comes back by itself. It is tried again once, at the latest ten seconds after a slower mode is right, and if it fails then the screen is black for half a minute, a minute at most. After that it is tried only when the display is dark, or when the monitor has slept, and ever more rarely. A mode that is lost because its picture comes and goes has no such first try. Any other: unplug the monitor and plug it in again |

**A watchdog has to stand guard.** A read of a port whose clock stands may never come back, and then the whole Pi hangs. So the driver arms the hardware's watchdog right before such reads and takes it back right after them, some four times a second: if a read hangs, the Pi restarts by itself after 15 seconds. It asks whatever watchdog macOS has ([GuardCalls.h](../BroadcomBCM2712Watchdog/GuardCalls.h) is the contract). BroadcomBCM2712Watchdog has the guard, also with `wdt=-1`.

**Without one monitors do not come and go,** and there is no sound. The log says `the plugs are not watched: nobody guards the reads`. The picture does not need it.

**If no monitor is there when the Pi starts,** the screen stays as the firmware has made it, and none can come before the next start. With one at either port the other port waits for its own.

## How it works

**The picture unit** (in Broadcom's words the HVS) reads the pictures from memory all the time and feeds both ports. For each port it follows a list: this picture, from this address, then the pointer on top. A new picture is a new list. The unit takes it when it begins its next picture, so nothing tears.

**Without a copy.** At 3840 x 2160 a copy of every new picture would move about 6 GB a second, half of what the memory can do. If there is a node `vram` the list names macOS's own picture. For that it has to lie in one piece, and macOS makes such pictures only in the memory of a node `vram`, and only for one display. The driver sees to it that this is the one that has a monitor when macOS starts, or HDMI 0 if both have one. **What the other port shows is copied,** also if its monitor was plugged in later and is the only one. After the next start it is shown straight. macOS gets a picture back only when the port has left it.

**With copies** the driver holds what is on the screen a second time, compares each new picture with it and writes only what differs.

**What macOS is told of the monitor** is what the monitor says of itself. Only macOS Recovery and the first start behind an installation or an update are not told its size, with a firmware's picture of at most 1920 x 1080 that the loader has drawn at the normal size: macOS would begin there at twice the size, with Recovery's first page enlarged and a progress bar that jumps.

**In the dark** a port of the driver's own is switched off. With the firmware's picture the signal stays, and the pixels go black, for the sake of OLED monitors.

**When the whole system sleeps** the screen is dark in the same way. macOS tells the window server to switch the display off only after it has let the system sleep, and does not wait, so that can come too late; and after a start with text there is no window server. So the driver switches off itself what is still on when the kernel says that the sleep begins. After the wake:

| | What is on the screen |
|---|---|
| macOS had the display off, before the sleep or soon after it | What macOS wants, as after any dark |
| macOS never had it off | The same picture as before, by itself, as soon as somebody uses the system again |
| The kernel's text was there | The same text. With the firmware's picture what the kernel writes during the sleep is in the log only |
| The system wakes for the network or an alarm | Nothing: the screen stays dark. Without a window server, as in single-user mode, it stays so for two minutes at most |

If somebody else is at the ports in that very moment, as when a monitor is being plugged in, the driver waits for less than half a second for each, and then leaves the picture on for this sleep.

| File, in `BroadcomBCM2712Display/` | What |
|---|---|
| `BroadcomBCM2712Display.cpp` | The display towards macOS, one for each port. The only class that knows Apple's |
| `WhichWay.hpp`, `BoardFacts.cpp` | Who drives the ports, and how; what the device tree and the kernel's catalogue of drivers say about that |
| `BroadcomBCM2712FirmwareScreen.cpp` | The firmware's picture. It takes the node, and makes the ports of the driver's own |
| `BroadcomBCM2712HdmiPort.cpp` | A port of the driver's own |
| `PortWords.hpp`, `PortProgram.hpp`, `PortRunner.hpp` | What a port is told for a mode; in which order; who does it |
| `PictureFlip.hpp`, `PictureList.hpp`, `PointerList.hpp` | The picture unit's lists |
| `Monitor.hpp`, `ModeJudge.hpp`, `LeftWord.hpp`, `DataLine.hpp` | What an EDID says; whether a mode is shown; what a monitor still expects from before a restart; the monitor's two wires |
| `PlugThread.cpp`, `HotPlug.hpp`, `PlugGuard.hpp` | Monitors that come and go; when a port may be read |
| `Compositor.hpp`, `PointerOverPicture.hpp`, `StraightPicture.hpp`, `OtherPictures.hpp` | Copying; the pointer over the picture; which picture needs no copy; bringing macOS's own pictures up to date if no GPU does |
| `RecordedStrength.hpp`, `RecordedPointer.hpp` | Numbers that we have only from a recording, see "Sources" |
| `AppleSystem.hpp` | For which macOS the driver is built |
| `IOMobileFramebuffer.hpp`, `AppleSurface.hpp` | Declarations of Apple's classes |
| `ApplePlaces.hpp`, `AppleState.hpp` | The fields inside Apple's objects that have no method; what the driver writes there |
| `BroadcomBCM2712Display/macOS26/IOMobileFramebuffer.hpp`, `Places.hpp`, `ReportPlaces.hpp`, `SwapPlaces.hpp` | The same for macOS 26.5 and 26.7.5: the classes, generated, so do not edit; and each field with the function of Apple's that shows it. `macOS27` has those for 27.3.1 |
| `DisplayNumbers.hpp`, `LayerHooks.hpp` | The numbers of modes and colour, and what programs get for an answer; which surfaces a swap may bring |
| `BroadcomBCM2712Display/Swaps/NextSwap.hpp`, `Seen.hpp`, `SimpleCourse.hpp` | Which of macOS's swaps is next; whether a picture has to be read again; how swaps are shown one after the other. The other files in that folder belong to these |

Most of the `.hpp` files without a `.cpp` have no kernel dependencies, for the unit tests.

## What to look at

After each start the log has `screen at 0x..., memory type 0x44`, and then one of the first two lines:

| Line in the log, after `BroadcomBCM2712Display:` | What it says |
|---|---|
| `the firmware's picture stays: ...` | Why, see "How it decides". |
| `a D0 chip: the HDMI ports are to be the driver's own` | The next lines are of these ports, here with one monitor at HDMI 0 |
| `port 0 is ours, 1920 x 1080 at 148500000 Hz as the firmware left it` | The driver has the port. `the port stays as the firmware has set it up: ...` says why not |
| `port 1 is ours; it has no monitor yet` | The empty port waits |
| `the kernel's text stays on the screen until macOS's first picture` | The port changes to the monitor's best mode then |
| `port 1 is black until macOS's first picture: ...` | The only monitor is at HDMI 1, and the kernel's screen has another size than the mode there |
| `WindowServer's pictures are shown from where they lie, if they are one piece of memory` | `every picture is copied: ...` says what is missing |
| `a monitor with 21 modes, the first is 3840 x 2160 at 60 Hz` | From the EDID |
| `port 0: the monitor has 3840 x 2160, state 0x70f` | **The monitor itself says that it has the signal.** With `0x60f` it does not say that it sees the scrambling, which 4K at 60 Hz needs: expect no picture then |
| `port 1: channel 1 of the signal is missing at the monitor`, `port 1: channel 1 is there again after 24 s` | The monitor has the signal's clock and another channel, but not this one, so it has no picture. Look at the cable and its plugs |
| `port 0 does not show 3840 x 2160: the firmware does not answer for the clock; it is tried again` | Said once. The port is dark and is tried every few seconds until the firmware answers. No mode is ruled out for it |
| `port 0 shows the kernel's text again, 1920 x 1080 at 60 Hz` | Root has asked for it. A kernel whose messages are switched off at the console has this line in the system log only |
| `HDMI 0 is ours; its monitor may go and come` | The watchdog's guard is there |
| `the window server draws without the graphics chip: ...` | Ten seconds after the first picture, at a port of the driver's own: see "Known limits" |
| `display 0: dark`, `display 0: awake` | macOS has switched the display off, and on |
| `display 0: off while the machine sleeps`, `display 0: on again, as macOS did not have it off` | The system slept, and macOS had not switched the display off |

`ioreg -rd1 -c BroadcomBCM2712Display` has the numbers for each port. **It also has the monitor's serial number,** where Apple's drivers put it: look before you pass the output on.

| Property | What |
|---|---|
| `Pictures Shown Straight` | Grows with each picture that needs no copy |
| `Pictures Copied: ...` | How many were copied, and why. `In Pieces`: `vram` is missing or too small, or it is the port that had no monitor at the start, or the second monitor |
| `Straight Pictures Still Read When the Next Swap Ended` | Should be 0: macOS got a picture back that the port still read |
| `Modes Refused` | How many modes the port or the monitor did not take |

**If the screen stays black** after a key: ssh goes on. `caffeinate -u -t 600 &` wakes the display from there. If that does not help, start with `bcm2712-display-modes=0`. **Once macOS has drawn its first picture at a port of the driver's own a panic is not to be seen on the screen;** read it on a serial line.

## Known limits

- **With one monitor use HDMI 0,** the port beside the USB-C plug. A start with a monitor at HDMI 1 alone is experimental, above all Recovery and the installation.
- After the first time that the screen was off, the monitor can come to macOS as a new one, once in each start. The picture goes for about a second then, and at 3840 x 2160 and 60 Hz it may not come back by itself.
- **At the driver's own ports macOS can still draw with the processor.** That is so if the graphics driver works, but its part for programs is not installed in macOS, as right after an installation, or cannot be read yet, as at a login window before the disk is unlocked; or if the graphics chip stops working later. It is slow at 3840 x 2160, old content can come back on the screen, and the pointer can leave trails: the driver mends that only with the firmware's picture. The log says that the window server draws without the graphics chip. If it stays so, `bcm2712-display-modes=0` helps.
- The mending with the firmware's picture is experimental.
- After a key has woken the display the picture can be black for a while, and the log notes nothing unusual. The reason is not known.
- With two monitors HDMI 1 can stay black for many minutes after a monitor was plugged in, as macOS may give no other picture for so long. Without a GPU it draws very slowly.
- With the firmware's picture nothing is done for a monitor that goes. When the monitor is switched to another input and back, the picture may not come back.
- With two monitors the pictures of the second are copied. At 3840 x 2160 on both, with much that moves, the memory is probably not fast enough.
- A cable that is changed for a worse one while the display is dark: a mode that it does not carry stays black until the monitor is plugged in once more.
- At 4K and 50 or 60 Hz: a monitor that is pulled out in the dark stays one for macOS if its port does not notice the cable. The log and the windows are as if it slept.
- A monitor that changes its list of modes without dropping its line is not noticed.
- A monitor that needs more than ten seconds to raise its line after waking stays black until it is plugged in once more.
- System Information lists no display on its graphics page. macOS looks there only for classes with Apple's names, and this driver does not take them.
- With the firmware's picture a picture can tear: the driver writes into the one picture that is being shown.

## Build and test

`Tools/build.sh Display` builds the kext, `Tools/build.sh test Display` runs the unit tests on the Mac. The driver also reads headers in the folders `BroadcomBCM2712Sound` and `BroadcomBCM2712Watchdog`. It needs neither kext to start.

## Sources

**No source of Linux's drivers was opened for this driver, and nothing was taken from one.** We know of no public document that describes these registers. What is known of them is from our own recordings of what an unchanged Linux writes to the display's registers on a Raspberry Pi 5 with a D0 chip, while the mode changes, ports go off and on and a pointer moves. What each place means is worked out from that, and the driver calculates its values itself, from the timing and the public standards.

**Some numbers could not be calculated.** The driver has them as they were recorded, each group in a file of its own that says so:

| File | What the numbers are |
|---|---|
| `RecordedStrength.hpp` | Nine numbers: how strongly a port drives its signal at fast data rates. For rates up to 202.5 MHz the driver takes what the firmware has left in the port |
| `RecordedPointer.hpp` | Two settings in the list for a pointer: how it is laid over the picture |

Those for sound are in the folder `BroadcomBCM2712Sound`, see [its page](BroadcomBCM2712Sound.md).

| What | From | Licence |
|---|---|---|
| Places and meaning of the ports' and the picture unit's registers, the order of the steps, the waits | Our own recordings, and registers read on Raspberry Pis | - |
| The electrical settings of a port | What the firmware leaves in it, read at each start | - |
| Modes, names and sizes of monitors | VESA's standards for EDID, DMT and DisplayID; CTA-861; HDMI 1.4b and 2.0. The layout of DisplayID's timings also as libdisplay-info and edid-decode read it | Documents; the two programs: MIT |
| The packets to the monitor, colours, scrambling | CTA-861, HDMI 1.4b and 2.0, ITU-R BT.709 | Documents |
| The pins of the monitor's data line | `pinctrl` in [raspberrypi/utils](https://github.com/raspberrypi/utils) | BSD-3-Clause |
| How that line is spoken | The I2C specification; VESA's E-DDC | Documents |
| Which interrupt lines say "plugged in" and "pulled out" | The Pi 5's device tree, as a description of the board | Only facts |
| Keys and numbers in `DisplayProperties.cpp` | IOAVFamily and AppleParavirtGPUIOGPUFamily in the Kernel Debug Kit for macOS 26.5, as seen in the binaries; `IOGraphicsTypes.h` in Apple's SDK; IEC 61966-2-1 for the colours | Nothing was copied |
| Names, order and sizes of Apple's classes, and fields in their objects | IOMobileGraphicsFamily, IOSurface and AppleParavirtGPUIOGPUFamily in the Kernel Debug Kits for macOS 26.5 and 27.3.1, as seen in the binaries | Declarations and offsets only |
| How a picture goes through Apple's class | IOMobileGraphicsFamily, AppleParavirtGPUIOGPUFamily and AppleMobileDispH13G-DFR in the same kit, as seen in the binaries; Apple's published [XNU](https://github.com/apple-oss-distributions/xnu) for the kernel's side | Nothing was copied |
| What macOS asks of a display, and when | The programs of macOS 26.5: read, and watched while they run | - |
