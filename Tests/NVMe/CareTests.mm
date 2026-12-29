//
//  CareTests.mm
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Care.hpp on the Mac. The memory is a model with a cache in front of it that behaves as badly as it may: it takes up lines by itself,
//  and lets go of dirty ones, at any time. The drive sees only the memory behind it.
//

#import <XCTest/XCTest.h>
#include <map>
#include <memory>
#include <random>
#include <vector>
#include "../../BroadcomBCM2712NVMe/Care.hpp"

namespace {

using NVMe::Plan;

struct Cached {
    struct Line { uint8_t bytes[64]; bool dirty; };
    std::vector<uint8_t> memory;
    std::map<uint64_t, Line> lines;
    std::mt19937 random { 2712 };

    explicit Cached(size_t size) : memory(size) { }
    Line &line(uint64_t at)
    {
        const auto [found, isNew] = lines.try_emplace(at / 64);
        if (isNew) {
            std::copy_n(&memory[at / 64 * 64], 64, found->second.bytes);
            found->second.dirty = false;
        }
        return found->second;
    }
    uint8_t read(uint64_t at) { return line(at).bytes[at % 64]; }
    void write(uint64_t at, uint8_t value) { Line &l = line(at); l.bytes[at % 64] = value; l.dirty = true; }
    void clean(uint64_t number)
    {
        if (const auto found = lines.find(number); found != lines.end() && found->second.dirty) {
            std::copy_n(found->second.bytes, 64, &memory[number * 64]);
            found->second.dirty = false;
        }
    }
    void clean(uint64_t from, uint64_t to) { for (uint64_t l = from / 64; l <= (to - 1) / 64; l++) { clean(l); } }
    void flush(uint64_t from, uint64_t to) { for (uint64_t l = from / 64; l <= (to - 1) / 64; l++) { clean(l); lines.erase(l); } }
    /// What a cache may do by itself between `from` and `to`
    void mischief(uint64_t from, uint64_t to)
    {
        for (uint64_t at = from / 64 * 64; at < to; at += 64) {
            switch (random() % 4) {
            case 0: line(at); break;
            case 1: clean(at / 64); lines.erase(at / 64); break;
            case 2: clean(at / 64); break;
            default: break;
            }
        }
    }
};

/// What the kernel's description of memory is to the driver: bytes that follow each other for it, in pages of 4 KiB that lie anywhere. What the driver asks for happens in the model's cache
struct Described {
    Cached &cached;
    std::vector<uint64_t> pages;                        ///< Where each is in memory
    uint64_t skipped, size;                             ///< So many bytes of the first page are not in it
    int held = 0;
    unsigned wrong = 0;                                 ///< Asked for something else than the two, for bytes that are not in it, or when nobody held it

    uint64_t place(uint64_t offset) const { return pages.at((skipped + offset) / 4096) + (skipped + offset) % 4096; }
    void write(uint64_t offset, uint8_t value) { cached.write(place(offset), value); }
    uint8_t read(uint64_t offset) { return cached.read(place(offset)); }
    void mischief() { for (uint64_t page : pages) { cached.mischief(page, page + 4096); } }
    void retain() { held++; }
    void release() { held--; }
    void performOperation(uint32_t what, uint64_t offset, uint64_t length)
    {
        wrong += held <= 0 || (what != 1 && what != 2) || length == 0 || offset + length > size;
        for (uint64_t at = offset; at < offset + length && at < size; at += 64 - place(at) % 64) {        // line by line
            if (what == 1) {                            // kIOMemoryIncoherentIOFlush in the kernel's IOMemoryDescriptor.h
                cached.flush(place(at), place(at) + 1);
            } else if (what == 2) {                     // kIOMemoryIncoherentIOStore
                cached.clean(place(at), place(at) + 1);
            }
        }
    }
};

} // namespace

@interface CareTests : XCTestCase
@end

@implementation CareTests

/// One command after the other at every distance from a line, with somebody else's bytes right before and after the data, who writes to them while
/// the drive is at work. `how` can weaken the plan, to see that the model notices.
- (int)faultsWith:(Plan (*)(Plan))how toMemory:(bool)toMemory shared:(bool)shared
{
    int faults = 0;
    for (uint64_t start : { 0, 1, 4, 32, 60, 63 }) {
        for (uint64_t length : { 512, 4096, 4100, 516, 64 }) {
            if (toMemory && shared != (start != 0 || length % 64 != 0)) {
                continue;
            }
            for (int round = 0; round < 12; round++) {
                Cached m(16384);
                m.random.seed(unsigned(start * 1000 + length * 10 + uint64_t(round)));
                const uint64_t from = 4096 + start, to = from + length, low = from - 100, high = to + 100;
                for (uint64_t at = low; at < high; at++) {
                    m.write(at, uint8_t(at * 7));
                }
                m.mischief(low, high);
                const Plan plan = how(NVMe::plan(toMemory, from, to, length));
                if (plan != Plan::none) {
                    m.clean(from, to);
                }
                std::vector<uint8_t> disk(length);
                for (uint64_t i = 0; i < length; i++) {                         // the drive at work, a part at a time
                    if (i % 64 == 0) {
                        m.mischief(low, high);
                        m.write(from - 1, uint8_t(i / 64 + 1));                 // the neighbours
                        m.write(to, uint8_t(i / 64 + 2));
                    }
                    if (!toMemory) {
                        disk[i] = m.memory[from + i];
                    } else {
                        m.memory[from + i] = uint8_t(i * 13 + 5);
                    }
                }
                m.mischief(low, high);
                const uint8_t before = uint8_t((length - 1) / 64 + 1), after = uint8_t((length - 1) / 64 + 2);
                if (plan == Plan::cleanAndFlush || plan == Plan::shared) {
                    m.flush(from, to);
                }
                m.mischief(low, high);
                bool right = m.read(from - 1) == before && m.read(to) == after;
                for (uint64_t i = 0; i < length; i++) {
                    right = right && (toMemory ? m.read(from + i) == uint8_t(i * 13 + 5) : disk[i] == uint8_t((from + i) * 7));
                }
                faults += !right;
            }
        }
    }
    return faults;
}

- (void)testDataArrivesAndNeighboursKeepTheirs
{
    XCTAssertEqual([self faultsWith:[](Plan p) { return p; } toMemory:true shared:false], 0);
    XCTAssertEqual([self faultsWith:[](Plan p) { return p; } toMemory:false shared:true], 0);      // the disk is written from any memory
}

/// The model must notice each thing that is left out, or it proves nothing.
- (void)testTheModelNoticesWhatIsMissing
{
    XCTAssertGreaterThan([self faultsWith:[](Plan) { return Plan::none; } toMemory:false shared:false], 0);
    XCTAssertGreaterThan([self faultsWith:[](Plan) { return Plan::none; } toMemory:true shared:false], 0);
    XCTAssertGreaterThan([self faultsWith:[](Plan) { return Plan::clean; } toMemory:true shared:false], 0);
}

/// Whole commands as the driver has them, by its own operations: for a part of the callers' memory, or for the kernel's copy of that part. `offset` is where the part begins
- (int)faultsOfCommands:(bool)toMemory copied:(bool)copied offset:(uint64_t)offset length:(uint64_t)length
{
    struct Work { Described *memory; uint64_t offset, length; };
    int faults = 0;
    for (unsigned round = 0; round < 12; round++) {
        Cached m(32 * 4096);
        m.random.seed(unsigned(offset * 10 + length + round));
        Described callers { m, { 0x7000, 0x3000, 0x12000, 0x5000, 0x4000, 0x1a000 }, copied ? 20u : 0u, 6 * 4096 - 20 }, copy { m, { 0xb000, 0x9000, 0x1c000, 0x16000 }, 0, (length + 4095) / 4096 * 4096 };
        const auto old = [&](uint64_t at) { return uint8_t(at * 7 + at / 4096 + round); };
        const auto fresh = [&](uint64_t at) { return uint8_t(at * 13 + at / 4096 + 5 + round); };
        for (uint64_t at = 0; at < callers.size; at++) {
            callers.write(at, old(at));
        }
        if (copied) {                                                           // by the kernel, also where the drive is to write
            for (uint64_t at = 0; at < length; at++) {
                copy.write(at, callers.read(offset + at));
            }
        }
        Described &used = copied ? copy : callers;
        const uint64_t start = copied ? 0 : offset;
        used.mischief();

        Work work = { nullptr, offset, length };
        const bool isCopy = NVMe::choose(work, &used, &callers);
        const Plan plan = NVMe::plan(toMemory, used.place(start), used.place(start + length - 1) + 1, length);
        used.retain();
        const Plan cleaned = NVMe::clean(work, plan);
        faults += isCopy != copied || cleaned != plan;
        std::vector<uint8_t> disk(length);
        for (uint64_t at = 0; at < length; at++) {                              // the drive at work, a part at a time
            if (at % 512 == 0) {
                used.mischief();
            }
            uint8_t &byte = m.memory[used.place(start + at)];
            toMemory ? void(byte = fresh(at)) : void(disk[at] = byte);
        }
        used.mischief();
        const bool right = NVMe::flushAnd(work, cleaned, [&] {                  // the caller looks as soon as it hears of the end
            bool right = used.held == 0;
            used.mischief();
            for (uint64_t at = 0; copied && toMemory && at < length; at++) {
                callers.write(offset + at, copy.read(at));
            }
            for (uint64_t at = 0; at < callers.size; at++) {
                const bool isNew = toMemory && at >= offset && at < offset + length;
                right = right && callers.read(at) == (isNew ? fresh(at - offset) : old(at));
            }
            for (uint64_t at = 0; !toMemory && at < length; at++) {
                right = right && disk[at] == old(offset + at);
            }
            return right;
        });
        faults += !right || callers.wrong + copy.wrong != 0 || callers.held != 0;
    }
    return faults;
}

/// The driver's own operations on the caches. No machine shows them: QEMU's drive sees the caches, and the driver's counts say only what it meant to do
- (void)testTheDriversOwnOperations
{
    for (bool toMemory : { false, true }) {
        for (uint64_t offset : { 0, 1536, 8192 }) {                             // also within a page, as a program may read into the middle of one
            for (uint64_t length : { 512, 516, 4096, 8192, 12288 }) {           // 516: a line is shared at the end, and is flushed all the same. Nobody writes to its other bytes here, so all must be right
                XCTAssertEqual([self faultsOfCommands:toMemory copied:false offset:offset length:length], 0, @"offset %llu, %llu bytes, %s memory", offset, length, toMemory ? "to" : "from");
                XCTAssertEqual([self faultsOfCommands:toMemory copied:true offset:offset + 4 length:length], 0, @"copied: offset %llu, %llu bytes, %s memory", offset + 4, length, toMemory ? "to" : "from");
            }
        }
    }
}

/// A command without data, such as a flush of the drive's: nothing is asked for, and its caller hears of the end all the same
- (void)testACommandWithoutData
{
    struct Work { Described *memory; uint64_t offset, length; } work = { };
    XCTAssertEqual(NVMe::clean(work, Plan::none), Plan::none);
    XCTAssertEqual(NVMe::flushAnd(work, Plan::none, [] { return 2712; }), 2712);
}

/// Why a shared line is counted and reported: nothing that is done to it helps.
- (void)testASharedLineIsAtRisk
{
    XCTAssertGreaterThan([self faultsWith:[](Plan p) { return p; } toMemory:true shared:true], 0);
}

- (void)testPlans
{
    XCTAssertEqual(NVMe::plan(true, 0, 0, 0), Plan::none);
    XCTAssertEqual(NVMe::plan(false, 0, 0, 0), Plan::none);
    XCTAssertEqual(NVMe::plan(false, 3, 515, 512), Plan::clean);
    XCTAssertEqual(NVMe::plan(true, 0x1000, 0x1200, 512), Plan::cleanAndFlush);
    XCTAssertEqual(NVMe::plan(true, 0x1040, 0x1240, 512), Plan::cleanAndFlush);
    XCTAssertEqual(NVMe::plan(true, 0x1004, 0x1204, 512), Plan::shared);
    XCTAssertEqual(NVMe::plan(true, 0x1000, 0x1204, 516), Plan::shared);
    XCTAssertEqual(NVMe::plan(true, 0x1020, 0x1240, 544), Plan::shared);
}

/// Every command ends once; what ends again, or never began, has nothing to be done.
- (void)testTheLedger
{
    auto ledger = std::make_unique<NVMe::Ledger<64>>();
    XCTAssertTrue(ledger->begin(0, Plan::clean));
    XCTAssertTrue(ledger->begin(63, Plan::cleanAndFlush));
    XCTAssertTrue(ledger->begin(5, Plan::shared));
    XCTAssertTrue(ledger->begin(6, Plan::none));
    XCTAssertEqual(ledger->open, 3u);
    XCTAssertFalse(ledger->begin(5, Plan::clean));
    XCTAssertEqual(ledger->end(5), Plan::shared);
    XCTAssertEqual(ledger->end(5), Plan::none);
    XCTAssertEqual(ledger->end(63), Plan::cleanAndFlush);
    XCTAssertEqual(ledger->end(6), Plan::none);
    XCTAssertEqual(ledger->end(0), Plan::clean);
    XCTAssertEqual(ledger->open, 0u);
    XCTAssertEqual(ledger->cleaned, 3u);
    XCTAssertEqual(ledger->flushed, 2u);
    XCTAssertEqual(ledger->shared, 1u);
    XCTAssertEqual(ledger->done, 3u);
    XCTAssertEqual(ledger->wrong, 1u);
    XCTAssertFalse(ledger->begin(64, Plan::clean));
    XCTAssertEqual(ledger->end(64), Plan::none);
    XCTAssertEqual(ledger->wrong, 3u);
    XCTAssertTrue(ledger->begin(5, Plan::clean));                       // the number is free again
}

@end
