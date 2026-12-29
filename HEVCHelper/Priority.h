//
//  Priority.h
//  Sets the priority of the calling thread, by the kernel's number. C, since the kernel wants it through pointers.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  By number, as the quality of service depends on who starts a program. We have seen that macOS gives a program from a shell 31 whatever it asks for,
//  launchd's daemons at most 37, and only what has a window 46 or 47.
//
//  By XNU's source, macOS lets a thread of the usual class sink below its priority while it computes and others wait for a core, and looks at it again
//  only eight times a second. So one that works for every picture can stand behind programs of a lower priority for 125 ms. A thread of the class
//  SCHED_RR has its priority fixed. Any process may ask for that, without an entitlement. macOS takes it away again from a thread that computes for
//  about a second without a pause.
//
//  In a simulator (QEMU), beside busy processes, 413 of 100,000 messages took over 16.7 ms with 37 and sinking, 39 with a fixed 48, and 10 with a fixed
//  37. We think that the few that are left come from the simulator. That 48 is better than 37 was not shown: it is our choice.
//

#ifndef Priority_h
#define Priority_h

#include <mach/mach.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdbool.h>

enum {
    // The helper takes kHelpersPriority. The others are for comparison
    kEverybodysPriority = 31,                       ///< what a program gets that asks for nothing
    kDaemonsPriority = 37,                          ///< the most that one of launchd's daemons gets through its quality of service
    kPlayersPriority = 47,                          ///< a program whose window is in front
    kHelpersPriority = 48,                          ///< the helper, fixed: just above every usual program, and below WindowServer and the sound
    kRealTimePriority = 97                          ///< real time: 1 ms of work within 2 ms, every 4 ms
};

/// From 64 on it asks for the real-time class, whose priority is always the kernel's, whatever the number. `fixed` counts only below that. False if it was refused
static inline bool takePriority(int priority, bool fixed)
{
    if (priority < 1) return false;
    if (priority < 64) {
        const struct sched_param wanted = { .sched_priority = priority };
        return pthread_setschedparam(pthread_self(), fixed ? SCHED_RR : SCHED_OTHER, &wanted) == 0;
    }
    mach_timebase_info_data_t base;
    mach_timebase_info(&base);
    const uint32_t ms = (uint32_t)(1000000ull * base.denom / base.numer);
    thread_time_constraint_policy_data_t policy = { 4 * ms, ms, 2 * ms, 1 };
    return thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&policy, THREAD_TIME_CONSTRAINT_POLICY_COUNT) == KERN_SUCCESS;
}

#endif
