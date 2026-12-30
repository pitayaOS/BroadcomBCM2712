#!/bin/bash
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
#
# run.sh [old|fast|driver|both|all] [part of a test's name]: builds SDHost.hpp with its tests and the model of host and card, with checks of memory and arithmetic, and runs them.
# old: finding a card, reading and writing at 3.3 V; fast: the modes at 1.8 V; driver: cards that fail, that are slow, that come and go; both: old and fast; all: the three of them.
# PIECE: another folder with an SDHost.hpp to be tested; FRAME: another folder with an SDModel.hpp, for "old". Neither is needed for the files that are here.
set -euo pipefail; here=$(cd "$(dirname "$0")" && pwd); frame=${FRAME:-$here/fast}; piece=${PIECE:-$here/../../../../../BroadcomBCM2712SDHCI}; out=$(mktemp -d); which=${1:-all}
trap 'rm -rf "$out"' EXIT
limited() { perl -e 'alarm shift; exec @ARGV or die "$!\n"' "${LIMIT:-900}" "$@"; } # LIMIT: seconds for one test program; the alarm stays over exec and ends the program itself, so a test that hangs leaves nothing behind
build() { xcrun clang++ -std=c++20 -Wall -Wextra -g -O2 -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$piece" -I"$here/.." -I"$2" -I"$here" "$3" -o "$out/$1"; }
if [ "$which" = old ] || [ "$which" = both ] || [ "$which" = all ]; then build old "$frame" "$here/tests.cpp"; limited "$out/old" "${@:2}"; fi
if [ "$which" = fast ] || [ "$which" = both ] || [ "$which" = all ]; then build fast "$here/fast" "$here/fast/tests.cpp"; limited "$out/fast" "${@:2}"; fi
if [ "$which" = driver ] || [ "$which" = all ]; then build driver "$here/fast" "$here/driver/tests.cpp"; limited "$out/driver" "${@:2}"; fi
