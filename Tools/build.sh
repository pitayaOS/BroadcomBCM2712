#!/bin/bash
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
# build.sh [driver]...: builds the kexts with Xcode, outside the IDE, into build/xcode/Build/Products/<configuration>
# build.sh test [driver]...: runs the unit tests
# A driver is Clocks, Display, GPIO, HEVC, IOMMU, Mailbox, NVMe, PCIe, SDHCI, Sound, UART or Watchdog; without one, all. CONFIGURATION=Debug for a debug build.
# MACOS=27: for macOS 27.3.1, into build/xcode-27. Without it, or with 26, for macOS 26.5 and 26.7.5
cd "$(dirname "$0")/.." && mkdir -p build || exit 1
what=(-configuration "${CONFIGURATION:-Release}" build); name=build
[ "${1:-}" = test ] && { what=(-destination platform=macOS test); name=test; shift; }
[ $# -gt 0 ] || set -- all
xcode=build/xcode; kit=""
case "${MACOS:-26}" in 26) ;; 27) kit=-27; xcode+=-27; what+=(MACOS_KIT=27);; *) echo "MACOS is 26 or 27, not $MACOS" >&2; exit 2;; esac
r=0
for driver in "$@"; do
    case "$driver" in all) scheme="All BCM2712 Drivers";; Clocks|Display|GPIO|HEVC|IOMMU|Mailbox|NVMe|PCIe|SDHCI|Sound|UART|Watchdog) scheme="BroadcomBCM2712$driver";; *) sed -n 4,7p "$0"; exit 2;; esac
    log="build/$name$kit-$driver.log"
    xcodebuild -project BroadcomBCM2712.xcodeproj -scheme "$scheme" -derivedDataPath "$xcode" "${what[@]}" > "$log" 2>&1 || r=$?
    grep -E '(error|warning): |^error|(BUILD|TEST) (SUCC|FAIL)|instructions, none|vtable slots|^Test Case.*failed|Executed ' "$log" | grep -v 'libkmod.a' | sort -u | cut -c1-300
done
exit $r
