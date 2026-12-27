//
//  ConfigSpace.hpp
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Where the registers of a device's configuration space are, and which interrupt line it has. No kernel dependencies, for the unit tests.
//
//  The BCM2712's controller has the root port's registers at its base, and one window of 4 KiB that shows the function whose address was
//  written to an index register. Sources: EDK2's port to the Raspberry Pi 5 (BSD-2-Clause-Patent), Bcm2712Pcie.h and PciSegmentLib.c.
//  Other hosts, such as QEMU's, have 4 KiB for every function, in one block (ECAM).
//  EDK2's copyright lines and licence are in CREDITS.md, "EDK2".
//

#ifndef ConfigSpace_hpp
#define ConfigSpace_hpp

#include <stdint.h>

namespace PCIe {

constexpr uint32_t kWindowData = 0x8000, kWindowIndex = 0x9000;         ///< In the BCM2712's registers
constexpr uint32_t kNoDevice = 0xffffffff;                              ///< What a read gives where nobody answers

struct Function {
    uint32_t bus, device, function;

    constexpr uint32_t address() const { return bus << 20 | device << 15 | function << 12; }
};

struct Place {
    bool exists;
    uint32_t offset;                                                    ///< From the controller's or the block's start
    uint32_t index;                                                     ///< What the index register must hold; only if isWindow
    bool isWindow;
};

/// `offset`: of the register, below 4096.
constexpr Place placeInController(Function f, uint32_t offset)
{
    if (offset >= 4096 || f.bus > 255 || f.device > 31 || f.function > 7) {
        return { false, 0, 0, false };
    }
    if (f.bus == 0) {                                                   // the root port, alone
        return { f.device == 0 && f.function == 0, offset, 0, false };
    }
    // One link ends at one device. Its bus shows the same device under every other number too.
    return { f.bus != 1 || f.device == 0, kWindowData + offset, f.address(), true };
}

constexpr Place placeInBlock(Function f, uint32_t offset, uint32_t buses)
{
    const bool exists = offset < 4096 && f.bus < buses && f.device <= 31 && f.function <= 7;
    return { exists, exists ? f.address() + offset : 0, 0, false };
}

/// The line, 0 to 3, at the next bridge up, for the line `pin` of a device. PCI turns the four lines by one for each device number.
constexpr uint32_t lineAbove(uint32_t device, uint32_t pin) { return (device + pin) % 4; }

} // namespace PCIe

#endif /* ConfigSpace_hpp */
