//
//  RecordedSound.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Seventeen values that an HDMI port and its sound are told. They are not calculated: they were recorded on our own Raspberry Pi 5, one with a D0 chip, while its ordinary Linux
//  played sound over HDMI. Thirteen from the registers: they are the same at both ports, with 1080p60 and with 4K60. The format for 44.1 kHz from the registers and the marks from the words in memory, with a test sound of our own. No source of
//  Linux's was read, and no public document that we know names them.
//
//  Recorded with two channels only, at 48 kHz with 16 and 24 bit and at 44.1 kHz with 16. What single bits mean is not known; the names say when a value is written.
//
//  They stand alone in this file so that they can be taken out or replaced in one place; SoundPort.hpp and Frames.hpp, which use them, have to be changed if they are gone. Without them there is no sound over HDMI; the picture does not need them.
//

#ifndef RecordedSound_hpp
#define RecordedSound_hpp

#include <stdint.h>

namespace Sound {

struct Recorded {
    // Seven settings at the start. The first two go to the sound's control word, one after the other
    static constexpr uint32_t kReset = 0x8207, kRun = 0x3028;
    static constexpr uint32_t kFormat = 0x20900, kLevels = 0x0808'0E1C;         ///< hd +0x18 and +0x14. The first for 48 kHz
    static constexpr uint32_t kPortFormat = 0x0C00'0003, kPortOrder = 0x10;     ///< hdmi +0x4a8 and +0x4a4
    static constexpr uint32_t kPortPacket = 0x2100'2003;                        ///< hdmi +0x4c0
    static constexpr uint32_t kFormat44 = 0x20800;                              ///< hd +0x18 for 44.1 kHz. For other rates it is not known
    // Two switches
    static constexpr uint32_t kClockPacket = 1u << 24;                          ///< Beside N in hdmi +0x4d0
    static constexpr uint32_t kInfoPacket = 1u << 4;                            ///< In hdmi +0x4c4, and seen in +0x4cc: the packet in the slot at +0x2890 is sent
    // Four at the end, all to the control word: the first before the packet is switched off, the others after it
    static constexpr uint32_t kEnd = 0x8006, kAfter[3] = { 0x1, 0x2, 0x200 };
    // Three marks in the lowest four bits of each word in memory: the left ear's at the start of a block of 192 frames, the left ear's else, the right ear's
    static constexpr uint32_t kBlock = 8, kLeft = 2, kRight = 4;
};

} // namespace Sound

#endif /* RecordedSound_hpp */
