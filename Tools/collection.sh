#!/bin/bash
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
# collection.sh <kernel> <output> [--without <driver>]... [--kext <path>]... [bundle id...]: a kernel collection for the Raspberry Pi 5
#   <kernel>    kernel.development.bcm2712 of the XNU for the Pi 5. The file itself is not changed
#   --without   leave one of this project's drivers out: Clocks, Display, GPIO, HEVC, IOMMU, Mailbox, NVMe, PCIe, Sound, UART or Watchdog. PCIe without NVMe is refused, and HEVC without IOMMU or Watchdog
#   --macos     the kexts of Apple's that a whole macOS starts with: Tools/apple-kexts/<build>.txt, names only. There is a list for 25F71
#   --kext      a kext of your own, or of another project, such as RP1's
#   bundle id   further kexts of Apple's, out of the KDK. What they need comes along
# Build the kexts first: Tools/build.sh. Needs Apple's Kernel Debug Kit of the macOS that is to start, 26.5 (25F71) or 26.7.5 (25G450), at its usual place or in $KDK. If both are there, 26.5's is taken. No root, nothing is installed or loaded, and
# nothing is written but <output> and a folder beside it, which goes at the end. Documents/KernelCollection.md says what is done to two of Apple's kexts, and why.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; products="${PRODUCTS:-$here/../build/xcode/Build/Products/Release}"
usage() { sed -n 4,9p "$0"; exit 2; }
stop() { echo "collection.sh: $*" >&2; exit 1; }
[ $# -ge 2 ] || usage
kernel="$1"; out="$2"; shift 2; case "$out" in /*) ;; *) out="$PWD/$out";; esac
kits=/Library/Developer/KDKs; kdk="${KDK:-$kits/KDK_26.5_25F71.kdk}"; [ -n "${KDK:-}" ] || [ -d "$kdk" ] || [ ! -d "$kits/KDK_26.7.5_25G450.kdk" ] || kdk="$kits/KDK_26.7.5_25G450.kdk"
apple="$kdk/System/Library/Extensions"
[ -f "$kernel" ] || stop "no kernel at $kernel"
build="$(plutil -extract ProductBuildVersion raw "$kdk/System/Library/CoreServices/SystemVersion.plist" 2>/dev/null)" || build=
case "$build" in
    25F71|25G450) ;;
    "") stop "no Kernel Debug Kit at $kdk. Apple has it at developer.apple.com, Downloads: that of 26.5 (25F71) or of 26.7.5 (25G450), whichever macOS is to start";;
    *) stop "the Kernel Debug Kit at $kdk is for $build, which is not supported yet: only 25F71 (26.5) and 25G450 (26.7.5) are";;
esac
case "$out" in "$kdk"*|/System/*|/Library/*) stop "not into $out";; esac
[ ! -e "$out" ] && [ ! -L "$out" ] || stop "$out is there already: nothing is replaced. Give another name, and keep the collection that worked last"

ours=(Clocks Display GPIO HEVC IOMMU Mailbox NVMe PCIe Sound UART Watchdog); kexts=(); ids=(com.apple.kec.corecrypto)
while [ $# -gt 0 ]; do
    case "$1" in
        --without) [ $# -ge 2 ] || usage; left=(); for d in "${ours[@]}"; do [ "$d" = "$2" ] || left+=("$d"); done
                   [ ${#left[@]} -lt ${#ours[@]} ] || stop "no driver $2 here"; ours=(${left[@]+"${left[@]}"}); shift 2;;
        --macos) [ -f "$here/apple-kexts/$build.txt" ] || stop "there is no list of Apple's kexts for $build yet"; while read -r id; do ids+=("$id"); done < "$here/apple-kexts/$build.txt"; shift;;
        --kext) [ $# -ge 2 ] || usage; kexts+=("${2%/}"); shift 2;;
        -*) usage;;
        *) ids+=("$1"); shift;;
    esac
done
for d in ${ours[@]+"${ours[@]}"}; do kexts+=("$products/BroadcomBCM2712$d.kext"); done
idOf() { plutil -extract CFBundleIdentifier raw "$1/Contents/Info.plist"; }
names=" "; for k in ${kexts[@]+"${kexts[@]}"}; do [ -d "$k" ] || stop "no kext at $k (Tools/build.sh makes ours)"; names+="$(idOf "$k") "; done
hasPCIe=; hasNVMe=; case "$names" in *" io.xcr.BroadcomBCM2712PCIe "*) hasPCIe=yes;; esac; case "$names" in *" io.xcr.BroadcomBCM2712NVMe "*) hasNVMe=yes;; esac
# Apple's own driver would take the drive, and it does not know that the drive does not see the processors' caches
[ -z "$hasPCIe" ] || [ -n "$hasNVMe" ] || stop "REFUSED: BroadcomBCM2712PCIe without BroadcomBCM2712NVMe can damage the data on an NVMe drive"
# The decoder's driver gets its memory from the IOMMU's, and neither touches a register without the watchdog's guard: such a collection would start, and never decode a film
case "$names" in *" io.xcr.BroadcomBCM2712HEVC "*)
    case "$names" in *" io.xcr.BroadcomBCM2712IOMMU "*) ;; *) stop "REFUSED: BroadcomBCM2712HEVC without BroadcomBCM2712IOMMU decodes nothing, as it gets the decoder's memory from that kext. Add --without HEVC, or leave IOMMU in";; esac
    case "$names" in *" io.xcr.BroadcomBCM2712Watchdog "*) ;; *) stop "REFUSED: BroadcomBCM2712HEVC without BroadcomBCM2712Watchdog decodes nothing, as it touches no register without that kext's guard. Add --without HEVC, or leave Watchdog in";; esac;;
esac

work="$out.work"; mkdir -p "$(dirname "$out")"; [ ! -e "$work" ] || stop "$work is there already: from a run that was ended? Look at it, then delete it"
mkdir "$work"
# Not grep -q: it ends at its first match, mount dies of the closed pipe, and with pipefail that is "not mounted". And rm -x stays out of whatever is mounted there all the same
clean() { local r=$?; trap - EXIT; hdiutil detach "$work/mnt" > /dev/null 2>&1 || true; if mount | grep -F " on $work/mnt " > /dev/null; then echo "still mounted: $work/mnt" >&2; else rm -rfx "$work"; fi; exit $r; }
trap clean EXIT
mkdir -p "$work/kexts" "$work/mnt" "$work/kdk"
extensions="$apple"
if [ -n "$hasPCIe$hasNVMe" ]; then
    ditto "$apple/IOPCIFamily.kext" "$work/kexts/IOPCIFamily.kext"; ids+=(com.apple.iokit.IOPCIFamily)
    if [ -n "$hasNVMe" ]; then
        ditto "$apple/IONVMeFamily.kext" "$work/kexts/IONVMeFamily.kext"; ids+=(com.apple.iokit.IONVMeFamily com.apple.iokit.IOStorageFamily com.apple.security.sandbox com.apple.security.quarantine)
        case "$names" in *" io.xcr.NVMeStubs "*) ;; *) kexts+=("$products/NVMeStubs.kext");; esac
    fi
    python3 - "$work/kexts" <<'P'
import os, plistlib, sys
pci, nvme = (f"{sys.argv[1]}/{name}.kext/Contents" for name in ("IOPCIFamily", "IONVMeFamily"))
with open(f"{pci}/MacOS/IOPCIFamily", "rb") as f:
    binary = f.read()
# A section's header: 16 bytes for its name, 16 for its segment's. The new name is as long as the old one
old, new = (name.ljust(16, b"\0") + b"__LINKINFO".ljust(16, b"\0") for name in (b"__symbolsets", b"__notheeded"))
if old not in binary:
    sys.exit("IOPCIFamily is not as expected: is this one of the two KDKs?")
with open(f"{pci}/MacOS/IOPCIFamily", "wb") as f:
    f.write(binary.replace(old, new))
print("IOPCIFamily, a copy: its section __symbolsets is called __notheeded")
if os.path.isdir(nvme):
    with open(f"{nvme}/Info.plist", "rb") as f:
        plist = plistlib.load(f)
    plist["OSBundleLibraries"]["io.xcr.NVMeStubs"] = "1.0.0"
    with open(f"{nvme}/Info.plist", "wb") as f:
        plistlib.dump(plist, f)
    print("IONVMeFamily, a copy: its Info.plist names io.xcr.NVMeStubs as one library more")
P
    for k in "$apple"/*.kext; do                                # a view of the KDK without the two, or kmutil takes those
        case "${k##*/}" in IOPCIFamily.kext|IONVMeFamily.kext) ;; *) ln -s "$k" "$work/kdk/";; esac
    done
    extensions="$work/kdk"
fi
for k in ${kexts[@]+"${kexts[@]}"}; do
    [ -d "$k" ] || stop "no kext at $k (Tools/build.sh makes ours)"
    ids+=("$(idOf "$k")"); ditto "$k" "$work/kexts/$(basename "$k")"
done
# kmutil wants an arm64e kernel for arm64e kexts, and the Pi's says that it is arm64: in a copy its header says arm64e
python3 - "$kernel" "$work/kernel" <<'P'
import struct, sys
with open(sys.argv[1], "rb") as f:
    d = bytearray(f.read())
if struct.unpack_from("<2I", d) != (0xFEEDFACF, 0x0100000C):
    sys.exit("collection.sh: that is no arm64 kernel")
struct.pack_into("<I", d, 8, 0xC0000002)
with open(sys.argv[2], "wb") as f:
    f.write(d)
P
roots=(-r "$extensions")
if [ -n "$(ls "$work/kexts")" ]; then
    chmod -R u+rwX,go+rX "$work/kexts"
    size=$(($(du -sm "$work/kexts" | cut -f1) * 5 / 4 + 20))
    hdiutil create -size "${size}m" -fs HFS+ -layout NONE -volname kexts -srcfolder "$work/kexts" -format UDRW -o "$work/kexts.dmg" > "$work/hdiutil.txt" 2>&1 || { tail -5 "$work/hdiutil.txt" >&2; stop "hdiutil has made no image of the kexts"; }
    python3 "$here/hfs-root.py" "$work/kexts.dmg"
    hdiutil attach -imagekey diskimage-class=CRawDiskImage -readonly -nobrowse -owners on -mountpoint "$work/mnt" "$work/kexts.dmg" > "$work/hdiutil.txt" 2>&1 || { tail -5 "$work/hdiutil.txt" >&2; stop "the image of the kexts cannot be mounted"; }
    roots+=(-r "$work/mnt")
fi
want=(); for i in "${ids[@]}"; do want+=(-b "$i"); done
kmutil create -z -x -V development -a arm64e -n boot -s none --build "$build" "${roots[@]}" -B "$work/made" -k "$work/kernel" "${want[@]}" > "$work/kmutil.txt" 2>&1 || true
[ -s "$work/made.development" ] || { tail -20 "$work/kmutil.txt" | cut -c1-600 >&2; stop "kmutil has made no collection"; }
inside="$(kmutil inspect --no-header -B "$work/made.development" | awk '{print $1}')"
for i in "${ids[@]}"; do grep -Fxq "$i" <<< "$inside" || stop "$i is not in the collection"; done
if grep -Fxq com.apple.iokit.IONVMeFamily <<< "$inside" && grep -Fxq com.apple.iokit.AppleVirtIOStorage <<< "$inside"; then
    stop "REFUSED: Apple's IONVMeFamily and AppleVirtIOStorage have a class of the same name, and the kernel starts only one of them: the NVMe drive would be missing. Leave AppleVirtIOStorage out"
fi
if grep -Fxq io.xcr.BroadcomBCM2712HEVC <<< "$inside" && grep -Fxq com.apple.driver.AppleVideoToolboxParavirtualization <<< "$inside"; then
    stop "REFUSED: BroadcomBCM2712HEVC and Apple's AppleVideoToolboxParavirtualization have a class of the same name, and both are in it. Leave Apple's out, or add --without HEVC --without IOMMU"
fi
mv -n "$work/made.development" "$out"; [ ! -e "$work/made.development" ] || stop "$out has come meanwhile, and stays as it is"
echo "$out, for $build: $(wc -l <<< "$inside" | tr -d ' ') kexts, of which ours:$(grep '^io\.xcr\.' <<< "$inside" | sed 's/^io\.xcr\./ /' | tr -d '\n')"
