//
//  InventedBlock.hpp
//  IOMMUTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  An IOMMU block that behaves as the recordings show, and is as hard on its driver as a real one could be.
//
//  It takes only the accesses that were recorded, in a recorded order, and says the first that is another one (fault()). And it knows of the table
//  only what it was told: an entry counts from the moment its 16 KiB were written to +0x18, or all were told at once, and only as the bytes that were
//  in memory then (Machine::stored()). So a driver that changes the table and forgets either hands out an address that leads to the old page, or to
//  none: reach() shows it.
//
//  What no recording shows is invented here:
//    - the block keeps every entry for good until it is told
//    - it does not answer, or it answers late. No recorded read ever had to be made twice
//    - somebody writes into the page of the table that the start names besides the table's place (touch())
//
//  The values of the start come from the driver's own file (RecordedValues.hpp), so this block does not notice a wrong one there. The registers and
//  the answers after the start are written out here; keep it so.
//
#pragma once
#include <cstdio>
#include <string>
#include <vector>
#include "../../BroadcomBCM2712IOMMU/Block.hpp"

namespace BroadcomBCM2712IOMMU {

class InventedBlock final : public Machine {
public:
    /// table: the memory that the driver writes its table to; physical: where the block is to believe that it lies
    InventedBlock(const Layout &layout, uint8_t *table, uint64_t physical)
        : fLayout(layout.at(physical)), fTable(table), fPhysical(physical), fMemory(layout.length(), 0xa5), fKnown(kPages, 0) {
        fMapping = mapping(0, kPages);
    }

    void write(Where where, uint32_t place, uint32_t value) override { access(true, where, place, value); }
    uint32_t read(Where where, uint32_t place) override { return access(false, where, place, 0); }

    void stored(uint64_t first, uint64_t bytes) override {
        fAccess = nullptr;
        if (first > fLayout.length() || bytes > fLayout.length() - first) {
            fail("stored() names bytes outside of the table");
            return;
        }
        if (bytes == 0) return;
        if (fLayout.caught && first >= fLayout.sink()) {    // the page behind all free addresses is no part of the table that the block knows
            for (uint64_t k = first; k < first + bytes; k++) fMemory[k] = fTable[k];
            return;
        }
        if (fOn && first + bytes > fLayout.spare()) {
            fail("the lower page for the addresses outside is changed while the block is on");
            return;
        }
        if (fOn && first < fLayout.above()) {
            fail("the upper level is changed while the block is on, and nothing tells the block");
            return;
        }
        // How many entries in memory map something is counted as they change: the block is asked it at every 16 KiB that it is told of
        uint32_t from = 0, to = kPages;
        if (first >= fLayout.above()) {
            from = uint32_t((first - fLayout.above()) / fLayout.bytes);
            to = uint32_t((first + bytes - 1 - fLayout.above()) / fLayout.bytes) + 1;
        }
        fMapping -= mapping(from, to);
        for (uint64_t k = first; k < first + bytes; k++) fMemory[k] = fTable[k];
        fMapping += mapping(from, to);
    }

    /// A device has written: the driver sees it only from here on
    void loaded(uint64_t first, uint64_t bytes) override {
        const uint64_t named = startNames(fLayout);
        const bool sink = first >= fLayout.sink() && first + bytes <= fLayout.length();
        const bool left = named != UINT64_MAX && first >= named && first + bytes <= named + kPage;
        fAccess = nullptr;
        if (!fLayout.caught || (!sink && !left)) {
            fail("loaded() names bytes that no device writes");
            return;
        }
        for (uint64_t k = first; k < first + bytes; k++) fTable[k] = fMemory[k];
    }

    /// The number of the page that the table leads this device address to, by the walk that the block has to make, for every address of `cover` bits;
    /// UINT64_MAX: to none. As the table is in memory now, not as the block took notice of it
    uint64_t led(uint64_t address) const {
        if (!fLayout.cover || address >> fLayout.cover != 0) return UINT64_MAX;
        const uint64_t upper = raw(fMemory.data(), (address >> fLayout.split) * fLayout.bytes);
        if ((upper & ~fLayout.mask()) != fLayout.upper) return UINT64_MAX;
        const uint64_t physical = number(upper) << 12;
        if (physical < fPhysical + fLayout.above() || physical + kPage > fPhysical + fLayout.length()) return UINT64_MAX;
        const uint64_t entry = raw(fMemory.data(), physical - fPhysical + ((address >> 12) % many()) * fLayout.bytes);
        return !fLayout.caught && entry == fLayout.nothing ? UINT64_MAX : number(entry);
    }
    /// What a device behind the block gets at this device address: false if nothing, or if the block is not on
    bool reach(uint64_t address, uint64_t &physical) const {
        if (!fOn || address < fBase || address - fBase >= uint64_t(kPages) * kPage) return false;
        const uint64_t entry = fKnown[(address - fBase) / kPage];
        if (entry == fLayout.nothing) return false;
        physical = number(entry);
        return true;
    }

    /// A device that has gone astray writes a word at this address. False: the address is somebody's, or leads to none
    bool stray(uint64_t address, uint32_t value) {
        if (!fOn || !fLayout.caught || led(address) != (fPhysical + fLayout.sink()) >> 12) return false;
        for (uint32_t k = 0; k < 4; k++) fMemory[fLayout.sink() + (address & 0xffc) + k] = uint8_t(value >> (8 * k));
        return true;
    }
    /// Somebody writes into the page that the start names besides the table's place. False: the layout has no such page
    bool touch(uint32_t value) {
        const uint64_t named = startNames(fLayout);
        if (!fOn || named == UINT64_MAX) return false;
        for (uint32_t k = 0; k < 4; k++) fMemory[named + 0x20 + k] = uint8_t(value >> (8 * k));
        return true;
    }

    /// Is every entry that the block knows one that maps, with all its other bits as the layout has them, or the one for nothing? Does each page that
    /// says it lies in a piece really do so? And is the upper level right?
    bool sound() const {
        for (uint32_t page = 0; page < kPages; page++) {
            if (fKnown[page] == fLayout.nothing) continue;
            const uint64_t beside = fKnown[page] & ~fLayout.mask();
            if (beside == fLayout.set) continue;
            const Piece *piece = nullptr;
            for (const Piece &one : fLayout.pieces) if (one.pages && beside == (fLayout.set | one.set)) piece = &one;
            if (!piece) return false;
            const uint32_t begin = page - page % piece->pages;
            const uint64_t physical = number(fKnown[begin]);
            if (physical % piece->pages != 0 || number(fKnown[page]) != physical + (page - begin) || (fKnown[begin] & ~fLayout.mask()) != beside)
                return false;
            for (uint32_t k = 1; page == begin && k < piece->pages; k++) if ((fKnown[begin + k] & ~fLayout.mask()) != beside) return false;
        }
        return !fLayout.cover || upperSound();
    }
    /// The entry of a page as the block took notice of it
    uint64_t knownAt(uint32_t page) const { return page < kPages ? fKnown[page] : 0; }
    /// Does the block know the table as the driver has it now?
    bool current() const {
        for (uint32_t page = 0; page < kPages; page++) if (fKnown[page] != entry(fTable, page)) return false;
        return true;
    }

    /// The first access that no recording has, in words; empty: none
    const std::string &fault() const { return fFault; }
    uint64_t accesses() const { return fAccesses; }
    bool on() const { return fOn; }
    /// 'r' or 'w' for each access
    const std::string &log() const { return fLog; }

    // For the tests of trouble
    uint64_t silentFrom = UINT64_MAX;                   // from this access on every read gives 0
    uint64_t lateFrom = 0;                              // from this access on, the read that the block awaits gives 0 for `late` times, and is awaited still;
    uint32_t late = 0;                                  // then it is answered as recorded
    uint32_t version = 0;                               // if not 0: what the read of +0x38 gives, in place of the recorded value

private:
    enum class State { fresh, idle, asked, told, unit, all, dead };
    const Layout fLayout;
    uint8_t *const fTable;
    const uint64_t fPhysical;
    std::vector<uint8_t> fMemory;                       // the table as the block can read it
    std::vector<uint64_t> fKnown;                       // each page's entry as the block took notice of it
    State fState = State::fresh;
    size_t fStep = 0;                                   // of the start
    uint32_t fPlace = 0, fUnits = 0, fLast = 0, fOnValue = 0;
    uint64_t fBase = 0, fAccesses = 0;
    uint32_t fMapping = 0;                              // entries in memory that map something
    bool fOn = false;
    std::string fFault, fLog;
    const char *fAccess = nullptr;                      // the access that is being made, for fail(): "a write to" or "a read of"
    Where fWhere = Where::block;
    uint32_t fAt = 0;

    uint64_t raw(const uint8_t *table, uint64_t spot) const {
        uint64_t value = 0;
        for (uint32_t k = 0; k < fLayout.bytes; k++) value |= uint64_t(table[spot + k]) << (8 * k);
        return value;
    }
    uint64_t number(uint64_t entry) const { return (entry & fLayout.mask()) >> fLayout.shift; }
    uint32_t many() const { return 1u << (fLayout.split - 12); }                // entries of a lower page
    uint32_t lowers() const { return kPages / many(); }                         // lower pages for the block's own addresses

    /// Where in the table the lower page lies that this one of the block's own upper entries names. False: it names none, or one outside of the table
    bool lower(const uint8_t *table, uint32_t index, uint64_t &spot) const {
        const uint64_t upper = raw(table, ((startBase() >> fLayout.split) + index) * fLayout.bytes);
        if ((upper & ~fLayout.mask()) != fLayout.upper) return false;
        const uint64_t physical = number(upper) << 12;
        if (physical < fPhysical + fLayout.above() || physical + kPage > fPhysical + fLayout.spare()) return false;
        spot = physical - fPhysical;
        return true;
    }
    /// The first of the block's own addresses: the start names their highest 256 MiB, in the low byte of what is written to +0x14
    static uint64_t startBase() {
        for (size_t k = 0; k < kStartSteps; k++)
            if (kStart[k].write && !kStart[k].cache && kStart[k].place == 0x14)
                return (uint64_t(kStart[k].value & 0xff) << 28) - uint64_t(kBelow) * kPage;
        return 0;
    }
    /// The entry of one of the block's own pages, found as the block has to find it: through the upper level, if there is one
    uint64_t entry(const uint8_t *table, uint32_t page) const {
        if (!fLayout.cover) return raw(table, uint64_t(page) * fLayout.bytes);
        uint64_t spot = 0;
        return lower(table, page / many(), spot) ? raw(table, spot + uint64_t(page % many()) * fLayout.bytes) : fLayout.nothing;
    }
    uint32_t mapping(uint32_t from, uint32_t to) const {
        uint32_t count = 0;
        for (uint32_t page = from; page < to; page++) count += entry(fMemory.data(), page) != fLayout.nothing;
        return count;
    }

    /// Does every upper entry of the block's own addresses name a lower page of the table that no other one names? Outside of them each is 0; or with
    /// `caught` each names the one more lower page, whose every entry is that of the page behind all free addresses, but for the page that the start
    /// names, which is 0
    bool upperSound() const {
        const uint64_t left = startNames(fLayout), outside = ((fPhysical + fLayout.spare()) >> 12) << fLayout.shift | fLayout.upper;
        uint32_t named = 0;
        for (uint64_t index = 0; index < fLayout.above() / fLayout.bytes; index++) {
            const uint64_t upper = raw(fMemory.data(), index * fLayout.bytes), ours = index - (startBase() >> fLayout.split);
            if (ours >= lowers()) {
                const uint64_t place = index * fLayout.bytes;
                const bool empty = !fLayout.caught || (place >= left && place - left < kPage);
                if (upper != (empty ? 0 : outside)) return false;
                continue;
            }
            uint64_t spot = 0;
            if (!lower(fMemory.data(), uint32_t(ours), spot)) return false;
            for (uint32_t other = 0; other < uint32_t(ours); other++) {
                uint64_t there = 0;
                if (lower(fMemory.data(), other, there) && there == spot) return false;
            }
            named++;
        }
        for (uint64_t spot = fLayout.spare(); fLayout.caught && spot < fLayout.sink(); spot += fLayout.bytes)
            if (raw(fMemory.data(), spot) != fLayout.nothing) return false;
        return named == lowers();
    }

    /// what: where the recordings have something else. After it the block answers nothing more
    uint32_t fail(const char *what) {
        if (fFault.empty()) {
            char text[80] = "";
            if (fAccess) snprintf(text, sizeof text, "access %llu, %s %s +0x%x: ",
                                  fAccesses, fAccess, fWhere == Where::cache ? "the cache unit" : "the block", fAt);
            fFault = std::string(text) + what;
        }
        fState = State::dead;
        return 0;
    }

    uint32_t access(bool write, Where where, uint32_t place, uint32_t value) {
        fAccesses++;
        fAccess = write ? "a write to" : "a read of", fWhere = where, fAt = place;
        fLog += write ? 'w' : 'r';
        uint32_t answer = 0;
        if (!write && late > 0 && fAccesses > lateFrom && awaited(where, place)) late--;       // not yet: the block stays where it is
        else answer = answered(write, where, place, value);
        return !write && fAccesses > silentFrom ? 0 : answer;
    }

    /// Is this the read that the block is to answer next?
    bool awaited(Where where, uint32_t place) const {
        const bool cache = where == Where::cache;
        switch (fState) {
        case State::fresh: return !kStart[fStep].write && cache == bool(kStart[fStep].cache) && place == kStart[fStep].place;
        case State::asked: return cache && place == 0x0;
        case State::unit: return !cache && place == 0x18;
        case State::all: return !cache && place == 0x00;
        default: return false;
        }
    }

    uint32_t answered(bool write, Where where, uint32_t place, uint32_t value) {
        const bool cache = where == Where::cache;
        switch (fState) {
        case State::dead:
            return 0;
        case State::fresh: {                            // the start, step by step
            const Step &step = kStart[fStep];
            if (write != bool(step.write) || cache != bool(step.cache) || place != step.place) return fail("not the next access of the start");
            if (write) {
                const uint32_t table = uint32_t(fPhysical >> fLayout.unit);
                if (value != step.value + (step.table ? table : 0))
                    return fail(step.table ? "not the table's place, as the block is to believe it" : "another value than the start's");
                if (!cache && place == 0x00) fOnValue = value;
            }
            const uint32_t answer = !write && place == 0x38 && !cache && version ? version : step.value;
            if (++fStep == kStartSteps) {
                // Invented: on, with the table as it is in memory
                for (uint32_t page = 0; page < kPages; page++) fKnown[page] = entry(fMemory.data(), page);
                fBase = startBase();
                fOn = true;
                fState = State::idle;
            }
            return write ? 0 : answer;
        }
        case State::idle:
        case State::told:
            if (write && cache && place == 0x0 && value == 3 && (fState == State::idle || fUnits > 0)) {
                fState = State::asked;
                return 0;
            }
            if (fState == State::idle) return fail("not a write of 3 to the cache unit");
            if (write && !cache && place == 0x18) {     // one 16 KiB, each once, rising
                const uint32_t page = value & 0x3fffffff, first = uint32_t(fBase >> 12);
                if (value >> 30 != 1) return fail("not bit 30 set and bit 31 clear");
                if (page < first || page - first >= kPages || page % kUnit != 0) return fail("not a 16 KiB of the block's own addresses");
                if (fUnits > 0 && page <= fLast) return fail("not each 16 KiB once, rising");
                // With nothing mapped any more all is told at once, in every recording, and never one 16 KiB
                if (fMapping == 0) return fail("a 16 KiB at +0x18 while nothing is mapped");
                for (uint32_t k = page - first; k < page - first + kUnit; k++) fKnown[k] = entry(fMemory.data(), k);
                fLast = page, fUnits++, fPlace = value, fState = State::unit;
                return 0;
            }
            if (write && !cache && place == 0x00 && value == (fOnValue | 4) && fUnits == 0) {      // all at once
                for (uint32_t page = 0; page < kPages; page++) {
                    fKnown[page] = entry(fMemory.data(), page);
                    if (fKnown[page] != fLayout.nothing) return fail("all at once while something is mapped");
                }
                fState = State::all;
                return 0;
            }
            return fail("not a 16 KiB at +0x18, all at once at +0x0, or the cache unit again");
        case State::asked:
            if (write || !cache || place != 0x0) return fail("not the read of the cache unit");
            fState = State::told, fUnits = 0;
            return 0x80000001;
        case State::unit:
            if (write || cache || place != 0x18) return fail("not the read of +0x18");
            fState = State::told;
            return fPlace & 0x3fffffff;
        case State::all:
            if (write || cache || place != 0x00) return fail("not the read of +0x0");
            fState = State::idle;
            return fOnValue;
        }
        return 0;
    }
};

}
