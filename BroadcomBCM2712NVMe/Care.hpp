//
//  Care.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What has to happen to a command's data, before the drive gets the command and after it is done, on a machine where a device does not see the
//  processors' caches. No kernel dependencies, for the unit tests.
//
//  The drive reads memory (a write to the disk):   clean before: what the caches have goes to memory.
//  The drive writes memory (a read of the disk):   clean before, so that no dirty line can fall on the new data later; flush after, so that
//                                                  nobody reads what a cache took up meanwhile.
//  A read of the disk must not have anything else in its first or last cache line: a processor may write to its part of the line at any
//  time, and then either that or the drive's data is lost, whatever is done to the line. It does not happen: Apple's driver asks for
//  memory that starts on a page of the drive's, and for any other the kernel makes a copy in pages of its own. If it ever does, it is counted.
//

#ifndef Care_hpp
#define Care_hpp

#include <stdint.h>

namespace NVMe {

constexpr uint64_t kLine = 64;

enum class Plan : uint8_t {
    none,               ///< The command has no data, or there is no command
    clean,
    cleanAndFlush,
    shared,             ///< The same, but a cache line at an end has something else in it: at risk
};

/// The data of a command: `address` is of its first byte in memory, `end` follows the last one. Between them it is in whole pages.
constexpr Plan plan(bool toMemory, uint64_t address, uint64_t end, uint64_t length)
{
    if (length == 0) {
        return Plan::none;
    }
    if (!toMemory) {
        return Plan::clean;
    }
    return address % kLine != 0 || end % kLine != 0 ? Plan::shared : Plan::cleanAndFlush;
}

/// What is under way, by the number of the command. Each command that begins must end once, however it ends.
template <uint32_t Commands>
struct Ledger {
    Plan plans[Commands];
    uint64_t cleaned = 0, flushed = 0, shared = 0, done = 0;            ///< Commands with data
    uint64_t wrong = 0;                                                 ///< Begun twice, or a number that cannot be
    uint32_t open = 0;

    bool begin(uint32_t command, Plan plan)
    {
        if (command >= Commands || plans[command] != Plan::none) {
            wrong++;
            return false;
        }
        if (plan == Plan::none) {
            return true;
        }
        plans[command] = plan;
        cleaned++;
        shared += plan == Plan::shared;
        open++;
        return true;
    }
    /// What begin() was told, and forgets it: so nothing is done twice.
    Plan end(uint32_t command)
    {
        if (command >= Commands) {
            wrong++;
            return Plan::none;
        }
        const Plan plan = plans[command];
        if (plan != Plan::none) {
            plans[command] = Plan::none;
            flushed += plan != Plan::clean;
            done++;
            open--;
        }
        return plan;
    }
};

// What is done to a command's data, in the driver's order: choose() and clean() before the drive gets the command, flushAnd() after it. `Work` has the data's `memory`, `offset` and `length`; `Memory` is
// an IOMemoryDescriptor in the driver, and a part of the model in the unit tests. All of it is here so that the tests run the very operations, and not only the plan for them: QEMU's DMA is coherent, and shows
// nothing of one that is left out.

/// As IOMemoryDescriptor::performOperation() knows them; the driver holds them against the kernel's header
constexpr uint32_t kFlush = 1, kStore = 2;

/// The memory that the drive will use: the callers' own, where the command is for `length` bytes from `offset` on, or the kernel's copy of just these, which begins with them. Whether it is a copy
template <class Work, class Memory>
bool choose(Work &work, Memory *used, Memory *callers)
{
    work.memory = used;
    const bool isCopy = used != callers;
    if (isCopy) {
        work.offset = 0;
    }
    return isCopy;
}

/// Gives the plan back, for the ledger: what has not been here cannot be entered there
template <class Work>
Plan clean(const Work &work, Plan plan)
{
    if (work.memory != nullptr) {
        work.memory->performOperation(kStore, work.offset, work.length);
    }
    return plan;
}

/// `caller` lets the caller hear of the command's end, and only then may anybody look at the data
template <class Work, class Caller>
auto flushAnd(const Work &work, Plan plan, Caller caller)
{
    if (work.memory != nullptr) {
        if (plan != Plan::clean) {
            work.memory->performOperation(kFlush, work.offset, work.length);
        }
        work.memory->release();
    }
    return caller();
}

} // namespace NVMe

#endif /* Care_hpp */
