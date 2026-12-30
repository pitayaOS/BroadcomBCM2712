#!/bin/bash
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
#
#  card-use.sh: uses a card in the Pi's slot as a person does, in a macOS that runs from another disk. As root. IT ERASES THE CARD.
#
#    card-use.sh all <MiB of the card> <MiB to write> --yes-erase-this-card
#                       ExFAT, then APFS, then ExFAT again: format, a large file and many small ones, unmount, mount, compare, delete and write again, check the file system. At the end the
#                       files stay on the card, which is ejected. Another system can compare them there: `sha256sum -c SUMS`, in the card's folder
#    card-use.sh after <MiB of the card>           after a restart: are the files there and the file system right?
#    card-use.sh busy <MiB of the card>            copies without an end, for a shutdown amid it; then `after` again
#
#  The card is found by its driver, BroadcomBCM2712SDHCI, and not by a disk's number. Its size as `diskutil info` has it, in MiB, has to be said, and it has to be an external disk. If one of these does not
#  fit, nothing is touched.
#  For a slow machine: SMALL=<n>, so many small files in place of 2000; ROUNDS="ExFAT", in place of "ExFAT APFS ExFAT".
#  Each step has a line, right or WRONG, and at the end comes `CARD <word>: RIGHT` or `WRONG`.
set -u
word="${1:-}"; size="${2:-}"; name=PICARD; place="/Volumes/$name"; bad=0; small="${SMALL:-2000}"; work=$(mktemp -d /private/tmp/card-use.XXXXXX) || exit 2
trap 'rm -rf "$work"' EXIT
end() { [ "$bad" = 0 ] && echo "CARD $word: RIGHT" || echo "CARD $word: WRONG, $bad times"; exit "$bad"; }
stop() { echo "$*"; bad=$((bad + 1)); end; }
judge() { if [ "$1" = 0 ]; then echo "$2: right"; else echo "$2: WRONG"; bad=$((bad + 1)); fi; }
info() { diskutil info "$disk" 2> /dev/null | sed -n "s/^ *$1: *//p" | head -1; }

[ "$(id -u)" = 0 ] || stop "as root"
# The whole disk right below the driver: the first with a name. A second whole one would be a second card
disks=$(ioreg -rlc BroadcomBCM2712SDHCI -w0 | awk '/<class IOMedia,/ { name = ""; whole = "" } /"BSD Name" = / { name = $NF } /"Whole" = / { whole = $NF } name != "" && whole != "" { if (whole == "Yes") print name; name = ""; whole = "" }' | tr -d '"')
disk=$(echo "$disks" | head -1)
case "$disk" in disk[0-9]|disk[0-9][0-9]) ;; *) stop "BroadcomBCM2712SDHCI has no disk: nothing was touched";; esac
[ "$(info 'Device Location')" = External ] && [ "$(info 'Virtual')" != Yes ] && [ "$(info 'Whole')" = Yes ] || stop "$disk is not external: nothing was touched"
[ "$(info 'Part of Whole')" = "$disk" ] || stop "$disk is a part of something else: nothing was touched"
bytes=$(info 'Disk Size' | sed 's/^.*(\([0-9]*\) Bytes).*$/\1/')
[ "$((${bytes:-0} / 1048576))" = "$size" ] || stop "$disk has $((${bytes:-0} / 1048576)) MiB and not ${size:-?}: nothing was touched"
echo "the card is $disk, $size MiB, external"

# <what> <MiB>: a large file and $small small ones. The sums are of what was meant to be written, and not of what the card gives back
fill() {
    local folder="$place/$1" sum n
    mkdir -p "$folder" "$work/$1" || return 1
    sum=$(dd if=/dev/urandom bs=1048576 count="$2" 2> /dev/null | tee "$folder/large" | shasum -a 256 | cut -d' ' -f1)
    echo "    $1: the large file is written"
    for n in $(seq "$small"); do echo "file $n of $1, $RANDOM $RANDOM $RANDOM"; done > "$work/lines"
    (cd "$work/$1" && split -l 1 -a 4 "$work/lines" s) || return 1
    cp "$work/$1"/s* "$folder/" || return 1
    { [ ! -f "$place/SUMS" ] || grep -v " $1/" "$place/SUMS"; echo "$sum  $1/large"; (cd "$work" && shasum -a 256 "$1"/s*); } > "$work/SUMS"
    rm -rf "${work:?}/$1"; cp "$work/SUMS" "$place/SUMS" && sync
}
compare() { (cd "$place" 2> /dev/null && [ "$(wc -l < SUMS)" -gt "$small" ] && shasum -a 256 -c SUMS > "$work/compared" 2>&1); judge $? "$1: $(grep -c ': OK$' "$work/compared" 2> /dev/null) files as they were written"; }
# Only the volume, by its name, as the Finder does it, and not `unmountDisk` and `mountDisk`: those take the hidden partition EFI along, which Spotlight then begins to read and holds
here() { mount | grep -q " on $place "; }
in_() { here || diskutil mount "$name" >> "$work/said" 2>&1; here; }
out_() {    # a program may still look at a file for a moment, as with every disk
    local n
    for n in $(seq 24); do here || return 0; diskutil unmount "$place" >> "$work/said" 2>&1; here || return 0; sleep 5; done
    return 1
}
# Out and in again: what macOS remembers of the files is gone, and they come from the card
again() { : > "$work/said"; out_ && in_; local code=$?; judge $code "$1: unmounted and mounted"; [ $code = 0 ] || tail -5 "$work/said"; }
# Unmounted first, and with patience: a Spotlight that looks at the volume just now would keep the check from being made
check() {
    local part code; part=$(mount | sed -n "s|^/dev/\(disk[0-9]*s[0-9]*\) on $place .*|\1|p"); : > "$work/said"
    out_ || { judge 1 "$1: unmounted for the check"; tail -5 "$work/said"; return; }
    diskutil verifyVolume "$part" > "$work/said" 2>&1; code=$?; judge $code "$1: the file system"; [ $code = 0 ] || tail -5 "$work/said"
    in_; judge $? "$1: mounted again"
}
speed() { echo "    $1: $(($2 * 10 / ($3 > 0 ? $3 : 1) / 10)) MiB/s ($2 MiB in $3 s)"; }
# The driver's own lines about failures since this macOS started
quiet() {
    /usr/bin/log show --last boot --style compact --predicate 'eventMessage BEGINSWITH "BroadcomBCM2712SDHCI"' 2> /dev/null > "$work/log"
    ! grep -E 'SDHCI: ((read|write) of|too many|tuning again|the card (is GONE|takes no more writes|was silent|is not left|was taken out)|no disk)' "$work/log"; judge $? "the driver's log has no failure"
    grep -E ' MiB, |given up|modes 0x' "$work/log" | sed 's/^.*BroadcomBCM2712SDHCI: /    /' | tail -6
}

round() {   # <file system> <MiB>
    local at=$SECONDS
    diskutil eraseDisk "$1" "$name" GPT "$disk" > "$work/said" 2>&1 && here; judge $? "$1: formatted, in $((SECONDS - at)) s"
    here || { tail -5 "$work/said"; return; }
    touch "$place/.metadata_never_index"; mdutil -i off "$place" > /dev/null 2>&1        # Spotlight would hold the card just when it is to be unmounted
    at=$SECONDS; fill one "$2"; judge $? "$1: written"; speed "written, with the making of it" "$2" $((SECONDS - at))
    again "$1"; at=$SECONDS; compare "$1"; speed "read and compared" "$2" $((SECONDS - at))
    rm -rf "$place/one"/s*[a-m] && fill two $(($2 / 4)) && grep -v ' one/s.*[a-m]$' "$place/SUMS" > "$work/SUMS" && cp "$work/SUMS" "$place/SUMS"; judge $? "$1: half of the small ones deleted, more written"
    again "$1, after it"; compare "$1, after it"
    check "$1"
}

case "$word" in
all)
    more="${3:-}"; [ "${4:-}" = --yes-erase-this-card ] || stop "everything on $disk would be lost: --yes-erase-this-card. Nothing was touched"
    case "$more" in ''|*[!0-9]*) stop "how many MiB?";; esac
    [ "$more" -ge 16 ] && [ $((more * 2)) -lt "$size" ] || stop "$more MiB do not fit"
    [ "$(info 'Media Read-Only')" = No ] || stop "$disk is write-protected"
    for system in ${ROUNDS:-ExFAT APFS ExFAT}; do round "$system" "$more"; done
    quiet
    diskutil eject "$disk" > "$work/said" 2>&1; code=$?; sed 's/^/    /' "$work/said"; [ "$code" = 0 ] && ! here; judge $? "ejected"; sleep 5; quiet;;
after)
    in_ || stop "the volume $name does not mount: $(tail -1 "$work/said")"
    compare "after the restart"; check "after the restart"; quiet;;
busy)
    in_ || stop "the volume $name does not mount: $(tail -1 "$work/said")"
    mkdir -p "$place/busy" || stop "$place cannot be written to"
    echo "copying without an end: shut macOS down now"; n=0
    while cp "$place/one/large" "$place/busy/$((n % 4))"; do n=$((n + 1)); echo "copied $n"; done; bad=1;;
*) sed -n 5,18p "$0"; exit 2;;
esac
end
