// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

#include "FirmwareScreen.hpp"

namespace screen {

// The answer lies in a register of this processor core that nobody saves. An interrupt between
// the question and the answer could overwrite it, so they are held off meanwhile.
uint64_t translate(uintptr_t address)
{
    uint64_t interrupts, answer;
    __asm__ volatile("mrs %0, DAIF\n"
                     "msr DAIFSet, #7\n"
                     "at s1e1r, %2\n"
                     "isb\n"
                     "mrs %1, PAR_EL1\n"
                     "msr DAIF, %0\n"
                     : "=&r"(interrupts), "=&r"(answer)
                     : "r"(address)
                     : "memory");
    return answer;
}

} // namespace screen
