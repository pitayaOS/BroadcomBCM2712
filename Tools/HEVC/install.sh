#!/bin/bash
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
# install.sh install [folder] | look | on | off | remove: the helper of BroadcomBCM2712HEVC, for the person at the Pi, in macOS, as root (`look` also without)
#   install   takes `helper` and its launchd file out of [folder], or out of this script's own, and puts them in their places; launchd starts the helper at once and with macOS
#   look      are both files as they should be, does the helper run, does it fit the driver, and does the decoder work? Changes nothing
#   on        the decoder is tried again, also if it was left alone, as a start of macOS had ended while it began (see `begun` below)
#   off       the helper ends, and does not run until macOS's next start. Films are then decoded by macOS
#   remove    the helper ends, and its files go. Films are then decoded by macOS
# macOS's moving wallpaper is a film, too, and comes to this decoder by itself. Where it is in the way, or plays without this decoder, its process is ended; macOS starts it again within seconds
# The kexts are not its business: they are in the kernel collection.
# UPDATING: the new helper first, then the restart into the new kexts. The driver refuses a helper that is too old for it. BACK: first the restart into the old kexts, then the old helper.
#   /Library/Application Support/BroadcomBCM2712HEVC/helper               the program, root:wheel, 755
#   /Library/LaunchDaemons/io.xcr.BroadcomBCM2712HEVC.helper.plist        launchd's file for it, root:wheel, 644
#   /Library/Application Support/BroadcomBCM2712HEVC/begun                the helper's own note: how the decoder's last beginning ended. If two starts of macOS ended in it, the decoder
#                                                                         stays off until `install`, `on` or `remove` takes the note away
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
place="/Library/Application Support/BroadcomBCM2712HEVC"; folder="$top$place"; helper="$folder/helper"; plist="$top/Library/LaunchDaemons/$label.plist"; note="$folder/begun"

driver() { ioreg -r -c BroadcomBCM2712HEVCDriver -d 1 -w 0 2> /dev/null; }
number() { driver | sed -n "s/^.*[{,]\"$1\"=\([0-9][0-9]*\).*\$/\1/p" | head -1; }          # one of the driver's numbers; nothing if it has none of that name
offers() { driver | grep ', registered, ' > /dev/null; }                                  # it takes films and a helper. With the comma: ioreg says `!registered` of one that does not
version() { local n; n="$(number "driver's version")"; echo "${n:-1}"; }                    # the n of 1.0.0d<n>. The first ones do not say it
playing() { local a b; a="$(number "films on the decoder")"; b="$(number "films ended")"; [ "${a:-0}" != "${b:-0}" ]; }
# If a film is on the decoder: is it the moving wallpaper's? Its process is ended, and macOS starts it again. 1: a film is still there, so it is another program's
aside() {
    playing || return 0
    pkill -TERM -f '^/System/Library/[^ ]*/WallpaperAerialsExtension( |$)' || return 1
    for _ in 1 2 3 4 5 6 7 8 9 10; do playing || return 0; sleep 1; done
    return 1
}
# The wallpaper's film that was opened while no helper was there stays with the processor, to an end that never comes. Once the decoder works its process is ended, and its next film comes here
fetch() {
    [ "$(number begun)" = 2 ] && ! playing || return 0
    pkill -TERM -f '^/System/Library/[^ ]*/WallpaperAerialsExtension( |$)' && echo "macOS's moving wallpaper starts again, now with this decoder"
    return 0
}
# macOS 27 ends a helper that is built for macOS 26: that one asks for its sandbox by this name (HEVCHelper/Kernel.h). $1: the helper's file
tooOldFor27() { local n; n="$(sw_vers -productVersion 2> /dev/null)"; case "${n%%.*}" in ''|*[!0-9]*) return 1;; esac; [ "${n%%.*}" -ge 27 ] && LC_ALL=C grep -q kSBXProfilePureComputation "$1" 2> /dev/null; }
known() { launchctl print "system/$label" > /dev/null 2>&1; }
off() {     # launchd forgets the helper and ends it. That takes a moment, and before that it would not take a new one
    known || return 0
    launchctl bootout "system/$label"
    for _ in 1 2 3 4 5 6 7 8 9 10; do known || return 0; sleep 1; done
    return 1
}
on() { [ ! -f "$plist" ] || known || launchctl bootstrap system "$plist"; }
forget() { rm -f "$note" "$note.new"; }     # somebody wants the decoder: what earlier starts left counts no more
# Why the decoder is left alone: the driver says it, or the node in the device tree if no driver runs. Nothing if nobody knows a reason
why() { { driver; ioreg -p IODeviceTree -l -w 0 2> /dev/null; } | sed -n 's/^.*"left alone" = "\(.*\)"$/\1/p' | head -1; }
# It gives up root only after the decoder has begun, or is left alone. So when it runs as nobody, that is over
settled() { ps -axo user=,comm= | grep "^nobody .*$place/helper\$" > /dev/null; }
# Waits for a helper that launchd has just started. The first start of a program that macOS has not seen takes some seconds longer. $1, $2: the driver's `helpers` and `helpers too old` before
arrives() {
    local n now refused
    for n in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31 32 33 34 35 36 37 38 39 40 41 42 43 44 45 46 47 48 49 50 51 52 53 54 55 56 57 58 59 60; do
        now="$(number helpers)"; refused="$(number "helpers too old")"
        [ "${refused:-0}" -le "$2" ] || return 0            # pair() says it
        [ "${now:-0}" -le "$1" ] || ! settled || return 0
        sleep 1
    done
    return 1
}
# Does the decoder work? A driver before 1.0.0d3 has no number `begun`: it begins by itself
works() {
    local reason
    case "$(number begun)" in
    '') return 0;;
    2) echo "decoder: works. Its first picture since macOS's start was right"; return 0;;
    1) echo "decoder: is beginning, look again in a moment"; return 1;;
    esac
    reason="$(why)"; echo "decoder: LEFT ALONE: ${reason:-no helper has asked for it yet}. Films are decoded by macOS"; return 1
}
asRoot() { [ "$(id -u)" = 0 ] || stop "as root: sudo bash $0 $word"; }
noLinks() { [ ! -L "$folder" ] && [ ! -L "$helper" ] && [ ! -L "$plist" ] || stop "there is a link where the folder or one of the two files should be: nothing was changed"; }

# Do the driver that runs and the helper that it has fit? The driver says it: nobody can ask the file. $1: how many helpers it had refused as too old before. One that is refused comes
# again every second, for a minute at least, so the count goes on
pair() {
    local has old reason; reason="$(why)"
    [ -n "$(driver)" ] || { echo "driver: none runs: ${reason:-the kext is not in the collection, or its node is not in the device tree, or hevc=off is set}. Films are decoded by macOS"; return 1; }
    offers || { echo "driver: 1.0.0d$(version), but it does not offer itself: ${reason:-its lines in the log say why, see Documents/BroadcomBCM2712HEVC.md}. Films are decoded by macOS"; return 1; }
    has="$(number "helper's version")"; old="$(number "helpers too old")"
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
    ! tooOldFor27 "$from/helper" || stop "$from/helper is built for macOS 26, and macOS 27 ends it: nothing was changed. MACOS=27 Tools/build.sh HEVC builds the one for macOS 27"
    case "$(file -b "$from/helper")" in "Mach-O 64-bit executable arm64"*) ;; *) stop "$from/helper is no program for arm64: nothing was changed";; esac
    [ "$(plutil -extract Label raw "$from/$label.plist" 2> /dev/null)" = "$label" ] && [ "$(plutil -extract ProgramArguments.0 raw "$from/$label.plist" 2> /dev/null)" = "$place/helper" ] ||
        stop "$from/$label.plist does not start $place/helper: nothing was changed"
    [ ! -d "$helper" ] && [ ! -d "$plist" ] || stop "there is a folder where one of the two files should be: nothing was changed"
    aside || stop "a film is on the decoder, and would have errors meanwhile: nothing was changed. End the program that plays it, then again"
    mkdir -p "$folder" && chown root:wheel "$folder" && chmod 755 "$folder" || stop "$folder cannot be made"
    # Both beside their places first, and then into them at once: never half a file, and the old helper runs until then
    newHelper="$folder/helper.new"; newPlist="$folder/$label.plist.new"; trap 'rm -f "$newHelper" "$newPlist"' EXIT
    rm -f "$newHelper" "$newPlist"
    cp "$from/helper" "$newHelper" && chown root:wheel "$newHelper" && chmod 755 "$newHelper" || stop "the helper cannot be copied: the old one, if any, runs on"
    cp "$from/$label.plist" "$newPlist" && chown root:wheel "$newPlist" && chmod 644 "$newPlist" || stop "the launchd file cannot be copied: the old helper, if any, runs on"
    aside || stop "a film has come to the decoder meanwhile: nothing was changed. End the program that plays it, then again"
    helpers="$(number helpers)"; tooOld="$(number "helpers too old")"
    off || stop "the old helper did not end in 10 s: its files were not changed"
    mv -f "$newHelper" "$helper" && mv -f "$newPlist" "$plist" || { on; stop "the files cannot be put into their places"; }
    forget; sync
    on || stop "both files are in their places, but launchd does not take $plist"
    echo "installed: $helper, $plist"
    if offers; then
        arrives "${helpers:-0}" "${tooOld:-0}"; came=$?
        pair "${tooOld:-0}" || exit 1
        [ $came = 0 ] || stop "the driver has no helper that works after 60 s"
        works || exit 1
        fetch
    else
        pair 0
        echo "Without a driver the helper sleeps. That is as it should be before the restart into the new kexts"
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
    ! tooOldFor27 "$helper" || { echo "helper: WRONG, it is built for macOS 26, and macOS 27 ends it. Install the one that MACOS=27 Tools/build.sh HEVC builds"; wrong=1; }
    if known; then echo "launchd: $(launchctl print "system/$label" | sed -n 's/^	state = //p' | head -1)"; else echo "launchd: does not know the helper"; wrong=1; fi
    echo "boot arguments: $(sysctl -n kern.bootargs 2> /dev/null | tr ' ' '\n' | grep -E '^(hevc|iommu)' | tr '\n' ' ')"
    tooOld="$(number "helpers too old")"; [ "${tooOld:-0}" = 0 ] || sleep 3
    pair "${tooOld:-0}" || wrong=1
    if offers; then
        begun=1; works || { wrong=1; begun=0; }
        now="$(number helpers)"; why="none has come"; [ "${tooOld:-0}" = 0 ] || why="it refused all that came as too old: install the one that was built with these kexts"
        [ "${now:-0}" -gt 0 ] || { echo "helper: the driver has had none since macOS's start, $why"; wrong=1; }
        echo "since macOS's start: $(number "films started") films, $(number pictures) pictures, $(number "frames failed") frames failed, helper too late $(number "helper too late") times"
        [ "$(number stuck)" = 0 ] || { echo "THE DECODER IS STUCK: films are decoded by macOS until its next start"; wrong=1; }
        strays="$(ioreg -r -c BroadcomBCM2712IOMMUDriver -d 1 -w 0 2> /dev/null | sed -n 's/^.*"words written outside of any mapping" = \([0-9]*\).*$/\1/p')"
        [ $begun = 0 ] || [ "$strays" = 0 ] || { echo "words written outside of the decoder's memory: ${strays:-nobody looks}. It has to be 0: please report it"; wrong=1; }
    fi
    [ $wrong = 0 ] || { echo "look: NOT RIGHT"; exit 1; }
    echo "look: right";;
on)
    asRoot; noLinks
    [ -x "$helper" ] && [ -f "$plist" ] || stop "it is not installed: install.sh install"
    helpers="$(number helpers)"; tooOld="$(number "helpers too old")"
    forget; sync
    # One that launchd knew before may have left the decoder alone, and sleeps: a new one looks again. One that launchd starts only now must not be ended, as it is at work with its note
    if known; then
        case "$(number begun)" in
        0) launchctl kickstart -k "system/$label" > /dev/null || stop "launchd does not start the helper again";;
        *) helpers=$((${helpers:-0} - 1));;                 # it stays, so no other one comes
        esac
    else
        on || stop "launchd does not take $plist"
    fi
    if offers; then
        arrives "${helpers:-0}" "${tooOld:-0}"; came=$?
        pair "${tooOld:-0}" || exit 1
        [ $came = 0 ] || stop "the driver has no helper that works after 60 s"
        works || exit 1
        fetch
    else
        pair 0; exit 1
    fi;;
off)
    asRoot
    off || stop "the helper did not end in 10 s"
    # Only now: when the wallpaper comes back, it finds no helper and has macOS's own decoder
    aside || echo "a film was on the decoder, and has only errors from here on: end the program that plays it, and open it again"
    echo "off until macOS's next start, or until install.sh on. Films are decoded by macOS";;
remove)
    asRoot; noLinks
    off || stop "the helper did not end in 10 s: nothing was removed"
    rm -f "$helper" "$plist"; forget
    [ ! -e "$helper" ] && [ ! -e "$plist" ] || stop "the files cannot be removed"
    if [ -d "$folder" ]; then rmdir "$folder" 2> /dev/null || echo "$folder has something else in it, and stays"; fi
    sync
    # Only now: when the wallpaper comes back, it finds no helper and has macOS's own decoder
    aside || echo "a film was on the decoder, and has only errors from here on: end the program that plays it, and open it again"
    echo "removed. Films are decoded by macOS";;
*) sed -n 4,17p "$0"; exit 2;;
esac
