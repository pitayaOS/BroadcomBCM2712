# Making a kernel collection

macOS on a Raspberry Pi 5 starts from one file that holds the kernel and all its kexts: a kernel collection. `Tools/collection.sh` is for people who build by hand; the app [pitayaOS-Installer](https://github.com/pitayaOS/pitayaOS-Installer) does without it, and makes its own from the same sources. The script makes a collection with these drivers, **for macOS 26.5 (25F71), 26.7.5 (25G450) or 27.3.1 (26C91),** on a Mac, out of Apple's Kernel Debug Kit, the kernel for the Pi and the kexts that you have built. It needs no root, installs and loads nothing, and changes nothing of Apple's: it works on copies.

| What | State |
|---|---|
| Making a collection for macOS 26.5 | Works on a Mac with macOS 27.2 or 27.3 |
| Making one for macOS 26.7.5 | Works |
| Making one for macOS 27.3.1 | Works, with `MACOS=27` |
| Apple's kexts for a whole macOS | `--macos`: there is a list for each of the three |
| Starting macOS 27.3.1 with such a collection | Experimental. It needs more than this script puts in, see [below](#macos-27) |
| Starting from an NVMe drive with such a collection | Experimental |
| Starting with a collection that has `BroadcomBCM2712HEVC` and `BroadcomBCM2712IOMMU` in it | Experimental |

**Keep the collection that worked last,** and a way to start the Pi with it.

## What you need

- **Apple's Kernel Debug Kit (KDK) of the macOS that is to start,** 26.5 (25F71), 26.7.5 (25G450) or 27.3.1 (26C91), from [developer.apple.com](https://developer.apple.com/download/all/?q=Kernel%20Debug%20Kit), installed at its usual place, or its folder in `$KDK`. If those of 26.5 and 26.7.5 are both there the script takes that of 26.5, unless `$KDK` names the other. With `MACOS=27` it takes that of 27.3.1. It refuses every other version, and says at the end for which one the collection is.
- **The kernel:** `kernel.development.bcm2712`, built from [pitayaOS/xnu](https://github.com/pitayaOS/xnu#building), where it lies in `BUILD/development/xnu`. It is the kernel of macOS 26.5. There is none of 26.7.5's own, and with that version it is experimental. macOS 27 needs one that is made for it, and does not start with this one.
- **The kexts:** `Tools/build.sh`, or `MACOS=27 Tools/build.sh` for macOS 27.3.1.

## How to use it

```sh
Tools/build.sh
Tools/collection.sh <kernel> ~/pi.kc --macos                                       # a whole macOS 26.5, with all of this project's drivers
Tools/collection.sh <kernel> ~/pi.kc                                               # these drivers and what they need
Tools/collection.sh <kernel> ~/pi.kc --macos --without NVMe --without PCIe         # without a drive
RP1=~/RP1/build/xcode/Build/Products/Release
Tools/collection.sh <kernel> ~/pi.kc --macos --kext "$RP1/RP1.kext" --kext "$RP1/RP1Fan.kext"   # with the Pi's fan
KDK=/Library/Developer/KDKs/KDK_26.7.5_25G450.kdk Tools/collection.sh <kernel> ~/pi.kc --macos --kext <PitayaSecrets.kext>    # for macOS 26.7.5
```

**Each of these also puts in `BroadcomBCM2712Clocks`, which keeps the processor at its full clock from the first start on.** Have a working fan or cooler on the Pi, or add `--without Clocks`. The Pi's fan turns only with `RP1.kext` and `RP1Fan.kext` in the collection.

**`BroadcomBCM2712SDHCI`, the driver for the SD card slot, is left out unless you name it,** as with it macOS can erase cards: `--kext build/xcode/Build/Products/Release/BroadcomBCM2712SDHCI.kext`, after `Tools/build.sh SDHCI`. [Its page](BroadcomBCM2712SDHCI.md) says what else it needs.

`--kext` takes further kexts, for example those of [RP1](https://github.com/pitayaOS/RP1). A plain name after them is the identifier of one of Apple's kexts in the KDK; what it needs comes along, as Apple's `com.apple.driver.watchdog` does with BroadcomBCM2712Watchdog. **A whole macOS needs many more of Apple's kexts,** for file systems, networking, security and graphics: `--macos` takes them out of the KDK, by the names in `Tools/apple-kexts/`, a list for each build. **The lists for 26.7.5 and 27.3.1 have Apple's key store in them, which needs [PitayaSecrets](https://github.com/pitayaOS/PitayaSecrets):** build it, and give it with `--kext`. It has the identifier of Apple's `AppleVirtIOStorage` and takes its place, as that one has a class of the same name as Apple's NVMe family. Without it the script stops. **Do not add Apple's `HFS.kext` and `pthread.kext`:** the kernel has both built in, and panics with them. While it works, everything lies in `<output>.work`, which goes at the end. At the first thing that is wrong it stops with a message and leaves no collection behind. If there is already something at `<output>` it does not begin: nothing is replaced.

**The file goes onto the Pi through the loader:** [planckBoot](https://github.com/pitayaOS/planckBoot) takes it as `--kernel` and makes `macos.img` of it, see [its page](https://github.com/pitayaOS/planckBoot/blob/main/Using.md#building). `--build` there is the build that the script names at its end, `25F71`, `25G450` or `26C91`.

**It refuses a kext that is built for the other macOS.** The display's and the NVMe driver's kexts for 27 have the key `BuiltForMacOS` in their `Info.plist`, those for 26 have not.

**It refuses `BroadcomBCM2712PCIe` without `BroadcomBCM2712NVMe`.** Apple's own NVMe driver would then take the drive, and data on it could be damaged ([why](BroadcomBCM2712NVMe.md)).

**It refuses `BroadcomBCM2712HEVC` without `BroadcomBCM2712IOMMU` or without `BroadcomBCM2712Watchdog`.** That would damage nothing, but no film would ever be decoded: the video decoder gets its memory from the first, and no register of it is touched without the guard of the second ([more](BroadcomBCM2712HEVC.md)). To leave the video decoder out:

```sh
Tools/collection.sh <kernel> ~/pi.kc --without HEVC --without IOMMU
```

**It also refuses it together with Apple's `AppleVideoToolboxParavirtualization`,** which has a class of the same name. That kext can come along as something that another one needs, so the script looks at the finished collection. What macOS does with both is not known.

Its helper is no kext, and is not in the collection: `Tools/HEVC/install.sh` installs it on the Pi.

## macOS 27

```sh
MACOS=27 Tools/build.sh
MACOS=27 Tools/collection.sh <kernel for macOS 27> ~/pi27.kc --macos --kext <PitayaSecrets.kext> --kext <PitayaSMC.kext> ...
```

**A collection of these drivers and Apple's kexts alone does not bring up a whole macOS 27.** More kexts of other projects belong in it, each with `--kext`, among them [PitayaSecrets](https://github.com/pitayaOS/PitayaSecrets) and [PitayaSMC](https://github.com/pitayaOS/PitayaSMC). [Using](Using.md#macos-27) says where the rest is named, and what is known to run.

## What is done to two of Apple's kexts, and why

Both changes are made in copies, on your Mac, each time anew. **Do not pass such copies on, nor a collection: they are Apple's.** Nothing of Apple's is in this repository.

| Kext | What is changed in the copy | Why |
|---|---|---|
| IOPCIFamily | One section of the binary, the list `__symbolsets` in the segment `__LINKINFO`, gets another name of the same length, `__notheeded`. Code and data stay as they are | `BroadcomBCM2712PCIe` is a subclass of `IOPCIHostBridge`. IOPCIFamily exports that class, but the list says which names kexts of others may link to, and it is not in it. `kmutil` heeds the list |
| IONVMeFamily | One line more in its `Info.plist`: it links to `io.xcr.NVMeStubs`, too. The binary stays as it is | It needs five functions that the kernel for the Pi does not have, see below |

The kernel is copied as well: the Pi's says in its header that it is arm64, and `kmutil` puts Apple's arm64e kexts only into a collection with an arm64e kernel. In the copy four bytes of the header say so.

`kmutil` takes only kexts whose files belong to root. So that nobody has to be root, the kexts go into a disk image, `Tools/hfs-root.py` makes root the owner of everything in it, and the image is mounted, read only, while `kmutil` works.

## NVMeStubs

A kext with five functions that IONVMeFamily links to. They belong to the memory protection of Apple's own chips:

`nvme_ppl_get_desc`, `pmap_iommu_alloc_contiguous_pages`, `pmap_iommu_init`, `pmap_iommu_ioctl`, `pmap_iommu_map`

**None does what the real one does. Whoever calls one stops the machine with a panic that names it.** What is lost by it: the drivers in that family for the SSD controllers inside Apple's chips (`AppleANS2NVMeController`, `AppleANS2CGNVMeController`, `AppleANS2CGv2Controller`). A Pi has no such controller, so none of them ever starts there. `IONVMeController`, which drives any NVMe drive and on which `BroadcomBCM2712NVMe` is built, calls none of the five, as its binary shows.

## Sources

| What | From |
|---|---|
| Where owners stand in an HFS+ volume | Apple's Technical Note TN1150 |
| The names of the five functions, of the section and of its segment | The binaries of the KDKs for 26.5 and 27.3.1, as a linker sees them |
| Which of Apple's kexts a whole macOS starts with | For 26.7.5 the list of [distribution-pitayaOS](https://github.com/pitayaOS/distribution-pitayaOS). That for 27.3.1 differs in two names |
| How a section's name stands in a binary | Apple's `mach-o/loader.h` |
