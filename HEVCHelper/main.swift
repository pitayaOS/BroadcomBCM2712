//
//  main.swift
//  The helper process of the kext BroadcomBCM2712HEVC: it reads HEVC's headers for the kext until it is killed or the kext is gone. launchd starts it, and starts it again if it
//  ends (io.xcr.BroadcomBCM2712HEVC.helper.plist).
//
//  helper [<priority> [sinking]]
//      priority    of its one thread, by the kernel's number; without it kHelpersPriority (Priority.h)
//      sinking     any second argument: the priority goes down while the thread computes. Without it the priority is fixed
//
//  The order matters. launchd starts the helper as root, as the kext takes no other process. It takes its priority, opens the connection to the kext and maps the memory for the
//  messages. Then confine() gives up root for good and enters a sandbox that allows computing and nothing else (Kernel.swift, Kernel.h). Only after that does serve() ask for the
//  first message, so no byte of a film is read as root or outside the sandbox. If any of these steps fails the helper ends.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

import Darwin

let priority = CommandLine.arguments.count > 1 ? Int32(CommandLine.arguments[1]) ?? 0 : Int32(kHelpersPriority)
guard takePriority(priority, CommandLine.arguments.count < 3), let channel = Channel(), confine() else { exit(1) }
serve(channel)
