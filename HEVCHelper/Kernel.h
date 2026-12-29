//
//  Kernel.h
//  What the helper's Swift needs of C: the headers, and the way out of root and into the sandbox. It is the target's bridging header.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
#include <IOKit/IOKitLib.h>
#include <sandbox.h>
#include <unistd.h>
#include "Priority.h"
#include "../BroadcomBCM2712HEVC/Wire.h"

// The name of the profile "pure computation", see sandbox_init(3). macOS's library has it, but the SDK's header does not declare it
extern const char kSBXProfilePureComputation[];

/// Gives up root, with its groups, and takes the sandbox that allows computing and nothing else. 0, or the step that failed:
/// 1: a change of the groups or the user was refused. The groups go first, as only root may change them.
/// 2: they were changed, but the process is still root's, or can become it again.
/// 3: the sandbox was refused.
/// What the process has open already, the connection to the kext and its memory, goes on working. It cannot open anything new, neither files nor the network, and it
/// cannot leave the sandbox again.
static inline int helperConfine(void)
{
    if (getuid() == 0 || geteuid() == 0) {
        const gid_t group = (gid_t)-2;                                      // the user and the group "nobody"
        if (setgroups(1, &group) || setgid(group) || setuid((uid_t)-2)) return 1;
        if (getuid() == 0 || geteuid() == 0 || getgid() == 0 || setuid(0) == 0) return 2;
    }
    char *why = NULL;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    const int refused = sandbox_init(kSBXProfilePureComputation, SANDBOX_NAMED, &why);
#pragma clang diagnostic pop
    return refused ? 3 : 0;
}
