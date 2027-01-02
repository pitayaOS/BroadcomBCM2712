// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// Takes over the screen that the firmware has set up: maps its picture for writing and ends the
// text that the kernel writes into it.

#pragma once

#include <stdint.h>

#include "FirmwarePicture.hpp"

class IOMemoryDescriptor;
class IOMemoryMap;

namespace screen {

enum class TakeOverReason : uint8_t {
    kNone,
    kNoPlatform, // the kernel has nobody to ask for the record
    kRecordRefused,
    kNoDescriptor,
    kNoMapping,
    kNotInEffect, // the processor does not know the mapped address
    kWrongMemory, // a type that goes through the caches
};

// For the log; no address is in it.
struct TakeOver {
    TakeOverReason reason;
    RecordReason record; // if the record was refused
    uint8_t memoryType;  // if the memory has the wrong type
};

// Asks the processor about an address of the kernel's: the value of PAR_EL1. In a file of its
// own, since only a kernel may do it.
uint64_t translate(uintptr_t address);

class FirmwareScreen {
public:
    FirmwareScreen() = default;
    FirmwareScreen(const FirmwareScreen &) = delete;
    FirmwareScreen &operator=(const FirmwareScreen &) = delete;
    ~FirmwareScreen() { giveBack(); }

    // Maps the picture. Writes nothing to it; if it fails, nothing is left behind. Call it
    // before the display class's start(), and only once. `hasText` is false for a display
    // whose screen is not the one that the kernel writes its text on.
    TakeOver takeOver(bool hasText);

    // Unmaps the picture. Nobody may use address() any more. The kernel's text goes on if it
    // has not been ended.
    void giveBack();

    bool isTaken() const { return map_ != nullptr; }
    const FirmwarePicture &picture() const { return picture_; }
    uintptr_t address() const { return address_; }
    uint8_t memoryType() const { return memoryType_; }
    bool allowsAlignedOnly() const { return isDeviceMemory(memoryType_); }
    // How many pixels a point has in what the loader has drawn: 1 or 2. 0 if it is not known. The
    // kernel keeps the loader's word as long as it runs, also when its text ends.
    uint8_t scale() const { return scale_; }
    Mode mode() const { return modeFor(picture_.width, picture_.height); }

    // Whether the kernel can still write into this picture. As long as it can, nobody else
    // may. Any thread can ask at any time.
    bool canTextWrite() const { return __atomic_load_n(&canTextWrite_, __ATOMIC_ACQUIRE); }

    // To be called right before a picture of WindowServer's is brought into this screen, each
    // time. The first call ends the kernel's text; when it returns, the last character is
    // done. On an ordinary thread only: it waits for the console's locks.
    void beforePicture();

    // The other way round, when nobody draws in this screen any more: the kernel's text goes on
    // in it, from an empty screen. Only for a display whose takeOver() was told of the text. On an
    // ordinary thread, too.
    void textAgain();

    // After beforePicture(), if the screen has again what it had then: the text goes on where it
    // stopped. What the kernel has written meanwhile is in its log and not on the screen.
    void textGoesOn();

private:
    IOMemoryDescriptor *memory_ = nullptr;
    IOMemoryMap *map_ = nullptr;
    uintptr_t address_ = 0;
    FirmwarePicture picture_ = {};
    uint8_t memoryType_ = 0;
    uint8_t scale_ = 0;
    bool canTextWrite_ = false;
};

} // namespace screen
