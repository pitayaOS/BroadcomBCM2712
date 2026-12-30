#!/bin/bash
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
#
# run.sh [address|thread] [part of a test's name]: builds the class and SDDriver.cpp with a stand-in for the kernel and the model of sd-card-host, with checks of memory or of threads, and runs the tests.
# PIECE: another folder with the class to be tested; HOST: another one with SDHost.hpp. Neither is needed for the files that are here.
set -euo pipefail; here=$(cd "$(dirname "$0")" && pwd); piece=${PIECE:-$here/../../../../../BroadcomBCM2712SDHCI}; host=${HOST:-$here/../../../../../BroadcomBCM2712SDHCI}; out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
limited() { perl -e 'alarm shift; exec @ARGV or die "$!\n"' "${LIMIT:-300}" "$@"; } # LIMIT: seconds for one test program; the alarm stays over exec and ends the program itself, so a test that hangs leaves nothing behind
check=${1:-address}; [ "$check" = address ] && check=address,undefined
xcrun clang++ -std=c++20 -Wall -Wextra -Wno-unused-parameter -Wno-unused-private-field -g -O1 -fsanitize="$check" -I"$here/standin" -I"$here" -I"$piece" -I"$host" -I"$here/../../sd-card-host/tests/fast" \
    "$here"/tests.cpp "$here"/Board.cpp "$here"/standin/Kernel.cpp "$piece"/BroadcomBCM2712SDHCI.cpp "$piece"/SDDriver.cpp -o "$out/tests"
limited "$out/tests" "${@:2}"
