//
//  MemoryType.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#ifndef MemoryType_hpp
#define MemoryType_hpp

#include <stdint.h>

/// The memory type in effect at an address, as in MAIR_EL1: 0x00 to 0x0c is device memory (0x0c gathers and reorders writes), 0x44 is
/// normal memory that is not cached, 0xbb write-through, 0xff write-back. 0x100 if the address is not mapped. The address may be any.
inline uint32_t memoryType(const volatile uint32_t *address)
{
    address = reinterpret_cast<const volatile uint32_t *>(reinterpret_cast<uintptr_t>(address) & ~static_cast<uintptr_t>(3));       // device memory is not read at any other
    (void)*address;                                     // maps the page, if that waits for the first access
    uint64_t result, interrupts;                        // off meanwhile, as in the kernel's mmu_kvtop(): par_el1 belongs to the core, and nobody saves it
    asm volatile("mrs %1, daif\n msr daifset, #7\n at s1e1r, %2\n isb\n mrs %0, par_el1\n msr daif, %1" : "=&r"(result), "=&r"(interrupts) : "r"(address));
    return (result & 1) != 0 ? 0x100 : static_cast<uint32_t>(result >> 56);
}

/// Device memory: each access must lie at a multiple of its size
constexpr bool isDeviceMemory(uint32_t type) { return type < 0x10; }

#endif /* MemoryType_hpp */
