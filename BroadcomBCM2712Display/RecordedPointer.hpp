//
//  RecordedPointer.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Two settings of the picture unit for the pointer as a layer of its own (PointerList.hpp). They are not calculated: they were recorded on our own Raspberry Pi 5, one with a D0 chip, on 2026-12-24, from the unit's lists
//  while its ordinary Linux was at work and showed a pointer; all 454 lists with one had them. No source of Linux's was read, and no public document that we know names them.
//
//  They stand alone in this file so that they can be taken out; PointerList.hpp, which uses them, has to be changed then. Without them there is no such layer, and the driver draws the pointer into the picture, as it does without bcm2712-display-pointer=1.
//

#ifndef RecordedPointer_hpp
#define RecordedPointer_hpp

#include <stdint.h>

namespace Display::Recorded {

/// In the first word of a list's group, in place of a picture's 0xcc000: two bits fewer. The pointer lies over the picture by its own alpha, and its colours have been multiplied by it
constexpr uint32_t kPointerForm = 0xc000;
/// In the third word, beside how opaque it is in all: each dot has an alpha of its own
constexpr uint32_t kOwnAlpha = 1u << 29;

} // namespace Display::Recorded

#endif /* RecordedPointer_hpp */
