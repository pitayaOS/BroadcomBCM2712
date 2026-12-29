//
//  Messages.h
//  BroadcomBCM2712HEVC
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The messages between VideoToolbox in a macOS guest and the host of its video decoders, as macOS 26.5 has them. Apple does not document
//  them. Here: reading one that a process sent, and building the few that this driver sends. No allocation and nothing of the kernel, so
//  that it can be tried in an ordinary process.
//
//  A message is a head of 48 bytes and then parameters, without any padding: numbers are big-endian and stand at odd addresses.
//      head        size of the head | 'vtpv' | type | flags | UUID (16) | identifier (8) | 0 (8)
//      parameter   size with these 16 bytes | 'para' | name | kind | value
//

#ifndef Messages_h
#define Messages_h

#include <stdint.h>
#include <string.h>

enum { kHeadSize = 48, kParameterSize = 16, kLongestMessage = 512, kLongestEntry = 0x4000 };

enum MessageFlags : uint32_t {
    kToHostWantsReply = 0x01, kToGuestWantsReply = 0x02, kReplyOfHost = 0x04, kReplyOfGuest = 0x08, kMorePieces = 0x10
};

/// The start of a message from a process: a copy that the process cannot change any more. Parameters behind the copy count as not there.
struct MessageIn {
    const uint8_t *bytes;
    uint32_t size;                                  ///< of the copy

    static uint32_t get32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
    static uint64_t get64(const uint8_t *p) { return uint64_t(get32(p)) << 32 | get32(p + 4); }

    bool valid() const { return size >= kHeadSize && get32(bytes) == kHeadSize && get32(bytes + 4) == 'vtpv'; }
    uint32_t type() const { return get32(bytes + 8); }
    uint32_t flags() const { return get32(bytes + 12); }
    const uint8_t *uuid() const { return bytes + 16; }
    uint64_t identifier() const { return get64(bytes + 32); }

    /// The value of the first parameter of that name, or nullptr if it is not there, is of another kind or has fewer than `least` bytes in the copy.
    const uint8_t *find(uint32_t name, uint32_t kind, uint32_t least) const {
        for (uint32_t at = kHeadSize; size - at >= kParameterSize; ) {
            uint32_t length = get32(bytes + at), left = size - at;
            if (length < 8) return nullptr;
            if (length >= kParameterSize && get32(bytes + at + 4) == 'para' && get32(bytes + at + 8) == name)
                return get32(bytes + at + 12) == kind && length - kParameterSize >= least && left - kParameterSize >= least ? bytes + at + kParameterSize : nullptr;
            if (length > left) return nullptr;
            at += length;
        }
        return nullptr;
    }
    bool number(uint32_t name, uint32_t kind, uint32_t &value) const {      ///< '=s32' or '=u32'
        const uint8_t *p = find(name, kind, 4);
        if (p) value = get32(p);
        return p != nullptr;
    }
    bool number64(uint32_t name, uint64_t &value) const {
        const uint8_t *p = find(name, '=s64', 8);
        if (p) value = get64(p);
        return p != nullptr;
    }
    /// How long a value is that find() has found; 0 if its end is not in the copy.
    uint32_t length(const uint8_t *value) const {
        const uint32_t whole = get32(value - kParameterSize) - kParameterSize;
        return whole <= uint32_t(bytes + size - value) ? whole : 0;
    }
    /// The temporal layer of the picture in a frame, 0 to 6: that of its first slice (H.265, 7.3.1.2: a unit's type is in its first byte, its layer + 1 in
    /// the second). 7 if there is none in the copy. The frame is an atom 'sbuf' of atoms; 'sdat' has the units as in a film, each after its length.
    uint32_t layer() const {
        const uint8_t *p = find(',sbf', '=sbf', 16), *end = bytes + size;
        if (!p || get32(p + 4) != 'sbuf') return 7;
        for (p += 8; end - p >= 8 && get32(p + 4) != 'sdat'; p += get32(p))
            if (get32(p) < 8 || get32(p) > uint32_t(end - p)) return 7;
        for (p += 8; end - p >= 6; p += 4 + get32(p)) {
            if ((p[4] >> 1 & 63) < 32) return (p[5] & 7) ? (p[5] & 7) - 1 : 7;
            if (get32(p) < 2 || get32(p) > uint32_t(end - p - 4)) return 7;
        }
        return 7;
    }
};

/// A message to a process.
struct MessageOut {
    uint8_t bytes[kLongestMessage];
    uint32_t size = 0;

    MessageOut(uint32_t type, uint32_t flags, const uint8_t uuid[16], uint64_t identifier) {
        put32(kHeadSize); put32('vtpv'); put32(type); put32(flags); put(uuid, 16); put64(identifier); put64(0);
    }
    /// The reply to a request: the same type, UUID and identifier.
    explicit MessageOut(const MessageIn &request) : MessageOut(request.type(), kReplyOfHost, request.uuid(), request.identifier()) {}

    MessageOut &s32(uint32_t name, int32_t value) { parameter(name, '=s32', 4); put32(uint32_t(value)); return *this; }
    MessageOut &u32(uint32_t name, uint32_t value) { parameter(name, '=u32', 4); put32(value); return *this; }
    MessageOut &s64(uint32_t name, uint64_t value) { parameter(name, '=s64', 8); put64(value); return *this; }
    MessageOut &uuid(uint32_t name, const uint8_t value[16]) { parameter(name, '=uui', 16); put(value, 16); return *this; }
    template <uint32_t N> MessageOut &list(uint32_t name, const uint8_t (&value)[N]) {
        static_assert(N <= kLongestMessage - 200, "a longer list needs a longer message");
        parameter(name, '=pls', N); put(value, N); return *this;
    }
    MessageOut &list(uint32_t name, const char *xml) { parameter(name, '=pls', uint32_t(strlen(xml))); put(xml, uint32_t(strlen(xml))); return *this; }

private:
    void put(const void *p, uint32_t n) {           // what does not fit is left out: that would be a mistake in this kext
        if (n > sizeof(bytes) - size) return;
        memcpy(bytes + size, p, n);
        size += n;
    }
    void put32(uint32_t v) { const uint8_t b[4] = { uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v) }; put(b, 4); }
    void put64(uint64_t v) { put32(uint32_t(v >> 32)); put32(uint32_t(v)); }
    void parameter(uint32_t name, uint32_t kind, uint32_t length) { put32(kParameterSize + length); put32('para'); put32(name); put32(kind); }
};

#endif /* Messages_h */
