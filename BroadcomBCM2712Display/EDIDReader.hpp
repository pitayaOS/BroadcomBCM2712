//
//  EDIDReader.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Reads a monitor's whole EDID over its data line and says how good it is. Nothing here depends on the kernel, and nothing writes a byte of an EDID into a log: it can hold a serial number.
//
//  A cable that is pulled in the middle is not noticed on the wires: they are pulled up, so all ones come, or all zeros if something holds them. Hence the plug is looked at before each block and after it, and a
//  block counts only if its sum is right and it is not empty. One that is torn and has the right sum by chance, one in 256, is told by reading it a second time: isSameAgain().
//

#ifndef EDIDReader_hpp
#define EDIDReader_hpp

#include <stdint.h>
#include "DataLine.hpp"
#include "Monitor.hpp"

namespace Display {

/// Pins: as DataLine wants them, and bool isIn(), whether something is plugged in at this port now
template <typename Pins>
class EDIDReader
{
public:
    static constexpr uint32_t kBlock = Monitor::kBlock, kMostBlocks = 4, kTries = 3;
    static_assert(kBlock == DataLine<Pins>::kBlock, "one size of a block");

    /// whole: all that the monitor has, up to kMostBlocks. part: the first block is right, a later one is not to be had; what is there counts, but it is no proof of another monitor.
    /// none: nobody answers, or never the right thing. gone: the plug was out at one of the looks, and nothing counts. held: somebody holds the wires
    enum class Result : uint32_t { whole, part, none, gone, held };
    static constexpr const char *text(Result result)
    {
        switch (result) {
        case Result::whole: return "whole";
        case Result::part: return "a part of it";
        case Result::none: return "not to be had";
        case Result::gone: return "the monitor went away";
        case Result::held: return "somebody holds the wires";
        }
        return "?";
    }
    /// The same with what end() said: whether nobody answered, or something came that is not right
    static constexpr const char *text(Result result, typename DataLine<Pins>::End end)
    {
        return result != Result::none ? text(result) : end == DataLine<Pins>::End::done ? "bytes came, the sum or the fixed bytes are wrong" : DataLine<Pins>::text(end);
    }

    EDIDReader(Pins &pins, uint32_t port) : _pins(pins), _line(pins, port) {}

    /// `size`: the bytes that are right, from the first on without a gap; behind them all is 0
    Result read(uint8_t (&bytes)[kMostBlocks * kBlock], uint32_t &size)
    {
        size = 0;
        __builtin_memset(bytes, 0, sizeof(bytes));
        uint32_t blocks = 1;
        for (uint32_t i = 0; i < blocks; i++) {
            uint8_t block[kBlock] = {};
            const Result result = readRight(i, block);
            if (result == Result::gone) {
                __builtin_memset(bytes, 0, sizeof(bytes));
                size = 0;
                return result;
            }
            if (result != Result::whole) {
                return i == 0 ? result : Result::part;
            }
            __builtin_memcpy(bytes + i * kBlock, block, kBlock);
            size = (i + 1) * kBlock;
            if (i < 2) {                                        // with the second block the number is final
                const uint32_t all = Monitor::blocksOf(bytes, size);
                blocks = all < kMostBlocks ? all : kMostBlocks;
            }
        }
        return Result::whole;
    }

    /// How the last try ended on the wires
    typename DataLine<Pins>::End end() const { return _end; }

    /// Before an EDID other than the one from before is believed. False, too, if it can't be read now
    bool isSameAgain(const uint8_t (&bytes)[kMostBlocks * kBlock], uint32_t size)
    {
        for (uint32_t i = 0; i < size / kBlock; i++) {
            uint8_t block[kBlock] = {};
            if (readRight(i, block) != Result::whole || __builtin_memcmp(block, bytes + i * kBlock, kBlock) != 0) {
                return false;
            }
        }
        return size != 0;
    }

private:
    using Line = DataLine<Pins>;
    static constexpr uint32_t kPause = 1'000;                   ///< Microseconds between two tries

    Pins &_pins;
    Line _line;
    typename Line::End _end = Line::End::noAnswer;

    /// A block that is right, or why not
    Result readRight(uint32_t i, uint8_t (&block)[kBlock])
    {
        _end = Line::End::noAnswer;
        for (uint32_t attempt = 0; attempt < kTries; attempt++) {
            if (attempt != 0) {
                _pins.wait(kPause);
            }
            if (!_pins.isIn()) {
                return Result::gone;
            }
            _end = _line.readBlock(i, block);
            if (!_pins.isIn()) {
                return Result::gone;
            }
            if (_end == Line::End::done && isRight(i, block)) {
                return Result::whole;
            }
        }
        return _end == Line::End::held ? Result::held : Result::none;
    }

    /// blocksOf() looks at the first block's fixed bytes and its sum. A later one of zeros alone has the right sum, too, but no kind
    static bool isRight(uint32_t i, const uint8_t (&block)[kBlock])
    {
        if (i == 0) {
            return Monitor::blocksOf(block, kBlock) != 0;
        }
        uint8_t sum = 0;
        for (const uint8_t byte : block) {
            sum += byte;
        }
        return sum == 0 && block[0] != 0;
    }
};

} // namespace Display

#endif /* EDIDReader_hpp */
