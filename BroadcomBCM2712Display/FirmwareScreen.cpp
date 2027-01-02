// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

#include "FirmwareScreen.hpp"

#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>

namespace screen {

TakeOver FirmwareScreen::takeOver(bool hasText)
{
    giveBack();
    IOPlatformExpert *platform = IOService::getPlatform();
    if (platform == nullptr) {
        return { TakeOverReason::kNoPlatform, RecordReason::kNone, 0 };
    }
    PE_Video video = {};
    if (platform->getConsoleInfo(&video) != kIOReturnSuccess) {
        return { TakeOverReason::kNoPlatform, RecordReason::kNone, 0 };
    }
    // The call succeeds even if there is no screen, so the record itself has to tell.
    const ConsoleRecord record = { video.v_baseAddr, video.v_rowBytes, video.v_width, video.v_height, video.v_depth,
        video.v_offset, video.v_length };
    const RecordReason wrong = judgeRecord(record, picture_);
    if (wrong != RecordReason::kNone) {
        return { TakeOverReason::kRecordRefused, wrong, 0 };
    }

    // Without a task the address is a physical one.
    memory_ = IOMemoryDescriptor::withAddressRange(picture_.physical, picture_.bytes, kIODirectionInOut, nullptr);
    if (memory_ == nullptr) {
        giveBack();
        return { TakeOverReason::kNoDescriptor, RecordReason::kNone, 0 };
    }
    // The kernel has the same memory mapped as write-combining for its text.
    map_ = memory_->map(kIOMapWriteCombineCache);
    if (map_ == nullptr || map_->getVirtualAddress() == 0) {
        giveBack();
        return { TakeOverReason::kNoMapping, RecordReason::kNone, 0 };
    }
    address_ = map_->getVirtualAddress();

    // What was asked for need not be what is in effect: outside of the main memory that the
    // device tree names it becomes device memory. Each memory page is asked for its type, and
    // if any of them is device memory, the whole picture counts as that.
    const uintptr_t end = address_ + picture_.bytes;
    memoryType_ = kUncachedMemory;
    for (uintptr_t at = address_; at < end; at = (at | (PAGE_SIZE - 1)) + 1) {
        const MappedAs mapped = readTranslation(translate(at));
        if (!mapped.isMapped) {
            giveBack();
            return { TakeOverReason::kNotInEffect, RecordReason::kNone, 0 };
        }
        if (!reachesPictureUnit(mapped)) {
            giveBack();
            return { TakeOverReason::kWrongMemory, RecordReason::kNone, mapped.type };
        }
        if (isDeviceMemory(mapped.type)) {
            memoryType_ = mapped.type;
        }
    }
    scale_ = video.v_scale;
    __atomic_store_n(&canTextWrite_, hasText, __ATOMIC_RELEASE);
    return { TakeOverReason::kNone, RecordReason::kNone, 0 };
}

void FirmwareScreen::giveBack()
{
    address_ = 0;
    scale_ = 0;
    picture_ = {};
    if (map_ != nullptr) {
        map_->release();
        map_ = nullptr;
    }
    if (memory_ != nullptr) {
        memory_->release();
        memory_ = nullptr;
    }
}

void FirmwareScreen::beforePicture()
{
    if (!canTextWrite()) {
        return;
    }
    IOPlatformExpert *platform = IOService::getPlatform();
    if (platform == nullptr) {
        return;
    }
    // Only the operation counts; a record would make the kernel set up its screen again.
    platform->setConsoleInfo(nullptr, kPEDisableScreen);
    __atomic_store_n(&canTextWrite_, false, __ATOMIC_RELEASE);
}

void FirmwareScreen::textAgain()
{
    IOPlatformExpert *platform = IOService::getPlatform();
    if (canTextWrite() || platform == nullptr) {
        return;
    }
    // Said before it is so: the first character may come at once.
    __atomic_store_n(&canTextWrite_, true, __ATOMIC_RELEASE);
    // The kernel keeps the letters of its screen, and when it scrolls draws only what differs
    // from them, but its picture is not there any more. So it begins with an empty screen. Not in
    // a start without text, where the same would bring Apple's progress picture.
    PE_Video video = {};
    if (platform->getConsoleInfo(&video) == kIOReturnSuccess && video.v_display == 0) {
        platform->setConsoleInfo(nullptr, kPEReleaseScreen);
        platform->setConsoleInfo(nullptr, kPEAcquireScreen);
    }
    platform->setConsoleInfo(nullptr, kPEEnableScreen);
}

void FirmwareScreen::textGoesOn()
{
    IOPlatformExpert *platform = IOService::getPlatform();
    if (canTextWrite() || platform == nullptr) {
        return;
    }
    __atomic_store_n(&canTextWrite_, true, __ATOMIC_RELEASE);
    platform->setConsoleInfo(nullptr, kPEEnableScreen);
}

} // namespace screen
