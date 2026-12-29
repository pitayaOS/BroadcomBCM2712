# BroadcomBCM2712HEVC

The Raspberry Pi 5's hardware video decoder for macOS: an IOKit driver in C++, and a helper process in Swift. It decodes HEVC (H.265), Main and Main 10, 4:2:0, in 8 and 10 bits, up to 4096 x 2160.

**This is a preview.** It was tried with our own test programs and a few films. This version, 1.0.0d2, has run on one Pi since 29 December 2026. Longer tests were made with builds before it, all of them called 1.0.0d1. The tables below say which result is whose.

**Programs that decode through macOS's VideoToolbox can use it without knowing of it.** A macOS that runs as a guest gets its decoders from the host, and VideoToolbox knows that by a service in the I/O Registry. This kext offers that service. No file of macOS is changed. What the driver does not take, macOS decodes with the processor, as before.

**H.265 is covered by patents of others.** The licence of this project gives no right to those. Whether you need one is for you to find out.

## What works, and how it was tried

Two Raspberry Pi 5, both with a D0 chip, with macOS 26.5. "Right" means: each picture is bit by bit the one that a decoder in software (FFmpeg's) makes of the same film.

| What | Result | Version |
|---|---|---|
| 132 of our short films, one after the other | All right | **1.0.0d2** |
| 15 films with damaged picture data, and a good one after each | Each picture came or ended with an error, and the good film was right each time | **1.0.0d2** |
| Two films of 1920 x 1080, one after the other, ten plays in all; in four of them the helper was killed again and again, 20 times in all | Of the 18,000 pictures of all ten plays 17,892 right, 108 ended with an error, none was wrong. The films recovered each time | **1.0.0d2** |
| Films of 3840 x 2160 with 10 bits and of 1920 x 1080 with 8 bits in a player, 40 and 60 s | The player got 1,200 of 1,200 and 1,800 of 1,800 pictures. By its own count: the monitor's signal was not recorded | **1.0.0d2** |
| A helper that is too old under the new driver | Refused, and named in the log once. After the right one was installed films were decoded, without a restart | **1.0.0d2** |
| 158 short films, most of them made to try the format's features one by one. Six are by ordinary encoders, with 10 bits, five of those 3840 pixels wide | All right, 4,338 pictures. 42 of the films again with the last build: right | 1.0.0d1, several builds |
| A film of 1920 x 1080, 30 pictures a second, in a player over the whole screen, 60 s. The monitor's signal was recorded | All 1,800 pictures seen, each for two refreshes but the first and the last, with 8 and with 10 bits | 1.0.0d1, an earlier build |
| The same with 8 bits once more | Seen: every one of the 1,744 pictures that the recording covers | 1.0.0d1, the last build |
| The same film in a window, begun 57 times within an hour | 91,438 pictures, none failed, late or left out | 1.0.0d1, an earlier build |
| Eight jumps in a film, and a dragged slider | Each reached its end, no frame failed | 1.0.0d1, an earlier build |
| Two films of 1920 x 1080, one after the other, ten plays in all; in four of them the helper was killed again and again, 25 times in all | Of the 18,000 pictures of all ten plays 17,906 right, 94 ended with an error, none was wrong. The films recovered each time | 1.0.0d1, the last build |
| 17 films with damaged picture data | Every picture before the damage right, and the whole film after it right each time. One gave a wrong picture without an error, see "Known limits" | 1.0.0d1, an earlier build |

**All times and loads below were measured with the processor at 2400 MHz,** that is with the boot argument `bcm2712-full-clocks=1` of [BroadcomBCM2712Clocks](BroadcomBCM2712Clocks.md). Without it the Pi runs at 1500 MHz and the driver is slower, as the processor copies each picture; how much slower we have not measured.

**How long a picture takes,** without anything shown:

| Film | A picture | Version |
|---|---|---|
| 3840 x 2160, 10 bits, 25 Mbit/s, the Pi at rest | 15.1 ms, 66 pictures a second | **1.0.0d2** |
| The same | 15.5 to 15.9 ms | 1.0.0d1, the last build |
| The same, a minute after the desktop has come, while macOS is still busy | 20.1 ms | **1.0.0d2** |
| 3840 x 2160, 10 bits, 88 Mbit/s | 26 ms, 38 a second | 1.0.0d1, an earlier build |
| 1920 x 1080, 1.7 Mbit/s | 3.1 ms | the same |

**In a player, compared with macOS's own decoder.** One Pi with a graphics and a display driver of ours that are not public, an earlier build of 1.0.0d1, one run each. The monitor had 1920 x 1080 at 60 Hz, so the larger film was not shown in its full size:

| Film, 30 pictures a second | Decoder | Came to the player | Seen on the monitor | Of all four cores |
|---|---|---|---|---|
| 1920 x 1080, 8 bits | macOS's | 1800 of 1800 | 1800 | 23 % |
| the same | this driver | 1800 of 1800 | 1800 | 11 % |
| 1920 x 1080, 10 bits | this driver | 1800 of 1800 | 1800 | 13 % |
| 3840 x 2160, 10 bits | macOS's | 549 of 1200 | 433 | 76 % |
| the same | this driver | 1200 of 1200 | 1185 | 30 % |

**At 3840 x 2160 the screen does not show all that the decoder makes.** With later graphics drivers, and later builds of 1.0.0d1, only 814 to 906 of the 1,200 pictures were seen. They were lost behind the player, on the way to the screen. With only the drivers that are public we have no numbers for what reaches a screen.

**In the simulator** (QEMU, macOS 26.5) the chip's part is played by a decoder that knows our recordings and complains about each access that is not in them:

| What | Version |
|---|---|
| 112 recorded films played through VideoToolbox: each of 288,624 accesses is as recorded, and the watchdog's guard was set and taken back 2,140 times each | 1.0.0d2, with BroadcomBCM2712Watchdog 1.0.0d4 |
| A helper that is too old is refused. Without a watchdog that has the guard no register is touched | 1.0.0d2 |
| Several films at once, a helper that sends wrong answers, a decoder that never ends a step | 1.0.0d1, the last build or earlier ones. Not repeated with 1.0.0d2 |

These tests are not public yet. The unit tests are.

## What is not tested or not known

- **This version for longer than some minutes** on a Pi, and on more than one.
- **Sleep.** Neither this kext nor BroadcomBCM2712IOMMU does anything for it. What becomes of the decoder after it nobody has tried.
- **A C1 or C0 chip.** Everything above was on a D0, and so were the recordings.
- **Films in ordinary programs.** We played films with two programs of our own, one of them with macOS's own player classes (AVPlayer). macOS's moving wallpaper came to the decoder by itself. Browsers, the TV app and other players nobody has tried, nor films with copy protection.
- **What players do when a frame ends with an error amid a film.** The driver gives them "bad data" or "malfunction" in place of a wrong picture. Whether a player then goes on, stops or shows a message we have not looked at.
- Several films at once are right in the simulator. On a Pi we have no numbers.

## When macOS decodes by itself

**Whether a film is taken is decided at its start.** If it is not, VideoToolbox takes the next decoder in its list, macOS's own in software, and the program notices nothing. That is so if

- it is not Main, Main 10 or Main Still Picture with 4:2:0, has different depths for brightness and colour, is wider than 4096 or higher than 2160 (so also an upright film of 2160 x 3840), is above level 6.2 or beyond what its own level allows, or has another mark than `hvc1`,
- the program rules out decoders of this kind, for example as it allows only those in a sandbox, or has a decoder of its own,
- its headers cannot be read, or say another size than the program did,
- the helper is not there, does not answer in time, or is too old,
- the firmware does not give the decoder its clock,
- the same program has eight films open already,
- the decoder has not ended a step within 500 ms at any time since macOS's start, or its memory unit has stopped answering. We know no safe way to bring them back, so the decoder is not used again until the next start. Films that are open then end with errors.

**After a good start there is no way back.** What cannot be decoded amid a film ends with an error for that frame.

Because macOS now takes itself for a guest with a decoder, `VTIsHardwareDecodeSupported` says yes for HEVC. A program may choose a heavier film because of that.

## The parts

| Part | What it does |
|---|---|
| `BroadcomBCM2712HEVC` | Takes the films from VideoToolbox, drives the decoder, and copies each picture into the program's buffer |
| [`BroadcomBCM2712IOMMU`](BroadcomBCM2712IOMMU.md) | Gives the decoder the memory that it may reach. Without it nothing is decoded |
| `HEVCHelper`, a process called `helper` | Reads the films' headers |
| [`BroadcomBCM2712Watchdog`](BroadcomBCM2712Watchdog.md) | Its guard restarts the Pi if an access to the decoder never comes back. Without it no register is touched |

**Why there is a helper.** The decoder does not read a film's headers: a program has to, and has to tell it what is in them. Films come from anywhere, and headers are made for mistakes in whoever reads them. So this is not done in the kernel but in a process of its own, in Swift with strict memory safety. Once the driver has taken it, it gives up root, becomes `nobody`, and goes into a sandbox that allows computing and nothing else. It gives back plain numbers, and the driver checks them before a register sees them. It gets the coded frames to read, and never sees a picture.

The driver keeps all that is known of a film. If the helper dies launchd starts the next one, which goes on where the last one was: on a Pi it was there 41 to 48 ms later (1.0.0d1). A frame that was lost with it counts as lost, and what is made from it ends with an error instead of a wrong picture.

A helper has 250 ms for an answer. One frame may take up to 600 ms, shared by the films that are open. A helper that takes longer is ended, and launchd starts the next one. These times are our choice.

## What you need

**macOS 26.5 (25F71), and no other.** The messages of VideoToolbox are Apple's own, and the driver does not check the version: do not update macOS on the Pi. `bcm2712-full-clocks=1` is advised, not required.

**1. All three kexts in the kernel collection,** see [KernelCollection](KernelCollection.md). `Tools/collection.sh` puts them in, and refuses BroadcomBCM2712HEVC without the other two. It also refuses it together with Apple's `AppleVideoToolboxParavirtualization`, which has a class of the same name.

**2. Two nodes in the device tree,** `DeviceTree/hevc.dtsi` and `DeviceTree/iommu.dtsi`, under `arm-io`, beside the watchdog's. **The tree in [pitayaOS/DeviceTrees](https://github.com/pitayaOS/DeviceTrees) has both already:** add them only to a tree that has none, and never twice. `interrupt-parent` in the first is the handle of the interrupt controller in the Pi's tree: put in yours if it is another.

**3. The kernel's function `bcm2712-firmware`,** by which both kexts switch the decoder's clock. [BroadcomBCM2712Mailbox](BroadcomBCM2712Mailbox.md) says how it is called. A kernel that filters has to let these through, all for clock 11:

| Tag | What |
|---|---|
| 0x00038001 | On. The drivers never switch it off |
| 0x00038002 | Its rate: 500,000,000 between films and 910,000,000 while one is open |
| 0x00030001, 0x00030002, 0x00030047 | Its state, its rate, its rate as measured |

The kernel of [pitayaOS/xnu](https://github.com/pitayaOS/xnu) lets them through; we read that in its source on 29 December 2026. If the clock is not on by all of these answers, both kexts leave the hardware alone and say so in the log.

**4. The helper,** see the next section.

**5. The boot arguments** `hevc=decoder iommu=decoder`. Without them both kexts do nothing.

## Installing

`Tools/build.sh` builds every kext and the helper into `build/xcode/Build/Products/Release`. Make the collection from it, see [KernelCollection](KernelCollection.md). A collection that `Tools/collection.sh` made with these two kexts has not been started anywhere yet: those on our Pis were made by an older script. Bring these three files into one folder on the Pi:

- `helper`, from there,
- `HEVCHelper/io.xcr.BroadcomBCM2712HEVC.helper.plist`,
- `Tools/HEVC/install.sh`.

On the Pi, in that folder:

```sh
sudo bash install.sh install    # the helper and its launchd file into their places; launchd starts it, now and with macOS
sudo bash install.sh look       # are the files right, does the helper run, does it fit the driver?
sudo bash install.sh remove     # both files away. Films are then decoded by macOS
```

| Where | What | Owner, mode |
|---|---|---|
| `/Library/Application Support/BroadcomBCM2712HEVC/helper` | The program | root:wheel, 755 |
| `/Library/LaunchDaemons/io.xcr.BroadcomBCM2712HEVC.helper.plist` | launchd's file for it | root:wheel, 644 |

Then start macOS with a collection that has the kexts. For a first start on a new board we took `hevc=look` and no `iommu`: the driver then switches the decoder's clock on, reads two registers under the watchdog's guard, and writes none. On a Pi with a D0 chip the log then says `looked at two registers, 0x444444 0x202, and the decoder is left alone`. After that `hevc=decoder iommu=decoder`.

**Updating: the helper first, then the restart into the new kexts.** A new helper works with older kexts. The driver refuses a helper that is too old for it, and films are then macOS's until the right one is installed. **Going back: the restart into the old kexts first, then the old helper.** `install.sh install` changes nothing while a film is open.

**macOS's moving wallpaper is such a film,** and it comes to this decoder by itself. If `install.sh` says that a film is on the decoder and you see none, choose a still picture in System Settings, Wallpaper, for the moment, or do it over ssh while nobody is logged in. A film that is open when the helper is taken away does not change to macOS's decoder: each of its frames ends with an error until it is closed, or until a helper is there again. On a Pi the wallpaper went on by itself then.

**Try it:** open a film whose mark is `hvc1`, as an `.mp4` or `.mov`, in a program that plays with macOS's own player classes. If `films started` and `pictures` grow (`ioreg`, below), the chip decodes it. A film marked `hev1` goes to macOS.

**Without the driver launchd starts the helper again every second,** also before the restart into the new kexts. If the kexts go for good, use `install.sh remove`.

`install.sh` was tried in a sandbox on a Mac, with pretended system calls. On a Pi it has run once, all three words, with the helper as Xcode builds it: 14 films of 14 right.

**The two kexts that ran on the Pi were built by our own scripts from these sources.** Those that Xcode builds here have the same instructions.

## Boot arguments

| Argument | What it does |
|---|---|
| `hevc=decoder` | **Has to be set.** Drives the decoder. Without `hevc` the kext does not start |
| `iommu=decoder` | **Has to be set, too.** It belongs to [BroadcomBCM2712IOMMU](BroadcomBCM2712IOMMU.md) |
| `hevc=look` | Switches the decoder's clock on, reads two registers, shows them in the log and the registry, and writes none |
| `hevc=map` | For a simulator: all that comes before the first access to a register, and no access |
| `hevchelp=<ms>` | How long the helper has for an answer, 10 to 60000. 250 is the usual |
| `hevcwait=<ms>` | How long one frame may wait for it, shared by the open films, up to 60000. 600 is the usual |
| `hevcsay=<n>` | Writes what the decoder answered to each of the first n pictures into the log. For reports |
| `log-hevc=<n>` | 1 only errors and basic lines, 2 more detail, the usual. `pilog=<n>` is the same for every driver that prints through `PiLog/` |

## What the log and the registry say

`sudo dmesg | grep BroadcomBCM2712HEVC` after a good start:

- `decoder: BCM2712; the helper has 250 ms`: the driver is ready.
- `the helper is 1.0.0d2, the driver 1.0.0d2`: the helper has come. If these two differ, see "Installing".

| Line | What it means |
|---|---|
| `THE HELPER IS TOO OLD: ...` | Install the one that was built with these kexts. The line comes once, the count `helpers too old` goes on |
| `the decoder's clock is not known to be on: the decoder is left alone` | The kernel's function is missing, or does not let the tags above through |
| `no guard: the decoder is left alone` | The watchdog's driver has no guard, or did not give it |
| `this node is not the decoder's: left alone` | The node names other registers |
| `the decoder's clock did not come to its rate: this film is left to macOS` | The firmware did not switch to 910 MHz. The next film tries it again |
| `no memory, no interrupt, or an IOMMU block that does not answer: ...` | One of the three. The lines of BroadcomBCM2712IOMMU may say more |
| Neither of the two good lines, and none of these | The node is missing or another driver has it, `hevc=decoder` is not set, or the watchdog's or the IOMMU's service has not come |
| `ANSWERS NOT AS KNOWN: ...` | The decoder said something that is in no recording. A damaged film does that. If a good one does, please report the line |
| `THE DECODER IS NOT USED AGAIN: ...` | It is stuck. macOS decodes until its next start |

`ioreg -rc BroadcomBCM2712HEVCDriver -d 1 -w 0` has `Decoder`, the numbers since macOS's start:

| Number | What |
|---|---|
| `films started`, `films not started` | Taken, and left to macOS. If `films started` grows when you open a film, this driver decodes it |
| `pictures`, `frames failed` | Given to programs, and ended with an error |
| `skipped` | Pictures that cannot be shown after a jump, as the standard has it. No error |
| `helper too late`, `helpers ended`, `helpers` | How often it did not answer in time, how often the driver ended it, how many there have been |
| `pictures with an answer not as known` | See the log line above |
| `stuck` | 1: the decoder is not used again |
| `first steps`, `second steps`, `copies`, each with `us in all` and `us the longest` | How long the decoder's two steps and the copy took, in microseconds |
| `driver's version`, `helper's version` | The number behind `1.0.0d` |

## Known limits

**Damaged films.** The driver would rather end a picture with an error than show a wrong one, and after a lost key picture it decodes nothing until the next. It does the same where a slice is missing or broken amid a picture and dependent slices follow, so such a place can cost more than one picture. Not all damage can be seen, though. **A film that is damaged in one of these ways can show wrong pictures without an error:**

- Headers that are whole and say something wrong. A film whose headers said 10 bits and whose data had 8 gave a wrong picture. In the other 16 films that we damaged on purpose the decoder or the helper noticed it (1.0.0d1).
- A key picture, or a set of parameters, that lies wholly behind a place where the frame is cut off.
- A key picture whose type and first slice are both broken, in a frame without sets of parameters. What follows may be made from an older picture, until the next key picture.
- A set of parameters whose damaged header says that it is something a decoder ignores.

The other way round, a film that has its sets of parameters only at its beginning, and loses track of them by damage, can end with errors to its end. Opening it again helps.

**What it refuses, though the standard allows it,** at a film's start or, amid a film, with an error: a set of parameters above 4,096 bytes (but for a video parameter set amid a film, which is only ignored), a frame above 10 MiB, different depths for brightness and colour, and a Main film that carries the extension for screen contents.

**Others:**

- A film that changes its size or depth within has only errors from there on.
- A few rare features stood in very few of the films that we recorded, among them long-term reference pictures, and rows that are decoded apart in a very narrow picture. They are right in the films that we have, and may be wrong in others.
- If a program jumps forward and does not say so, a picture may be made from a wrong one. macOS's own player says so.
- One picture is decoded at a time, whoever it is for. A film with 240 large pictures a second is too much for the chip.
- Each picture is copied by the processor, as the decoder lays it out in strips. At 3840 x 2160 that took about 9 ms (1.0.0d1). It runs beside the next picture.
- The driver keeps up to 16 of a film's buffers ready, and up to 512 MiB of all films. After a second without use they go back.
- The messages between VideoToolbox and a host are Apple's own and not documented. They are those of macOS 26.5; another version may have others.
- The watchdog's guard is set while the decoder works. A kernel that hangs or is halted by a debug probe in that moment restarts the Pi after 15 seconds, also with `wdt=-1`.

## Build and test

`Tools/build.sh HEVC` builds the two kexts and the helper, `Tools/build.sh test HEVC` runs the unit tests on the Mac.

Xcode's analyzer warns at three places about reference counts, and we take all three for false alarms: `toss()` gives up a reference that it was handed, `IOSurfaceRoot::root()` gives an object that IOSurface keeps, and BroadcomBCM2712IOMMU's `map()` keeps the memory on purpose until it is taken back.

| File | What |
|---|---|
| `Decoder.hpp` | The core: from a picture's numbers to the picture. No kernel header, so the tests can run it |
| `List.hpp`, `Registers.hpp` | What is written to the decoder: a list in memory, and the registers of its two steps |
| `Strips.hpp` | How a picture lies in the decoder's memory, and the copy out of it |
| `Hardware.hpp` | Memory, interrupt and time limit on the real chip |
| `Video.cpp`, `Messages.h`, `Atoms.hpp`, `Lists.h` | The talk with VideoToolbox |
| `Talk.hpp`, `Wire.h`, `Lost.h`, `Layout.h` | The talk with the helper |
| `BroadcomBCM2712HEVC.cpp` | The kext: its threads, the helper's connection, the numbers |
| `RecordedValues.hpp` | The recorded values, see below |
| `HEVCHelper/` | The helper. `Parser/` reads the headers, and has no unsafe pointer |

## Sources

| What | From |
|---|---|
| What has to be written to the decoder, in which order, and what it answers | **Our recordings:** what Linux wrote to the decoder and read from it on a Raspberry Pi 5 while it played test films. Which number stands for what we worked out from them, by comparing films. **Linux's driver was not read,** nor was any other driver for this decoder. There is no code of others here |
| 465 values in `RecordedValues.hpp` | 462 are the standard's start values, in an order that is from the recordings. For 461 of them the recordings alone allow only one value; the last one rests on the standard. 3 are values of one status register, as they were recorded, and nobody has explained to us what they mean |
| How the headers of a film are read | The standard, ITU-T H.265, version 9 of September 2023 |
| Addresses, interrupt, the clock's number | The Pi 5's device tree, as its firmware hands it to a kernel, read as a description of the board |
| The tags for the clock | The recordings, and the wiki of Raspberry Pi's firmware |
| The messages of VideoToolbox, and the names of the two classes that it looks for | Seen in the programs of macOS 26.5. Apple publishes nothing about them |
| Functions of IOSurface in the kernel | Their names in the Kernel Debug Kit for 26.5. Declarations only |
| All else of macOS | Apple's published headers |

To check the results we ran HM, the standard's reference decoder, and FFmpeg as programs. HM's source was also read, for the start of the context variables. No code of either is here. See [CREDITS](../CREDITS.md).
