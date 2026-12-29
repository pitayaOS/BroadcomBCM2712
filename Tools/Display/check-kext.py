#!/usr/bin/env python3
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""check-kext.py <binary> [stamp]: a build phase. Fails if

- the kext has instructions that the Pi cannot run; or
- our class's vtable is not IOMobileFramebufferLegacy's but for the methods we override, or one that Apple leaves pure is still missing.
  Needs the KDK of macOS 26.5; without it, a warning.

Both checks are in ../Shared/apple_classes.py ($SHARED_TOOLS). Without that folder the kext still builds, unchecked, with a warning."""
import importlib.util, os, sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
CLASS = "BroadcomBCM2712Display"


def apple():
    """Apple's slots. What Apple leaves pure has the name it has in Apple's own subclass."""
    spec = importlib.util.spec_from_file_location("classes", f"{HERE}/apple-classes.py")
    classes = importlib.util.module_from_spec(spec); spec.loader.exec_module(classes)
    return [name for name, _ in classes.named(classes.LEGACY[1], classes.slots(*classes.LEGACY), classes.slots(*classes.SUBCLASS))]


shared = os.environ.get("SHARED_TOOLS", f"{HERE}/../../../Shared")
if os.path.isfile(f"{shared}/apple_classes.py"):
    sys.path.insert(0, shared)
    import apple_classes
    apple_classes.check(sys.argv[1], CLASS, apple)
else:
    print(f"warning: no {shared}/apple_classes.py: neither the kext's instructions nor its vtable were checked")
if len(sys.argv) > 2:
    open(sys.argv[2], "w").close()
