#!/bin/bash
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
# For people who build by hand: the app at github.com/pitayaOS/pitayaOS-Installer does without this script
# collection.sh <kernel> <output> [--without <driver>]... [--kext <path>]... [bundle id...]: a kernel collection for the Raspberry Pi 5
#   <kernel>    kernel.development.bcm2712 of the XNU for the Pi 5. The file itself is not changed
#   --without   leave one of this project's drivers out: Clocks, Display, GPIO, HEVC, IOMMU, Mailbox, NVMe, PCIe, Sound, UART or Watchdog. PCIe without NVMe is refused, and HEVC without IOMMU or Watchdog
#   --macos     the kexts of Apple's that a whole macOS starts with: Tools/apple-kexts/<build>.txt, names only. There is a list for each: 25F71, 25G450 and 26C91
#   --kext      a kext of your own, or of another project, such as RP1's. One with the identifier of a kext of Apple's takes its place, as PitayaSecrets does
#   bundle id   further kexts of Apple's, out of the KDK. What they need comes along
# MACOS=27 is for macOS 27.3.1 (26C91), with a kernel for that; without it, or with 26, for 26.5 (25F71) or 26.7.5 (25G450). Build the kexts first, with the same word: Tools/build.sh, or MACOS=27 Tools/build.sh. Needs Apple's Kernel Debug Kit of
# the macOS that is to start, at its usual place or in $KDK. If the kits of 26.5 and 26.7.5 are both there, 26.5's is taken. A kext that is built for the other macOS is refused. No root, nothing is installed or loaded, and
# nothing is written but <output> and a folder beside it, which goes at the end. Documents/KernelCollection.md says what is done to two of Apple's kexts, and why.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
usage() { sed -n 5,13p "$0"; exit 2; }
stop() { echo "collection.sh: $*" >&2; exit 1; }
macos="${MACOS:-26}"; case "$macos" in 26) kit=; builds="26.5 (25F71) or 26.7.5 (25G450)";; 27) kit=-27; builds="27.3.1 (26C91)";; *) stop "MACOS is 26 or 27, not $macos";; esac
products="${PRODUCTS:-$here/../build/xcode$kit/Build/Products/Release}"
[ $# -ge 2 ] || usage
kernel="$1"; out="$2"; shift 2; case "$out" in /*) ;; *) out="$PWD/$out";; esac
kits=/Library/Developer/KDKs
if [ -n "${KDK:-}" ]; then kdk="$KDK"
elif [ "$macos" = 27 ]; then kdk="$kits/KDK_27.3.1_26C91.kdk"
else kdk="$kits/KDK_26.5_25F71.kdk"; [ -d "$kdk" ] || [ ! -d "$kits/KDK_26.7.5_25G450.kdk" ] || kdk="$kits/KDK_26.7.5_25G450.kdk"; fi
apple="$kdk/System/Library/Extensions"
[ -f "$kernel" ] || stop "no kernel at $kernel"
build="$(plutil -extract ProductBuildVersion raw "$kdk/System/Library/CoreServices/SystemVersion.plist" 2>/dev/null)" || build=
case "$macos $build" in
    "26 25F71"|"26 25G450"|"27 26C91") ;;
    *" ") stop "no Kernel Debug Kit at $kdk. Apple has it at developer.apple.com, Downloads. MACOS=$macos needs that of $builds";;
    "26 26C91") stop "the Kernel Debug Kit at $kdk is for macOS 27.3.1: say MACOS=27, here and for Tools/build.sh";;
    "27 25F71"|"27 25G450") stop "the Kernel Debug Kit at $kdk is for macOS 26, and MACOS is 27";;
    *) stop "the Kernel Debug Kit at $kdk is for $build, which is not supported: MACOS=$macos needs $builds";;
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
idOf() { plutil -extract CFBundleIdentifier raw "$1/Contents/Info.plist" 2> /dev/null || stop "$1 is no kext: it has no identifier" ; }
# A kext with BuiltForMacOS in its Info.plist is for that macOS alone. The display's and the NVMe driver's for 27 have it, and theirs for 26 have not. kmutil does not link the wrong one either, but does not say why
fits() {
    local for; for="$(plutil -extract BuiltForMacOS raw "$1/Contents/Info.plist" 2> /dev/null)" || for=
    case "$(idOf "$1")" in io.xcr.BroadcomBCM2712Display|io.xcr.BroadcomBCM2712NVMe) for="${for:-26}";; esac
    [ -z "$for" ] || [ "${for%%.*}" = "$macos" ] || stop "REFUSED: $1 is built for macOS ${for%%.*}, and the collection is for $macos. MACOS=27 Tools/build.sh makes ours for 27, Tools/build.sh those for 26"
}
names=" "; for k in ${kexts[@]+"${kexts[@]}"}; do [ -d "$k" ] || stop "no kext at $k ($([ "$macos" = 26 ] || echo "MACOS=$macos ")Tools/build.sh makes ours)"; id="$(idOf "$k")"; fits "$k"
    case "$names" in *" $id "*) stop "two kexts are called $id, and only one can be in it: $k is the second. To put a kext of your own in place of this project's, leave that one out with --without";; esac
    names+="$id "
done
hasPCIe=; hasNVMe=; case "$names" in *" io.xcr.BroadcomBCM2712PCIe "*) hasPCIe=yes;; esac; case "$names" in *" io.xcr.BroadcomBCM2712NVMe "*) hasNVMe=yes;; esac
# Apple's own driver would take the drive, and it does not know that the drive does not see the processors' caches
[ -z "$hasPCIe" ] || [ -n "$hasNVMe" ] || stop "REFUSED: BroadcomBCM2712PCIe without BroadcomBCM2712NVMe can damage the data on an NVMe drive"
# The decoder's driver gets its memory from the IOMMU's, and neither touches a register without the watchdog's guard: such a collection would start, and never decode a film
case "$names" in *" io.xcr.BroadcomBCM2712HEVC "*)
    case "$names" in *" io.xcr.BroadcomBCM2712IOMMU "*) ;; *) stop "REFUSED: BroadcomBCM2712HEVC without BroadcomBCM2712IOMMU decodes nothing, as it gets the decoder's memory from that kext. Add --without HEVC, or leave IOMMU in";; esac
    case "$names" in *" io.xcr.BroadcomBCM2712Watchdog "*) ;; *) stop "REFUSED: BroadcomBCM2712HEVC without BroadcomBCM2712Watchdog decodes nothing, as it touches no register without that kext's guard. Add --without HEVC, or leave Watchdog in";; esac;;
esac
# Apple's key store links to AppleVirtIOStorage, which has a class of the same name as IONVMeFamily. PitayaSecrets has its identifier, and takes its place
storage=com.apple.iokit.AppleVirtIOStorage; secrets=
for k in ${kexts[@]+"${kexts[@]}"}; do [ "$(idOf "$k")" != "$storage" ] || [ "$(plutil -extract CFBundleExecutable raw "$k/Contents/Info.plist")" != PitayaSecrets ] || secrets=yes; done
case " ${ids[*]} " in *" com.apple.driver.AppleVPKeyStore "*) [ -z "$hasNVMe" ] || [ -n "$secrets" ] || stop "Apple's key store, which a whole macOS $build has, needs PitayaSecrets beside an NVMe drive: build github.com/pitayaOS/PitayaSecrets, and add --kext <its PitayaSecrets.kext>";; esac
# A list for macOS 27 has kexts that link to this name, and a kernel for 26 lacks it: kmutil would end with a page of names
case "$macos ${ids[*]} " in "27 "*" com.apple.driver.AppleSEPManager "*) [ -n "$(nm "$kernel" 2> /dev/null | grep -F _gIOPlatformRootUnmountActionKey || true)" ] || stop "$kernel is no kernel for macOS 27";; esac
instead=" "; for k in ${kexts[@]+"${kexts[@]}"}; do
    id="$(idOf "$k")"; theirs="$apple/${id##*.}.kext"; case "$id" in com.apple.*) ;; *) continue;; esac
    [ -d "$theirs" ] && [ "$(plutil -extract CFBundleIdentifier raw "$theirs/Contents/Info.plist" 2> /dev/null)" = "$id" ] || stop "$k calls itself $id, and there is no such kext in the kit whose place it could take"
    instead+="${id##*.}.kext "; echo "$id: $(basename "$k") in place of Apple's"
done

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
    sys.exit("IOPCIFamily is not as expected: is this one of the KDKs that the script is for?")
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
    instead+="IOPCIFamily.kext IONVMeFamily.kext "
fi
if [ "$instead" != " " ]; then                                  # a view of the KDK without those that have a copy or another kext in their place, or kmutil takes them
    for k in "$apple"/*.kext; do case "$instead" in *" ${k##*/} "*) ;; *) ln -s "$k" "$work/kdk/";; esac; done
    extensions="$work/kdk"
fi
for k in ${kexts[@]+"${kexts[@]}"}; do
    [ -d "$k" ] || stop "no kext at $k (Tools/build.sh makes ours)"
    ids+=("$(idOf "$k")"); to="$work/kexts/$(basename "$k")"; [ ! -e "$to" ] || stop "two kexts have the folder name $(basename "$k"): give one of them another"; ditto "$k" "$to"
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
# kmutil may know another kext of the same identifier: that ours is the one in it, its UUID says
uuids="$(kmutil inspect --no-header --show-kext-uuids -B "$work/made.development")"
for k in "$work/kexts"/*.kext; do
    line="$(awk -F '\t' -v id="$(idOf "$k")" '$1 == id' <<< "$uuids")"; found=
    for uuid in $(dwarfdump --uuid "$k/Contents/MacOS/$(plutil -extract CFBundleExecutable raw "$k/Contents/Info.plist")" | awk '{print $2}'); do case "$line" in *"$uuid"*) found=yes;; esac; done
    [ -n "$found" ] || stop "$(basename "$k") is not in the collection, but another kext with its identifier"
done
if [ -z "$secrets" ] && grep -Fxq com.apple.iokit.IONVMeFamily <<< "$inside" && grep -Fxq "$storage" <<< "$inside"; then
    stop "REFUSED: Apple's IONVMeFamily and AppleVirtIOStorage have a class of the same name, and the kernel starts only one of them: the NVMe drive would be missing. Leave AppleVirtIOStorage out"
fi
if grep -Fxq io.xcr.BroadcomBCM2712HEVC <<< "$inside" && grep -Fxq com.apple.driver.AppleVideoToolboxParavirtualization <<< "$inside"; then
    stop "REFUSED: BroadcomBCM2712HEVC and Apple's AppleVideoToolboxParavirtualization have a class of the same name, and both are in it. Leave Apple's out, or add --without HEVC --without IOMMU"
fi
mv -n "$work/made.development" "$out"; [ ! -e "$work/made.development" ] || stop "$out has come meanwhile, and stays as it is"
echo "$out, for $build: $(wc -l <<< "$inside" | tr -d ' ') kexts, of which ours:$(grep '^io\.xcr\.' <<< "$inside" | sed 's/^io\.xcr\./ /' | tr -d '\n')"
