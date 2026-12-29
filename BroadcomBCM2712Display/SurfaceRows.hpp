// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// How the rows of a surface can be read, or why they cannot.

#ifndef SURFACE_ROWS_HPP
#define SURFACE_ROWS_HPP

#include <stdint.h>

namespace surface_rows {

inline constexpr uint32_t kFormatBGRA = 0x42475241;
inline constexpr uint32_t kFormatRGhA = 0x52476841;

struct Mapping {
    uint64_t address;  // 0: none
    uint64_t length;   // in bytes, 0: none
    bool alignedOnly;
};

enum class Reason : uint8_t {
    none,             // it can be read
    noSurface,
    noMapping,
    tooLarge,         // width, height or bytes a row need more than 32 bits
    outsideMapping,
    pastLastAddress,  // the picture would go on behind the last 64-bit address
    rowTooShort,
    notAligned,
};

// What the judgement rests on. Without a surface only the mapping's are set.
struct Numbers {
    uint64_t width;
    uint64_t height;
    uint64_t rowBytes;
    uint64_t baseOffset;
    uint64_t mappingAddress;
    uint64_t mappingLength;
    uint32_t format;
};

struct Rows {
    uint64_t firstPixel;  // address
    uint32_t width;
    uint32_t height;
    uint32_t rowBytes;
    uint32_t format;
    bool alignedOnly;
};

struct CachedPages {
    const uint64_t *list;  // addresses of the pages
    uint64_t pageSize;     // in bytes
    uint64_t firstPixel;   // its place in the first page
};

template <class Notes>
struct Description {
    Rows rows;
    bool hasCachedPages;
    CachedPages cachedPages;
    Notes notes;
};

// The description is empty unless the reason is none.
template <class Notes>
struct Answer {
    Reason reason;
    Numbers numbers;
    Description<Notes> description;

    constexpr bool readable() const { return reason == Reason::none; }
};

// 0: not known here.
constexpr uint32_t bytesOfPixel(uint32_t format) {
    switch (format) {
        case kFormatBGRA: return 4;
        case kFormatRGhA: return 8;
        default: return 0;
    }
}

constexpr Reason judge(const Numbers &numbers, bool alignedOnly) {
    if (numbers.mappingAddress == 0 || numbers.mappingLength == 0) {
        return Reason::noMapping;
    }
    if (numbers.width > UINT32_MAX || numbers.height > UINT32_MAX ||
        numbers.rowBytes > UINT32_MAX) {
        return Reason::tooLarge;
    }

    // From here on no product of two of the three runs over.
    const uint64_t size = numbers.height * numbers.rowBytes;
    if (numbers.baseOffset > numbers.mappingLength ||
        size > numbers.mappingLength - numbers.baseOffset) {
        return Reason::outsideMapping;
    }

    const uint64_t behindAddress = UINT64_MAX - numbers.mappingAddress;
    if (numbers.baseOffset > behindAddress ||
        (size > 0 && size - 1 > behindAddress - numbers.baseOffset)) {
        return Reason::pastLastAddress;
    }

    if (numbers.width * bytesOfPixel(numbers.format) > numbers.rowBytes) {
        return Reason::rowTooShort;
    }

    const uint64_t unit = numbers.format == kFormatRGhA ? 2 : 4;
    const uint64_t firstPixel = numbers.mappingAddress + numbers.baseOffset;
    if (alignedOnly && (firstPixel % unit != 0 || numbers.rowBytes % unit != 0)) {
        return Reason::notAligned;
    }
    return Reason::none;
}

// Surface is IOSurface, or whatever has its five questions.
//
// askForPages is called as bool(const Rows &judged, CachedPages &pages). It
// fills in the pages and returns true, or returns false if there are none.
//
// Notes has a default value and can be assigned. They are copied before the
// pages are asked for.
template <class Surface, class Notes, class AskForPages>
constexpr Answer<Notes> describe(const Surface *surface, const Mapping &mapping,
                                 bool wantsCachedPages, AskForPages &&askForPages,
                                 const Notes &notes) {
    Answer<Notes> answer{};
    const bool alignedOnly = mapping.alignedOnly;
    Numbers &numbers = answer.numbers;
    numbers.mappingAddress = mapping.address;
    numbers.mappingLength = mapping.length;
    if (surface == nullptr) {
        answer.reason = Reason::noSurface;
        return answer;
    }

    // Each question once: a second answer may be another one.
    numbers.width = surface->getWidth();
    numbers.height = surface->getHeight();
    numbers.rowBytes = surface->getBytesPerRow();
    numbers.baseOffset = surface->getBaseOffset();
    numbers.format = surface->getPixelFormat();

    answer.reason = judge(numbers, alignedOnly);
    if (!answer.readable()) {
        return answer;
    }

    Description<Notes> &description = answer.description;
    description.rows = {
        numbers.mappingAddress + numbers.baseOffset,
        static_cast<uint32_t>(numbers.width),
        static_cast<uint32_t>(numbers.height),
        static_cast<uint32_t>(numbers.rowBytes),
        numbers.format,
        alignedOnly,
    };
    description.notes = notes;

    if (wantsCachedPages && numbers.format == kFormatBGRA) {
        const Rows &judged = description.rows;
        description.hasCachedPages = askForPages(judged, description.cachedPages);
        if (!description.hasCachedPages) {
            description.cachedPages = {};
        }
    }
    return answer;
}

}  // namespace surface_rows

#endif
