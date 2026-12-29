#!/bin/bash
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
# install.sh install [folder] | look | remove: the helper of BroadcomBCM2712HEVC, for the person at the Pi, in macOS, as root (`look` also without)
#   install   takes `helper` and its launchd file out of [folder], or out of this script's own, and puts them in their places; launchd starts the helper now and with macOS
#   look      are both files as they should be, does the helper run, and does it fit the driver? Changes nothing
#   remove    the helper ends, and both files go. Films are then decoded by macOS
# The kexts and the boot arguments are not its business: they are in the kernel collection.
# UPDATING: the new helper first, then the restart into the new kexts. The driver refuses a helper that is too old for it. BACK: first the restart into the old kexts, then the old helper.
#   /Library/Application Support/BroadcomBCM2712HEVC/helper               the program, root:wheel, 755
#   /Library/LaunchDaemons/io.xcr.BroadcomBCM2712HEVC.helper.plist        launchd's file for it, root:wheel, 644
# HEVC_TEST_ROOT=/a/folder, for tests: that folder stands for /. Refused if root runs this.
set -u
label=io.xcr.BroadcomBCM2712HEVC.helper; word="${1:-}"
stop() { echo "install.sh: $*" >&2; exit 1; }
top="${HEVC_TEST_ROOT:-}"
if [ -n "$top" ]; then
    [ "$EUID" != 0 ] && [ "$UID" != 0 ] || stop "HEVC_TEST_ROOT is for tests, and never for root"      # bash's own numbers: a pretended `id` does not change them
    case "$top" in /*) ;; *) stop "HEVC_TEST_ROOT has to begin with /";; esac
    [ -d "$top" ] || stop "no folder $top"
else
    PATH=/usr/bin:/bin:/usr/sbin:/sbin; export PATH
fi
place="/Library/Application Support/BroadcomBCM2712HEVC"; folder="$top$place"; helper="$folder/helper"; plist="$top/Library/LaunchDaemons/$label.plist"

driver() { ioreg -r -c BroadcomBCM2712HEVCDriver -d 1 -w 0 2> /dev/null; }
number() { driver | sed -n "s/^.*[{,]\"$1\"=\([0-9][0-9]*\).*\$/\1/p" | head -1; }          # one of the driver's numbers; nothing if it has none of that name
offers() { driver | grep ', registered, ' > /dev/null; }                                  # it takes films and a helper. With the comma: ioreg says `!registered` of one that does not
version() { local n; n="$(number "driver's version")"; echo "${n:-1}"; }                    # the n of 1.0.0d<n>. The first ones do not say it
playing() { local a b; a="$(number "films on the decoder")"; b="$(number "films ended")"; [ "${a:-0}" != "${b:-0}" ]; }
known() { launchctl print "system/$label" > /dev/null 2>&1; }
off() {     # launchd forgets the helper and ends it. That takes a moment, and before that it would not take a new one
    known || return 0
    launchctl bootout "system/$label"
    for _ in 1 2 3 4 5 6 7 8 9 10; do known || return 0; sleep 1; done
    return 1
}
on() { [ ! -f "$plist" ] || known || launchctl bootstrap system "$plist"; }
asRoot() { [ "$(id -u)" = 0 ] || stop "as root: sudo bash $0 $word"; }
# What nobody thinks of: macOS's moving wallpaper is a film too, and it comes to this decoder by itself
wallpaper="If you see none, it is macOS's moving wallpaper: choose a still picture in System Settings, Wallpaper, for the moment, or do this over ssh while nobody is logged in"
noLinks() { [ ! -L "$folder" ] && [ ! -L "$folder/helper" ] && [ ! -L "$plist" ] || stop "there is a link where the folder or one of the two files should be: nothing was changed"; }

# Do the driver that runs and the helper that it has fit? The driver says it: nobody can ask the file. $1: how many helpers it had refused as too old before; launchd starts one that is refused
# again every second, so the count goes on as long as such a one is installed
pair() {
    [ -n "$(driver)" ] || { echo "driver: none runs. Films are decoded by macOS. Is the kext in the collection, its node in the device tree, and are the boot arguments hevc=decoder iommu=decoder set?"; return 1; }
    offers || { echo "driver: 1.0.0d$(version), but it does not offer itself. sudo dmesg | grep BroadcomBCM2712 says why"; return 1; }
    local has old; has="$(number "helper's version")"; old="$(number "helpers too old")"
    [ "${old:-0}" -le "${1:-0}" ] || { echo "driver: 1.0.0d$(version), and it REFUSES the helper as too old. Install the one that was built with these kexts, or a newer one"; return 1; }
    echo "driver: 1.0.0d$(version)"
    if [ "${has:-0}" -gt 0 ]; then echo "helper: 1.0.0d$has, the last one that the driver has worked with"
        [ "$has" -ge "$(version)" ] || echo "        older than the driver, which takes it all the same"
        [ "$has" -le "$(version)" ] || echo "        newer than the driver: right before the restart into the new kexts"
    fi
}

case "$word" in
install)
    [ $# -le 2 ] || stop "install takes one folder"
    asRoot; noLinks
    from="${2:-$(dirname "$0")}"; from="$(cd "$from" 2> /dev/null && pwd)" || stop "no folder ${2:-}"
    for file in helper "$label.plist"; do
        [ -f "$from/$file" ] && [ ! -L "$from/$file" ] || stop "no $file in $from: nothing was changed. Tools/build.sh HEVC builds the helper, and HEVCHelper/ has the launchd file"
        ! xattr -p com.apple.quarantine "$from/$file" > /dev/null 2>&1 || stop "$from/$file is marked as downloaded: nothing was changed. If you trust it: xattr -d com.apple.quarantine '$from/$file'"
    done
    case "$(file -b "$from/helper")" in "Mach-O 64-bit executable arm64"*) ;; *) stop "$from/helper is no program for arm64: nothing was changed";; esac
    [ "$(plutil -extract Label raw "$from/$label.plist" 2> /dev/null)" = "$label" ] && [ "$(plutil -extract ProgramArguments.0 raw "$from/$label.plist" 2> /dev/null)" = "$place/helper" ] ||
        stop "$from/$label.plist does not start $place/helper: nothing was changed"
    [ ! -d "$helper" ] && [ ! -d "$plist" ] || stop "there is a folder where one of the two files should be: nothing was changed"
    ! playing || stop "a film is on the decoder, and would have errors meanwhile: nothing was changed. End it, then again. $wallpaper"
    mkdir -p "$folder" && chown root:wheel "$folder" && chmod 755 "$folder" || stop "$folder cannot be made"
    # Both beside their places first, and then into them at once: never half a file, and the old helper runs until then
    newHelper="$folder/helper.new"; newPlist="$folder/$label.plist.new"; trap 'rm -f "$newHelper" "$newPlist"' EXIT
    rm -f "$newHelper" "$newPlist"
    cp "$from/helper" "$newHelper" && chown root:wheel "$newHelper" && chmod 755 "$newHelper" || stop "the helper cannot be copied: the old one, if any, runs on"
    cp "$from/$label.plist" "$newPlist" && chown root:wheel "$newPlist" && chmod 644 "$newPlist" || stop "the launchd file cannot be copied: the old helper, if any, runs on"
    helpers="$(number helpers)"; tooOld="$(number "helpers too old")"
    off || stop "the old helper did not end in 10 s: its files were not changed"
    mv -f "$newHelper" "$helper" && mv -f "$newPlist" "$plist" || { on; stop "the files cannot be put into their places"; }
    sync
    on || stop "both files are in their places, but launchd does not take $plist"
    echo "installed: $helper, $plist"
    if offers; then
        for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30; do
            now="$(number helpers)"; refused="$(number "helpers too old")"
            [ "${now:-0}" -le "${helpers:-0}" ] && [ "${refused:-0}" -le "${tooOld:-0}" ] || break
            sleep 1
        done
        pair "${tooOld:-0}" || exit 1
        [ "${now:-0}" -gt "${helpers:-0}" ] || stop "the driver has no helper after 30 s"
    else
        pair 0
        echo "Until the driver runs the helper ends by itself, and launchd starts it again every second. That is as it should be before the restart into the new kexts"
    fi;;
look)
    wrong=0
    for one in "$folder:755" "$helper:755" "$plist:644"; do
        path="${one%:*}"; is="$(stat -f '%Su:%Sg %Lp' "$path" 2> /dev/null)"
        if [ -L "$path" ]; then echo "$path: WRONG, it is a link"; wrong=1
        elif [ -z "$is" ]; then echo "$path: not there"; wrong=1
        elif [ "$is" != "root:wheel ${one##*:}" ]; then echo "$path: WRONG, $is and not root:wheel ${one##*:}"; wrong=1
        else echo "$path: $is"; fi
    done
    if known; then echo "launchd: $(launchctl print "system/$label" | sed -n 's/^	state = //p' | head -1)"; else echo "launchd: does not know the helper"; wrong=1; fi
    echo "boot arguments: $(sysctl -n kern.bootargs 2> /dev/null | tr ' ' '\n' | grep -E '^(hevc|iommu)' | tr '\n' ' ')"
    tooOld="$(number "helpers too old")"; [ "${tooOld:-0}" = 0 ] || sleep 3
    pair "${tooOld:-0}" || wrong=1
    if offers; then
        now="$(number helpers)"; [ "${now:-0}" -gt 0 ] || { echo "helper: the driver has had none since macOS's start"; wrong=1; }
        echo "since macOS's start: $(number "films started") films, $(number pictures) pictures, $(number "frames failed") frames failed, helper too late $(number "helper too late") times"
        [ "$(number stuck)" = 0 ] || { echo "THE DECODER IS STUCK: films are decoded by macOS until its next start"; wrong=1; }
        strays="$(ioreg -r -c BroadcomBCM2712IOMMUDriver -d 1 -w 0 2> /dev/null | sed -n 's/^.*"words written outside of any mapping" = \([0-9]*\).*$/\1/p')"
        [ "$strays" = 0 ] || { echo "words written outside of the decoder's memory: ${strays:-nobody looks}. It has to be 0: please report it"; wrong=1; }
    fi
    [ $wrong = 0 ] || { echo "look: NOT RIGHT"; exit 1; }
    echo "look: right";;
remove)
    asRoot; noLinks
    ! playing || echo "a film is on the decoder: it has only errors from here on, until it is ended. $wallpaper"
    off || stop "the helper did not end in 10 s: nothing was removed"
    rm -f "$helper" "$plist"
    [ ! -e "$helper" ] && [ ! -e "$plist" ] || stop "the files cannot be removed"
    if [ -d "$folder" ]; then rmdir "$folder" 2> /dev/null || echo "$folder has something else in it, and stays"; fi
    sync
    echo "removed. Films are decoded by macOS";;
*) sed -n 4,12p "$0"; exit 2;;
esac
