# Making a kernel collection

macOS on a Raspberry Pi 5 starts from one file that holds the kernel and all its kexts: a kernel collection. `Tools/collection.sh` makes one with these drivers, on a Mac, out of Apple's Kernel Debug Kit, the kernel for the Pi and the kexts that you have built. It needs no root, installs and loads nothing, and changes nothing of Apple's: it works on copies.

| What | How it was tried |
|---|---|
| The script as it is here, with a kernel from [pitayaOS/xnu](https://github.com/pitayaOS/xnu) and the KDK for 26.5 | On one Mac with macOS 27.2 |
| Its collection starts from an NVMe drive, writes and reads it | In the simulator (QEMU): about 230,000 blocks written by four processes at once, every block of the drive compared, none wrong; also with a drive that reports errors, and one that stops answering |
| With `BroadcomBCM2712HEVC` and `BroadcomBCM2712IOMMU`, which are new in it | The collection was made on a Mac with macOS 27.3, 53 kexts. It has not been started anywhere yet |
| Its collection on a Pi | Not yet. Pis run collections made the same way by an older script of ours |

## What you need

- **Apple's Kernel Debug Kit (KDK) for macOS 26.5 (25F71)**, from [developer.apple.com](https://developer.apple.com/download/all/?q=Kernel%20Debug%20Kit), installed at its usual place, or its folder in `$KDK`. The script refuses another version.
- **The kernel:** `kernel.development.bcm2712`, built from [pitayaOS/xnu](https://github.com/pitayaOS/xnu).
- **The kexts:** `Tools/build.sh`.

## How to use it

```sh
Tools/build.sh
Tools/collection.sh <kernel> ~/pi.kc                                               # all of this project's drivers
Tools/collection.sh <kernel> ~/pi.kc --without NVMe --without PCIe                 # without a drive
Tools/collection.sh <kernel> ~/pi.kc --kext ~/RP1/build/xcode/Build/Products/Release/RP1.kext
```

`--kext` takes further kexts, for example those of [RP1](https://github.com/pitayaOS/RP1). A plain name after them is the identifier of one of Apple's kexts in the KDK; what it needs comes along, as Apple's `com.apple.driver.watchdog` does with BroadcomBCM2712Watchdog. **A whole macOS needs many more of Apple's kexts than this script puts in by itself**: file systems, networking, security, graphics. Which ones is not described here yet. While it works, everything lies in `<output>.work`, which goes at the end. At the first thing that is wrong it stops with a message and leaves no collection behind. If there is already something at `<output>` it does not begin: nothing is replaced.

**It refuses `BroadcomBCM2712PCIe` without `BroadcomBCM2712NVMe`.** Apple's own NVMe driver would then take the drive, and data on it could be damaged ([why](BroadcomBCM2712NVMe.md)).

**It refuses `BroadcomBCM2712HEVC` without `BroadcomBCM2712IOMMU` or without `BroadcomBCM2712Watchdog`.** That would damage nothing, but no film would ever be decoded: the video decoder gets its memory from the first, and no register of it is touched without the guard of the second ([more](BroadcomBCM2712HEVC.md)). To leave the video decoder out:

```sh
Tools/collection.sh <kernel> ~/pi.kc --without HEVC --without IOMMU
```

**It also refuses it together with Apple's `AppleVideoToolboxParavirtualization`,** which has a class of the same name. That kext can come along as something that another one needs, so the finished collection is looked at. Nobody has tried to start one with both.

Its helper is no kext, and is not in the collection: `Tools/HEVC/install.sh` installs it on the Pi.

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

**None does what the real one does. Whoever calls one stops the machine with a panic that names it.** What is lost by it: the drivers in that family for the SSD controllers inside Apple's chips (`AppleANS2NVMeController`, `AppleANS2CGNVMeController`, `AppleANS2CGv2Controller`). A Pi has no such controller, so none of them ever starts there. `IONVMeController`, which drives any NVMe drive and on which `BroadcomBCM2712NVMe` is built, calls none of the five. That was seen in the binary, and in the simulator no call ever came.

## Sources

| What | From |
|---|---|
| Where owners stand in an HFS+ volume | Apple's Technical Note TN1150 |
| The names of the five functions, of the section and of its segment | Seen in the binaries of the KDK for 26.5, as a linker sees them |
| How a section's name stands in a binary | Apple's `mach-o/loader.h` |
