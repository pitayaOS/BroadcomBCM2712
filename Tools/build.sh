#!/bin/bash
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
# build.sh [driver]...: builds the kexts with Xcode, outside the IDE, into build/xcode/Build/Products/<configuration>
# build.sh test [driver]...: runs the unit tests
# A driver is Clocks, Display, GPIO, HEVC, IOMMU, Mailbox, NVMe, PCIe, SDHCI, Sound, UART or Watchdog; without one, all. CONFIGURATION=Debug for a debug build.
cd "$(dirname "$0")/.." && mkdir -p build || exit 1
what=(-configuration "${CONFIGURATION:-Release}" build); name=build
[ "${1:-}" = test ] && { what=(-destination platform=macOS test); name=test; shift; }
[ $# -gt 0 ] || set -- all
r=0
for driver in "$@"; do
    case "$driver" in all) scheme="All BCM2712 Drivers";; Clocks|Display|GPIO|HEVC|IOMMU|Mailbox|NVMe|PCIe|SDHCI|Sound|UART|Watchdog) scheme="BroadcomBCM2712$driver";; *) sed -n 4,6p "$0"; exit 2;; esac
    log="build/$name-$driver.log"
    xcodebuild -project BroadcomBCM2712.xcodeproj -scheme "$scheme" -derivedDataPath build/xcode "${what[@]}" > "$log" 2>&1 || r=$?
    grep -E '(error|warning): |^error|(BUILD|TEST) (SUCC|FAIL)|instructions, none|vtable slots|^Test Case.*failed|Executed ' "$log" | grep -v 'libkmod.a' | sort -u | cut -c1-300
done
exit $r
