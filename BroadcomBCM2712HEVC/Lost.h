//
//  Lost.h
//  What was in a frame that no helper gave an answer for, in time or at all, as far as the next helper has to be told (Wire.h, `lost`). Only the headers of its units are looked
//  at, two bytes of each (H.265, 7.3.1.2), and every length is checked: the frame may be lost because the helper died of it. C, so that the kext and the helper in Swift can both use it.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Why it matters: for the parser there never was such a frame. If a key picture is lost that starts the picture order counts anew, the pictures after it can find older ones with the
//  counts that they ask for. They would be made from those: wrong, and nobody would know.
//
#ifndef Lost_h
#define Lost_h

#include <stdint.h>

enum {
    kLostPicture = 1,                   // a picture, of whatever kind
    kLostBase = 2,                      // one that the order counts of later pictures are counted from (prevTid0Pic, H.265, 8.3.1)
    kLostKey = 4,                       // a key picture (IRAP), or the end of a sequence
    kLostVPS = 8, kLostSPS = 16, kLostPPS = 32,     // a parameter set of this kind
    kLostSets = 64,                     // perhaps parameter sets of any kind. The parser forgets its own only if this film had such in its frames: those of most films come once, at the start
    kLostUnknown = 7 | kLostSets,       // nobody can say what it was: the worst of all
    kLostMostUnits = 4096               // so many units are looked at in one frame; the parser takes fewer (Most.units in Limits.swift)
};

/// What is lost with this frame, as the bits above. `lengthSize`: bytes of the length in front of each unit
static inline uint32_t lostUnits(const uint8_t *bytes, uint32_t count, uint32_t lengthSize)
{
    uint32_t lost = 0, at = 0;
    if (!bytes || (lengthSize != 1 && lengthSize != 2 && lengthSize != 4)) return kLostUnknown;
    for (int unit = 0; at < count; unit++) {
        if (unit == kLostMostUnits || count - at < lengthSize) return lost | kLostUnknown;
        uint32_t length = 0;
        for (uint32_t i = 0; i < lengthSize; i++) length = length << 8 | bytes[at + i];
        at += lengthSize;
        if (length < 2 || length > count - at) return lost | kLostUnknown;
        const uint32_t type = bytes[at] >> 1 & 63, layer = (uint32_t)(bytes[at] & 1) << 5 | bytes[at + 1] >> 3, temporal = bytes[at + 1] & 7;
        if (bytes[at] >> 7 || !temporal) {
            // Not a valid header. If it names a parameter set all the same, that kind is lost in any case. The lengths were right so far, so what comes behind it counts too
            lost |= kLostUnknown;
            if (!layer && type >= 32 && type <= 34) lost |= (uint32_t)kLostVPS << (type - 32);
        } else if (!layer) {
            if (type < 16) {
                lost |= kLostPicture;
                // Not a leading picture, nor one that no other of its temporal layer refers to
                if (temporal == 1 && type % 2 && type < 6) lost |= kLostBase;
            } else if (type < 24 || type == 36 || type == 37) {
                lost |= kLostPicture | kLostKey;
            } else if (type >= 32 && type <= 34) {
                lost |= (uint32_t)kLostVPS << (type - 32);
            }
        }
        at += length;
    }
    // A frame without a slice had one when it was made, and nobody knows of what kind
    return lost & kLostPicture ? lost : lost | kLostPicture | kLostKey;
}

/// Whether a frame with `units` need not be read at all, as `lost` is missing before it: the parser would refuse its picture, like all others until the next key picture (lost() in
/// Film.swift). But a frame with parameter sets has to be read: the parser keeps those, and later pictures need them. Unread they would count as lost, and with them all of their kind
static inline int lostUseless(uint32_t lost, uint32_t units)
{
    return (lost & (kLostBase | kLostKey)) != 0 && !(units & (kLostKey | kLostVPS | kLostSPS | kLostPPS));
}

#endif
