#!/usr/bin/env python3
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""check-kext.py <binary> [stamp]: a build phase. Fails if

- the kext has instructions that the Pi cannot run; or
- IOWatchdog.hpp does not fit Apple's class: the size of an instance, and each slot of the vtable but for the methods we override.
  Needs the KDK of macOS 26.5; without it, a warning.

Both are done by ../Shared/apple_classes.py, in $SHARED_TOOLS. Without it nothing is checked: a warning."""
import os
import re
import sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
SHARED = os.environ.get("SHARED_TOOLS", f"{HERE}/../../../Shared")
WATCHDOG_KEXT = "watchdog.kext/Contents/MacOS/watchdog"
CLASS, BASE = "BroadcomBCM2712Watchdog", "IOWatchdog"
# The pure virtual ones have no name in Apple's vtable. The order: start() calls the first, stop() the second, and nobody the third;
# the names are those of SMCWatchDogTimer, Apple's subclass in AppleSMC.kext.
PURE = {272: "enableWatchdog()", 273: "disableWatchdog()", 274: "extendWatchdog()"}


def check(binary):
    sys.path.insert(0, SHARED)
    import apple_classes
    apple = f"{apple_classes.EXTENSIONS}/{WATCHDOG_KEXT}"

    def slots():
        return [f"{BASE}::{PURE[i]}" if i in PURE and "pure" in name else name for i, name in enumerate(apple_classes.slots(apple, BASE))]

    def header():
        with open(f"{HERE}/../../{CLASS}/IOWatchdog.hpp") as f:
            says = int(re.search(r"sizeof\(IOWatchdog\) == (0x[0-9a-f]+)", f.read())[1], 16)
        real = apple_classes.size(apple, BASE)
        return [] if says == real else [f"an {BASE} has {real:#x} bytes, the header says {says:#x}"]

    apple_classes.check(binary, CLASS, slots, header)


if __name__ == "__main__":
    if os.path.isfile(f"{SHARED}/apple_classes.py"):
        check(sys.argv[1])
    else:
        print(f"warning: no {SHARED}/apple_classes.py: the kext was not checked")
    if len(sys.argv) > 2:
        open(sys.argv[2], "w").close()
