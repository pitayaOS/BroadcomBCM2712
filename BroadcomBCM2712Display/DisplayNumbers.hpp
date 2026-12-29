// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The numbers by which macOS knows modes, the colour and a display, the results
// that programs get, and what is calculated from a mode.
//
// Rests on two facts of Apple's: a program hands both numbers of a request back
// as 32 bits, colour first (IOMobileFramebufferUserClient::
// s_set_digital_out_mode), and a result of 0 dots per inch counts as an error
// (IOMobileFramebufferLegacy::get_display_area).
#pragma once

#include <stdint.h>

namespace frame {

// Results for programs. The values are those of IOReturn.h.
constexpr uint32_t kSuccess       = 0;
constexpr uint32_t kGeneralError  = 0xe00002bc; // kIOReturnError
constexpr uint32_t kBadArgument   = 0xe00002c2; // kIOReturnBadArgument
constexpr uint32_t kUnsupported   = 0xe00002c7; // kIOReturnUnsupported
constexpr uint32_t kNoMonitor     = 0xe00002d9; // kIOReturnNotAttached
constexpr uint32_t kUnknownNumber = kBadArgument;
constexpr uint32_t kModeRefused   = 0xe00002ca; // kIOReturnIOError
constexpr uint32_t kStopped       = 0xe00002d7; // kIOReturnOffline
constexpr uint32_t kNoDots        = 0xe00002f0; // kIOReturnNotFound

// A mode's number is its place in the list plus one. The one colour format has
// a number that no mode can have, so a request with its two numbers exchanged
// is always refused.
constexpr uint32_t kColourNumber = 0x40000000;

constexpr uint32_t numberOfMode(uint32_t index) { return index + 1; }

constexpr bool findMode(uint32_t number, uint32_t count, uint32_t *index)
{
    const uint32_t place = number - 1;  // 0 becomes the greatest number
    if (place >= count)
        return false;
    *index = place;
    return true;
}

// To the nearest whole number; 0 if there is no such number.
constexpr uint32_t dotsPerInch(uint32_t width, uint32_t centimetres)
{
    if (centimetres == 0)
        return 0;
    // width / (centimetres / 2.54)
    const uint64_t divisor = uint64_t(centimetres) * 100;
    const uint64_t dots = (uint64_t(width) * 254 + divisor / 2) / divisor;
    return dots > UINT32_MAX ? 0 : uint32_t(dots);
}

// One for each output, never to be changed: macOS files a display's settings
// under it.
constexpr const char *kDisplayUUID[2] = {
    "11C45A11-A825-4B74-867A-D39EB791D650",
    "839BFA4A-82BF-4551-80F3-F47D16A1D952",
};

} // namespace frame
