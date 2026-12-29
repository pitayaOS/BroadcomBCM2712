//
//  EDIDJudge.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Whether an EDID that was just read over the monitor's wires is the one that macOS knows, another one, or nothing to go by. Nothing here depends on the kernel, so the unit tests run it on the Mac with the
//  wires that DataLineTests.mm plays; and nothing writes a byte of an EDID into a log: it can hold a serial number.
//
//  **The firmware's EDID and our own reading of the same monitor are not the same:** the firmware gives fewer blocks than the second one says there are, and so fewer modes, 26 in place of 28, for example, with the same first one.
//  Compared in each byte our first reading, after the first dark, would be another monitor, and macOS would lose its display for it. So one that only the firmware has told of is known by its first block, which has the
//  maker, the number and the serial number. From then on our own reading is compared with our own, in each byte: a monitor with a switch may offer something else, with the same first block.
//

#ifndef EDIDJudge_hpp
#define EDIDJudge_hpp

#include <stdint.h>
#include "HotPlug.hpp"
#include "Monitor.hpp"
#include "PlugGuard.hpp"

namespace Display {

/// How many blocks to ask the firmware for, once so many bytes are there. A monitor with HDMI 2.1 says it in the second block, so this is asked again after that one; an EDID that is damaged is read as its byte says
inline uint32_t blocksToRead(const uint8_t *bytes, uint32_t size, uint32_t most)
{
    const uint32_t all = Monitor::blocksOf(bytes, size), blocks = all != 0 ? all : 1u + bytes[126];
    return blocks < most ? blocks : most;
}

/// A port's line for "pulled out" while its EDID is read. `lines`: the word with all of them, or null if they say nothing
struct PlugLine {
    const volatile uint32_t *lines;
    uint32_t port;
    bool isIn() const { return lines == nullptr || (*lines & plugWent(port)) == 0; }
};

/// Reader: as EDIDReader. `known`: what macOS knows, 0 bytes if that is nothing. Another one is read twice. A part of one, which has its first block, only counts if that is another. `size`: what is to be believed of
/// `bytes`, 0 if nobody answers. `isFirmwares`: the known one was never read by ourselves, and one with the same first block is the same monitor. It is read twice, as from now on it is what counts
template <typename Reader, uint32_t kMost>
Judged judgeEDID(Reader &reader, uint8_t (&bytes)[kMost], uint32_t &size, const uint8_t *known, uint32_t knownSize, bool isFirmwares = false)
{
    using Result = typename Reader::Result;
    size = 0;
    const Result result = reader.read(bytes, size);
    if (result != Result::whole && result != Result::part) {
        size = 0;
        return Judged::nobody;
    }
    const bool isWhole = result == Result::whole;
    const uint32_t compared = isWhole ? size : Monitor::kBlock;
    if (knownSize >= compared && (!isWhole || knownSize == size) && __builtin_memcmp(known, bytes, compared) == 0) {
        return isWhole ? Judged::same : Judged::nobody;
    }
    if (!reader.isSameAgain(bytes, size)) {
        return Judged::nobody;
    }
    return isFirmwares && knownSize >= Monitor::kBlock && __builtin_memcmp(known, bytes, Monitor::kBlock) == 0 ? Judged::same : Judged::other;
}

} // namespace Display

#endif /* EDIDJudge_hpp */
