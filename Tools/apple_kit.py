# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""apple_kit.py: for which macOS a driver is built, 26 or 27, and Apple's Kernel Debug Kit (KDK) that its checks compare with. For the build phases and
the generators in Tools: a module, to be imported before ../Shared's apple_classes.py, which looks for $KDK when it is imported.

choose() takes 26 or 27 out of sys.argv if it is the first argument; else $MACOS_KIT says it, the project's build setting, which Xcode hands to a
build phase; else it is 26. An explicit $KDK wins over the kit's own, as long as it is one of the same macOS: system() sees to that.
Apple's Python 3.9 can read this file as well."""
import os
import plistlib
import sys

# What the kit is for, as the headers' texts and BuiltForMacOS name it. 26.5 and 26.7.5 have the same code in both families, IONVMeFamily and IOPCIFamily
NAMES = {"26": "26.5 (25F71) and 26.7.5 (25G450)", "27": "27.3.1 (26C91)"}
# What Info.plist says in BuiltForMacOS; a kext for 26 has no such key
BUILT_FOR = {"26": None, "27": "27.3.1"}
KDK_27 = "/Library/Developer/KDKs/KDK_27.3.1_26C91.kdk"         # for 26 ../Shared/kdk.py knows the place, and others if that kit is not whole


def choose():
    kit = sys.argv.pop(1) if len(sys.argv) > 1 and sys.argv[1].isdigit() else os.environ.get("MACOS_KIT") or "26"
    if kit not in NAMES:
        sys.exit(f"error: the macOS to build for is {kit}: only 26 and 27 are known")
    if kit == "27" and not os.environ.get("KDK"):
        os.environ["KDK"] = KDK_27
    return kit


def system(kit, kdk):
    """Which macOS this KDK is of, by its own word, for the line that says what a kext was compared with. One of another macOS than `kit` ends the program: what
    is compared with it proves nothing for `kit`. None if the KDK is not there; who needs it says so"""
    if not os.path.isdir(kdk):
        return None
    try:
        with open(f"{kdk}/System/Library/CoreServices/SystemVersion.plist", "rb") as f:
            says = plistlib.load(f)
        version, build = says["ProductVersion"], says["ProductBuildVersion"]
    except (OSError, KeyError, plistlib.InvalidFileException):
        sys.exit(f"error: {kdk} does not say of which macOS it is")
    if version.split(".")[0] != kit:
        sys.exit(f"error: {kdk} is of macOS {version} ({build}), and the kext is to be compared with macOS {kit}: set $KDK and the kit alike, or leave $KDK out")
    return f"macOS {version} ({build})"
