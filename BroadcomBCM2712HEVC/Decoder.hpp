//
//  Decoder.hpp
//  One picture on the BCM2712's HEVC decoder, from the parser's numbers to the picture in its two buffers: which accesses, in which order, with which memory.
//  The order is that in which Linux was recorded to do it on a Raspberry Pi 5; the values are List.hpp's and Registers.hpp's. What a film keeps between its pictures
//  is here too: the three pairs of buffers for the first step, and the pictures that later ones are made from.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  No IOKit, no lock and no clock: the kext gives a Machine that is the hardware (Hardware.hpp), a test can give one that only pretends. One picture at a time,
//  whoever it is for; the caller sees to that.
//
//  The numbers come from the helper process and count as a stranger's: nothing is believed of them but what List::make() and the checks here have looked at.
//
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "List.hpp"
#include "Registers.hpp"

namespace BroadcomBCM2712HEVC {

/// Memory that the decoder reads or writes: wired, in one piece for the decoder, and ours until it is given back
struct Buffer {
    uint64_t address = 0;                               // the decoder's, a multiple of 4096
    uint8_t *bytes = nullptr;                           // ours
    uint64_t length = 0;
    void *owner = nullptr;                              // the machine's own
    bool made() const { return bytes != nullptr; }
};

enum class Use : uint32_t { list, data, first, second, luma, chroma, motion };

/// What the core needs of where it runs. Range 0 is the decoder's first range of registers (a+0x...), 1 its second (b+0x...).
class Machine {
public:
    virtual bool make(uint64_t bytes, Use use, Buffer &buffer) = 0;     // all 0, and at least `bytes`: a kernel gives whole pages of its own size. False: there is none
    virtual void unmake(Buffer &buffer) = 0;
    virtual void write(uint32_t range, uint32_t place, uint32_t value) = 0;
    virtual uint32_t read(uint32_t range, uint32_t place) = 0;
    virtual bool wait() = 0;                            // for the decoder's interrupt. False: none came in the time that the machine allows
protected:
    ~Machine() = default;
};

/// b+0x0: what is written there before a film's first picture, and what is read there after the first and after the second step. decode() writes the first; the other
/// two are only compared (Answers). Recorded, and not explained: so it is in RecordedValues.hpp.
extern const uint32_t kStatus[3];

enum class Outcome : uint32_t {
    decoded,
    refused,                                            // the numbers are not a picture that we can give the decoder: List's reason says why
    changed,                                            // another size or depth than the film began with
    lost,                                               // a picture that this one is made from is not there
    memory,
    never,                                              // the first step was not enough after all tries
    stuck,                                              // no interrupt came. The decoder is not used again
    strange                                             // the first step ended with an answer that no recording has: this picture is lost, and the decoder goes on
};

/// What the decoder said of the last picture, for a log: b+0x0 after each step, and the three answers to the last try of the first. 0: not asked
struct Answers {
    uint32_t one = 0, pairs = 0, read74 = 0, read70 = 0, read38 = 0, two = 0;
    /// As in every recording of a picture that was decoded. Others need not mean a fault: no damaged film was recorded
    bool known() const { return one == kStatus[1] && two == kStatus[2] && read74 == pairs && read70 == pairs && read38 == 1; }
};

/// What a film has on the decoder
class Film {
public:
    enum : uint32_t { kKept = 18 };                     // 16 that a picture can be made from, itself, and the one before it, which may still be on its way out

private:
    friend class Decoder;
    struct Kept {
        bool used = false, moves = false;               // moves: its motion was kept
        uint32_t id = 0;                                // the caller's number for its frame
        Buffer luma, chroma, motion;
    };
    bool fBegun = false;
    Shape fShape = {};
    StepOneBuffers fSizes;
    Buffer fOne[3][2];
    Kept fKept[kKept];
    uint32_t fStarted = 0;                              // pictures that came as far as the first step
    uint32_t fLast = kKept;                             // where the newest picture is
};

/// Where a decoded picture is: in strips (Strips.hpp)
struct Decoded {
    const Buffer *luma = nullptr, *chroma = nullptr;
    Shape shape = {};
};

class Decoder {
public:
    enum : uint32_t { kListBytes = 0x10000, kTries = 8, kSegments = 600 };
    static constexpr uint64_t kMostBytes = 1ull << 28;  // for one buffer of the first step; nothing near it was seen

    explicit Decoder(Machine &machine) : fMachine(machine) {}

    /// Before the first picture. False: no memory for the list
    bool begin() { return fList.made() || fMachine.make(kListBytes, Use::list, fList); }
    /// After the last. A decoder that is stuck keeps what it has: nobody knows whether it still reads or writes there.
    void end() { if (!fStuck && fList.made()) fMachine.unmake(fList); }

    bool stuck() const { return fStuck; }
    Refused reason() const { return fReason; }          // after Outcome::refused
    const Answers &answers() const { return fAnswers; } // of the last picture that came as far as the first step
    uint32_t tries() const { return fTries; }           // of the last picture's first step

    /// words: the parser's numbers of one frame (Layout.h). data: the decoder's address of the frame's coded bytes, a multiple of 64, as the parser saw them: each
    /// unit behind its length; bytes: how many there are. After `decoded`, `out` says where the picture is. It stays there, unchanged, while the film's next picture
    /// is decoded, so that it can be copied meanwhile; not longer than that, and not beyond the film's end.
    Outcome decode(Film &film, const int32_t *words, size_t count, uint64_t data, uint64_t bytes, Decoded &out);

    /// A film's end, also after a fault. Its memory goes back, unless the decoder is stuck.
    void close(Film &film);

private:
    Machine &fMachine;
    Buffer fList;
    bool fStuck = false;
    Refused fReason = Refused::none;
    uint32_t fTries = 0;
    Answers fAnswers;
    Data fData[kSegments];

    bool room(Buffer &buffer, uint64_t bytes, Use use);
    Outcome lose() { fStuck = true; return Outcome::stuck; }
};

/// A buffer of `bytes`, in the decoder's pages: the one that is there if it was asked for with this size, else a new one in its place. What a machine gives
/// beyond that is not used, and not counted: a film whose buffers keep their size keeps its buffers whatever the machine's pages are, as recorded.
inline bool Decoder::room(Buffer &buffer, uint64_t bytes, Use use) {
    uint64_t whole = (bytes + 4095) & ~uint64_t(4095);
    if (buffer.made() && buffer.length == whole) return true;
    if (buffer.made()) fMachine.unmake(buffer);
    buffer = Buffer();
    if (!fMachine.make(whole, use, buffer) || !buffer.made() || buffer.length < whole || (buffer.address & 4095) != 0 || buffer.address >> 38 != 0) return false;
    buffer.length = whole;
    return true;
}

inline Outcome Decoder::decode(Film &film, const int32_t *words, size_t count, uint64_t data, uint64_t bytes, Decoded &out) {
    using namespace hevc;
    out = Decoded();
    fTries = 0;
    fAnswers = Answers();
    if (fStuck) return Outcome::stuck;
    fReason = Refused::count;
    if (!fList.made() || count < Picture::words) return Outcome::refused;
    uint32_t segments = uint32_t(words[Picture::slice_segments]);
    if (segments == 0 || segments > kSegments || count < Picture::words + size_t(Slice::words) * segments) return Outcome::refused;
    for (uint32_t s = 0; s < segments; s++) {
        const int32_t *slice = words + Picture::words + Slice::words * s;
        uint64_t first = uint32_t(slice[Slice::slice_segment_data_offset]), end = uint64_t(uint32_t(slice[Slice::unit_offset])) + uint32_t(slice[Slice::NumBytesInNalUnit]);
        fReason = Refused::data;
        if (first >= end || end > bytes || end > 0xffffffff) return Outcome::refused;
        fData[s] = {uint32_t(first), uint32_t(end)};
    }
    // The pictures that this one names, in the parser's order: that is the order of the 16 groups of registers too
    uint8_t groups[16];
    for (uint32_t k = 0; k < 16; k++) groups[k] = uint8_t(k);
    List list(reinterpret_cast<Pair *>(fList.bytes), size_t(fList.length / sizeof(Pair)));
    fReason = list.make(words, count, fData, segments, data, groups);
    if (fReason != Refused::none) return Outcome::refused;                  // from here on the picture's size and its counts are within bounds
    uint32_t pairs = uint32_t(list.count());

    Shape shape = Shape::of(words);
    if (!film.fBegun) {
        film.fShape = shape;
        film.fSizes.begin(shape);
        film.fBegun = true;
    } else if (shape.width != film.fShape.width || shape.height != film.fShape.height || shape.block != film.fShape.block || shape.deep != film.fShape.deep) {
        return Outcome::changed;
    }

    // What the film keeps: the pictures that this one's headers name, to be used now or later. All others are free for a new picture
    uint32_t named = 0;
    for (uint32_t i = Picture::NumPocStCurrBefore; i <= Picture::NumPocLtFoll; i++) {
        if (words[i] < 0 || words[i] > 16) { fReason = Refused::references; return Outcome::refused; }
        named += uint32_t(words[i]);
    }
    if (named > 16) { fReason = Refused::references; return Outcome::refused; }
    Film::Kept *of[16] = {};
    for (auto &kept : film.fKept) {
        bool needed = false;
        for (uint32_t k = 0; kept.used && k < named; k++)
            if (!words[Picture::reference_missing + k] && uint32_t(words[Picture::reference_id + k]) == kept.id) { of[k] = &kept; needed = true; }
        kept.used = needed;
    }
    // One that a slice's lists name has to be there: List::make() has looked that every entry is below 16, not that we have its picture
    for (uint32_t s = 0; s < segments; s++) {
        const int32_t *slice = words + Picture::words + Slice::words * s;
        int32_t type = slice[Slice::slice_type];
        if (slice[Slice::dependent_slice_segment_flag]) continue;           // it has its slice's lists
        for (uint32_t x = 0; x < (type == 0 ? 2u : type == 1 ? 1u : 0u); x++)
            for (uint32_t j = 0; j < uint32_t(slice[Slice::num_ref_idx_active + x]) && j < 15; j++) {
                uint32_t entry = uint32_t(slice[Slice::RefPicList + 15 * x + j]);
                if (entry >= named || !of[entry]) return Outcome::lost;
            }
    }
    int32_t col = words[Picture::ColPic];
    bool uses = words[Picture::slice_temporal_mvp_enabled_flag] != 0;
    if (uses && col >= 0 && (uint32_t(col) >= named || !of[col])) return Outcome::lost;

    Film::Kept *now = nullptr;
    for (auto &kept : film.fKept)
        if (!kept.used && &kept != film.fKept + film.fLast && (!now || (kept.luma.made() && !now->luma.made()))) now = &kept;       // one that has its memory already, if there is one
    if (!now) return Outcome::lost;                                                             // cannot be: 16 are named at most, and one is the newest
    bool moves = keepsMotion(words);
    if (!room(now->luma, shape.lumaBytes(), Use::luma) || !room(now->chroma, shape.chromaBytes(), Use::chroma)) return Outcome::memory;
    if (moves && !room(now->motion, shape.motionBytes(), Use::motion)) return Outcome::memory;

    // The first step, until it was enough
    uint32_t pair = film.fStarted % 3;
    Buffer *one = film.fOne[pair];
    uint32_t read38 = 0;
    for (;; fTries++) {
        if (fTries == kTries) return Outcome::never;
        for (uint32_t kind = 0; kind < 2; kind++) {
            if (film.fSizes.bytes(pair, kind) > kMostBytes) return Outcome::never;
            if (!room(one[kind], film.fSizes.bytes(pair, kind), kind ? Use::second : Use::first)) return Outcome::memory;
        }
        if (film.fStarted == 0 && fTries == 0) {
            fMachine.write(1, 0x0, kStatus[0]);
            fMachine.write(1, 0x0, fMachine.read(1, 0x0));
        }
        Write first[5];
        for (size_t k = 0, n = stepOne(film.fSizes, pair, one[0].address, one[1].address, pairs, first); k < n; k++) fMachine.write(0, first[k].place, first[k].value);
        fMachine.write(0, 0x6c, uint32_t(fList.address >> 6));
        if (fTries == 0) film.fStarted++;
        if (!fMachine.wait()) return lose();
        fMachine.write(1, 0x0, fAnswers.one = fMachine.read(1, 0x0));
        fAnswers.pairs = pairs;
        uint32_t read74 = fAnswers.read74 = fMachine.read(0, 0x74);
        fAnswers.read70 = fMachine.read(0, 0x70);
        read38 = fAnswers.read38 = fMachine.read(0, 0x38);
        if (enough(read74, read38, pairs)) { fTries++; break; }
        // Not enough, and the decoder names no buffer as too small: no recording has that. The step has ended and nothing runs, as after a try that was not enough, so the next picture begins as after one of those
        if (!film.fSizes.grow(pair, read38)) return Outcome::strange;
    }

    // The second step
    Second second = {};
    second.first = one[0].address;
    second.second = one[1].address;
    second.firstPart = film.fSizes.part(pair, 0);
    second.secondPart = film.fSizes.part(pair, 1);
    second.luma = now->luma.address;
    second.chroma = now->chroma.address;
    second.references = named;
    // One that is missing, and that no list names, is never read. As in the recordings of Linux, the entry before stands for it, and the picture itself if there is none
    for (uint32_t k = 0; k < named; k++)
        if (of[k]) second.reference[k] = {of[k]->luma.address, of[k]->chroma.address};
        else if (k) second.reference[k] = second.reference[k - 1];
        else second.reference[k] = {now->luma.address, now->chroma.address};
    second.motion = moves ? now->motion.address : 0;
    second.earlier = uses && col >= 0 && of[col]->moves ? of[col]->motion.address : 0;
    Write all[80];
    for (size_t k = 0, n = stepTwo(words, second, all); k < n; k++) fMachine.write(0, all[k].place, all[k].value);
    if (!fMachine.wait()) return lose();
    fMachine.write(1, 0x0, fAnswers.two = fMachine.read(1, 0x0));

    film.fLast = uint32_t(now - film.fKept);
    now->used = true;
    now->moves = moves;
    now->id = uint32_t(words[Picture::id]);
    out.luma = &now->luma;
    out.chroma = &now->chroma;
    out.shape = shape;
    return Outcome::decoded;
}

inline void Decoder::close(Film &film) {
    if (!fStuck) {
        for (auto &pair : film.fOne)
            for (auto &buffer : pair)
                if (buffer.made()) fMachine.unmake(buffer);
        for (auto &kept : film.fKept) {
            Buffer *all[3] = {&kept.luma, &kept.chroma, &kept.motion};
            for (Buffer *buffer : all)
                if (buffer->made()) fMachine.unmake(*buffer);
        }
    }
    film = Film();
}

}  // namespace BroadcomBCM2712HEVC
