//
//  SwapPace.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What became of the last 512 swaps, for one question: if a moved window shows 30 new pictures a second at 60 Hz, does WindowServer send only 30, or do swaps without news take the time
//  of the others? Only with the boot argument bcm2712-display-pace=1, as the property "Pace" of each display, laid out as below.
//
//  Times are microseconds. `news` is asked against the picture that was given last, not against the one that is drawn into, which may be three swaps old: that is why "Copies of Nothing" cannot answer this.
//

#ifndef SwapPace_hpp
#define SwapPace_hpp

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace Display {

struct SwapPace {
    static constexpr uint32_t kRecords = 512, kVersion = 4, kKnown = 15;
    static constexpr uint32_t kNotDrawn = ~0u, kNoRow = ~0u, kNoTime = 0x80000000;

    struct Record {
        uint32_t arrived;               ///< Since the driver's start, the low 32 bits
        uint32_t turned, copied, looked, ended;     ///< Since `arrived`: a free picture was there, it was drawn, it was compared with the last one, and the wait was over. The first three 0 if nothing was drawn
        uint32_t written;               ///< Pixels written into the picture; 0 also if it was copied whole
        uint32_t news;                  ///< 0: all as in the picture given last; else the first row that is not, counted from 1; the pointer does not count. kNotDrawn: the same surface as before, unchanged
                                        ///< With one picture only, 1 for a row that nobody knows, and for each copy of the whole picture
        uint32_t who;                   ///< Bits 0 to 7 the thread, 8 to 15 the surface, both only numbered as they come, from 1 on, and 0 for one too many; bit 16 if a swap without news
                                        ///< may go at once, 17 if the pointer is another one or elsewhere, 18 see begin(), 19 if the picture was shown straight; bits 24 to 31 what the swap changes
        uint32_t row, rowThen;          ///< Where the port was in its picture at `taken` and at `copied`: up to its height, and there in the blank. The second one says how fast it goes
        uint32_t theirs;                ///< Since `arrived`, signed: when WindowServer began to make this picture; kNoTime if it does not say. Since version 3
        uint32_t taken;                 ///< Since `arrived`: when the driver took it, which may be a refresh later and by another thread. Until then nothing was done for it. Since version 4
        uint32_t wanted, told;          ///< Since `arrived`, signed: the time for which WindowServer wants the picture, and the one that it is told; kNoTime if none
    };
    struct Header {
        uint32_t version, bytes, records, count;    ///< count: all swaps so far. The newest record is count - 1, modulo `records`
    };
    static constexpr size_t kBytes = sizeof(Header) + kRecords * sizeof(Record);

    /// `memory`: kBytes that stay as long as this is used, of 4 bytes' alignment. They are the property's, and whoever reads it meanwhile may see the newest record half done
    /// With bcm2712-display-pace=2 three seconds of one way and three of the other, in turn, so that one recording has both
    static constexpr uint64_t kTurn = 3'000'000;
    void use(void *memory, bool isInTurn = false)
    {
        _isInTurn = isInTurn;
        _header = static_cast<Header *>(memory);
        _records = reinterpret_cast<Record *>(_header + 1);
        memset(memory, 0, kBytes);
        *_header = { kVersion, sizeof(Record), kRecords, 0 };
    }

    /// Whether use() has been called. Nothing else may be called before
    bool isUsed() const { return _header != nullptr; }

    /// If the one before has not ended yet, both go to the port in the same refresh, and end() ends both: bit 18 of `who`
    /// `now`: when it came, and `taken` is now
    void begin(uint64_t now, const void *thread, uint32_t updates, uint32_t row, uint64_t taken)
    {
        const bool isJoined = _isOpen && _openCount < kMostOpen;
        if (isJoined) {
            _open[_openCount++] = { _record, _began };
        }
        _began = now;
        _record = { static_cast<uint32_t>(now), 0, 0, 0, 0, 0, kNotDrawn, numberOf(thread, _threads) | updates << 24, row, kNoRow, kNoTime, static_cast<uint32_t>(taken - now), kNoTime, kNoTime };
        _isSwift = _isInTurn && now / kTurn % 2 == 1;
        _record.who |= (_isSwift ? 1u << 16 : 0) | (isJoined ? 1u << 18 : 0);
        _isOpen = true;
    }
    /// The pointer that the swap brings, or null; `seed`: of what is in it. It is on the screen, but not in what is compared, so it is news of its own
    void pointer(const void *surface, uint32_t seed, int x, int y)
    {
        const bool isNew = surface != _pointer || (surface != nullptr && (seed != _pointerSeed || x != _pointerX || y != _pointerY));
        _record.who |= isNew ? 1u << 17 : 0;
        _pointer = surface;
        _pointerSeed = seed;
        _pointerX = x;
        _pointerY = y;
    }
    /// The screen has none any more: the same one again is new
    void forgetPointer() { _pointer = nullptr; }
    /// Microseconds from now on, or before; what does not fit is far away in any case
    void wanted(int64_t fromNow, uint64_t now) { _record.wanted = fits(fromNow + static_cast<int64_t>(since(now))); }
    void theirs(int64_t fromNow, uint64_t now) { _record.theirs = fits(fromNow + static_cast<int64_t>(since(now))); }
    void told(uint64_t now, int64_t fromNow)
    {
        _record.told = fits(fromNow + static_cast<int64_t>(since(now)));
        for (uint32_t i = 0; i < _openCount; i++) {
            _open[i].record.told = fits(fromNow + static_cast<int64_t>(now - _open[i].began));
        }
    }
    void surface(const void *surface) { _record.who |= numberOf(surface, _surfaces) << 8; }
    /// Shown from where it lies: nothing is copied, and nobody has looked for what is new
    void straight(uint64_t now, uint32_t row)
    {
        _record.who |= 1u << 19;
        _record.rowThen = row;
        _record.turned = _record.copied = _record.looked = since(now);
        _record.news = 1;
    }
    void turned(uint64_t now) { _record.turned = since(now); }
    void copied(uint64_t now, uint64_t pixels, uint32_t row)
    {
        _record.rowThen = row;
        _record.copied = since(now);
        _record.written = static_cast<uint32_t>(pixels);
    }
    void looked(uint64_t now, uint32_t news)
    {
        _record.looked = since(now);
        _record.news = news;
    }
    /// All of them, but for the last `keeps`, which went into the refresh after
    void end(uint64_t now, uint32_t keeps = 0)
    {
        const uint32_t ends = _openCount + 1 > keeps ? _openCount + 1 - keeps : 0;
        for (uint32_t i = 0; i < _openCount && i < ends; i++) {
            _open[i].record.ended = static_cast<uint32_t>(now - _open[i].began);
            _records[_header->count % kRecords] = _open[i].record;
            _header->count++;
        }
        if (keeps != 0) {
            _openCount = _openCount > ends ? _openCount - ends : 0;
            for (uint32_t i = 0; i < _openCount; i++) {
                _open[i] = _open[i + ends];
            }
            Record &first = _openCount != 0 ? _open[0].record : _record;
            first.who &= ~(1u << 18);
            return;
        }
        _openCount = 0;
        _record.ended = since(now);
        _records[_header->count % kRecords] = _record;
        _header->count++;
        _isOpen = false;
    }
    /// Whether this swap need not wait for the next picture: it brought nothing new, so the port goes on showing what it shows, and WindowServer can send the next one at once. Never two in a row: one that sends
    /// nothing new for ever would take a whole core
    bool goesAtOnce()
    {
        const bool may = _isSwift && (_record.news == 0 || _record.news == kNotDrawn) && (_record.who >> 17 & 1) == 0 && !_wentAtOnce;
        _wentAtOnce = may;
        return may;
    }
    /// Between begin() and end(): something may be drawn without a swap, too
    bool isOpen() const { return _isOpen; }

private:
    Header *_header = nullptr;
    Record *_records = nullptr;
    Record _record = {};
    uint64_t _began = 0;
    static constexpr uint32_t kMostOpen = 7;
    struct Open { Record record; uint64_t began; } _open[kMostOpen] = {};      ///< Before _record, in the same refresh
    uint32_t _openCount = 0;
    const void *_pointer = nullptr;                                     ///< Like those below only compared
    uint32_t _pointerSeed = 0;
    int _pointerX = 0, _pointerY = 0;
    const void *_threads[kKnown] = {}, *_surfaces[kKnown] = {};         ///< Only compared, never read through; and never shown, as they are the kernel's addresses
    bool _isOpen = false, _isInTurn = false, _isSwift = false, _wentAtOnce = false;

    static uint32_t fits(int64_t time) { return static_cast<uint32_t>(static_cast<int32_t>(time > 0x7fffffff ? 0x7fffffff : time < -0x7fffffff ? -0x7fffffff : time)); }
    uint32_t since(uint64_t now) const { return static_cast<uint32_t>(now - _began); }
    static uint32_t numberOf(const void *what, const void *(&known)[kKnown])
    {
        for (uint32_t i = 0; what != nullptr && i < kKnown; i++) {
            if (known[i] == nullptr) {
                known[i] = what;
            }
            if (known[i] == what) {
                return i + 1;
            }
        }
        return 0;
    }
};
static_assert(sizeof(SwapPace::Record) == 56 && sizeof(SwapPace::Header) == 16);

} // namespace Display

#endif /* SwapPace_hpp */
