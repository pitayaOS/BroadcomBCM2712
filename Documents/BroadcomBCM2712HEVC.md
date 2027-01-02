# BroadcomBCM2712HEVC

The Raspberry Pi 5's hardware video decoder for macOS: an IOKit driver in C++, and a helper process in Swift. It decodes HEVC (H.265), Main and Main 10, 4:2:0, in 8 and 10 bits, up to 4096 x 2160.

**This is a preview.** Read "What does not work today" before you rely on it.

**Programs that decode through macOS's VideoToolbox can use it without knowing of it.** A macOS that runs as a guest in a virtual machine gets its decoders from the host, and VideoToolbox knows that by a service in the I/O Registry. This kext offers that service. No file of macOS is changed. What the driver does not take, macOS decodes with the processor, as before.

**H.265 is covered by patents of others.** The licence of this project gives no right to those. Whether you need one is for you to find out.

## What works

- **Films in HEVC Main and Main 10, 8 and 10 bits, up to 3840 x 2160,** in programs that play with macOS's own player classes (AVPlayer), or ask VideoToolbox themselves. Each picture is bit by bit the one that a decoder in software makes of the same film.
- **macOS's moving wallpaper.** It comes to this decoder by itself.
- **Jumps** in a film, also with a dragged slider.
- **Damaged films.** A picture that cannot be decoded ends with an error, and the film goes on at its next key picture. For what cannot be seen, see "Known limits".
- **The helper may die at any time.** launchd starts the next one, and a film that is open goes on.

**How fast it is,** with the processor at 2400 MHz, where [BroadcomBCM2712Clocks](BroadcomBCM2712Clocks.md) keeps it by itself. Without that driver, or with its boot argument `bcm2712-full-clocks=0`, the Pi runs at 1500 MHz and this driver is slower, as the processor copies each picture:

| Film | A picture takes |
|---|---|
| 3840 x 2160, 10 bits, 25 Mbit/s | 15 ms, so 66 pictures a second; some 20 ms while macOS is busy after its start |
| 3840 x 2160, 10 bits, 88 Mbit/s | 26 ms, 38 a second |
| 1920 x 1080, 1.7 Mbit/s | 3 ms |

A film of 1920 x 1080 with 30 pictures a second takes about half of the processor's time that macOS's own decoder takes for it. At 3840 x 2160 and 30 pictures a second macOS's own decoder does not keep up on a Pi 5, and this one does.

## What does not work today

- **macOS 26.5 (25F71) and 26.7.5 (25G450),** and 27.3.1 (26C91) as an experiment: on a D0 chip the decoder begins, and the small picture that is built into the helper comes out right. On 27.3.1 QuickTime Player plays a film of 3840 x 2160 at 30 pictures a second with the decoder; on 26.7.5 films are not tried, and a C1 on neither. Any other version may talk to the driver in another way, see "What you need".
- **At 3840 x 2160 not every picture may reach the screen.** The decoder makes them in time, but some can be lost behind the player, on the way to the screen.
- **A C0 chip** is not tried. The driver treats it like a C1. Boards with a C1 or a D0 work; [BroadcomBCM2712GPIO](BroadcomBCM2712GPIO.md) says how to tell them apart.
- **Sleep** is experimental. On a D0 with macOS 27.3.1 a film that plays in QuickTime Player when the Pi falls asleep stands still after the wake, and the Play button starts it again. A film that is opened after the wake plays as before. Hibernation is not supported: the decoder loses its settings, and neither this kext nor BroadcomBCM2712IOMMU makes them again.
- **Browsers, the TV app and other players** are experimental. On macOS 27.3.1 Safari decodes films with the processor, as its rules there allow it such a decoder only in a virtual machine: smooth up to 2560 x 1440 at 30 pictures a second, while at 3840 x 2160 most pictures are missing. QuickTime Player uses the decoder. Films with copy protection are not supported.
- **If a frame ends with an error amid a film,** the program hears "bad data" or "malfunction" in place of a wrong picture. Whether it then goes on, stops or shows a message is its own affair.

## When macOS decodes by itself

**Whether a film is taken is decided at its start.** If it is not, VideoToolbox takes the next decoder in its list, macOS's own in software, and the program notices nothing. That is so if

- it is not Main, Main 10 or Main Still Picture with 4:2:0, has different depths for brightness and colour, is wider than 4096 or higher than 2160 (so also an upright film of 2160 x 3840), is above level 6.2 or beyond what its own level allows, or has another mark than `hvc1`,
- the program rules out decoders of this kind, for example as it allows only those in a sandbox, or has a decoder of its own,
- its headers cannot be read, or say another size than the program did,
- the helper is not there, does not answer in time, or is too old,
- the decoder has not begun yet, or is left alone in this start of macOS, see the next section,
- the firmware does not give the decoder its clock,
- the same program has eight films open already,
- the decoder has not ended a step within 500 ms at any time since macOS's start, or its memory unit has stopped answering. We know no safe way to bring them back, so the decoder is not used again until the next start. Films that are open then end with errors.

**After a good start there is no way back.** What cannot be decoded amid a film ends with an error for that frame.

Because macOS takes itself for a guest with a decoder, `VTIsHardwareDecodeSupported` says yes for HEVC. A program may choose a heavier film because of that.

## When the decoder is touched

**No boot argument is needed.** With both kexts, their nodes in the device tree and the helper in place, the driver works by itself.

**While macOS starts, neither kext touches a register or the decoder's clock.** Both read the device tree, find out which chip this is, and wait. The decoder begins when macOS is up and the helper has come:

1. The helper writes a note to the disk: the decoder begins.
2. The kexts switch the decoder's clock on, set the watchdog's guard, and start the memory unit and the decoder.
3. The decoder makes one small picture that is built into the helper, a drawing of our own. It has to be right to the last bit.
4. The helper writes into its note that this Pi goes on. If the picture was right, films are taken from here on.

Until then, and if any of this goes wrong, macOS decodes films with the processor. What went wrong is not tried again before macOS's next start. Without the helper the decoder is never touched.

**If the Pi stops while the decoder begins,** the watchdog restarts it after 15 seconds, and the note says at the next start what happened. That start leaves the decoder alone. The one after it tries once more. If that one ends the same way, the decoder stays off until `install.sh install` or `install.sh on`. So a decoder that stops the Pi costs two starts, and never two in a row. A power cut in that moment looks the same: macOS then decodes films with the processor for one start.

**`hevc=off` switches the driver off** before macOS is up, and needs no file on the disk. Then neither kext touches anything.

## The parts

| Part | What it does |
|---|---|
| `BroadcomBCM2712HEVC` | Takes the films from VideoToolbox, drives the decoder, and copies each picture into the program's buffer |
| [`BroadcomBCM2712IOMMU`](BroadcomBCM2712IOMMU.md) | Gives the decoder the memory that it may reach. Without it nothing is decoded |
| `HEVCHelper`, a process called `helper` | Lets the decoder begin, and reads the films' headers |
| [`BroadcomBCM2712Watchdog`](BroadcomBCM2712Watchdog.md) | Its guard restarts the Pi if an access to the decoder never comes back. Without it no register is touched |

The driver keeps all that is known of a film. If the helper dies launchd starts the next one, which goes on where the last one was, some 50 ms later. A frame that was lost with it counts as lost, and what is made from it ends with an error instead of a wrong picture.

A helper has 250 ms for an answer. One frame may take up to 600 ms, shared by the films that are open. A helper that takes longer is ended, and launchd starts the next one. These times are our choice.

## What it does to security

- **Films' headers are not read in the kernel.** The decoder does not read them: a program has to, and has to tell it what is in them. Films come from anywhere, and headers are made for mistakes in whoever reads them. So a process of its own does it, the helper, in Swift with strict memory safety.
- **The helper has no rights when it reads a film.** launchd starts it as root. As root it opens its connection to the driver, lets the decoder begin with the picture that is built into it, and writes its note, one line in a file of its own. Then it gives up root, becomes `nobody`, and goes into a sandbox that allows computing and nothing else: no files, no network. Only after that does it get the first bytes of a film. It reads the coded frames, and never sees a picture.
- **The driver believes nothing of what the helper says.** It gives back plain numbers, and the driver checks them before a register sees them.
- **Every program can talk to the driver,** also one in a sandbox, as VideoToolbox does it inside the program. What a program sends is checked, and there are bounds for its films, frames and memory. But it is more of the kernel that a hostile program can reach than without this driver.
- **The decoder reaches memory by itself.** BroadcomBCM2712IOMMU gives it only that of the films. Whether the block stops an access to any other place is not known; [its page](BroadcomBCM2712IOMMU.md) says what the driver does about that.
- **VideoToolbox takes the Pi for a guest in a virtual machine.** It asks this driver for encoders and the like as well, and hears that there are none.
- Like every kext here it needs a Pi that starts a kernel collection of your own making. Without this driver nothing of the above is there, and macOS decodes films by itself.

## What you need

**A Raspberry Pi 5, with a C1 or a D0 chip.** The device tree has to say which one it is: `pin-layout` in the node `gpio` is `c0` for a C0 or C1 and `d0` for a D0, see [BroadcomBCM2712GPIO](BroadcomBCM2712GPIO.md). Without that entry it leaves the decoder alone.

**macOS 26.5 (25F71) or 26.7.5 (25G450).** macOS 27.3.1 (26C91) is experimental and needs a helper that is built for it, see "Installing". No other version is supported: the messages of VideoToolbox are Apple's own, and the driver does not check the version, so do not update macOS on the Pi to another one while you use it. [BroadcomBCM2712Clocks](BroadcomBCM2712Clocks.md) is advised, not required.

**1. All three kexts in the kernel collection,** see [KernelCollection](KernelCollection.md). `Tools/collection.sh` puts them in, and refuses BroadcomBCM2712HEVC without the other two. It also refuses it together with Apple's `AppleVideoToolboxParavirtualization`, which has a class of the same name.

**2. Two nodes in the device tree,** `DeviceTree/hevc.dtsi` and `DeviceTree/iommu.dtsi`, under `arm-io`, beside the watchdog's. **The tree in [pitayaOS/DeviceTrees](https://github.com/pitayaOS/DeviceTrees) has both already:** add them only to a tree that has none, and never twice. `interrupt-parent` in the first is the handle of the interrupt controller in the Pi's tree: put in yours if it is another.

**3. The kernel's function `bcm2712-firmware`,** by which both kexts switch the decoder's clock. [BroadcomBCM2712Mailbox](BroadcomBCM2712Mailbox.md) says how it is called. A kernel that filters has to let these through, all for clock 11:

| Tag | What |
|---|---|
| 0x00038001 | On. The drivers never switch it off |
| 0x00038002 | Its rate: 500,000,000 between films and 910,000,000 while one is open |
| 0x00030001, 0x00030002, 0x00030047 | Its state, its rate, its rate as measured |

The kernel of [pitayaOS/xnu](https://github.com/pitayaOS/xnu) lets them through. If the clock is not on by all of these answers, both kexts leave the hardware alone and say so in the log.

**4. The helper,** see the next section.

## Installing

`Tools/build.sh` builds every kext and the helper into `build/xcode/Build/Products/Release`. Make the collection from it, see [KernelCollection](KernelCollection.md). For macOS 27.3.1 it is `MACOS=27 Tools/build.sh`, and the folder is `build/xcode-27/Build/Products/Release`: the kexts of this decoder are the same for both, but **the helper is not. macOS 27 ends the one for macOS 26,** and `install.sh` says so and does not install it. Bring these three files into one folder on the Pi:

- `helper`, from there,
- `HEVCHelper/io.xcr.BroadcomBCM2712HEVC.helper.plist`,
- `Tools/HEVC/install.sh`.

On the Pi, in that folder:

```sh
sudo bash install.sh install    # the helper and its launchd file into their places; launchd starts it, at once and with macOS
sudo bash install.sh look       # are the files right, does the helper run, does it fit the driver, does the decoder work? If not, why
sudo bash install.sh off        # films are decoded by macOS, until its next start
sudo bash install.sh on         # the decoder is used again; also one that is left alone after two starts that ended
sudo bash install.sh remove     # the files away. Films are then decoded by macOS
```

| Where | What | Owner, mode |
|---|---|---|
| `/Library/Application Support/BroadcomBCM2712HEVC/helper` | The program | root:wheel, 755 |
| `/Library/LaunchDaemons/io.xcr.BroadcomBCM2712HEVC.helper.plist` | launchd's file for it | root:wheel, 644 |
| `/Library/Application Support/BroadcomBCM2712HEVC/begun` | The helper's own note, see "When the decoder is touched". `install`, `on` and `remove` take it away | root:wheel, 644 |

Then start macOS with a collection that has the kexts. `install.sh look` says `decoder: works` once the decoder has begun.

**Updating: the helper first, then the restart into the new kexts.** A new helper works with older kexts. The driver refuses a helper that is too old for it, and films are then macOS's until the right one is installed. **Going back: the restart into the old kexts first, then the old helper.** Kexts before 1.0.0d3 work only with the boot arguments `hevc=decoder iommu=decoder`. `install.sh install` changes nothing while a program has a film open.

**macOS's moving wallpaper is a film, too,** and it comes to this decoder by itself. Where it is in the way, `install.sh` ends its process, and macOS starts it again within seconds. A film of another program that is open when the helper is taken away does not change to macOS's decoder: each of its frames ends with an error until it is closed, or until a helper is there again. `install.sh remove` says so if there is one.

**Try it:** open a film whose mark is `hvc1`, as an `.mp4` or `.mov`, in a program that plays with macOS's own player classes. If `films started` and `pictures` grow (`ioreg`, below), the chip decodes it. A film marked `hev1` goes to macOS.

**Without the driver the helper does nothing:** it looks for the driver for a minute, and then sleeps until macOS's next start. If the kexts go for good, use `install.sh remove`.

## Boot arguments

None is needed. These are for switching the driver off, for tests and for the log:

| Argument | What it does |
|---|---|
| `hevc=off` | The driver does not start. [BroadcomBCM2712IOMMU](BroadcomBCM2712IOMMU.md) then touches nothing either |
| `hevc=decoder` | Together with `iommu=decoder`: drives the decoder also if the device tree does not name the chip. For tests |
| `hevc=look` | While macOS starts, switches the decoder's clock on, reads two registers under the watchdog's guard, shows them in the log and the registry, writes none, and leaves the decoder alone. The log says `looked at two registers, 0x444444 0x202, and the decoder is left alone` |
| `hevc=map` | For a simulator: all that comes before the first access to a register, and no access |
| `log-hevc=<n>` | 1 only errors and basic lines, 2 more detail, the usual, 3 also a short wait before the first accesses, so that the last line on the serial port names one that never came back. `pilog=<n>` is the same for every driver that prints through `PiLog/` |

With any other word behind `hevc=` the driver says so in the log and leaves the decoder alone; `hevc=on` is the same as none. `BroadcomBCM2712HEVC/BroadcomBCM2712HEVC.hpp` describes three more, for the helper's time limits and for reports.

## What the log and the registry say

`/usr/bin/log show --last boot --style compact --predicate 'eventMessage BEGINSWITH "BroadcomBCM2712HEVC"'`, for an administrator and without `sudo` (`dmesg` loses the start within minutes). After a good start:

- `waits for IOWatchdog`, then `waits for BroadcomBCM2712IOMMUDriver`: the driver looks for the watchdog's guard and the memory unit.
- `waits for the helper, and touches nothing before; it has 250 ms for an answer`: the driver is ready, and the decoder has not begun.
- `the decoder works: its first picture is right, after ... ms`: the decoder has begun.
- `the helper is 1.0.0d4, the driver 1.0.0d4`: the helper is ready for films. If these two differ, see "Installing".

If the last one is missing, the last line that is there says how far it came.

| Line | What it means |
|---|---|
| `THE HELPER IS TOO OLD: ...` | Install the one that was built with these kexts. The line comes once, `helpers too old` counts each try |
| `the device tree does not say which step of the chip this is ...` | `pin-layout` in the node `gpio` is missing, or is neither `d0` nor `c0` |
| `the boot argument is none that is known: ...` | There is another word behind `hevc=` than those above |
| `...: the decoder is left alone until macOS's next start, and films are decoded by the processor` | The decoder has not begun as it has to. What stands before it is the reason, see below |
| `THE LAST START ENDED WHILE THE DECODER BEGAN: ...` | The decoder is left alone in this start, and tried once more in the next |
| `TWO STARTS ENDED WHILE THE DECODER BEGAN: ...` | It stays off until `install.sh install` or `install.sh on` |
| `the helper could not write its note to the disk, ...` | Without the note the decoder is not touched |
| `THE WATCHDOG COULD NOT BE TAKEN BACK: this Pi will start anew` | The guard runs and cannot be stopped |
| `this node is not the decoder's: left alone` | The node names other registers |
| `the decoder's clock did not come to its rate: this film is left to macOS` | The firmware did not switch to 910 MHz. The next film tries it again |
| `ANSWERS NOT AS KNOWN: ...` | The decoder said something that is in no recording. A damaged film does that. If a good one does, please report the line |
| `THE DECODER IS NOT USED AGAIN: ...` | It is stuck. macOS decodes until its next start |
| No line at all | The node is missing or another driver has it, or `hevc=off` is set |

These are the reasons why the decoder does not begin:

| Reason | What it means |
|---|---|
| `the decoder's memory unit did not start` | The lines of [BroadcomBCM2712IOMMU](BroadcomBCM2712IOMMU.md) say why |
| `the decoder's clock is not known to be on` | The kernel's function is missing, or does not let the tags above through |
| `the decoder's clock did not come to its rate` | The firmware did not switch to 910 MHz |
| `no guard` | The watchdog's driver has no guard, or did not give it |
| `no memory, no interrupt, or a memory unit that does not answer` | One of the three |
| `the decoder did not make its first picture` | The line before says what the decoder answered. Please report both |
| `THE DECODER'S FIRST PICTURE IS WRONG` | Please report it, with the line before |

`install.sh look` shows the reason too. In the registry it is `left alone`, at the driver, or at the node in the device tree if the driver does not run.

`ioreg -rc BroadcomBCM2712HEVCDriver -d 1 -w 0` has `Decoder`, the numbers since macOS's start:

| Number | What |
|---|---|
| `begun` | 2: the decoder works. 0: it has not begun, or is left alone. 1: it is beginning. 3: something went wrong |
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

- Headers that are whole and say something wrong, for example 10 bits where the data have 8. In most such cases the decoder or the helper notices it.
- A key picture, or a set of parameters, that lies wholly behind a place where the frame is cut off.
- A key picture whose type and first slice are both broken, in a frame without sets of parameters. What follows may be made from an older picture, until the next key picture.
- A set of parameters whose damaged header says that it is something a decoder ignores.
- A frame that holds two pictures, which no correct film has, if the second has lost its first slice and only dependent slices are left of it. A later picture may then be made from a wrong one.

The other way round, a film that has its sets of parameters only at its beginning, and loses track of them by damage, can end with errors to its end. Opening it again helps.

**What it refuses, though the standard allows it,** at a film's start or, amid a film, with an error: a set of parameters above 4,096 bytes (but for a video parameter set amid a film, which is only ignored), a frame above 10 MiB, different depths for brightness and colour, and a Main film that carries the extension for screen contents.

**Others:**

- A film that changes its size or depth within has only errors from there on.
- A few rare features rest on very few recorded films, among them long-term reference pictures, and rows that are decoded apart in a very narrow picture. Films with them may come out wrong.
- If a program jumps forward and does not say so, a picture may be made from a wrong one. macOS's own player says so.
- One picture is decoded at a time, whoever it is for. A film with 240 large pictures a second is too much for the chip.
- Each picture is copied by the processor, as the decoder lays it out in strips. At 3840 x 2160 that takes about 9 ms. It runs beside the next picture.
- The driver keeps up to 16 of a film's buffers ready, and up to 512 MiB of all films. After a second without use they go back.
- The messages between VideoToolbox and a host are Apple's own and not documented. The driver knows those of macOS 26.5; 26.7.5 and 27.3.1 have the same.
- The note on the disk is only about the decoder's first picture. If a film stops the Pi, the next start uses the decoder again, and a film that macOS opens by itself, as the moving wallpaper is, can stop it anew. `hevc=off` or `install.sh remove` is the way out.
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
| `HEVCHelper/` | The helper. `Parser/` reads the headers, and has no unsafe pointer. `Note.swift` decides when the decoder begins |
| `Tools/HEVC/trial.py` | Makes `HEVCHelper/FirstPicture.swift`, the decoder's first picture |

## Sources

| What | From |
|---|---|
| What has to be written to the decoder, in which order, and what it answers | **Our recordings:** what Linux wrote to the decoder and read from it on a Raspberry Pi 5 while it played test films. Which number stands for what we worked out from them, by comparing films. **Linux's driver was not read,** nor was any other driver for this decoder. There is no code of others here |
| 465 values in `RecordedValues.hpp` | 462 are the standard's start values, in an order that is from the recordings. For 461 of them the recordings alone allow only one value; the last one rests on the standard. 3 are values of one status register, as they were recorded, and what they mean is not known |
| How the headers of a film are read | The standard, ITU-T H.265, version 9 of September 2023 |
| The decoder's first picture, `HEVCHelper/FirstPicture.swift` | Our own drawing: `Tools/HEVC/trial.py` draws it and has FFmpeg with x265 encode it. What has to come out is what HM makes of it, and FFmpeg agrees |
| Addresses, interrupt, the clock's number | The Pi 5's device tree, as its firmware hands it to a kernel, read as a description of the board |
| The tags for the clock | The recordings, and the wiki of Raspberry Pi's firmware |
| The messages of VideoToolbox, and the names of the two classes that it looks for | Seen in the programs of macOS 26.5, and compared with those of 26.7.5 and 27.3.1. Apple publishes nothing about them |
| Functions of IOSurface in the kernel | Their names in the Kernel Debug Kits for 26.5, 26.7.5 and 27.3.1. Declarations only |
| All else of macOS | Apple's published headers |

HM, the standard's reference decoder, and FFmpeg serve as programs to check the results. HM's source was also read, for the start of the context variables. No code of either is here. See [CREDITS](../CREDITS.md).
