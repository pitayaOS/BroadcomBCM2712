// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// The picture that the firmware has set up before macOS starts: judging the kernel's record of
// it, judging the memory it is mapped as, and describing the one mode that its screen has.
// Only calculations; the calls into the kernel are in FirmwareScreen.cpp.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "PixelForms.hpp"

namespace screen {

// The parts of the kernel's PE_Video that matter here.
struct ConsoleRecord {
    uint64_t address; // the low two bits are flags
    uint64_t rowBytes;
    uint64_t width;
    uint64_t height;
    uint64_t depth;
    uint64_t offset; // from the address to the picture
    uint64_t length; // of the memory from the address on; 0 if the record does not say
};

enum class RecordReason : uint8_t {
    kNone,
    kNoAddress,
    kNot32Bits,
    kBadSize,
    kRowTooShort,
    kRowUneven,    // not a multiple of 4 bytes
    kOffsetUneven, // likewise; no pixel could be written with one aligned access
    kTooFar,       // sums that do not fit into 64 bits
    kLengthTooShort,
};

struct FirmwarePicture {
    uint64_t physical; // of the first pixel
    uint64_t bytes;    // from there to the end of the last pixel
    uint64_t rowBytes;
    uint32_t width;
    uint32_t height;
};

constexpr RecordReason judgeRecord(const ConsoleRecord &record, FirmwarePicture &picture)
{
    const uint64_t address = record.address & ~uint64_t(3);
    if (address == 0) {
        return RecordReason::kNoAddress;
    }
    if (record.depth != 32) {
        return RecordReason::kNot32Bits;
    }
    if (!isPossibleSize(record.width, record.height)) {
        return RecordReason::kBadSize;
    }
    if (record.rowBytes < record.width * 4) {
        return RecordReason::kRowTooShort;
    }
    if ((record.rowBytes & 3) != 0) {
        return RecordReason::kRowUneven;
    }
    if ((record.offset & 3) != 0) {
        return RecordReason::kOffsetUneven;
    }
    uint64_t bytes = 0, behindOffset = 0, end = 0;
    if (__builtin_mul_overflow(record.height - 1, record.rowBytes, &bytes)
        || __builtin_add_overflow(bytes, record.width * 4, &bytes)
        || __builtin_add_overflow(record.offset, bytes, &behindOffset)
        || __builtin_add_overflow(address, behindOffset, &end)) {
        return RecordReason::kTooFar;
    }
    // The length counts from the address, not from the picture.
    if (record.length != 0 && record.length < behindOffset) {
        return RecordReason::kLengthTooShort;
    }
    picture = { address + record.offset, bytes, record.rowBytes, static_cast<uint32_t>(record.width),
        static_cast<uint32_t>(record.height) };
    return RecordReason::kNone;
}

// What the processor says of a mapped address: the value of PAR_EL1 after AT S1E1R.
struct MappedAs {
    bool isMapped;
    uint8_t type; // of memory, as in MAIR_EL1
};

constexpr MappedAs readTranslation(uint64_t parEl1)
{
    return (parEl1 & 1) != 0 ? MappedAs { false, 0 } : MappedAs { true, static_cast<uint8_t>(parEl1 >> 56) };
}

constexpr uint8_t kUncachedMemory = 0x44;

// Device memory allows aligned accesses only. What is written to it, and to uncached memory,
// reaches the picture unit without cleaning a cache; any other type is no use here.
constexpr bool isDeviceMemory(uint8_t type)
{
    return type == 0x00 || type == 0x04 || type == 0x08 || type == 0x0c;
}

constexpr bool reachesPictureUnit(const MappedAs &mapped)
{
    return mapped.isMapped && (mapped.type == kUncachedMemory || isDeviceMemory(mapped.type));
}

// One direction of a mode, in whole pixels or lines, in the order in which they come.
struct Timing {
    uint32_t visible;
    uint32_t frontPorch;
    uint32_t sync;
    uint32_t backPorch;
    bool isPulsePositive;

    constexpr uint32_t total() const { return visible + frontPorch + sync + backPorch; }
    bool operator==(const Timing &) const = default;
};

struct Mode {
    Timing horizontal;
    Timing vertical;
    uint32_t rate; // pictures a second, with 16 bits after the point
    bool isClockKnown;
    uint64_t clock; // of the pixels, in Hz; 0 and without meaning if it is not known

    bool operator==(const Mode &) const = default;
};

// The mode of a firmware's picture. Nobody can ask the firmware for its timing, so porches and
// pulses are those that VESA's Coordinated Video Timings with reduced blanking (version 1)
// calculate for this size at 60 Hz, and the clock is said not to be known.
constexpr Mode modeFor(uint32_t width, uint32_t height)
{
    // The length of the vertical pulse tells the shape of the picture. The standard takes the
    // width in steps of 8 pixels.
    const uint32_t steps = width / 8;
    const auto isShape = [steps, height](uint32_t across, uint32_t down) {
        return steps == height * across / down / 8;
    };
    const uint32_t pulse = isShape(4, 3) ? 4
        : isShape(16, 9)                 ? 5
        : isShape(16, 10)                ? 6
        : isShape(5, 4) || isShape(15, 9) ? 7
                                         : 10;
    // The pause between two pictures has at least 460 microseconds. A line lasts
    // (1000000 / 60 - 460) / height microseconds, so that is 460 / that, and one more line.
    constexpr uint32_t kFront = 3;
    constexpr uint32_t kLeastBack = 6;
    uint32_t pause = height * 1380 / 48620 + 1;
    if (pause < kFront + pulse + kLeastBack) {
        pause = kFront + pulse + kLeastBack;
    }
    return { { width, 48, 32, 80, true }, { height, kFront, pulse, pause - kFront - pulse, false }, 60u << 16, false, 0 };
}

// The screen shows its own size with 8 bits of red, green and blue, and nothing else.
constexpr bool canShowSize(const FirmwarePicture &picture, uint64_t width, uint64_t height)
{
    return width == picture.width && height == picture.height;
}

constexpr bool canShowColours(uint32_t redBits, uint32_t greenBits, uint32_t blueBits)
{
    return redBits == 8 && greenBits == 8 && blueBits == 8;
}

} // namespace screen
