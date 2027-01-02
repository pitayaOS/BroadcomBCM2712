#!/usr/bin/env python3
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""check-kext.py [26|27] <binary> [stamp]: a build phase. Fails if the kext has instructions that the Pi cannot run, or if our declarations do not fit
IONVMeFamily's classes in the Kernel Debug Kit of the macOS it is built for (../apple_kit.py): the sizes, each slot of both vtables but for the methods we
override, and every place past the vtables that we use, in the controller, in a command and in a buffer. For each of these there is one function of Apple's in which it
can be seen. And Info.plist has to say for which macOS the kext is, as far as it is not 26.

The vtables and the instructions are done by ../Shared/apple_classes.py, in $SHARED_TOOLS. Without it nothing is checked: a warning."""
import os
import plistlib
import re
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
SHARED = os.environ.get("SHARED_TOOLS", f"{HERE}/../../../Shared")
SOURCE = f"{HERE}/../../BroadcomBCM2712NVMe"
sys.path.insert(0, os.path.dirname(HERE))
import apple_kit

# Which header has which class: {}: 26 or 27
CONTROLLER, BUFFER, REQUEST = "IONVMeController-{}.hpp", "AppleNVMeBuffer.hpp", "AppleNVMeRequest.hpp"
CLASSES = {"BroadcomBCM2712NVMe": ("IONVMeController", CONTROLLER), "BroadcomBCM2712NVMeBuffer": ("AppleNVMeBuffer", BUFFER)}

# The header whose places these are, Apple's function, what has to stand in it, and how often: P(name) is the place that the header gives this name,
# P(name-8) one before it, and P(name-other) how far it is from the other. Instructions without addresses, one blank between words. All of these hold for both macOS
LOOKS = (
    # Who makes the lists of pages. The function in it is called with (object, size, alignment, mapper), and is signed with this type
    (CONTROLLER, "__ZN16IONVMeController17AllocateResourcesEv", r"add x5, x19, #P(kAllocator)$", 2),
    (CONTROLLER, "__ZN16AppleNVMeRequest17AllocatePRPBufferEjjP19NVMeBufferAllocatorP8IOMapper",
     r"ldp x\d+, x16, \[x2\]\n(?s:.*)lsl w2, w\d+, w\d+\n(?s:.*)mov x17, #P(kAllocatorType)\nbraa x16, x17$", 1),
    (CONTROLLER, "__ZN16AppleNVMeRequest4InitEPvyjttbP19NVMeBufferAllocator12NVMeCGType_tbP8IOMapper",
     r"ldp x0, x8, \[x23\]\n(?s:.*?)lsl w2, w10, w9\nmov x1, x22\nmov x17, #P(kAllocatorType)\nblraa x8, x17$", 1),
    # A buffer. Init() gets the size in w1 and the alignment in w2, and goes from the physical address back to the fields before it
    (BUFFER, "__ZN15AppleNVMeBuffer4InitEjjP8IOMappert", r"mov x22, x2\nmov x23, x1\nmov x20, x0\n(?s:.*)mov x25, x20\nstr xzr, \[x25, #P(kPhysical)\]!\n"
     r"stur x24, \[x25, #P(kMemory-kPhysical)\]\nstp w23, w22, \[x25, #P(kSize-kPhysical)\]$", 1),
    (BUFFER, "__ZN15AppleNVMeBuffer4InitEjjP8IOMappert", r"stp w23, w22, \[x25, #P(kAlignment-kPhysical-4)\]$", 1),
    (BUFFER, "__ZN15AppleNVMeBuffer4InitEjjP8IOMappert", r"ldr x2, \[x20, #P(kMemory)\]\nadd x0, x20, #P(kCommand)\nmov x1, x25\n(?:.*\n){1,2}bl .*<__Z9MapBufferPP12IODMACommandPy", 1),
    (BUFFER, "__ZN15AppleNVMeBuffer4freeEv", r"ldr x0, \[x0, #P(kCommand)\]\n(?s:.*)ldr x0, \[x19, #P(kMemory)\]$", 1),
    (BUFFER, "__ZNK15AppleNVMeBuffer18GetPhysicalAddressEv", r"ldr x0, \[x0, #P(kPhysical)\]\nret$", 1),
    (BUFFER, "__ZNK15AppleNVMeBuffer17GetVirtualAddressEv", r"ldr x0, \[x0, #P(kMemory)\]$", 1),
    # The last look: the timer, and the handler that goes through both completion queues and uses none of its arguments
    (CONTROLLER, "__ZN16IONVMeController15CheckForTimeoutEP18IOTimerEventSource", r"ldr x0, \[x19, #P(kRequestTimer)\]\n(?:.*\n){0,1}bl .*<__ZN21AppleNVMeRequestTimer19DisableRequestTimerEv", 1),
    (CONTROLLER, "__ZN16IONVMeController15CheckForTimeoutEP18IOTimerEventSource", r"ldr x0, \[x19, #P(kRequestTimer)\]\n(?:.*\n){0,2}bl .*<__ZN21AppleNVMeRequestTimer18EnableRequestTimerEb", 1),
    (CONTROLLER, "__ZN16IONVMeController22HandleInterruptRequestEP22IOInterruptEventSourcei", r"ldr x1, \[x19, #P(kCompletionQueues)\]\nmov x0, x19\nbl .*22ProcessCompletionQueue", 1),
    (CONTROLLER, "__ZN16IONVMeController22HandleInterruptRequestEP22IOInterruptEventSourcei", r"ldr x8, \[x19, #P(kCompletionQueues)\]\nadd x1, x8, #0x30\nmov x0, x19\nbl .*22ProcessCompletionQueue", 1),
    # The thread for sleep and wake begins where the vtable says, so at our ThreadEntry(). 0x3ea4 is the sign of that method there
    (CONTROLLER, "__ZN16IONVMeController17AllocateResourcesEv", r"add x16, x16, x17\nldr x8, \[x16\]\nmov x17, x16\nmov x16, x8\nmovk x17, #0x3ea4, lsl #48$", 1),
    # A command: how it is sent, and what is read of it
    (REQUEST, "__ZN16IONVMeController22ProcessSyncNVMeRequestEP16AppleNVMeRequest", r"ldr x0, \[x1, #P(kOwner)\]$", 1),
    (REQUEST, "__ZN16IONVMeController22ProcessCompletionQueueEP24AppleNVMeCompletionQueue", r"ldp w8, w9, \[x28\]\nstr w8, \[x27, #P(kAnswer)\]$", 1),
    (REQUEST, "__ZN16IONVMeController12SetNumQueuesEtt", r"ldr w8, \[x20, #P(kAnswer)\]$", 1),
    (REQUEST, "__ZN16IONVMeController22ProcessCompletionQueueEP24AppleNVMeCompletionQueue", r"str wzr, \[x27, #P(kResult)\]$", 1),
    (REQUEST, "__ZN16IONVMeController16AbortAllRequestsEi", r"str w20, \[x22, #P(kResult)\]$", 1),
    (REQUEST, "__ZN16IONVMeController22ProcessSyncNVMeRequestEP16AppleNVMeRequest", r"ldr w21, \[x19, #P(kResult)\]$", 1),
    (REQUEST, "__ZN16IONVMeController20IssueIdentifyCommandEP18IOMemoryDescriptorjb", r"str x21, \[x20, #P(kMemory)\]$", 1),
    (REQUEST, "__ZN16IONVMeController18RingSQTailDoorbellEP24AppleNVMeSubmissionQueueP16AppleNVMeRequest", r"ldrh w\d+, \[x2, #P(kQueue)\]$", 1),
    (REQUEST, "__ZN16IONVMeController10SetSQEntryEP16AppleNVMeRequestttPh", r"add x8, x1, #P(kWord0)\nldp q0, q1, \[x8\]\nldp q2, q3, \[x8, #0x20\]$", 1),
    (REQUEST, "__ZN16AppleNVMeRequest28BuildCommandSetTempThresholdEt",
     r"str w8, \[x0, #P(kWord0)\]\nstrh wzr, \[x0, #P(kQueue)\]\n(?:.*\n)?str w8, \[x0, #P(kWord10)\]\nstr w1, \[x0, #P(kWord11)\]$", 1),
    (REQUEST, "__ZN16AppleNVMeRequest23BuildCommandGetFeaturesEh", r"str w8, \[x0, #P(kWord0)\]\nstrh wzr, \[x0, #P(kQueue)\]\nstr w1, \[x0, #P(kWord10)\]\nret$", 1),
    (REQUEST, "__ZN16AppleNVMeRequest29BuildCommandSetFeaturesCommonEh", r"str w8, \[x0, #P(kWord0)\]\nstrh wzr, \[x0, #P(kQueue)\]\nstr w1, \[x0, #P(kWord10)\]\nret$", 1),
    (REQUEST, "__ZN16AppleNVMeRequest20GenerateIOVMSegmentsEyy", r"^bl ", 1),
)


def code(apple):
    """{function: its instructions as one text} of the part of the binary that the Pi's kernel loads"""
    with open(apple, "rb") as f:
        data = f.read()
    if data[:4] == b"\xca\xfe\xba\xbe":                              # objdump heeds no architecture: give it the arm64e part. 27 has one more behind it, for newer processors
        parts = [struct.unpack_from(">5I", data, 8 + 20 * i) for i in range(struct.unpack_from(">I", data, 4)[0])]
        at, length = next((o, z) for cpu, sub, o, z, _ in parts if cpu == 0x100000C and sub & 0xFFFFFF == 2)
        data = data[at:at + length]
    with tempfile.NamedTemporaryFile() as thin:
        thin.write(data)
        thin.flush()
        out = subprocess.run(["xcrun", "objdump", "-d", "--no-show-raw-insn", thin.name], capture_output=True, text=True, check=True).stdout
    functions = {}
    for name, body in re.findall(r"^[0-9a-f]+ <(.*)>:\n((?:.+\n)*)", out, re.M):
        functions[name] = "\n".join(re.sub(r"\s+", " ", re.sub(r"\s*; =.*", "", re.sub(r"^\s*[0-9a-f]+:\s*", "", line))).strip() for line in body.splitlines())
    return functions


def places(functions, headers):
    """What is wrong with the places past the vtables. `headers`: {name with {}: text}"""
    says = {header: {name: int(at, 16) for name, at in re.findall(r"\b(k\w+) = (0x[0-9a-f]+)\b", text)} for header, text in headers.items()}
    bad, seen = [], set()

    def place(header):
        def put(m):
            names = [name for name in m[1].split("-") if name.startswith("k")]
            seen.update((header, name) for name in names)
            if any(name not in says[header] for name in names):
                return "missing"
            first, *others = (says[header][word] if word in names else int(word) for word in m[1].split("-"))
            return f"{first - sum(others):#x}"
        return put

    for header, function, pattern, times in LOOKS:
        wanted = re.sub(r"P\(([\w-]+)\)", place(header), pattern)
        found = len(re.findall(wanted, functions.get(function, ""), re.M))
        if found < times:
            names = " ".join(dict.fromkeys(name for put in re.findall(r"P\(([\w-]+)\)", pattern) for name in re.findall(r"k\w+", put)))
            bad.append(f"{function} does not show {names or 'what it is looked at for'}" + (f" where the header has it: {', '.join(f'{n} {says[header].get(n, 0):#x}' for n in names.split())}" if names else ""))
    for header, names in says.items():
        bad += [f"nothing is looked for that would show {name} of {header}" for name in names if (header, name) not in seen]
    # The allocator is ours only as long as nothing of IONVMeController's writes there
    at = says[CONTROLLER].get("kAllocator", 0)
    writes = re.compile(rf"^(?:st[ru]r? .*, \[x(?!16)\d+, #(?:{at:#x})\]|stp .*, \[x(?!16)\d+, #(?:{at:#x}|{at - 8:#x})\])$", re.M)
    bad += [f"{name} writes at kAllocator: {m[0]}" for name, body in functions.items() if name.startswith("__ZN16IONVMeController") for m in writes.finditer(body)]
    return bad


def size(base, header, real):
    """What is wrong with the size that the header gives an instance"""
    found = re.search(rf"sizeof\({base}\) == (0x[0-9a-f]+)", header)
    return [] if found and int(found[1], 16) == real else [f"an {base} has {real:#x} bytes, the header says {found[1] if found else 'nothing'}"]


def info(plist, kit):
    """What is wrong with BuiltForMacOS. Who puts kexts into a collection reads it"""
    says, wanted = plist.get("BuiltForMacOS"), apple_kit.BUILT_FOR[kit]
    return [] if says == wanted else [f"Info.plist: BuiltForMacOS is {says}, and has to be {wanted}"]


def headers(kit):
    texts = {}
    for header in (CONTROLLER, BUFFER, REQUEST):
        with open(f"{SOURCE}/{header.format(kit)}") as f:
            texts[header] = f.read()
    return texts


def check(binary, kit):
    sys.path.insert(0, SHARED)
    import apple_classes
    apple = f"{apple_classes.EXTENSIONS}/IONVMeFamily.kext/Contents/MacOS/IONVMeFamily"
    with open(f"{os.path.dirname(os.path.dirname(os.path.abspath(binary)))}/Info.plist", "rb") as f:
        bad = info(plistlib.load(f), kit)
    if bad:
        sys.exit(f"error: {bad[0]}")
    system, texts = apple_kit.system(kit, apple_classes.KDK), headers(kit)
    for ours, (base, header) in CLASSES.items():
        def more():
            return size(base, texts[header], apple_classes.size(apple, base)) + (places(code(apple), texts) if base == "IONVMeController" else [])
        apple_classes.check(binary, ours, lambda: apple_classes.slots(apple, base), more)
    if system:
        print(f"compared with IONVMeFamily of {system}, in {os.path.basename(apple_classes.KDK)}")


if __name__ == "__main__":
    kit = apple_kit.choose()
    if os.path.isfile(f"{SHARED}/apple_classes.py"):
        check(sys.argv[1], kit)
    else:
        print(f"warning: no {SHARED}/apple_classes.py: the kext was not checked")
    if len(sys.argv) > 2:
        open(sys.argv[2], "w").close()
