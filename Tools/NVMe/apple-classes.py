#!/usr/bin/env python3
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""apple-classes.py <out.hpp>: writes BroadcomBCM2712NVMe/IONVMeController.hpp, the declaration of Apple's driver for any NVMe drive.

Apple publishes no header for it. The names, order and size come from the vtable and the metaclass in the KDK's IONVMeFamily, so that our class
gets Apple's vtable with our overrides in it. Run it again for another macOS; check-kext.py compares each build with Apple's.
Needs ../Shared, which is not public, or its path in $SHARED_TOOLS."""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.environ.get("SHARED_TOOLS", f"{HERE}/../../../Shared"))
from apple_classes import EXTENSIONS, ours, size, slots

FAMILY, CLASS = f"{EXTENSIONS}/IONVMeFamily.kext/Contents/MacOS/IONVMeFamily", "IONVMeController"
# What IOService declares and Apple overrides, with the return types of the public header; and what we override, as read in Apple's code
RETURNS = {
    "free": "void", "start": "bool", "stop": "void", "getWorkLoop": "IOWorkLoop *", "setPowerState": "IOReturn", "setProperties": "IOReturn",
    "systemWillShutdown": "void", "terminate": "bool", "finalize": "bool", "willTerminate": "bool", "didTerminate": "bool", "configureReport": "IOReturn",
    "updateReport": "IOReturn", "callPlatformFunction": "IOReturn", "setAggressiveness": "IOReturn", "initialPowerStateForDomainState": "unsigned long",
    "AllocateNVMeBuffer": "AppleNVMeBuffer *", "AllocateNVMeQueue": "AppleNVMeBuffer *", "SubmitCommand": "void",
}
KNOWN = {"IOService", "OSDictionary", "OSObject", "OSSymbol", "IOMemoryDescriptor", "IOInterruptEventSource", "IOFilterInterruptEventSource", "IOReportChannelList", "task",
         "AppleNVMeRequest", "AppleNVMeBuffer"}
WORDS = {"unsigned", "signed", "int", "long", "short", "char", "bool", "const", "void"}
# Methods outside the vtable that we call, as the KDK's binary has them, with what they return as read in Apple's code. check-kext.py looks only for HandleInterruptRequest(); look for the other by hand for another macOS
PLAIN = {"HandleInterruptRequest(IOInterruptEventSource*, int)": "void", "ProcessSyncNVMeRequest(AppleNVMeRequest*)": "IOReturn"}
REQUEST_TIMER = 0x128       # where CheckForTimeout() has its timer; check-kext.py looks there
PREAMBLE = """//
//  IONVMeController.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Declarations of interfaces of Apple's. Our own text here is under the Apache License 2.0; CREDITS.md says where each declaration comes from.
//
//  Apple's driver for any NVMe drive, in IONVMeFamily of macOS 26.5 (25F71), for which Apple publishes no header. Made by
//  Tools/NVMe/apple-classes.py from the KDK; do not edit. The order of the methods is the order in Apple's vtable. Return types are not in the
//  binary: uint64_t stands for all that we do not know, so look at the method before you use more of a result than its low bits.
//

#ifndef IONVMeController_hpp
#define IONVMeController_hpp

#include <IOKit/IOFilterInterruptEventSource.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winconsistent-missing-override"
#pragma clang diagnostic ignored "-Wsuggest-override"
#pragma clang diagnostic ignored "-Woverloaded-virtual"

class AppleNVMeBuffer; class AppleNVMeRequest;
"""


def types(names):
    """(enums, structs) that the methods mention and nothing declares: what is passed by value is an enum, the rest are behind pointers"""
    enums, structs = set(), set()
    for name in names:
        for p in re.split(r",(?![^()]*\))", re.match(r"[\w:]+::~?\w+\((.*)\)(?: const)?$", name)[1]):
            for t in re.findall(r"[A-Za-z_]\w*", p):
                if t not in WORDS and t not in KNOWN:
                    (structs if "*" in p else enums).add(t)
    return enums, structs - enums


def declare(name):
    rest = name.split("::", 1)[1]
    returns = RETURNS.get(re.match(r"~?\w+", rest)[0], "uint64_t")
    return f"    virtual {returns}{'' if returns.endswith('*') else ' '}{rest.replace('task*', 'task_t')};\n"


def main(path):
    table, bytes_ = slots(FAMILY, CLASS), size(FAMILY, CLASS)
    assert not any("pure" in n for n in table), "Apple's class is not as expected"
    names = [n for n in table if ours(n, CLASS)]
    enums, structs = types(names)
    text = PREAMBLE + "".join(f"enum {t} : int;\n" for t in sorted(enums)) + "".join(f"struct {t};\n" for t in sorted(structs))
    text += f"\nclass {CLASS} : public IOService\n{{\n    OSDeclareDefaultStructors({CLASS})\n\npublic:\n" + "".join(map(declare, names))
    text += "\n    // Outside the vtable\n" + "".join(f"    {returns} {name};\n" for name, returns in PLAIN.items())
    text += f"    static constexpr uintptr_t kRequestTimer = {REQUEST_TIMER:#x};        ///< Where the controller has its AppleNVMeRequestTimer, as CheckForTimeout() uses it\n"
    text += f"\nprotected:\n    UInt8 _apple[{bytes_:#x} - sizeof(IOService)];\n}};\nstatic_assert(sizeof({CLASS}) == {bytes_:#x});\n"
    open(path, "w").write(text + "\n#pragma clang diagnostic pop\n\n#endif /* IONVMeController_hpp */\n")
    print(f"{path}: {CLASS} {len(table)} slots, {bytes_:#x} bytes")


if __name__ == "__main__":
    main(sys.argv[1])
