# BroadcomBCM2712Sound

Sound over the Raspberry Pi 5's HDMI ports for macOS: an IOKit driver in C++, on Apple's IOAudioFamily. Each port whose monitor takes sound becomes a sound device of macOS's, called HDMI, or HDMI 1 for the second port.

**Without such a port macOS still has a sound device,** called No Speaker. It plays nothing and keeps the right time, so a film with sound runs as if somebody listened. It needs no hardware, no node, no boot argument and no other driver.

**Sound that is heard needs [BroadcomBCM2712Display](BroadcomBCM2712Display.md).** The port belongs to that driver: it finds out whether the monitor takes sound, and sets up the port's part of it. This one has the ring of samples, and the channel of the DMA that brings them to the port.

**Stereo only,** 16 bits, 48,000 and 44,100 Hz. macOS's volume and mute work. **At first the volume is at full level:** turn the monitor or the amplifier down before the first sound.

## What works

On a Pi with a D0 chip, at HDMI 0. "Works" is said by recordings of what comes out of the port; what a monitor or receiver makes of it is not tried with each:

| What | State |
|---|---|
| Sound at 48,000 and 44,100 Hz, also short tones | Works |
| macOS's volume and mute | Works: half the volume is 14 dB quieter and a quarter 24 dB, as macOS says it, mute is silent, and nothing clicks at a change |
| Films with sound, also in Safari | Experimental |
| Sound that goes on through another mode, the dark and the waking | Experimental |
| Short sounds after a pause, after the display was dark, after a restart and after a sleep of the system | Works: whole from the beginning to the end, without a click. See "Between two sounds" |
| A monitor that is pulled out and comes back while sound plays | Experimental |

The rest:

| What | State |
|---|---|
| HDMI 1, and both ports at once | Experimental. macOS gets the sound device for HDMI 1, but **it is not known whether anything is heard there** |
| No Speaker, the device that plays nothing | Experimental |
| Sound that is heard, on a Pi with a C1 chip | **Not supported.** macOS has No Speaker there |
| More than two channels, 24 bits, other rates, compressed sound | Not supported |

## No Speaker

A Mac always has a speaker, and programs count on it: without any output Safari stops each film that has sound. So this device is there from the start of macOS to its end, whatever is plugged in.

- **macOS chooses it by itself only if there is no other output.** HDMI, USB and Bluetooth come before it. So when a monitor with speakers comes, the sound goes there without anybody's doing.
- If you choose it yourself in System Settings, macOS remembers that as it does with any device, and stays with it until you choose another one.
- While nobody plays, it does nothing at all. While somebody does, the driver wakes about three times a second to tell macOS the time.
- AirPlay is not chosen by macOS in its place: nothing is sent to a speaker in the house that nobody has asked for.
- `bcm2712-silent-sound=0` switches it off, for tests.

**With a system counter faster than 24 MHz it stays away,** and the log says so: macOS then starts no sound at any device, and each program that tries would wait some seconds in vain. See the counter below.

## What you need

For No Speaker only this kext, Apple's `com.apple.iokit.IOAudioFamily`, and the system counter of 24 MHz. For sound that is heard all of this:

- **A Pi with a D0 chip.** On a C1 chip the port cannot be the display driver's own, so there is only No Speaker. [BroadcomBCM2712GPIO](BroadcomBCM2712GPIO.md) says how to tell the chips apart.
- A kernel collection with this kext, BroadcomBCM2712Display, Apple's `com.apple.iokit.IOAudioFamily`, and a watchdog driver that has a guard: [BroadcomBCM2712Watchdog](BroadcomBCM2712Watchdog.md).
- The node `sound` in the device tree. No boot argument is needed.
- A system counter of 24 MHz (`sysctl hw.tbfrequency` says 24000000). With a faster one macOS starts no sound, whatever the driver does. The Pi 5's own runs at 54 MHz. [planckBoot](https://github.com/pitayaOS/planckBoot) sets it to 24 MHz and changes the device tree to match: leave 54 MHz in the tree that you give it. With another loader both are yours to do, before the kernel starts.

| Boot argument | What it does |
|---|---|
| `bcm2712-display-modes=0` | Only No Speaker: just a port of the display driver's own carries sound. [Its page](BroadcomBCM2712Display.md) says when it has them; it needs no argument for that |
| `bcm2712-hdmi-sound=0` | No sound over HDMI. BroadcomBCM2712Display reads it |
| `bcm2712-silent-sound=0` | No Speaker is not there |

### The node

It stands at the root of the tree, not under `arm-io`. The trees for macOS in [DeviceTrees](https://github.com/pitayaOS/DeviceTrees) have it already: add it only to a tree that has none, never twice. Both ports are always in it, HDMI 0 first. For a Pi with a D0 chip:

```
sound {
    name = "sound";
    dma-channels = <0x00010700 0x10 0x00010800 0x10>;
    dma-requests = <0x41fa000c 0x41fa000d>;
};
```

| Property | Meaning |
|---|---|
| `dma-channels` | Where the registers of the two DMA channels lie, 64 bits for each port, **the low half first**: 0x1000010700 is channel 7, 0x1000010800 channel 8. Taken are two different channels from 6 to 11, that is 0x1000010600 to 0x1000010b00 |
| `dma-requests` | One cell for each port: bits 0 to 4 say which request of the DMA the port raises, bits 16 to 23 how urgent the channel is |

- **Take `dma-requests` from your own Pi's tree,** as its firmware hands it to a kernel: the cell behind the controller in `dmas` of each HDMI port's node. The C1 chip has other numbers than the D0. Under Linux you find them below `/proc/device-tree`.
- HDMI 0 plays with channel 7, which Linux uses for it, too. Whether channel 8 plays at HDMI 1 is not known.
- What does not fit is refused with a line in the log, and then nothing is mapped or written. So is a channel that is already running when the driver starts: it is somebody else's.

### The guard

If a block of the chip has no clock, the first access to it can hang the whole board, and no code gets out of that. So the driver lets the watchdog be armed for 15 seconds, touches the DMA channel for the first time, and has the watchdog taken back. It does the same when the port begins with sound for the first time. If the board hangs there, it restarts by itself.

It asks any driver that is built on Apple's class `IOWatchdog`, by the call in [GuardCalls.h](../BroadcomBCM2712Watchdog/GuardCalls.h). That works with the boot argument `wdt=-1`, too. **Without a guard it touches nothing, there is no sound over HDMI,** and the log says `nobody guards what is touched for the first time`.

**Look at the log after the first start.** The lines of this kext begin with `BroadcomBCM2712Sound:`, those of the display with `BroadcomBCM2712Display:`.

| Line | Meaning |
|---|---|
| `a silent device is there: macOS takes it if there is no other output` | No Speaker is there |
| `no silent sound device: ...` | It is not, with the reason |
| `port 0: 2 channels at 48000 and 44100 Hz, request 12` | The device is there |
| `port 0: sound at 48000 Hz, N ..., CTS ...: done` | From the display driver: the port sends sound. `again` after each time that it was lit |
| `port 0: the channel's bits 8 and 9 were ... before its first reset and are ... after it` | Only to know, see "Known limits" |
| `port 0: the monitor says nothing of sound` | From the display driver: no device for this port |
| `the device tree names no channel for the port: no sound` | The node is missing, or one of its properties has another length |
| `the device tree's node is wrong, ...: no sound` | With the reason |
| `somebody else uses the channel, ...: no sound` | Name another channel in the node |
| `nobody guards what is touched for the first time (the watchdog: 0x...): no sound` | No watchdog driver, or none with a guard |
| `port 0: the machine sleeps, and the sound has ended`, `port 0: the machine is awake` | Around each sleep of the whole machine |
| `port 0 does not begin: 0x...` | The port does not take the sound now. Programs play on in silence, and the driver tries again. The line comes three times at most |
| `the channel cannot be stopped, ...` | A fault: nothing is heard until the next start of macOS. Programs play on in silence |

`ioreg -rc BroadcomBCM2712SoundEngine -d 1 -w 0` has counters. They are written when a sound has ended, and when the channel begins while nobody plays. `Sound Starts` counts macOS's sounds, `Channel Begins` how often the DMA's channel began. `Channel Errors`, `Port Refused` and `Sound Written Late` should be 0. `Channel Stood` counts how often the DMA stood while macOS played; a sound that begins in the dark counts there, and that is right.

## How it works

**The DMA goes round in a ring for ever.** It holds 15,360 frames, 320 milliseconds at 48,000 Hz, in four pieces. The channel takes the next word whenever the port asks for one. There is no interrupt: every 40 milliseconds the driver looks where the channel is, and tells macOS when the ring was at its beginning.

**The words in the ring are finished frames** as IEC 60958 has them: the sample, the status bits, the parity, and a mark for left, right or the start of a block. So silence is not zeros, but frames with a silent sample. macOS gives floating point numbers; the driver turns them into 16 bits with whole numbers only.

**Between two sounds the channel goes on with silence.** A receiver or monitor to which sound begins anew may need a second or more before it lets anything through, and a short sound is over by then. So the silence begins when the port is lit, and macOS's next sound joins in wherever the channel is in the ring. It ends before the machine sleeps, and when the driver goes.

**N and CTS,** from which the monitor makes the sound's clock, are calculated for the clock that the port really has, and sent anew with each mode.

**In the dark there is silence.** While the screen is dark the port sends nothing, no sound either. For programs the sound goes on: macOS's time runs on, and nobody is stopped.

- A sound that was playing runs on silently, and is heard again after the waking.
- A sound that begins in the dark waits. It is heard from the moment on when the port is lit.
- The same holds while no monitor is there, or one that takes no sound. The HDMI device stays once it is there, and macOS stays with it.
- It holds, too, if the port does not take the sound, or if something else, such as the firmware, has changed the port's picture and the display driver has given the port up. Programs play on, and the driver tries again from time to time. A port that was given up is silent until the next start of macOS.

**No Speaker** is a clock and nothing else. The place in its ring is calculated from the time since the sound's begin, not added up, so it is as right after hours as in the first second. The samples are thrown away unread.

**The order is always the same:** the port is told to begin, then the channel runs; the channel stands, then the port is told the end. The display driver runs the port's steps itself, under the lock that it takes for all it does at a port, and touches no port that is not lit.

## Known limits

- **A short sound in the first seconds after a waking or a change of mode may not be heard:** the monitor finds the sound anew then.
- After the waking it can take some seconds until there is sound again. A device that answers anew after the dark can need about 4: the port is lit twice for it.
- 44,100 Hz is offered to macOS if the monitor takes 48,000 Hz with 16 bits. Whether it takes 44,100, too, is not looked at.
- If the DMA stands while the screen is lit, there is a hole of that length. What a monitor plays then, silence or the last sample, is not known.
- The channel has two bits, 8 and 9 of its first register, that the data sheet does not name. Linux sets them. The driver leaves them as they are, and sound comes all the same.
- A channel that cannot be stopped keeps its memory, about 140 KB, until the next start, and plays silence. Otherwise it would read memory that belongs to somebody else by then.
- Before the sleep of the whole machine the driver ends the sound, and begins anew after it. Tried on a D0 only.

## The recorded values

We know of no public document for the port's sound part. Most of what is written there can be calculated from the standards. **Seventeen values cannot,** and they stand alone in one file, [RecordedSound.hpp](../BroadcomBCM2712Sound/RecordedSound.hpp):

| How many | What |
|---|---|
| 8 | Settings when sound begins, one of them for 48,000 and one for 44,100 Hz |
| 2 | Bits that switch the two packets for sound on |
| 4 | What is written when sound ends |
| 3 | The marks in the words in memory: start of a block, left, right |

All are recorded on a Raspberry Pi 5 with a D0 chip while its ordinary Linux plays sound over HDMI. Thirteen are what Linux then writes into the port's registers; they are the same at both ports, at 1920 x 1080 and at 3840 x 2160, both at 60 Hz. The value for 44,100 Hz is read from the registers, too, and the three marks from the words in memory, both at HDMI 0 while Linux plays a test sound. **No source code of Linux's was opened for it.** What the single bits mean we do not know; the names in the file only say when a value is written. For other rates there is no value, so the driver refuses them.

The order of the steps at the beginning and the end is that of the recordings. In one thing the driver differs on purpose: after a change of mode that Linux leaves N and CTS as they are for the mode before, and this driver sends those of the new one.

## Build and test

`Tools/build.sh Sound` builds the kext, `Tools/build.sh Display` the display's. `HdmiSound.hpp` has the rules of the standards, `Frames.hpp` the words, `SoundClock.hpp` the place in the ring, `SoundDMA.hpp` the channel, `SoundPort.hpp` the port's steps, all without any kernel header; `SoundInterface.hpp` is what the two kexts say to each other; `BroadcomBCM2712Sound.cpp` is the ports' device. `BroadcomBCM2712NoSpeaker.cpp` is the silent one, with `SilentClock.hpp` for its time; `StereoStream.hpp` is what both offer to macOS.

## Sources

| What | From | Licence |
|---|---|---|
| N and CTS, the packets | HDMI 1.3a, CTA-861 | Documents |
| The frame, its status bits and its parity | IEC 60958 | Document |
| The DMA channel's registers and control blocks | Raspberry Pi's data sheet of the BCM2711, "DMA4". The BCM2712's channels work like them | Document |
| Requests and urgency | The Pi 5's device tree, as its firmware hands it to a kernel | Only facts, read as a description of the board |
| The places of the port's registers for sound, the order of the steps, the seventeen values | Our recordings on a Pi, see above | |
| Where the DMA writes to, and the form of the words in memory | A look at a Pi's registers and memory while its Linux plays | |
| Which output macOS chooses by itself | Read in the CoreAudio of macOS 26.5 | Only facts |
| How a sound device is made | Apple's public headers of IOAudioFamily; some details read in its binary | Nothing was copied |
