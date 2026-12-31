#!/usr/bin/env python3
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""check-kext.py [26|27] <binary> [stamp]: a build phase. Fails if the kext has instructions that the Pi cannot run, or if IOPCIHostBridge.hpp does not fit
Apple's class: the size of an instance, and each slot of the vtable but for the methods we override. One kext serves both macOS, and a build compares it with the
Kernel Debug Kit of the one that it is made for (../apple_kit.py); by hand, with either.

Both are done by ../Shared/apple_classes.py, in $SHARED_TOOLS. Without it nothing is checked: a warning."""
import os
import re
import sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
SHARED = os.environ.get("SHARED_TOOLS", f"{HERE}/../../../Shared")
sys.path.insert(0, os.path.dirname(HERE))
import apple_kit

CLASS, BASE = "BroadcomBCM2712PCIe", "IOPCIHostBridge"


def check(binary, kit):
    sys.path.insert(0, SHARED)
    import apple_classes
    system = apple_kit.system(kit, apple_classes.KDK)
    apple = f"{apple_classes.EXTENSIONS}/IOPCIFamily.kext/Contents/MacOS/IOPCIFamily"

    def header():
        with open(f"{HERE}/../../{CLASS}/IOPCIHostBridge.hpp") as f:
            says = int(re.search(r"sizeof\(IOPCIHostBridge\) == (0x[0-9a-f]+)", f.read())[1], 16)
        real = apple_classes.size(apple, BASE)
        return [] if says == real else [f"an {BASE} has {real:#x} bytes, the header says {says:#x}"]

    def slots():
        """Apple's, with the pure ones named after those of IOPCI2PCIBridge, its own subclass of the same IOPCIBridge"""
        return [name for name, _ in apple_classes.named(BASE, apple_classes.slots(apple, BASE), apple_classes.slots(apple, "IOPCI2PCIBridge"))]

    apple_classes.check(binary, CLASS, slots, header)
    if system:
        print(f"compared with IOPCIFamily of {system}, in {os.path.basename(apple_classes.KDK)}")


if __name__ == "__main__":
    kit = apple_kit.choose()
    if os.path.isfile(f"{SHARED}/apple_classes.py"):
        check(sys.argv[1], kit)
    else:
        print(f"warning: no {SHARED}/apple_classes.py: the kext was not checked")
    if len(sys.argv) > 2:
        open(sys.argv[2], "w").close()
