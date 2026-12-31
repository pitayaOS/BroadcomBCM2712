#!/usr/bin/env python3
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""apple-classes.py [out.hpp]: writes the declarations of IOMobileFramebuffer and IOMobileFramebufferLegacy: BroadcomBCM2712Display/macOS26/IOMobileFramebuffer.hpp
of macOS 26.5 (and 26.7.5, which has the same), or with MACOS_KIT=27 macOS27/IOMobileFramebuffer.hpp of macOS 27.3.1.

Apple publishes no headers for them. The names, order and sizes come from the vtables and metaclasses in the KDK's kexts, so that our
class gets Apple's vtable with our overrides in it. Where a method is pure in both classes, its name comes from AppleParavirtDisplay,
Apple's own subclass for virtual machines. Run it again for another macOS; check-kext.py compares each build with Apple's.
Needs ../Shared, which is not public, or its path in $SHARED_TOOLS."""
import os, plistlib, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.environ.get("SHARED_TOOLS", f"{HERE}/../../../Shared"))
from apple_classes import named, ours, size, slots
# $MACOS_KIT, the build setting, says for which macOS, as AppleSystem.hpp has it. Its kit is $KDK, or build/kdk (for 27 build/kdk-27) if there is one (a link to a copy, for when an installed kit lacks
# some of Apple's kexts), or the installed one
SYSTEM = os.environ.get("MACOS_KIT") or "26"
COPY, INSTALLED, HOLDS = {"26": ("kdk", "KDK_26.5_25F71.kdk", "26.5 (25F71) and 26.7.5 (25G450)"), "27": ("kdk-27", "KDK_27.3.1_26C91.kdk", "27.3.1 (26C91)")}.get(SYSTEM) or sys.exit(f"error: MACOS_KIT is 26 or 27, not {SYSTEM}")
KDK = os.environ.get("KDK") or next((k for k in (os.path.join(os.path.dirname(os.path.realpath(__file__)), "../../build", COPY),) if os.path.isdir(k)), f"/Library/Developer/KDKs/{INSTALLED}")
EXTENSIONS = f"{KDK}/System/Library/Extensions"
FAMILY = f"{EXTENSIONS}/IOMobileGraphicsFamily.kext/Contents/MacOS/IOMobileGraphicsFamily"
BASE = (FAMILY, "IOMobileFramebuffer")
LEGACY = (FAMILY, "IOMobileFramebufferLegacy")
SUBCLASS = (f"{EXTENSIONS}/AppleParavirtGPUIOGPUFamily.kext/Contents/MacOS/AppleParavirtGPUIOGPUFamily", "AppleParavirtDisplay")

# What IOService declares and Apple overrides, with the return types of the public header.
RETURNS = {
    "init": "bool", "free": "void", "probe": "IOService *", "start": "bool", "stop": "void", "getWorkLoop": "IOWorkLoop *",
    "newUserClient": "IOReturn", "setPowerState": "IOReturn", "setProperties": "IOReturn", "systemWillShutdown": "void",
    "message": "IOReturn", "terminate": "bool", "finalize": "bool", "willTerminate": "bool", "didTerminate": "bool",
}
NESTED = ("SwapInfoBlob", "pstatechgreq")               # these are types of IOMobileFramebufferLegacy, and the first is a global one too
KNOWN = {"IOService", "OSDictionary", "OSObject", "IOUserClient", "IOMemoryMap", "IOSurface", "task", "IOMobileFramebufferUserClient"}
WORDS = {"unsigned", "signed", "int", "long", "short", "char", "bool", "float", "double", "const", "void"}
PREAMBLE = """//
//  IOMobileFramebuffer.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Declarations of interfaces of Apple's. Our own text here is under the Apache License 2.0; CREDITS.md says where each declaration comes from.
//
//  The classes of IOMobileGraphicsFamily in macOS VERSION, for which Apple publishes no headers. Made by Tools/Display/apple-classes.py
//  from the KDK; do not edit. The order of the methods is the order in Apple's vtables. Return types are not in the binaries:
//  uint64_t stands for all that we do not know, so look at the method before you use more of a result than its low bits.
//

#ifndef IOMobileFramebuffer_hpp
#define IOMobileFramebuffer_hpp

#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winconsistent-missing-override"
#pragma clang diagnostic ignored "-Wsuggest-override"
#pragma clang diagnostic ignored "-Woverloaded-virtual"

class IOSurface; class IOMobileFramebufferUserClient;
namespace IOMFB { struct RefreshTimingAttributes; namespace AP { struct DisplayedData; } }
"""



def parameters(name):
    return re.match(r"[\w:]+::~?\w+\((.*)\)(?: const)?$", name)[1]


def types(names):
    """(enums, structs) that the methods mention and nothing declares: what is passed by value is an enum, the rest are behind pointers"""
    enums, structs = set(), set()
    for name in names:
        for p in re.split(r",(?![^()]*\))", parameters(name)):
            for t in re.findall(r"[A-Za-z_][\w:]*", p):
                if t not in WORDS and t not in KNOWN and "::" not in t:
                    (structs if "*" in p else enums).add(t)
    return enums, structs - enums


def declare(name, pure=False):
    cls, rest = name.split("::", 1)
    method = re.match(r"~?\w+", rest)[0]
    for t in NESTED:
        rest = re.sub(rf"(?<![\w:]){t}\b", f"::{t}", rest)
    rest = rest.replace(f"{cls}::", "").replace("task*", "task_t").replace("(void)", "()")
    returns = RETURNS.get(method, "uint64_t")
    return f"    virtual {returns}{'' if returns.endswith('*') else ' '}{rest}{' = 0' if pure else ''};\n"



def version():
    """What the header says of itself: for which macOS it holds. A kit that is none of ours is named alone"""
    with open(f"{KDK}/System/Library/CoreServices/SystemVersion.plist", "rb") as f:
        says = plistlib.load(f)
    own = f"{says['ProductVersion']} ({says['ProductBuildVersion']})"
    return HOLDS if own in HOLDS else own


def main(path):
    sub = slots(*SUBCLASS)
    legacy = named(LEGACY[1], slots(*LEGACY), sub)
    base = named(BASE[1], slots(*BASE), [n for n, _ in legacy])
    assert len(base) < len(legacy) <= len(sub) and not any("pure" in n for n, _ in base + legacy), "Apple's classes are not as expected"
    first = [(n, p) for n, p in base if ours(n, BASE[1])]
    second = [(n, p) for n, p in legacy if ours(n, LEGACY[1])]
    enums, structs = types(n for n, _ in first + second)
    sizes = size(*BASE), size(*LEGACY)
    text = PREAMBLE.replace("VERSION", version()) + "".join(f"enum {t} : int;\n" for t in sorted(enums)) + "".join(f"struct {t};\n" for t in sorted(structs))
    text += "\nclass IOMobileFramebuffer : public IOService\n{\n    OSDeclareAbstractStructors(IOMobileFramebuffer)\n\npublic:\n"
    text += "".join(declare(n, p) for n, p in first)
    text += f"\nprotected:\n    UInt8 _apple1[{sizes[0]:#x} - sizeof(IOService)];\n}};\nstatic_assert(sizeof(IOMobileFramebuffer) == {sizes[0]:#x});\n"
    text += "\nclass IOMobileFramebufferLegacy : public IOMobileFramebuffer\n{\n    OSDeclareAbstractStructors(IOMobileFramebufferLegacy)\n\npublic:\n"
    text += "    struct pstatechgreq;\n    struct SwapInfoBlob;                                ///< Apple's class passes it on unread, so what is in it is for SwapReport.hpp to say\n"
    text += "    void update_swap_info_state_gated(IOMFBSwapIORequest *request, IOMFBSwapCompletionState state);\n"
    text += "    void swap_info_notify_dispatch_gated(SwapInfoBlob *);\n"
    text += "".join(declare(n, p) for n, p in second)
    text += f"\nprotected:\n    UInt8 _apple2[{sizes[1]:#x} - {sizes[0]:#x}];\n}};\nstatic_assert(sizeof(IOMobileFramebufferLegacy) == {sizes[1]:#x});\n"
    text += "\n#pragma clang diagnostic pop\n\n#endif /* IOMobileFramebuffer_hpp */\n"
    open(path, "w").write(text)
    print(f"{path}: IOMobileFramebuffer {len(base)} slots, {sizes[0]:#x} bytes; IOMobileFramebufferLegacy {len(legacy)} slots, {sizes[1]:#x} bytes")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else f"{HERE}/../../BroadcomBCM2712Display/macOS{SYSTEM}/IOMobileFramebuffer.hpp")
