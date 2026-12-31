#!/usr/bin/env python3
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""check-kext.py <binary> [stamp]: a build phase. Fails if

- the kext has instructions that the Pi cannot run; or
- our class's vtable is not IOMobileFramebufferLegacy's but for the methods we override, or one that Apple leaves pure is still missing.
  Needs the KDK of macOS 26.5, or with MACOS_KIT=27 that of 27.3.1; without it, a warning; or
- the kext does not say for which macOS it is: one for 27.3.1 has the key BuiltForMacOS, one for 26.5 and 26.7.5 has none; or
- its own macOS lacks a name that it takes, or the other one lacks none, so that a collection of the wrong macOS would take it
  (own/framebuffer-frame/tests/libraries.py). Needs the installed KDKs of both; without one, a warning.
Without MACOS_KIT, by hand, that key says which kit it is.

The first two are in ../Shared/apple_classes.py ($SHARED_TOOLS). Without that folder the kext still builds, unchecked, with a warning."""
import atexit, importlib.util, os, plistlib, sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
CLASS = "BroadcomBCM2712Display"


def built_for():
    """What the kext says, or None: "27.3.1" """
    with open(os.path.join(os.path.dirname(sys.argv[1]), "../Info.plist"), "rb") as f:
        return plistlib.load(f).get("BuiltForMacOS")


def apple():
    """Apple's slots. What Apple leaves pure has the name it has in Apple's own subclass."""
    return [name for name, _ in classes.named(classes.LEGACY[1], classes.slots(*classes.LEGACY), classes.slots(*classes.SUBCLASS))]


def load(name, path):
    """A module by its file: the sandbox of a build phase lets us read the files that the phase names, and no folder"""
    spec = importlib.util.spec_from_file_location(name, path)
    sys.modules[name] = module = importlib.util.module_from_spec(spec); spec.loader.exec_module(module)
    return module


def check_names():
    """By names: the macOS for which the kext is built takes it, and the other one refuses it"""
    own = f"{HERE}/own"
    if not os.path.isfile(f"{own}/kits.py"):            # as in the public copy
        print(f"warning: no {own}: it is not checked that the other macOS refuses the kext")
        return
    kits = load("kits", f"{own}/kits.py")
    load("machofile", f"{own}/framebuffer-frame/tests/machofile.py")
    there = kits.installed()
    if {kits.system(kit) for kit in there} != {"26", "27"}:
        print("warning: without the KDKs of 26.5 and 27.3.1 it is not checked that the other macOS refuses the kext")
        if len(sys.argv) > 2:                           # as apple_classes.py does it: no stamp, so that the check is made when the kits are back
            atexit.register(lambda: os.path.exists(sys.argv[2]) and os.unlink(sys.argv[2]))
        return
    bundle = os.path.abspath(os.path.join(os.path.dirname(sys.argv[1]), "../.."))
    if load("libraries", f"{own}/framebuffer-frame/tests/libraries.py").main(bundle, system, there) != 0:
        sys.exit("error: the kext does not fit its macOS, or fits the other one, too: see the lines above")


said = built_for()
system = os.environ.setdefault("MACOS_KIT", said.split(".")[0] if said else "26")
if said != {"26": None, "27": "27.3.1"}.get(system, ""):
    sys.exit(f"error: a kext for MACOS_KIT={system} must not say that it is built for macOS {said}")
shared = os.environ.get("SHARED_TOOLS", f"{HERE}/../../../Shared")
if os.path.isfile(f"{shared}/apple_classes.py"):
    sys.path.insert(0, shared)
    import apple_classes
    classes = load("classes", f"{HERE}/apple-classes.py")
    if system != "26":                                  # apple_classes.py looks for the kit of 26.5 by itself
        apple_classes.KDK, apple_classes.KDK_WRONG = classes.KDK, f"{classes.KDK} is not there"
    apple_classes.check(sys.argv[1], CLASS, apple)
    check_names()
else:
    print(f"warning: no {shared}/apple_classes.py: the kext's instructions, its vtable and what it takes were not checked")
if len(sys.argv) > 2:
    open(sys.argv[2], "w").close()
