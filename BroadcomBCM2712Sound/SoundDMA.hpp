//
//  SoundDMA.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  One channel of the BCM2712's DMA with 40 bit addresses, as BCM2711's data sheet describes it ("DMA4"): the ring of control blocks that takes our frames to the port for ever, and the words that start
//  and stop it. Whoever runs it has the registers and the memory; here are none.
//
//  Which request the port raises and how urgent the channel is stand in the device tree, `dmas` of the port's node: the C1 and the D0 have other numbers, so none is fixed here.
//  CS has two bits, 8 and 9, that the data sheet does not name and that Linux sets. On a D0 chip sound comes without a write of ours to them: control() keeps them as they are.
//

#ifndef SoundDMA_hpp
#define SoundDMA_hpp

#include "Frames.hpp"

namespace Sound {

struct SoundDMA {
    enum Register : uint32_t { kCS = 0x00, kBlock = 0x04, kDebug = 0x0c, kSource = 0x14, kSourceInfo = 0x18 };
    enum Control : uint32_t { kActive = 1u << 0, kEnd = 1u << 1, kInterrupt = 1u << 2, kError = 1u << 10, kUrgency = 0xffu << 16, kBusy = 1u << 24, kWaitForWrites = 1u << 28, kAbort = 1u << 30, kHalt = 1u << 31 };
    static constexpr uint32_t kReset = 1u << 23;                    ///< In kDebug

    /// The one cell of `dmas` behind the controller: bits 0 to 4 the request, 16 to 23 the two urgencies as they stand in CS
    struct Wire {
        uint32_t cell;
        constexpr uint32_t request() const { return cell & 0x1f; }
        constexpr uint32_t urgency() const { return cell & kUrgency; }
    };

    /// The device tree's node `sound`, for port 0 and 1: the channel's registers, and the cell. In the tree each place is one number of 64 bits, its low cell first
    struct Node {
        uint64_t places[2];
        Wire wires[2];
        static constexpr uint32_t kChannel = 0x100;                 ///< From one channel to the next, and what is mapped
        /// The only channels that are taken. On a D0 chip HDMI 0's sound runs at 0x1000010700, under Linux and under macOS
        static constexpr uint64_t kFirst = 0x10'0001'0600, kBeyond = 0x10'0001'0c00;
        static constexpr uint64_t kDisplay = 0x10'7c40'0000;        ///< The display's blocks. A test has them somewhere else, and its channels in the page behind them
        static constexpr uint32_t kEntrance = 0x32'001c, kTests = 0x34'0000;

        /// The Pi's own display and DMA, and not a test's in memory
        static constexpr bool isReal(uint32_t number, uint64_t entrance) { return entrance == kDisplay + kEntrance + 0x20 * number; }
        /// Null, or why nothing may be mapped or written. `entrance`: the port's, as the display driver says
        constexpr const char *wrong(uint32_t number, uint64_t entrance) const
        {
            if (number > 1 || entrance < kEntrance + 0x20 * number) {
                return "the port's own numbers are none";
            }
            const uint64_t blocks = entrance - kEntrance - 0x20 * number;
            if (blocks % 0x1000 != 0) {
                return "the port's entrance is not where it should be";
            }
            const uint64_t first = blocks == kDisplay ? kFirst : blocks + kTests, beyond = blocks == kDisplay ? kBeyond : first + 0x1000;
            for (const uint64_t &place : places) {
                if (place % kChannel != 0 || place < first || place >= beyond) {
                    return "it names a channel that the DMA does not have";
                }
            }
            if (places[0] == places[1]) {
                return "it names one channel for both ports";
            }
            for (const Wire &wire : wires) {
                if (wire.request() == 0 || (wire.cell & 0xffe0) != 0) {
                    return "it names a request that is none";
                }
            }
            return wires[0].request() == wires[1].request() ? "it names one request for both ports" : nullptr;
        }
    };

    struct ControlBlock { uint32_t info, source, sourceInfo, destination, destinationInfo, length, next, unused; };
    static_assert(sizeof(ControlBlock) == 32, "as the channel reads it");
    static constexpr uint32_t kBlocks = 4, kFramesPerBlock = Ring::kFrames / kBlocks, kRingBytes = Ring::kFrames * Frames::kBytes;
    static_assert(kFramesPerBlock % ChannelStatus::kFrames == 0 && kFramesPerBlock * Frames::kBytes % 64 == 0, "whole blocks of status, whole bursts");

    /// `ring` and `at`: where the frames and the blocks lie for the DMA, each in one piece. `entrance`: the port's place for the words. False if one of them is not to be had for the channel
    static constexpr bool blocks(ControlBlock (&out)[kBlocks], uint64_t ring, uint64_t at, uint64_t entrance, Wire wire)
    {
        constexpr uint64_t beyond = 1ull << 40;
        if (ring % 64 != 0 || at % 32 != 0 || entrance % 4 != 0 || ring > beyond - kRingBytes || at > (1ull << 37) - sizeof(out) || entrance >= beyond || wire.request() == 0) {
            return false;
        }
        for (uint32_t i = 0; i < kBlocks; i++) {
            const uint64_t from = ring + i * kFramesPerBlock * Frames::kBytes;
            out[i] = { 1u << 15 | wire.request() << 9 | 1u << 2 | 1u << 0,                      // written when the port asks; it answers each write; an interrupt at the end
                       static_cast<uint32_t>(from), kWide | kCounts | kFourBeats | static_cast<uint32_t>(from >> 32),
                       static_cast<uint32_t>(entrance), kFourBeats | static_cast<uint32_t>(entrance >> 32),
                       kFramesPerBlock * Frames::kBytes, static_cast<uint32_t>((at + (i + 1) % kBlocks * sizeof(ControlBlock)) >> 5), 0 };
        }
        return true;
    }

    /// CS for `now`, what is read there: the bits without a name stay. The interrupt's and the end's bits are cleared by writing 1, so they are only written where that is meant
    static constexpr uint32_t control(uint32_t now, Wire wire, uint32_t more) { return (now & 3u << 8) | wire.urgency() | more; }

    /// The frame that the channel reads next, or kNowhere if the source lies outside of the ring: then it is not our ring that is played
    static constexpr uint32_t kNowhere = ~0u;
    static constexpr uint32_t frame(uint64_t ring, uint32_t source, uint32_t sourceInfo)
    {
        const uint64_t from = static_cast<uint64_t>(sourceInfo & 0xff) << 32 | source;
        if (from < ring || from > ring + kRingBytes) {
            return kNowhere;
        }
        return static_cast<uint32_t>((from - ring) / Frames::kBytes) % Ring::kFrames;             // the end of the last block is the ring's beginning
    }

private:
    static constexpr uint32_t kFourBeats = 3u << 8, kCounts = 1u << 12, kWide = 2u << 13;       // bits of both information words; without kWide 32 bits at a time
};

} // namespace Sound

#endif /* SoundDMA_hpp */
