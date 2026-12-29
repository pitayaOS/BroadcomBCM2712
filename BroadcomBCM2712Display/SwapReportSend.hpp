// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Hands a swap report's message to the kernel. Together with
// SwapReportMethods.inc this is all that touches the kernel.

#pragma once

#include "SwapReport.hpp"

#include <IOKit/IOReturn.h>
#include <IOKit/IOUserClient.h>

namespace swap_report {

static_assert(kDone == static_cast<uint32_t>(kIOReturnSuccess));
static_assert(kBadArgument == static_cast<uint32_t>(kIOReturnBadArgument));
static_assert(kUnsupported == static_cast<uint32_t>(kIOReturnUnsupported));
static_assert(kMostWords <= kMaxAsyncArgs, "the kernel refuses a longer message");

// The kernel's function is static but protected, so it takes a subclass to call
// it. No object of this class is ever made.
class Sender : public IOUserClient {
public:
    // reference must be the program's own and not a copy: the kernel notes in it
    // that it has logged an error, and would otherwise log one for every swap.
    static uint32_t send(uint64_t *reference, uint64_t *words, uint32_t count)
    {
        // CanDrop makes a full port fail at once. Without it messages to a program
        // that no longer reads would pile up in the kernel without limit.
        return static_cast<uint32_t>(sendAsyncResult64WithOptions(
            reference, kIOReturnSuccess, words, count, kIOUserNotifyOptionCanDrop));
    }
};

}  // namespace swap_report
