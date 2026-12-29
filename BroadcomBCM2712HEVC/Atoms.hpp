//
//  Atoms.hpp
//  What the kext reads of VideoToolbox's own formats, in a copy that the process cannot change any more: where the record of a film's start lies in the format
//  description of the message `dsta`, where the coded bytes lie in the sample buffer of the message `dfrm`, and whether a jump in the film comes with it.
//  The layouts are as seen in macOS 26.5; Apple does not document them. Nothing is believed of the bytes: every length is held against what is there.
//  No IOKit, so that it can be tried in an ordinary process.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace BroadcomBCM2712HEVC {

struct Atoms {
    static uint32_t get16(const uint8_t *p) { return uint32_t(p[0]) << 8 | p[1]; }
    static uint32_t get32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
    enum : uint32_t { kDescription = 0x56 };            // the fixed part of a format description, before its atoms

    struct Description {
        uint32_t codec = 0, width = 0, height = 0;
        size_t record = 0, recordBytes = 0;             // the contents of its atom `hvcC`, from the value's start; 0 bytes: it has none
    };

    /// The value of `,fds`: its size, the codec at 4, width and height at 0x20 and 0x22, and from 0x56 on atoms, each a size of 32 bits, a type and its contents;
    /// all numbers with the higher byte first. False if it is not laid out so.
    static bool description(const uint8_t *value, size_t bytes, Description &out) {
        out = Description();
        if (bytes < kDescription) return false;
        size_t end = get32(value);
        if (end < kDescription || end > bytes) return false;
        out.codec = get32(value + 4);
        out.width = get16(value + 0x20);
        out.height = get16(value + 0x22);
        for (size_t at = kDescription; end - at >= 8;) {
            size_t length = get32(value + at);
            if (length < 8 || length > end - at) return false;
            if (get32(value + at + 4) == 0x68766343 && !out.recordBytes) {          // 'hvcC'
                out.record = at + 8;
                out.recordBytes = length - 8;
            }
            at += length;
        }
        return true;
    }

    /// The value of `,sbf`, whole: an atom `sbuf` of atoms, of which `sdat` has the coded bytes, each unit behind its length. False if it is not laid out so, or
    /// has no `sdat`, or more than one.
    static bool sample(const uint8_t *value, size_t bytes, size_t &data, size_t &dataBytes) {
        data = dataBytes = 0;
        if (bytes < 8 || get32(value + 4) != 0x73627566) return false;             // 'sbuf'
        size_t end = get32(value);
        if (end < 8 || end > bytes) return false;
        bool found = false;
        for (size_t at = 8; end - at >= 8;) {
            size_t length = get32(value + at);
            if (length < 8 || length > end - at) return false;
            if (get32(value + at + 4) == 0x73646174) {                              // 'sdat'
                if (found) return false;
                found = true;
                data = at + 8;
                dataBytes = length - 8;
            }
            at += length;
        }
        return found;
    }

    struct Time { int64_t value = 0; int32_t scale = 0; };                          // no time: a scale of 0
    struct Entry { bool reset = false; Time decode; };

    /// What the same value says of jumps. `reset`: an attachment of the whole buffer, `satt` or `sat2`, says ResetDecoderBeforeDecoding, as macOS's players put it on the first
    /// sample after a jump. Such an atom has one `dict` of `keyv`. Each of these has an `idxk`, the key's number in 16 bits, lower byte first (unlike the atoms' lengths), and the
    /// value: here `bulv`, a property list with true alone. We found the number, 10, by giving each public key to CoreMedia's own writer. `decode`: from the first times
    /// in `stia`, which are CMTime as the processor has them: the length, the time to show, the time to decode. What is not laid out so says nothing.
    static Entry entry(const uint8_t *value, size_t bytes) {
        Entry entry;
        size_t data, dataBytes;
        if (!sample(value, bytes, data, dataBytes)) return entry;
        const size_t end = get32(value);
        for (size_t at = 8; end - at >= 8;) {                                       // sample() has walked here
            const size_t length = get32(value + at);
            const uint32_t type = get32(value + at + 4);
            if (type == 0x73617474 || type == 0x73617432) entry.reset |= resets(value + at + 8, length - 8);
            if (type == 0x73746961 && length >= 80 && !entry.decode.scale) {
                const uint8_t *time = value + at + 8 + 48;
                uint64_t number = 0;
                uint32_t scale = 0, flags = 0;
                for (int k = 7; k >= 0; k--) number = number << 8 | time[k];
                for (int k = 3; k >= 0; k--) { scale = scale << 8 | time[8 + k]; flags = flags << 8 | time[12 + k]; }
                if ((flags & 0x1d) == 1 && scale && scale <= 0x7fffffff) entry.decode = { int64_t(number), int32_t(scale) };      // valid, and neither infinite nor indefinite
            }
            at += length;
        }
        return entry;
    }

    /// Whether `now` lies before `last`. No if one of them is no time
    static bool before(const Time &now, const Time &last) { return now.scale && last.scale && __int128(now.value) * last.scale < __int128(last.value) * now.scale; }

private:
    static bool resets(const uint8_t *value, size_t bytes) {
        static const uint8_t yes[] = { 'b', 'u', 'l', 'v', 'b', 'p', 'l', 'i', 's', 't', '0', '0', 0x09 };
        if (bytes < 8 || get32(value + 4) != 0x64696374) return false;             // 'dict'
        const size_t end = get32(value);
        if (end < 8 || end > bytes) return false;
        for (size_t at = 8; end - at >= 8;) {
            const size_t length = get32(value + at);
            if (length < 8 || length > end - at) return false;
            const uint8_t *pair = value + at + 8;                                   // 'keyv': 10 bytes of key, then the value with its length
            if (get32(value + at + 4) == 0x6b657976 && length >= 8 + 10 + 4 + sizeof(yes) && get32(pair) == 10 && get32(pair + 4) == 0x6964786b && pair[8] == 10 && pair[9] == 0) {
                bool same = true;
                for (size_t i = 0; i < sizeof(yes); i++) same &= pair[14 + i] == yes[i];
                return same;
            }
            at += length;
        }
        return false;
    }
};

}  // namespace BroadcomBCM2712HEVC
