#!/usr/bin/env python3
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""check-kext.py <binary> [stamp]: a build phase. Fails if the kext has instructions that the Pi cannot run, or if our declarations do not fit
IONVMeFamily's classes in the KDK of macOS 26.5: the sizes, each slot of both vtables but for the methods we override, and what the last look needs:
Apple's handler and where the controller has its timer for old commands.

Both are done by ../Shared/apple_classes.py, in $SHARED_TOOLS. Without it nothing is checked: a warning."""
import os
import re
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
SHARED = os.environ.get("SHARED_TOOLS", f"{HERE}/../../../Shared")
SOURCE = f"{HERE}/../../BroadcomBCM2712NVMe"
CLASSES = {"BroadcomBCM2712NVMe": ("IONVMeController", "IONVMeController.hpp"), "BroadcomBCM2712NVMeBuffer": ("AppleNVMeBuffer", "AppleNVMeBuffer.hpp")}


def last_look(apple):
    """What is wrong with the two that CommandTimeout() uses past the vtable: CheckForTimeout() must have the timer where the header says"""
    with open(apple, "rb") as f:
        data = f.read()
    if data[:4] == b"\xca\xfe\xba\xbe":                              # objdump heeds no architecture: give it the arm64e part
        parts = [struct.unpack_from(">5I", data, 8 + 20 * i) for i in range(struct.unpack_from(">I", data, 4)[0])]
        at, length = next((o, z) for cpu, _, o, z, _ in parts if cpu == 0x100000C)
        data = data[at:at + length]
    with tempfile.NamedTemporaryFile() as thin:
        thin.write(data)
        thin.flush()
        out = subprocess.run(["xcrun", "objdump", "-d", "--no-show-raw-insn", thin.name], capture_output=True, text=True, check=True).stdout
    with open(f"{SOURCE}/IONVMeController.hpp") as f:
        place = re.search(r"kRequestTimer = (0x[0-9a-f]+);", f.read())[1]
    bad = [] if "<__ZN16IONVMeController22HandleInterruptRequestEP22IOInterruptEventSourcei>:" in out else ["no HandleInterruptRequest(IOInterruptEventSource *, int)"]
    body = out.split("<__ZN16IONVMeController15CheckForTimeoutEP18IOTimerEventSource>:")
    body = body[1].split(">:")[0] if len(body) == 2 else ""
    for method, between in (("19DisableRequestTimerEv", 1), ("18EnableRequestTimerEb", 2)):
        if not re.search(rf"ldr\s+x0, \[x19, #{place}\]\n(?:.*\n){{0,{between}}}.*\bbl\s+.*<__ZN21AppleNVMeRequestTimer{method}", body):
            bad.append(f"CheckForTimeout() does not have the timer at {place} for {method}")
    return bad


def check(binary):
    sys.path.insert(0, SHARED)
    import apple_classes
    apple = f"{apple_classes.EXTENSIONS}/IONVMeFamily.kext/Contents/MacOS/IONVMeFamily"
    for ours, (base, header) in CLASSES.items():
        def sizes():
            with open(f"{SOURCE}/{header}") as f:
                says = int(re.search(rf"sizeof\({base}\) == (0x[0-9a-f]+)", f.read())[1], 16)
            real = apple_classes.size(apple, base)
            bad = [] if says == real else [f"an {base} has {real:#x} bytes, the header says {says:#x}"]
            return bad + (last_look(apple) if base == "IONVMeController" else [])
        apple_classes.check(binary, ours, lambda: apple_classes.slots(apple, base), sizes)


if __name__ == "__main__":
    if os.path.isfile(f"{SHARED}/apple_classes.py"):
        check(sys.argv[1])
    else:
        print(f"warning: no {SHARED}/apple_classes.py: the kext was not checked")
    if len(sys.argv) > 2:
        open(sys.argv[2], "w").close()
