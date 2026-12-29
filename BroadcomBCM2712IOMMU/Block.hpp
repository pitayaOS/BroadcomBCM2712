//
//  Block.hpp
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  One IOMMU block of the BCM2712, driven as Linux was recorded to drive the decoder's: the accesses when it starts, and what it is told
//  after mappings have changed. Every access here was seen in recordings of Linux on a Raspberry Pi 5; nothing comes from another driver's
//  source. What it offers is small: a device address for these pages, and to take it back.
//
//  No IOKit, no lock and no clock: the kext gives a Machine that is the hardware, a test one that is an invented block. One call at a time
//  for ALL blocks of the chip, as three of them share the cache unit: the caller sees to that with one lock.
//
//  Not in this file: the numbers of the table in memory (Layout, see DecoderLayout.hpp), without which a Block does not start, and the
//  values that Linux writes when it starts (kStart, see RecordedValues.hpp).
//
//  "The highest 256 MiB" below: one byte of a value that the start writes to +0x14 is bits 28 to 35 of the device addresses that Linux hands
//  out first. The addresses here end where those end.
//
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace BroadcomBCM2712IOMMU {

constexpr uint32_t kPage = 4096;                        // what the block translates in: every address and length of every recorded mapping is a multiple of it
constexpr uint32_t kPages = 3u << 16;                   // the 768 MiB of device addresses that Linux was seen to use, in the largest film of the recordings
constexpr uint32_t kBelow = kPages - (1u << 16);        // so many of them lie below the highest 256 MiB; Linux touched no other register for them
constexpr uint32_t kUnit = 4;                           // pages in what the block is told of at once: 16 KiB, after mapping and after unmapping
constexpr uint32_t kUnits = kPages / kUnit;
constexpr uint32_t kPatience = 64;                      // reads of a register that does not answer as recorded, before the block counts as stuck. Our own
                                                        // number: in the recordings the first read was always right

/// The block's own registers (the decoder's: 0x10_0000_5100), and the cache unit that it shares with two more blocks (0x10_0000_5b00)
enum class Where : uint32_t { block, cache };

/// What a Block needs of where it runs
class Machine {
public:
    virtual void write(Where where, uint32_t place, uint32_t value) = 0;
    virtual uint32_t read(Where where, uint32_t place) = 0;
    virtual void stored(uint64_t first, uint64_t bytes) = 0;    // these bytes of the table must be in memory, where the block reads them, before the next access
    virtual void loaded(uint64_t first, uint64_t bytes) = 0;    // a device may have written these bytes: what is read next has to come from memory
protected:
    ~Machine() = default;
};

/// Several pages as one: what the entries of such a piece carry besides Layout::set
struct Piece { uint32_t pages = 0; uint64_t set = 0; };    // pages: 0 for none
constexpr uint32_t kPieces = 3;

/// How the table lies in memory. One entry of 4 or 8 bytes for each page of the device addresses that the block serves, and before them, in a
/// table of two levels, the upper level. All of it is one piece of memory that the Block gets at the start:
///
///     the upper level, for every device address of `cover` bits
///     the lower pages, one behind the other, for the addresses that the Block hands out
///     with `caught`: one more lower page, and the page behind all free addresses
///
/// `caught`, our own decision: whether the block stops an access to an address that maps nothing is not known. So no address of `cover` bits
/// maps nothing. Every one that is not handed out leads to one page of ours; for those outside of the addresses that the Block hands out this
/// goes through the one more lower page. A device that goes astray at such an address writes there and not into somebody's memory, and it is
/// seen, as the page holds a pattern (Block::strays()). And above each mapping one 16 KiB stays free, so that a device which runs over a
/// mapping's end is seen, too, before it comes to the next.
/// Not seen: what it reads; a word that it writes just as it was; what it writes into another mapping, or behind its own end in the same page.
/// Not known: whether the block uses the table for addresses far from those in the recordings, and what it does with addresses of more than
/// `cover` bits.
///
/// One page of the upper level is left empty, as Linux leaves it for all we know: the one that the start names besides the table's place
/// (startNames()). What it is for is not known. The addresses that it would stand for lead to nothing; and whether anybody writes there is
/// looked at, too (Block::touched()).
///
/// Also our own decisions: that the lower pages lie in a row (an upper entry can name any page), and that all upper entries are written before
/// the block is started and never changed. So no mapping ever needs memory, and the block never has to learn of an upper entry.
struct Layout {
    uint32_t bytes = 0;                                 // of an entry: 4 or 8
    uint32_t shift = 0;                                 // where in an entry the physical page's number begins
    uint32_t bits = 0;                                  // how wide that number is
    uint64_t set = 0;                                   // the other bits of an entry that maps
    uint64_t nothing = 0;                               // an entry that maps nothing. A page whose entry would look like it cannot be mapped
    uint32_t unit = 0;                                  // the table's place is told in units of 1 << unit bytes: 12 or 14
    // Two levels, if `cover` is not 0. An upper entry has the lower page's number where a lower entry has its page's, and 0 names no lower page
    uint32_t cover = 0;                                 // the upper level has an entry for every device address of so many bits, counted from address 0
    uint32_t split = 0;                                 // from which bit of a device address on the upper level counts
    uint64_t upper = 0;                                 // the other bits of an upper entry
    Piece pieces[kPieces];                              // the largest first
    bool caught = false;                                // every free address leads to a page of ours. `nothing` is that page's entry then, from at() on
    // Do the numbers fit together? The two conditions about whole(): an entry of 4 bytes is written and read back as 32 bits, so a `set` or a
    // `nothing` with a bit above them could never be found in the table again, and the Block would count wrongly from its first page on
    bool known() const {
        return (bytes == 4 || bytes == 8) && bits >= 1 && bits <= bytes * 8 && shift <= bytes * 8 - bits && (unit == 12 || unit == 14) && (set & mask()) == 0
            && (set & ~whole()) == 0 && (nothing & ~whole()) == 0 && (cover != 0 || !caught) && levels() && sizes();
    }
    // The device addresses of the block are taken to have 36 bits, as the byte that the start writes is bits 28 to 35 of them. An upper level
    // that covers fewer would let the block read behind it. A lower page is one page. The addresses that are handed out begin at a lower
    // page's first entry, as `split` is not above 28
    bool levels() const {
        return cover == 0 || (cover >= 36 && cover <= 40 && split > 12 && split <= 28 && (uint64_t(bytes) << (split - 12)) == kPage && (upper & mask()) == 0
                              && (upper & ~whole()) == 0);
    }
    // A piece's bits are none of the others, and none that the entry for nothing has: so no page becomes "nothing" by the piece that it lies in
    bool sizes() const {
        uint32_t last = kPages;
        for (const Piece &piece : pieces) {
            if (piece.pages == 0) continue;
            if (piece.pages < 2 || piece.pages >= last || (piece.pages & (piece.pages - 1)) != 0) return false;
            if ((piece.set & (mask() | set | nothing | ~whole())) != 0) return false;
            last = piece.pages;
        }
        return true;
    }
    uint64_t mask() const { return ((bits < 64 ? 1ull << bits : 0) - 1) << shift; }
    uint64_t whole() const { return bytes == 4 ? 0xffffffffull : ~0ull; }      // the bits that an entry has
    uint64_t above() const { return cover ? uint64_t(bytes) << (cover - split) : 0; }                  // bytes of the upper level
    uint64_t spare() const { return above() + uint64_t(kPages) * bytes; }                              // with `caught`: the lower page for all addresses that the Block does not hand out
    uint64_t sink() const { return spare() + kPage; }                                                  // and the page behind all free addresses
    uint64_t length() const { return spare() + (caught ? 4 * kPage : 0); }                              // whole 16 KiB, as the kernel gives them: the last two pages are not used
    uint32_t gap() const { return caught ? 1 : 0; }                                                    // 16 KiB above each mapping that nobody gets
    /// The same for a table that lies there: with `caught`, the entry of a free address is that of the page behind it
    Layout at(uint64_t physical) const {
        Layout layout = *this;
        if (caught) layout.nothing = ((physical + sink()) >> 12) << shift | set;
        return layout;
    }
    uint64_t spot(uint32_t page) const { return above() + uint64_t(page) * bytes; }                    // where the entry of a page that the Block hands out lies
};

/// One access of Linux's start. `write`: 1 written, 0 read, and `value` is what was read. `cache`: 1 for the cache unit, 0 for the block.
/// `table`: 1 if the number that says where the table is has to be added to `value`
struct Step { uint8_t write; uint8_t cache; uint16_t place; uint32_t value; uint32_t table; };
extern const Step kStart[];                             // RecordedValues.hpp
extern const size_t kStartSteps;

/// Where in the table the page lies that the start names besides the table's place: a write whose value has the place's number in it and a small
/// number more. UINT64_MAX: none, or none that is whole inside the upper level and apart from the addresses that the Block hands out
inline uint64_t startNames(const Layout &layout) {
    uint64_t base = 0, spot = UINT64_MAX;
    for (size_t k = 0; k < kStartSteps; k++) {
        const Step &one = kStart[k];
        if (one.write && !one.cache && one.place == 0x14) base = (uint64_t(one.value & 0xff) << 28) - uint64_t(kBelow) * kPage;
        if (one.write && one.table && (one.value & 0x7fffffff) != 0) spot = uint64_t(one.value & 0x7fffffff) << layout.unit;
    }
    if (!layout.caught || spot == UINT64_MAX || spot + kPage > layout.above()) return UINT64_MAX;
    const uint64_t from = (base >> layout.split) * layout.bytes, to = from + (uint64_t(kPages) >> (layout.split - 12)) * layout.bytes;
    return spot + kPage <= from || spot >= to ? spot : UINT64_MAX;
}

class Block {
public:
    Block(Machine &machine, const Layout &layout) : fMachine(machine), fLayout(layout) {}

    /// Makes Linux's accesses of the start. `table`: Layout::length() bytes, ours for good from now on, lying at `physical` in one piece.
    /// False: there is no layout, or the block did not answer as it was recorded. Then it is not touched again.
    bool start(uint8_t *table, uint64_t physical);

    /// A device address for `count` pages of 4096 bytes, whose physical pages' numbers at() gives. False: no room, a page that an entry cannot
    /// hold, or a block that is stuck.
    bool map(uint32_t count, uint64_t (*at)(void *context, uint32_t index), void *context, uint64_t &address);

    /// Takes back what one map() gave. False: these are not the address and count of a mapping, and nothing was done; or the block is stuck, and
    /// may still reach these pages: whoever owns them has to keep them for good.
    bool unmap(uint64_t address, uint32_t count);

    bool usable() const { return fStarted && !fStuck; }
    bool stuck() const { return fStuck; }
    uint64_t base() const { return fBase; }             // of the device addresses that are handed out
    uint32_t mapped() const { return fMapped; }         // pages

    /// How many of the 1024 words behind all free addresses are not as they were put there: a device went astray. They are put back. Makes no
    /// access to the block, and works also when it is stuck.
    uint32_t strays();
    /// How many words of the page that the start names (startNames()) are not 0. They are left as they are. No access to the block
    uint32_t touched();

    // The two halves of map() and unmap(), open so that a test can hold them against Linux's accesses: one page into the table or out of it, and
    // what the block is told after a run of them
    bool enter(uint32_t page, uint64_t physical, uint64_t piece = 0);  // piece: Piece::set of the piece that the page lies in
    bool leave(uint32_t page);
    bool tell();

private:
    Machine &fMachine;
    Layout fLayout;                                     // from start() on with the entry of a free address (Layout::at())
    uint8_t *fTable = nullptr;
    uint64_t fBase = 0;
    uint32_t fOn = 0;                                   // what the start wrote last to the block's first register
    uint32_t fMapped = 0;
    bool fStarted = false, fStuck = false, fChanged = false;
    uint64_t fDirty[kUnits / 64] = {};                  // the 16 KiB that the block has not been told of
    uint64_t fTaken[kUnits / 64] = {};                  // the 16 KiB of addresses that are handed out
    uint64_t fFirst[kUnits / 64] = {};                  // of them, each mapping's first

    static bool bit(const uint64_t *bits, uint32_t at) { return bits[at / 64] >> (at % 64) & 1; }
    static void bit(uint64_t *bits, uint32_t at, bool value) { bits[at / 64] = (bits[at / 64] & ~(1ull << (at % 64))) | uint64_t(value) << (at % 64); }
    // An entry is written at once, as the block may read the table at any time
    void put(uint32_t page, uint64_t entry) { store(fLayout.spot(page), entry); }
    void store(uint64_t spot, uint64_t entry) {
        if (fLayout.bytes == 4) *reinterpret_cast<volatile uint32_t *>(fTable + spot) = uint32_t(entry);
        else *reinterpret_cast<volatile uint64_t *>(fTable + spot) = entry;
    }
    uint64_t get(uint32_t page) const {
        const uint8_t *entry = fTable + fLayout.spot(page);
        return fLayout.bytes == 4 ? *reinterpret_cast<const volatile uint32_t *>(entry) : *reinterpret_cast<const volatile uint64_t *>(entry);
    }
    bool answered(Where where, uint32_t place, uint32_t want) {
        for (uint32_t k = 0; k < kPatience; k++) if (fMachine.read(where, place) == want) return true;
        fStuck = true;
        return false;
    }
    /// The pattern of the page behind all free addresses: no two words of it are the same
    static uint32_t word(uint32_t index) { return 0x5ca77e12 ^ index * 0x9e3779b1; }
    volatile uint32_t *caught() const { return reinterpret_cast<volatile uint32_t *>(fTable + fLayout.sink()); }
    bool take(uint32_t units, uint32_t &first);
    void raise(uint64_t physical);
};

/// Writes the upper level. For the addresses that the Block hands out its entries name their lower pages; for all others nothing, or with
/// `caught` the one more lower page
inline void Block::raise(uint64_t physical) {
    if (!fLayout.cover) return;
    uint64_t base = 0;
    for (size_t k = 0; k < kStartSteps; k++) if (kStart[k].write && !kStart[k].cache && kStart[k].place == 0x14) base = (uint64_t(kStart[k].value & 0xff) << 28) - uint64_t(kBelow) * kPage;
    uint64_t outside = 0;
    if (fLayout.caught) {
        outside = ((physical + fLayout.spare()) >> 12) << fLayout.shift | fLayout.upper;
        for (uint64_t spot = fLayout.spare(); spot < fLayout.sink(); spot += fLayout.bytes) store(spot, fLayout.nothing);
        for (uint32_t index = 0; index < kPage / 4; index++) caught()[index] = word(index);
    }
    const uint64_t named = startNames(fLayout);
    for (uint64_t spot = 0; spot < fLayout.above(); spot += fLayout.bytes) store(spot, spot >= named && spot - named < kPage ? 0 : outside);
    const uint32_t many = 1u << (fLayout.split - 12);   // entries of a lower page
    for (uint32_t page = 0; page < kPages; page += many) {
        const uint64_t lower = (physical + fLayout.spot(page)) >> 12;
        store(((base >> fLayout.split) + page / many) * fLayout.bytes, lower << fLayout.shift | fLayout.upper);
    }
}

inline bool Block::start(uint8_t *table, uint64_t physical) {
    if (fStarted || fStuck || !fLayout.known() || !table || (reinterpret_cast<uintptr_t>(table) & 7) != 0) return false;
    if ((physical & ((1ull << fLayout.unit) - 1)) != 0 || physical >> fLayout.unit >= 0x7ffffff0) return false;
    // A lower page is named by its number, and an upper entry has to hold that of the last one
    if (fLayout.cover && fLayout.bits < 52 && (physical + fLayout.length() - 1) >> 12 >> fLayout.bits != 0) return false;
    fTable = table;
    fLayout = fLayout.at(physical);
    for (uint32_t page = 0; page < kPages; page++) put(page, fLayout.nothing);
    raise(physical);
    fMachine.stored(0, fLayout.length());
    uint32_t place = uint32_t(physical >> fLayout.unit);
    // In Linux's order, which has a write between the two reads that say what kind of block this is: a block that reads as recorded at the first
    // and not at the second has had that one write when it is refused. No recording shows another order, so this one is kept
    for (size_t k = 0; k < kStartSteps; k++) {
        const Step &step = kStart[k];
        Where where = step.cache ? Where::cache : Where::block;
        if (step.write) {
            fMachine.write(where, step.place, step.value + (step.table ? place : 0));
            if (!step.cache && step.place == 0x14) fBase = (uint64_t(step.value & 0xff) << 28) - uint64_t(kBelow) * kPage;      // the low byte is bits 28 to 35 of the highest 256 MiB
            if (!step.cache && step.place == 0x00) fOn = step.value;
        } else if (step.cache) {
            if (!answered(where, step.place, step.value)) return false;
        } else if (fMachine.read(where, step.place) != step.value) {
            fStuck = true;                              // not the block that was recorded, or not in the state in which Linux found it
            return false;
        }
    }
    fStarted = true;
    return true;
}

inline bool Block::enter(uint32_t page, uint64_t physical, uint64_t piece) {
    if (!usable() || page >= kPages || (fLayout.bits < 64 && physical >> fLayout.bits != 0)) return false;
    uint64_t entry = physical << fLayout.shift | fLayout.set | piece;
    if (entry == fLayout.nothing) return false;
    if (get(page) == fLayout.nothing) fMapped++;
    put(page, entry);
    bit(fDirty, page / kUnit, true);
    fChanged = true;
    return true;
}

inline bool Block::leave(uint32_t page) {
    if (!usable() || page >= kPages) return false;
    if (get(page) != fLayout.nothing) fMapped--;
    put(page, fLayout.nothing);
    bit(fDirty, page / kUnit, true);
    fChanged = true;
    return true;
}

inline uint32_t Block::strays() {
    if (!fLayout.caught || !fTable) return 0;
    fMachine.loaded(fLayout.sink(), kPage);
    uint32_t count = 0;
    for (uint32_t index = 0; index < kPage / 4; index++) {
        if (caught()[index] == word(index)) continue;
        caught()[index] = word(index);
        count++;
    }
    if (count) fMachine.stored(fLayout.sink(), kPage);
    return count;
}

inline uint32_t Block::touched() {
    const uint64_t named = fTable ? startNames(fLayout) : UINT64_MAX;
    if (named == UINT64_MAX) return 0;
    fMachine.loaded(named, kPage);
    uint32_t count = 0;
    for (uint32_t index = 0; index < kPage / 4; index++) count += reinterpret_cast<volatile uint32_t *>(fTable + named)[index] != 0;
    return count;
}

/// What Linux was seen to do after each run of changes: the cache unit, then each 16 KiB that changed, rising; or all at once if nothing is
/// mapped any more
inline bool Block::tell() {
    if (!usable()) return false;
    if (!fChanged) return true;
    uint32_t low = kUnits, high = 0;
    for (uint32_t word = 0; word < kUnits / 64; word++) {
        if (!fDirty[word]) continue;
        if (low == kUnits) low = word * 64 + uint32_t(__builtin_ctzll(fDirty[word]));
        high = word * 64 + 63 - uint32_t(__builtin_clzll(fDirty[word]));
    }
    fMachine.stored(fLayout.spot(low * kUnit), uint64_t(high - low + 1) * kUnit * fLayout.bytes);
    fMachine.write(Where::cache, 0x0, 3);
    if (!answered(Where::cache, 0x0, 0x80000001)) return false;
    if (fMapped == 0) {
        fMachine.write(Where::block, 0x00, fOn | 4);
        if (!answered(Where::block, 0x00, fOn)) return false;
        for (uint64_t &word : fDirty) word = 0;
    } else {
        for (uint32_t word = 0; word < kUnits / 64; word++) {
            while (fDirty[word]) {
                uint32_t unit = word * 64 + uint32_t(__builtin_ctzll(fDirty[word]));
                uint32_t number = uint32_t(fBase >> 12) + unit * kUnit;
                fMachine.write(Where::block, 0x18, 0x40000000 | number);
                if (!answered(Where::block, 0x18, number)) return false;
                fDirty[word] &= fDirty[word] - 1;
            }
        }
    }
    fChanged = false;
    return true;
}

/// From the top, as Linux was seen to hand them out: the highest stretch that is free
inline bool Block::take(uint32_t units, uint32_t &first) {
    uint32_t run = 0;
    for (uint32_t unit = kUnits; unit-- > 0;) {
        run = bit(fTaken, unit) ? 0 : run + 1;
        if (run == units) {
            for (uint32_t k = 0; k < units; k++) bit(fTaken, unit + k, true);
            first = unit;
            return true;
        }
    }
    return false;
}

inline bool Block::map(uint32_t count, uint64_t (*at)(void *context, uint32_t index), void *context, uint64_t &address) {
    if (!usable() || count == 0 || count > kPages || !at) return false;
    uint32_t units = (count + kUnit - 1) / kUnit, first = 0;
    for (uint32_t index = 0; index < count; index++) {
        uint64_t physical = at(context, index);
        if ((fLayout.bits < 64 && physical >> fLayout.bits != 0) || (physical << fLayout.shift | fLayout.set) == fLayout.nothing) return false;
    }
    if (!take(units + fLayout.gap(), first)) return false;             // the gap is above, where a device that runs over the end comes to
    bit(fFirst, first, true);
    // Each page with the largest piece that it lies in, if the layout has pieces (the decoder's has none): whole inside this one mapping, in a
    // row in physical memory, and aligned at both ends. Wherever a larger piece could begin a smaller one could, too, so the loop goes from the
    // smallest to the largest and keeps the last that fits. No piece goes across two mappings: that is our own decision
    const uint32_t from = first * kUnit;
    for (uint32_t index = 0, row = 0; index < count;) { // row: up to where the physical pages lie in a row
        const uint64_t physical = at(context, index);
        for (row = row > index ? row : index + 1; row < count && at(context, row) == physical + (row - index);) row++;
        Piece one;
        for (uint32_t k = kPieces; k-- > 0;) {
            const Piece &piece = fLayout.pieces[k];
            if (piece.pages && (from + index) % piece.pages == 0 && physical % piece.pages == 0 && row - index >= piece.pages) one = piece;
        }
        const uint32_t end = index + (one.pages ? one.pages : 1);
        for (; index < end; index++) enter(from + index, at(context, index), one.set);
    }
    if (!tell()) return false;
    address = fBase + uint64_t(first) * kUnit * kPage;
    return true;
}

inline bool Block::unmap(uint64_t address, uint32_t count) {
    if (!usable() || count == 0 || count > kPages || address < fBase || (address - fBase) % (uint64_t(kUnit) * kPage) != 0) return false;
    uint64_t first = (address - fBase) / (uint64_t(kUnit) * kPage);
    const uint32_t units = (count + kUnit - 1) / kUnit + fLayout.gap();
    if (first >= kUnits || units > kUnits - first) return false;
    // One whole mapping with its gap, no more and no less: it begins here, the next one or free addresses follow it, and just `count` of its
    // pages are in the table
    for (uint32_t k = 0; k < units; k++) if (!bit(fTaken, uint32_t(first) + k) || bit(fFirst, uint32_t(first) + k) != (k == 0)) return false;
    if (first + units < kUnits && bit(fTaken, uint32_t(first) + units) && !bit(fFirst, uint32_t(first) + units)) return false;
    for (uint32_t index = 0; index < units * kUnit; index++) if ((get(uint32_t(first) * kUnit + index) != fLayout.nothing) != (index < count)) return false;
    for (uint32_t index = 0; index < count; index++) leave(uint32_t(first) * kUnit + index);
    if (!tell()) return false;                          // the addresses stay taken: nobody gets them again
    for (uint32_t k = 0; k < units; k++) bit(fTaken, uint32_t(first) + k, false);
    bit(fFirst, uint32_t(first), false);
    return true;
}

}
