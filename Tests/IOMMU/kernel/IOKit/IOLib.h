//
//  IOLib.h
//  IOMMUTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Stands in for the kernel's header, for PowerTests.mm alone: only the names that Power.hpp uses, and a clock that only the test moves. No sleep takes
//  any real time.
//
#pragma once
#include <IOKit/IOReturn.h>                                 // the Mac's own: the same numbers as in the kernel
#include <mach/mach_time.h>
#include <stddef.h>
#include <stdint.h>

uint64_t pretendedTime();                                   // nanoseconds
void pretendedSleep(uint32_t milliseconds);

#define mach_absolute_time pretendedTime
inline void nanoseconds_to_absolutetime(uint64_t nanoseconds, uint64_t *result) { *result = nanoseconds; }
inline void IOSleep(uint32_t milliseconds) { pretendedSleep(milliseconds); }

// The way to the real firmware and the real watchdog has to compile. No test goes it
struct OSSymbol { static const OSSymbol *withCString(const char *) { return nullptr; } };
struct IOService {
    static IOService *getPlatform() { return nullptr; }
    IOReturn callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *) { return kIOReturnNoMemory; }
};
#define OSSafeReleaseNULL(x) ((x) = nullptr)
