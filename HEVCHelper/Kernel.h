//
//  Kernel.h
//  What the helper's Swift needs of C: the headers, the way out of root and into the sandbox, and the note on the disk. It is the target's bridging header.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
#include <IOKit/IOKitLib.h>
#include <sandbox.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <sys/sysctl.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Priority.h"
#include "../BroadcomBCM2712HEVC/Wire.h"

#if defined(MACOS_KIT) && MACOS_KIT >= 27
// macOS 27.3.1 ends a process that asks sandbox_init(3) for a profile by its name. It takes rules that are written out: these forbid everything
#define kHelperRules "(version 1)(deny default)"
#define kHelperRulesKind 0
#else
// The name of the profile "pure computation", see sandbox_init(3). macOS's library has it, but the SDK's header does not declare it. Tools/HEVC/install.sh knows a helper for macOS 26 by it
extern const char kSBXProfilePureComputation[];
#define kHelperRules kSBXProfilePureComputation
#define kHelperRulesKind SANDBOX_NAMED
#endif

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
    const int refused = sandbox_init(kHelperRules, kHelperRulesKind, &why);
#pragma clang diagnostic pop
    return refused ? 3 : 0;
}

// The note of Note.swift. Tools/HEVC/install.sh knows this place, too
#ifndef kNoteFolder                             // for a test
#define kNoteFolder "/Library/Application Support/BroadcomBCM2712HEVC"
#endif
#define kNoteFile kNoteFolder "/begun"

/// The note's text, ended with a 0; empty if there is none
static inline void helperReadNote(char *text, size_t room)
{
    const int file = open(kNoteFile, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    const ssize_t got = file < 0 ? 0 : read(file, text, room - 1);
    if (file >= 0) close(file);
    text[got > 0 ? got : 0] = 0;
}

/// The note is on the disk when this returns 0, and not only on its way there, as this start of macOS may end right after it. At every moment the old note or the new one is there, and never
/// half of one. Otherwise an error's number
static inline int helperWriteNote(const char *text)
{
    if (mkdir(kNoteFolder, 0755) && errno != EEXIST) return errno;
    if (unlink(kNoteFile ".new") && errno != ENOENT) return errno;
    const int file = open(kNoteFile ".new", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (file < 0) return errno;
    const ssize_t count = (ssize_t)strlen(text);
    int wrong = write(file, text, (size_t)count) == count ? 0 : EIO;
    if (!wrong && fcntl(file, F_FULLFSYNC)) wrong = errno;
    if (!wrong && rename(kNoteFile ".new", kNoteFile)) wrong = errno;
    if (!wrong && fcntl(file, F_FULLFSYNC)) wrong = errno;                  // the new name, too
    if (close(file) && !wrong) wrong = errno;
    return wrong;
}

/// The name of this start of macOS: 16 digits made of the one that the kernel gives each
static inline void helperStart(char *text, size_t room)
{
    char name[64] = "";
    size_t size = sizeof(name) - 1;
    if (sysctlbyname("kern.bootsessionuuid", name, &size, NULL, 0)) name[0] = 0;
    snprintf(text, room, "%016llx", (unsigned long long)wireSum(kWireSumBegins, (const uint8_t *)name, strlen(name)));
}

/// Whether SIGTERM is ignored
static inline void helperStay(int stays) { signal(SIGTERM, stays ? SIG_IGN : SIG_DFL); }
