#!/bin/bash
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
#
# Compiles the class, SDDriver.cpp and SDHost.hpp as a kext would be: against the kernel's headers, without the C++ library and with general registers only. The Mac's own build
# does not see what is missing there. PIECE and HOST: other folders with these files; KDK: another Kernel Debug Kit.
# Then looks whether each symbol that they need is one that the KDK's System.kext gives to kexts, or IOStorageFamily's.
set -euo pipefail; here=$(cd "$(dirname "$0")" && pwd); piece=${PIECE:-$here/../../../../../BroadcomBCM2712SDHCI}; host=${HOST:-$here/../../../../../BroadcomBCM2712SDHCI}; out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
kdk=${KDK:-/Library/Developer/KDKs/KDK_26.5_25F71.kdk}/System/Library/Extensions
headers=$(xcrun --show-sdk-path)/System/Library/Frameworks/Kernel.framework/Headers
for file in BroadcomBCM2712SDHCI SDDriver; do
    xcrun clang++ -std=c++20 -arch arm64e -mkernel -fapple-kext -fno-exceptions -fno-rtti -fno-threadsafe-statics -mgeneral-regs-only -DKERNEL -DAPPLE -nostdinc -I"$headers" -I"$piece" -I"$host" \
        -Wall -Wextra -Wno-unused-parameter -Wframe-larger-than=2048 -Os -c "$piece/$file.cpp" -o "$out/$file.o"
done
echo "it compiles for the kernel"
for kext in IOKit Libkern Mach BSDKernel; do nm -arch arm64e -g -j "$kdk/System.kext/PlugIns/$kext.kext/$kext" 2>/dev/null; done > "$out/given"
family=$(ls "$kdk"/IOStorageFamily.kext/Contents/MacOS/IOStorageFamily "$kdk"/IOStorageFamily.kext/IOStorageFamily 2>/dev/null | head -1 || true)
nm -arch arm64e -g -j "$family" >> "$out/given" 2>/dev/null || { echo "no IOStorageFamily in the KDK"; exit 1; }
nm -g -j -U "$out"/*.o | grep '^_' | sort -u > "$out/ours"; nm -g -j -u "$out"/*.o | grep '^_' | sort -u > "$out/needed"; sort -u "$out/given" -o "$out/given"
missing=$(comm -23 "$out/needed" "$out/given" | comm -23 - "$out/ours")
[ -z "$missing" ] || { echo "kexts do not get:"; echo "$missing"; exit 1; }
echo "all $(wc -l < "$out/needed" | tr -d ' ') symbols that they need are given to kexts"
