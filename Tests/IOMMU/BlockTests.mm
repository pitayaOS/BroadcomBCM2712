//
//  BlockTests.mm
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Block.hpp against an invented block (InventedBlock.hpp), through what it offers: map() and unmap(). Each kind of test goes through every
//  layout of InventedLayouts.hpp. The numbers come from a generator with a fixed start, so that every run is the same.
//
//  Whether the driver makes the accesses that Linux makes for the same mappings is not tried here: that needs the recordings.
//

#import <XCTest/XCTest.h>
#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <vector>
#include "../../BroadcomBCM2712IOMMU/DecoderLayout.hpp"
#include "../../BroadcomBCM2712IOMMU/RecordedValues.hpp"
#include "InventedBlock.hpp"
#include "InventedLayouts.hpp"

using namespace BroadcomBCM2712IOMMU;

namespace {

constexpr long kRounds = 2000;                              // of testMappingsAtRandom. More find more, and take longer
constexpr uint64_t kPlace = 0x1234;                         // where the table is said to lie, in the layout's units

using Pages = std::vector<uint64_t>;                        // the numbers of physical pages
uint64_t at(void *context, uint32_t index) { return (*static_cast<Pages *>(context))[index]; }

/// The first thing that is wrong, in words; empty: nothing
struct Wrong {
    std::string first;
    void unless(bool good, const char *what) { if (!good && first.empty()) first = what; }
    void add(const std::string &more) { if (first.empty()) first = more; }
};

/// Page numbers at random, as an entry of this layout can hold them
struct Numbers {
    std::mt19937_64 random{1};
    const Layout layout;
    const uint64_t nothing;                                 // the entry of a free address, as the driver has it from start() on
    const uint64_t largest;

    explicit Numbers(const Layout &l) : layout(l), nothing(l.at(kPlace << l.unit).nothing), largest(l.bits < 64 ? (1ull << l.bits) - 1 : ~0ull) {}
    uint64_t below(uint64_t n) { return n ? random() % n : 0; }

    Pages some(uint32_t count) {
        Pages pages;
        for (uint32_t k = 0; k < count; k++) {
            uint64_t number = below(8) ? below(largest + 1) : largest - below(4);
            if ((number << layout.shift | layout.set) == nothing) number ^= 1;
            pages.push_back(number);
        }
        return pages;
    }
    /// In rows, for a mapping that will begin at the page `first`: rows as they lie well for a piece, or beside it by a little, and that break off
    Pages rows(uint32_t count, uint64_t first, bool well) {
        static const uint64_t kBeside[] = {0, 0, 0, 1, 4, 16, 32, 64, 256, 512, 1024};
        Pages pages;
        while (pages.size() < count) {
            const uint64_t length = well || below(3) ? count : 1 + below(count), place = first + pages.size(), align = 4096;
            uint64_t number = below((largest >> 14) + 1) * align + place % align;       // as well aligned as its device address
            if (!well) number += kBeside[below(std::size(kBeside))];
            for (uint64_t k = 0; k < length && pages.size() < count; k++) pages.push_back(number + k);
        }
        return pages;
    }
};

/// A driver, the invented block behind it, and what was meant to be mapped
struct Bench {
    const Layout layout;
    uint8_t *const table;
    const uint64_t physicalTable;                           // where the table is said to lie
    InventedBlock block;
    Block driver;
    std::map<uint64_t, Pages> live;                         // the mappings, by device address
    uint32_t walked = 0;                                    // each look begins at another page
    long seen[kPieces + 1] = {};                            // pages looked at: in a piece of each size, and in none

    explicit Bench(const Layout &l, uint64_t place = kPlace)
        : layout(l), table(memory(l.length())), physicalTable(place << l.unit), block(l, table, physicalTable), driver(block, l) {}
    ~Bench() { free(table); }
    Bench(const Bench &) = delete;
    Bench &operator=(const Bench &) = delete;

    static uint8_t *memory(size_t bytes) {
        void *piece = nullptr;
        if (posix_memalign(&piece, 16384, bytes) != 0) abort();
        memset(piece, 0x5a, bytes);                         // it is not clean when the driver gets it
        return static_cast<uint8_t *>(piece);
    }
    bool start() { return driver.start(table, physicalTable); }
    /// What was found wrong, and the first access of the driver that no recording has, if there was one
    std::string told(const Wrong &wrong) const {
        return wrong.first.empty() || block.fault().empty() || wrong.first == block.fault() ? wrong.first : wrong.first + "; " + block.fault();
    }
    bool map(Pages &pages, uint64_t &address) { return driver.map(uint32_t(pages.size()), at, &pages, address); }

    /// Which bits each page's entry has to carry for its piece: that of the largest one that it lies in. The rule is told the other way round than in
    /// the driver, from every block of addresses of a size to its pages, the smallest size first
    std::vector<uint64_t> pieces(const std::vector<int64_t> &meant, const std::vector<int> &whose, std::vector<uint32_t> &which) const {
        std::vector<uint64_t> bits(kPages, 0);
        which.assign(kPages, kPieces);
        for (uint32_t k = kPieces; k-- > 0;) {
            const uint32_t size = layout.pieces[k].pages;
            for (uint32_t begin = 0; size && begin < kPages; begin += size) {
                bool whole = meant[begin] != -1 && meant[begin] % size == 0;
                for (uint32_t page = begin + 1; whole && page < begin + size; page++) whole = whose[page] == whose[begin] && meant[page] == meant[page - 1] + 1;
                for (uint32_t page = begin; whole && page < begin + size; page++) bits[page] = layout.pieces[k].set, which[page] = k;
            }
        }
        return bits;
    }

    /// Where the driver has to put the next mapping of so many pages: the highest free stretch, told from the mappings that live. -1: nowhere
    int64_t next(uint32_t count) const {
        const uint32_t gap = layout.caught ? 1 : 0, units = (count + kUnit - 1) / kUnit + gap;      // 16 KiB above each stay free
        uint32_t end = kUnits;
        for (auto it = live.rbegin(); it != live.rend(); ++it) {
            const uint32_t first = uint32_t((it->first - driver.base()) / kPage / kUnit);
            const uint32_t after = first + (uint32_t(it->second.size()) + kUnit - 1) / kUnit + gap;
            if (end - after >= units) break;
            end = first;
        }
        return end >= units ? int64_t(end - units) * kUnit : -1;
    }

    /// Everything that the block lets a device reach, against what was meant. Empty: all is right
    std::string looked() {
        if (!block.fault().empty()) return block.fault();
        if (!block.current()) return "the block does not know the table as it is";
        if (!block.sound())
            return "the table has an entry that neither maps nor is the one for nothing, a piece that is none, or an upper entry that is wrong";
        std::vector<int64_t> meant(kPages, -1);
        std::vector<int> whose(kPages, -1);
        std::vector<uint32_t> which;
        int mapping = 0;
        for (const auto &[address, pages] : live) {
            for (size_t k = 0; k < pages.size(); k++) {
                const uint64_t page = (address - driver.base()) / kPage + k;
                if (address < driver.base() || page >= kPages) return "an address outside of the block's";
                if (meant[page] != -1) return "two mappings share an address";
                meant[page] = int64_t(pages[k]), whose[page] = mapping;
            }
            mapping++;
        }
        const std::vector<uint64_t> bits = pieces(meant, whose, which);
        uint32_t count = 0;
        for (uint32_t page = 0; page < kPages; page++) {
            uint64_t physical = 0;
            const bool reached = block.reach(driver.base() + uint64_t(page) * kPage, physical);
            if (reached != (meant[page] != -1))
                return reached ? "an address that nobody was given reaches a page" : "a page of a mapping is not reached";
            if (!reached) continue;
            if (physical != uint64_t(meant[page])) return "an address reaches another page than was meant";
            if ((block.knownAt(page) & ~layout.mask()) != (layout.set | bits[page]))
                return "a page's entry says another piece than the largest that it lies in";
            seen[which[page]]++;
            count++;
        }
        uint64_t physical = 0;
        if (block.reach(driver.base() - kPage, physical) || block.reach(driver.base() + uint64_t(kPages) * kPage, physical))
            return "an address outside of the block's reaches a page";
        const std::string led = layout.cover ? walkedTo(meant) : "";
        if (!led.empty()) return led;
        if (driver.touched() != 0) return "a word in the page that the start names is said to be there, and nobody wrote it";
        if (driver.strays() != 0) return "a word behind the free addresses is said to have changed, and nobody wrote there";
        return count == driver.mapped() ? "" : "the driver counts other pages than are mapped";
    }

    /// The walk that the block has to make, for addresses inside and outside: to the page that was meant, else to none, or with `caught` to the page
    /// behind all free addresses
    std::string walkedTo(const std::vector<int64_t> &meant) {
        const uint64_t none = layout.caught ? (physicalTable + layout.sink()) >> 12 : UINT64_MAX;
        const uint64_t top = (1ull << layout.cover) - kPage, end = driver.base() + uint64_t(kPages) * kPage;
        for (uint32_t page = walked++ % 61; page < kPages; page += 61)
            if (block.led(driver.base() + uint64_t(page) * kPage) != (meant[page] == -1 ? none : uint64_t(meant[page])))
                return "the table leads an address elsewhere than it was meant";
        // One page of the upper level stays empty: the one that the start names besides the table's place (+0x30: the table's number and 0xe more).
        // So the addresses that it would stand for lead to nothing
        const uint64_t spot = 0xeull << layout.unit, from = spot / layout.bytes << layout.split, to = (spot + kPage) / layout.bytes << layout.split;
        for (uint64_t address = (walked * 4099ull) % 999983 * kPage; address <= top; address += 999983ull * kPage) {
            if (address >= driver.base() && address < end) continue;
            if (block.led(address) != (address >= from && address < to ? UINT64_MAX : none))
                return "the table leads an address outside of the block's elsewhere than to nothing, or to the page for them";
        }
        if (block.led(from) != UINT64_MAX || block.led(to - kPage) != UINT64_MAX || block.led(from - kPage) != none || block.led(to) != none)
            return "the page that the start names is not the one that is left empty";
        for (uint64_t address : {uint64_t(0), driver.base() - kPage, end, top})
            if (block.led(address) != none) return "the table leads an address at the edge elsewhere than to nothing, or to the page for them";
        return "";
    }
};

/// `kRounds` mappings made and taken back. After each call the block took no access that no recording has, and as many as it should; and every 16
/// rounds every page of every mapping is reached through the block and is the page that was meant, no other address reaches anything, and no two
/// mappings share an address
std::string mappings(const Layout &layout) {
    Bench bench(layout);
    Numbers numbers(layout);
    Wrong wrong;
    wrong.unless(bench.start() && bench.block.on(), "the driver does not start");
    wrong.add(bench.looked());
    // What a call may cost, by the recordings: the cache unit asked and read, then a write and a read for each 16 KiB, or for all at once
    uint64_t owed = bench.block.accesses();
    auto units = [](size_t pages) { return (pages + kUnit - 1) / kUnit; };
    auto takeBack = [&](std::map<uint64_t, Pages>::iterator it) {
        wrong.unless(bench.driver.unmap(it->first, uint32_t(it->second.size())), "a mapping could not be taken back");
        owed += 2 + 2 * (bench.live.size() == 1 ? 1 : units(it->second.size()));
        bench.live.erase(it);
    };
    for (long round = 0; round < kRounds && wrong.first.empty(); round++) {
        const bool take = !bench.live.empty() && (numbers.below(100) < (bench.driver.mapped() > kPages / 2 ? 70 : 45) || round % 97 == 96);
        if (take && round % 97 == 96) {                     // now and then all of them, so that nothing is left mapped
            while (!bench.live.empty() && wrong.first.empty()) takeBack(bench.live.begin());
        } else if (take) {
            takeBack(std::next(bench.live.begin(), long(numbers.below(bench.live.size()))));
        } else {
            // One in ten holds at least one piece of the largest size, whatever its address: left to chance alone a short run would have none
            const bool sure = layout.pieces[0].pages && round % 10 == 3;
            const uint32_t count = uint32_t(sure ? 2 * layout.pieces[0].pages + numbers.below(100)
                                            : numbers.below(4) ? 1 + numbers.below(24) : 1 + numbers.below(numbers.below(4) ? 2800 : 9000));
            const int64_t next = bench.next(count);
            Pages pages = sure || numbers.below(4) ? numbers.rows(count, next < 0 ? 0 : uint64_t(next), sure) : numbers.some(count);
            uint64_t address = 0;
            const bool went = bench.map(pages, address);
            wrong.unless(went == (next >= 0) && (!went || address == bench.driver.base() + uint64_t(next) * kPage),
                         "a mapping lies elsewhere than in the highest free stretch");
            if (went) bench.live[address] = pages, owed += 2 + 2 * units(count);
        }
        wrong.add(bench.block.fault());
        wrong.unless(bench.block.accesses() == owed,
                     "a call made other accesses than one for the cache unit and one for each of its 16 KiB, or for all");
        if (wrong.first.empty() && round % 16 == 0) wrong.add(bench.looked());
    }
    wrong.unless(!bench.driver.stuck(), "the driver counts the block as stuck");
    if (wrong.first.empty()) wrong.add(bench.looked());
    for (uint32_t k = 0; k < kPieces; k++)
        wrong.unless(!layout.pieces[k].pages || bench.seen[k], "a size of piece never occurred, so it was not tried");
    return bench.told(wrong);
}

/// What a caller could get wrong: no pages, too many, a page that an entry cannot hold, taking back what is not a mapping, twice, a part, two as one
std::string wrongNumbers(const Layout &layout) {
    Bench bench(layout);
    Numbers numbers(layout);
    Wrong wrong;
    wrong.unless(bench.start(), "the driver does not start");
    Block &driver = bench.driver;
    Pages one = numbers.some(5), two = numbers.some(8), three = numbers.some(4);
    uint64_t a = 0, b = 0, c = 0, x = 0;
    wrong.unless(bench.map(one, a) && bench.map(two, b) && bench.map(three, c), "right numbers are refused");
    bench.live[a] = one, bench.live[b] = two, bench.live[c] = three;
    const uint64_t gap = layout.caught ? 4 * kPage : 0;
    // So two of them can be asked for as one
    wrong.unless(c + 4 * kPage + gap == b && b + 8 * kPage + gap == a, "the three do not lie one behind the other");
    const uint64_t before = bench.block.accesses();
    wrong.unless(!driver.unmap(b, 12) && !driver.unmap(c, 16) && !driver.unmap(c, 12) && !driver.unmap(b, 16) && !driver.unmap(std::min(a, b), 16),
                 "two mappings are taken back as one");
    wrong.unless(!driver.map(0, at, &one, x), "a mapping of no pages is made");
    wrong.unless(!driver.map(kPages + 1, at, &one, x), "a mapping of more than all pages is made");
    wrong.unless(!driver.map(5, nullptr, &one, x), "a mapping without its pages is made");
    if (layout.bits < 64) {
        Pages large = {numbers.largest, numbers.largest + 1, numbers.largest};
        wrong.unless(!bench.map(large, x), "a page that an entry cannot hold is mapped");
    }
    // A page whose entry would be the one for "nothing". With `caught` there is always one: the page behind the free addresses
    Pages hollow(2, (numbers.nothing & layout.mask()) >> layout.shift);
    const bool isHollow = (hollow[0] << layout.shift | layout.set) == numbers.nothing;
    wrong.unless(isHollow || !layout.caught, "the entry of a free address is not that of a page");
    if (isHollow) wrong.unless(!bench.map(hollow, x) && !driver.enter(8, hollow[0]), "a page whose entry says that nothing is mapped is mapped");
    wrong.unless(!driver.unmap(a, 4) && !driver.unmap(a, 6) && !driver.unmap(a, 8) && !driver.unmap(a, 0) && !driver.unmap(b, 5)
                     && !driver.unmap(b, 7) && !driver.unmap(b, kPages + 1) && !driver.unmap(c, 8),
                 "a mapping is taken back with another count of pages");
    wrong.unless(!driver.unmap(a + kPage, 5) && !driver.unmap(a + 4 * kPage, 1) && !driver.unmap(b + 4 * kPage, 4),
                 "a mapping is taken back from its middle on");
    wrong.unless(!driver.unmap(driver.base() - 4 * kPage, 4) && !driver.unmap(driver.base() + uint64_t(kPages) * kPage, 4)
                     && !driver.unmap(~0ull, 4) && !driver.unmap(0, 4),
                 "an address outside of the block's is taken back");
    wrong.unless(bench.block.accesses() == before, "a call that was refused reached the block");
    if (wrong.first.empty()) wrong.add(bench.looked());
    wrong.unless(driver.unmap(a, 5) && driver.unmap(b, 8), "a mapping could not be taken back");
    wrong.unless(!driver.unmap(a, 5) && !driver.unmap(b, 8), "a mapping is taken back twice");
    wrong.unless(driver.unmap(c, 4), "the last mapping could not be taken back");
    bench.live.clear();
    if (wrong.first.empty()) wrong.add(bench.looked());
    return bench.told(wrong);
}

/// Until no address is left: refused, nothing lost, and all are free again afterwards
std::string full(const Layout &layout) {
    Bench bench(layout);
    Numbers numbers(layout);
    Wrong wrong;
    wrong.unless(bench.start(), "the driver does not start");
    uint64_t address = 0;
    for (Pages pages = numbers.some(700); bench.map(pages, address); pages = numbers.some(uint32_t(1 + numbers.below(1500)))) {
        if (!bench.live.emplace(address, pages).second) return "an address is handed out twice";
    }
    for (Pages last = numbers.some(kUnit); bench.map(last, address);)                       // the last holes
        if (!bench.live.emplace(address, last).second) return "an address is handed out twice";
    wrong.add(bench.looked());
    wrong.unless(bench.driver.mapped() > kPages - kPages / 8 && !bench.driver.stuck(), "a mapping is refused though there is room");
    for (const auto &[where, pages] : bench.live)
        wrong.unless(bench.driver.unmap(where, uint32_t(pages.size())), "a mapping could not be taken back");
    bench.live.clear();
    wrong.unless(bench.driver.mapped() == 0, "something is still mapped");
    Pages every = numbers.some(kPages), most = numbers.some(layout.caught ? kPages - kUnit : kPages);       // the last 16 KiB are the gap
    if (layout.caught) wrong.unless(!bench.map(every, address), "no gap stays above a mapping of all addresses");
    wrong.unless(bench.map(most, address) && address == bench.driver.base(), "one mapping of all addresses is refused");
    bench.live[address] = most;
    if (wrong.first.empty()) wrong.add(bench.looked());
    return bench.told(wrong);
}

/// A device goes astray. With `caught` the driver sees each word, once, wherever that was, also of a block that is stuck, and nobody's page is
/// touched. Without it there is nothing to see
std::string strays(const Layout &layout) {
    Bench bench(layout);
    Numbers numbers(layout);
    Wrong wrong;
    Block &driver = bench.driver;
    wrong.unless(driver.strays() == 0, "words are seen before the start");
    wrong.unless(bench.start(), "the driver does not start");
    Pages one = numbers.some(5), two = numbers.some(8);
    uint64_t a = 0, b = 0;
    wrong.unless(bench.map(one, a) && bench.map(two, b), "a mapping is refused");
    bench.live[a] = one, bench.live[b] = two;
    const uint64_t base = driver.base(), end = base + uint64_t(kPages) * kPage, top = layout.cover ? (1ull << layout.cover) - 4 : 0;
    const uint64_t before = bench.block.accesses();
    wrong.unless(driver.strays() == 0, "words are seen that nobody wrote");
    // Behind a mapping in its own 16 KiB, before the lowest one, at both edges of what is handed out, at address 0 and at the last, and over the end
    // of a mapping that fills its 16 KiB, where another one lies above: eight different words
    const uint32_t caught = layout.caught;
    for (uint64_t place : {a + 5 * kPage + 0x10, b - 0x20, base + 0x30, base - 0x40, end + 0x50, uint64_t(0x60), top, b + 8 * kPage + 0x70})
        wrong.unless(bench.block.stray(place, 0) == layout.caught, "a free address leads elsewhere than to the page for them");
    wrong.unless(driver.strays() == 8 * caught, "not each of eight words is seen");
    wrong.unless(driver.strays() == 0, "a word is seen twice");
    for (uint32_t offset = 0; offset < kPage; offset += 4)
        wrong.unless(bench.block.stray(end + offset, 0xffffffff) == layout.caught, "a free address leads elsewhere than to the page for them");
    wrong.unless(driver.strays() == kPage / 4 * caught, "not each word of the page is seen");
    wrong.unless(driver.strays() == 0, "a word is seen twice");
    wrong.unless(!bench.block.stray(a, 0) && !bench.block.stray(a + 4 * kPage + 0xffc, 0) && !bench.block.stray(b + 7 * kPage, 0),
                 "a mapping's address leads to the page for free ones");
    wrong.unless(bench.block.accesses() == before, "looking for words reaches the block");
    if (wrong.first.empty()) wrong.add(bench.looked());
    {   // the page that the start names: a word there is seen as long as it is there, and is no stray
        Bench other(layout);
        wrong.unless(other.start() && other.driver.touched() == 0, "a word is seen that nobody wrote");
        wrong.unless(other.block.touch(7) == layout.caught && other.driver.touched() == caught && other.driver.touched() == caught
                         && other.driver.strays() == 0,
                     "a word in the page that the start names is not seen");
    }
    wrong.unless(driver.unmap(a, 5) && bench.block.stray(a, 0) == layout.caught && driver.strays() == caught,
                 "a word at an address that was given back is not seen");
    bench.live.erase(a);
    if (wrong.first.empty()) wrong.add(bench.looked());
    bench.block.silentFrom = bench.block.accesses();        // a block that is stuck may still let a device go astray
    wrong.unless(!driver.unmap(b, 8) && driver.stuck(), "a block that does not answer does not count as stuck");
    wrong.unless(bench.block.stray(end, 0) == layout.caught && driver.strays() == caught, "behind a block that is stuck a word is not seen");
    return bench.told(wrong);
}

/// A short run for the tests of trouble: the start, two mappings made, and both taken back. False: a call failed, and the rest was not tried
struct Run {
    Pages one, two;
    uint64_t a = 0, b = 0;
    explicit Run(Numbers &numbers) : one(numbers.some(9)), two(numbers.some(3)) {}
    bool on(Bench &bench) { return bench.start() && bench.map(one, a) && bench.map(two, b) && bench.driver.unmap(a, 9) && bench.driver.unmap(b, 3); }
    /// After a fault every call has to fail, without an access
    bool stays(Bench &bench) {
        const uint64_t before = bench.block.accesses();
        const bool any = bench.map(two, b) || bench.driver.unmap(a, 9) || bench.driver.tell() || bench.start();
        return !any && !bench.driver.usable() && bench.block.accesses() == before;
    }
};

/// The block stops answering at each access of the short run in turn. A write is never answered, so silence is found at the first read after it
/// began: at once where the start reads what kind of block this is (the first and the third access), and elsewhere when the same read has been made
/// 64 times. The number stands here and is not taken from the driver, which would be held against itself
std::string silence(const Layout &layout) {
    Numbers numbers(layout);
    Bench good(layout);
    if (!Run(numbers).on(good)) return "the run fails without any trouble; " + good.block.fault();
    const std::string log = good.block.log();
    for (size_t from = 0; from < log.size(); from++) {
        Bench bench(layout);
        Run run(numbers);
        bench.block.silentFrom = from;
        const bool went = run.on(bench);
        const size_t read = log.find('r', from);            // the last access of all is a read, so there is one
        const uint64_t stops = read + 1 + (read == 0 || read == 2 ? 0 : 63);
        if (went || bench.block.accesses() != stops)
            return "silence from access " + std::to_string(from) + " on is not found at access " + std::to_string(stops);
        if (!run.stays(bench)) return "the block is touched again after silence from access " + std::to_string(from) + " on";
    }
    return "";
}

/// The block answers each read of the short run in turn only at a later try. At the 2nd and at the 64th the run goes on as if nothing had been, with
/// just those reads more; one try later the block counts as stuck. Where the start reads what kind of block this is it reads once: there an answer
/// that is late is none
std::string lateness(const Layout &layout) {
    Numbers numbers(layout);
    Bench good(layout);
    if (!Run(numbers).on(good)) return "the run fails without any trouble; " + good.block.fault();
    const std::string log = good.block.log();
    for (size_t from = 0; from < log.size(); from++) {
        if (log[from] != 'r') continue;
        const bool once = from == 0 || from == 2;
        for (uint32_t late : {1u, 63u, 64u}) {
            Bench bench(layout);
            Run run(numbers);
            bench.block.lateFrom = from, bench.block.late = late;
            const bool went = run.on(bench);
            const std::string which = "access " + std::to_string(from) + ", answered " + std::to_string(late) + " reads late: ";
            if (once || late == 64) {
                if (went || bench.block.accesses() != from + (once ? 1 : 64)) return which + "the driver does not give up, or not in time";
                if (!run.stays(bench)) return which + "the block is touched again";
            } else {
                if (!went || !bench.driver.usable() || bench.block.accesses() != log.size() + late || bench.driver.mapped() != 0)
                    return which + "the run does not go on as if nothing had been";
                const std::string looked = bench.looked();
                if (!looked.empty()) return which + looked;
            }
        }
    }
    return "";
}

/// A block that is another one, a second start, a table that lies askew, no layout: no start, and no access after the refusal
std::string starts(const Layout &layout) {
    Wrong wrong;
    Numbers numbers(layout);
    Pages pages = numbers.some(4);
    uint64_t address = 0;
    const uint64_t place = kPlace << layout.unit;
    {
        Bench bench(layout);
        bench.block.version = 0x20804775;
        wrong.unless(!bench.start() && !bench.driver.usable() && !bench.map(pages, address) && bench.block.accesses() == 1,
                     "a block of another kind is started, or touched after its first answer");
    }
    {
        Bench bench(layout);
        wrong.unless(!bench.map(pages, address) && !bench.driver.unmap(0xaf0000000, 4) && !bench.driver.tell() && bench.block.accesses() == 0,
                     "something is done before the start");
        wrong.unless(bench.start(), "the driver does not start");
        wrong.unless(!bench.start() && bench.driver.usable() && bench.block.fault().empty(), "a second start is taken, or does harm");
        wrong.unless(bench.driver.base() == 0xad0000000,
                     "the addresses begin elsewhere than 768 MiB below the end of the 256 MiB that the start names");
    }
    {
        Bench bench(layout);
        Block &driver = bench.driver;
        wrong.unless(!driver.start(bench.table, place + (layout.unit == 12 ? 0 : 4096) + 8), "a table that the block cannot be told is taken");
        wrong.unless(!driver.start(nullptr, place) && !driver.start(bench.table + 4, place), "a table that lies askew is taken");
        wrong.unless(!driver.start(bench.table, 0x7ffffff0ull << layout.unit),
                     "a table whose place reaches into the other bits of a register is taken");
        Block without(bench.block, Layout());
        wrong.unless(!without.start(bench.table, place), "a driver without a layout starts");
        wrong.unless(bench.block.accesses() == 0, "a start that is refused reaches the block");
    }
    // The last place whose lower pages all have a number that an upper entry can hold; and the next one
    if (layout.cover && layout.bits + 12 < layout.unit + 31) {
        const uint64_t last = ((1ull << layout.bits) << 12) - ((layout.length() + 0x3fff) & ~0x3fffull);
        Bench beyond(layout, (last + 0x4000) >> layout.unit), right(layout, last >> layout.unit);
        wrong.unless(!beyond.start() && beyond.block.accesses() == 0, "a table is taken whose last lower page no upper entry can name");
        wrong.unless(right.start(), "a table at the last right place is refused");
        if (wrong.first.empty()) wrong.add(right.looked());
    }
    return wrong.first;
}

/// The invented block itself: it notices a table that is said to lie elsewhere, and takes no 16 KiB at +0x18 while nothing is mapped, which no
/// recording has
std::string notices(const Layout &layout) {
    Wrong wrong;
    Bench askew(layout, kPlace + 1);
    wrong.unless(!askew.driver.start(askew.table, kPlace << layout.unit) && !askew.block.fault().empty(),
                 "a table that lies elsewhere is not noticed");
    Bench bench(layout);
    wrong.unless(bench.start(), "the driver does not start");
    bench.block.write(Where::cache, 0x0, 3);
    wrong.unless(bench.block.read(Where::cache, 0x0) == 0x80000001 && bench.block.fault().empty(), "the cache unit does not answer");
    bench.block.write(Where::block, 0x18, 0x40000000 | uint32_t(bench.driver.base() >> 12));
    wrong.unless(!bench.block.fault().empty(), "a 16 KiB is taken while nothing is mapped");
    return wrong.first;
}

/// A layout that is not sound: not known(), and a driver with it neither starts nor touches the block
bool refused(const Layout &layout, const Layout &sound) {
    Bench bench(sound);
    Block driver(bench.block, layout);
    return !layout.known() && !driver.start(bench.table, bench.physicalTable) && !driver.usable() && bench.block.accesses() == 0;
}

}

@interface BlockTests : XCTestCase
@end

@implementation BlockTests

/// Several layouts at once: they share nothing
- (void)tryWithEachLayout:(std::string (*)(const Layout &))test
{
    std::vector<std::string> wrong(std::size(kLayouts));
    std::string *const results = wrong.data();
    dispatch_apply(wrong.size(), DISPATCH_APPLY_AUTO, ^(size_t index) { results[index] = test(kLayouts[index].layout()); });
    for (size_t index = 0; index < wrong.size(); index++)
        XCTAssertTrue(wrong[index].empty(), @"layout \"%s\": %s", kLayouts[index].name, wrong[index].c_str());
}

- (void)testMappingsAtRandom { [self tryWithEachLayout:mappings]; }
- (void)testNumbersThatAreWrong { [self tryWithEachLayout:wrongNumbers]; }
- (void)testUntilNoAddressIsLeft { [self tryWithEachLayout:full]; }
- (void)testADeviceThatGoesAstray { [self tryWithEachLayout:strays]; }
- (void)testABlockThatStopsAnswering { [self tryWithEachLayout:silence]; }
- (void)testABlockThatAnswersLate { [self tryWithEachLayout:lateness]; }
- (void)testStartsThatMustNotBe { [self tryWithEachLayout:starts]; }
- (void)testTheInventedBlockNotices { [self tryWithEachLayout:notices]; }

/// The kext has the layout that is tried here as "caught", and no other
- (void)testTheDecodersLayoutIsTheOneThatIsTried
{
    const Layout ours = decoderLayout(), tried = layoutNamed("caught");
    XCTAssertTrue(ours.known());
    XCTAssertEqual(ours.bytes, tried.bytes);
    XCTAssertEqual(ours.shift, tried.shift);
    XCTAssertEqual(ours.bits, tried.bits);
    XCTAssertEqual(ours.set, tried.set);
    XCTAssertEqual(ours.nothing, tried.nothing);
    XCTAssertEqual(ours.unit, tried.unit);
    XCTAssertEqual(ours.cover, tried.cover);
    XCTAssertEqual(ours.split, tried.split);
    XCTAssertEqual(ours.upper, tried.upper);
    XCTAssertTrue(ours.caught && tried.caught);
    for (const Piece &piece : ours.pieces) XCTAssertEqual(piece.pages, 0u);
}

/// Each condition of Layout::known() by itself, with a layout that breaks only that one
- (void)testLayoutsThatAreNotSound
{
    struct Changed { const char *what; void (*change)(Layout &layout); };
    static const Changed kOneLevel[] = {
        {"an entry of 16 bytes", [](Layout &l) { l.bytes = 16; }},
        {"a number of no bits", [](Layout &l) { l.bits = 0; }},
        {"a number wider than the entry", [](Layout &l) { l.bits = 33; }},
        {"a number that reaches over the entry's end", [](Layout &l) { l.shift = 12, l.bits = 24; }},
        {"a number that begins far outside of the entry", [](Layout &l) { l.shift = 0xfffffff0; }},
        {"a place for the table in units of 8192 bytes", [](Layout &l) { l.unit = 13; }},
        {"other bits inside the number", [](Layout &l) { l.set = 0x1; }},
        {"other bits that an entry of 4 bytes cannot hold", [](Layout &l) { l.set = 0x100000000; }},
        {"an entry for nothing that 4 bytes cannot hold", [](Layout &l) { l.nothing = 0xffffffffffffffff; }},
    };
    static const Changed kTwoLevels[] = {                   // of "pieces"
        {"an upper level for fewer addresses than the block has", [](Layout &l) { l.cover = 35; }},
        {"an upper level for 41 bits", [](Layout &l) { l.cover = 41; }},
        {"a lower page of 2048 bytes", [](Layout &l) { l.split = 21; }},
        {"a lower page of 8192 bytes", [](Layout &l) { l.split = 23; }},
        {"an upper level that counts from inside a page", [](Layout &l) { l.split = 12; }},
        {"an upper level that counts from far outside of an address", [](Layout &l) { l.split = 22 + 64; }},
        {"other bits of an upper entry inside the number", [](Layout &l) { l.upper = 0x8000000; }},
        {"other bits of an upper entry that 4 bytes cannot hold", [](Layout &l) { l.upper = 0x120000000; }},
        {"a piece of one page", [](Layout &l) { l.pieces[2].pages = 1; }},
        {"a piece of 24 pages", [](Layout &l) { l.pieces[2].pages = 24; }},
        {"pieces that are not the largest first", [](Layout &l) { l.pieces[0].pages = 64; }},
        {"two pieces of one size", [](Layout &l) { l.pieces[1].pages = 8; }},
        {"a piece of more than the block's addresses", [](Layout &l) { l.pieces[0].pages = 1u << 18; }},
        {"a piece's bits inside the number", [](Layout &l) { l.pieces[2].set = 0x20000001; }},
        {"a piece's bits that every entry has", [](Layout &l) { l.pieces[2].set = 0x30000000; }},
        {"a piece's bits that 4 bytes cannot hold", [](Layout &l) { l.pieces[2].set = 0x120000000; }},
        {"a piece's bits that the entry for nothing has", [](Layout &l) { l.nothing = 0x20000000; }},
        {"free addresses on a page of the driver's own without an upper level", [](Layout &l) { l.cover = 0, l.caught = true; }},
    };
    Layout one;
    one.bytes = 4, one.shift = 0, one.bits = 28, one.unit = 14;
    Layout wide = one;                                      // what is too large for an entry of 4 bytes is right in one of 8
    wide.bytes = 8, wide.set = 0x100000000, wide.nothing = 0xffffffffffffffff;
    const Layout two = layoutNamed("pieces");
    XCTAssertTrue(one.known());
    XCTAssertTrue(wide.known());
    XCTAssertTrue(two.known());
    XCTAssertFalse(Layout().known());
    for (const Changed &changed : kOneLevel) {
        Layout layout = one;
        changed.change(layout);
        XCTAssertTrue(refused(layout, one), @"%s", changed.what);
    }
    for (const Changed &changed : kTwoLevels) {
        Layout layout = two;
        changed.change(layout);
        XCTAssertTrue(refused(layout, two), @"%s", changed.what);
    }
}

@end
