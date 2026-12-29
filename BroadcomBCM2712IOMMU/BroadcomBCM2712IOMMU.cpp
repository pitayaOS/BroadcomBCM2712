//
//  BroadcomBCM2712IOMMU.cpp
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The kext around the Block (Block.hpp): the block's registers, the table's memory, two locks, and the memory of whoever asks for an address.
//
//  The service sits on the device tree's node of the decoder's block and of no other. If the tree names the chip's step it offers itself, and touches the block when
//  the decoder's driver asks for it; iommu=off switches it off (Choice.hpp). The table's layout is that which was read on a Raspberry Pi 5 under
//  Linux (DecoderLayout.hpp).
//
//  Two locks, never held together. The block's: one for every block of the chip, as three of them share the cache unit; the Block is called with
//  it held and nowhere else, and the kext's own books are read and written with it held. The wiring's: around what the kext does to a caller's
//  memory, which may be paged in meanwhile; the block must not wait for that.
//
//  taken(), counted() and Parts::looked() do nothing here. They mark the places at which a build for our own tests counts; that build is not in
//  this repository.
//
#include "BroadcomBCM2712IOMMU.hpp"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <kern/thread.h>
#include <libkern/OSAtomic.h>
#include <pexpert/pexpert.h>
#include "Block.hpp"
#include "Power.hpp"
#include "DecoderLayout.hpp"
#include "RecordedValues.hpp"
#include "Choice.hpp"

// How our drivers print (../PiLog/PiLog.h): errors and basic lines always and on the serial port, the rest as detail
#define PI_LOG_NAME "BroadcomBCM2712IOMMU"
#define PI_LOG_SHORT "iommu"
#include "../PiLog/PiLog.h"
PI_LOG_LEVEL;

using BroadcomBCM2712IOMMU::Block;
using BroadcomBCM2712IOMMU::kPage;
using BroadcomBCM2712IOMMU::kPages;
using BroadcomBCM2712IOMMU::kUnit;
using BroadcomBCM2712IOMMU::kUnits;
using BroadcomBCM2712IOMMU::Layout;
using BroadcomBCM2712IOMMU::Machine;
using BroadcomBCM2712IOMMU::Where;

OSDefineMetaClassAndStructors(BroadcomBCM2712IOMMUDriver, IOService)

namespace {

constexpr uint64_t kUnitBytes = uint64_t(kUnit) * kPage;

constexpr uint64_t kBlockPlace = 0x5100;            // the decoder's block, the only one that this kext touches. 0x5200 is the display's and 0x5280 the cameras': never
constexpr uint32_t kRegisters = 0x80;               // bytes of its registers, and of the cache unit's, as the Raspberry Pi 5's own device tree has them

void taken();                                       // below, behind the two locks

/// A lock that is made by whoever comes first, and that knows who has it
struct Lock {
    IOLock *lock;
    thread_t holder;
    IOLock *made()
    {
        if (!lock) {
            IOLock *fresh = IOLockAlloc();
            if (fresh && !OSCompareAndSwapPtr(nullptr, fresh, reinterpret_cast<void *volatile *>(&lock))) IOLockFree(fresh);
        }
        return lock;
    }
    void take()
    {
        IOLockLock(made());
        holder = current_thread();
        taken();
    }
    void give()
    {
        holder = nullptr;
        IOLockUnlock(made());
    }
    bool mine() const { return holder == current_thread(); }
};
/// The block's lock: around every call of the Block and every look into the kext's books. One for every block of the chip
Lock gBlock = {nullptr, nullptr};
/// The wiring's lock: around the kext's prepare() of a caller's memory with the reading of its pages, and around its complete(). Apple's header
/// says that prepare() is not thread safe, and the same memory may be mapped more than once, by two threads at once. A lock of its own, and never
/// held with the block's: prepare() may page memory in, and the block must not wait for that
Lock gWiring = {nullptr, nullptr};

/// A thread has just taken one of the two. It must not have the other as well: whoever has the wiring's lock may wait for memory to be paged in,
/// and whoever has the block's makes every block of the chip wait. Nothing is counted here
void taken()
{
}

// What the kext asks of the kernel for itself goes through these four, and the table's memory has its own place for the same
// (BroadcomBCM2712IOMMUTable), so that a build for tests can see that all of it comes back. Nothing is counted here
void counted(SInt32 pieces, SInt64 bytes)
{
    (void)pieces, (void)bytes;
}
void *kernelMemory(size_t size)                     // for what has pointers in it
{
    void *memory = IOMallocZero(size);
    if (memory) counted(1, SInt64(size));
    return memory;
}
void kernelMemoryBack(void *memory, size_t size)
{
    IOFree(memory, size);
    counted(-1, -SInt64(size));
}
void *kernelData(size_t size)                       // for numbers and bytes
{
    void *memory = IOMallocData(size);
    if (memory) counted(1, SInt64(size));
    return memory;
}
void kernelDataBack(void *memory, size_t size)
{
    IOFreeData(memory, size);
    counted(-1, -SInt64(size));
}

struct Kernel {
    void *operator new(size_t size) noexcept { return kernelMemory(size); }
    void operator delete(void *p, size_t size) { kernelMemoryBack(p, size); }
};

struct KernelBlock final : Block, Kernel {
    using Block::Block;
};

class KernelMachine : public Machine, public Kernel
{
public:
    virtual ~KernelMachine() = default;
    IOBufferMemoryDescriptor *fTable = nullptr;     // not ours
    bool fWritten = false;                          // the block was written to: from then on it may read the table whenever it likes, and nothing is given back
    uint64_t fAsked = 0, fDone = 0;                 // stores of the table to memory, and how many of them the kernel made

protected:
    /// The block reads the table from memory, not from this processor's cache. No recording shows that this is needed, or what Linux does here
    void store(uint64_t first, uint64_t bytes)
    {
        fAsked++;
        fDone += fTable->performOperation(kIOMemoryIncoherentIOStore, first, bytes) == kIOReturnSuccess;
    }
    /// What a device may have written: out of this processor's cache, so that the next read gets it from memory
    void load(uint64_t first, uint64_t bytes)
    {
        fAsked++;
        fDone += fTable->performOperation(kIOMemoryIncoherentIOFlush, first, bytes) == kIOReturnSuccess;
    }
};

/// The block as the hardware has it: two ranges of kRegisters bytes each, the mapped registers. Decided here: which range, which place in it, that
/// nothing else can be named, and what counts as the first write. With iommu=map it is tried on ordinary memory as well
class HardwareMachine final : public KernelMachine
{
public:
    HardwareMachine(volatile uint32_t *block, volatile uint32_t *cache) : fBlock(block), fCache(cache) {}
    // Every recorded access has 4 bytes. Nothing outside of the two ranges can be named
    void write(Where where, uint32_t place, uint32_t value) override
    {
        if (place % 4 != 0 || place >= kRegisters) return;
        fWritten = true;
        tell("write", where, place);
        words(where)[place / 4] = value;
    }
    uint32_t read(Where where, uint32_t place) override
    {
        if (place % 4 != 0 || place >= kRegisters) return 0;
        const bool told = tell("read", where, place);
        const uint32_t value = words(where)[place / 4];
        if (told) PiDetail("access %u gave 0x%x", fTold, value);
        return value;
    }
    /// The start's accesses go to the log, each BEFORE it is made: if one never comes back, the log's last line names it. What is written is not
    /// told. The log goes out by itself, behind whatever else is waiting for the serial port, and no kext can ask whether a line has left. So with
    /// log-iommu=3, for a board on which this is tried for the first time, each gets some time: at 115200 baud 100 ms are more than 1000
    /// characters. All of it is far below the guard's 15 s, and below the 3 s for which another holder waits for the guard (Power.hpp)
    enum : uint32_t { kTold = 16, kLeaves = 100 };
    uint32_t fTold = 0;
    bool fTell = true;
    bool tell(const char *what, Where where, uint32_t place)
    {
        if (!fTell || fTold >= kTold) return false;
        fTold++;
        PiDetail("access %u: %s, %s +0x%x", fTold, what, where == Where::cache ? "the cache unit" : "the block", place);
#if PI_LOG_MAX > 1
        if (gPiLogLevel >= 3) IOSleep(kLeaves);     // log-iommu=3
#endif
        return true;
    }
    void stored(uint64_t first, uint64_t bytes) override { store(first, bytes); }
    void loaded(uint64_t first, uint64_t bytes) override { load(first, bytes); }

private:
    volatile uint32_t *const fBlock, *const fCache;
    volatile uint32_t *words(Where where) { return where == Where::cache ? fCache : fBlock; }
};

/// Is this the `reg` of the decoder's block, and of no other? Its first two cells are the place, the low cell first, counted from kSoC
bool isDecodersBlock(const void *reg, size_t length)
{
    uint64_t place = 0;
    if (!reg || length < sizeof(place)) return false;
    memcpy(&place, reg, sizeof(place));
    return place == kBlockPlace;
}


constexpr uint64_t kSoC = 0x1000000000;             // where the addresses of the device tree's nodes begin
constexpr uint64_t kCachePlace = 0x5b00;            // the cache unit that all three blocks share

/// One of the two ranges of registers, mapped
IOMemoryMap *registers(uint64_t at)
{
    IOMemoryDescriptor *memory = IOMemoryDescriptor::withAddressRange(at, kRegisters, kIODirectionOutIn, nullptr);
    IOMemoryMap *map = memory ? memory->map(kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(memory);
    return map;
}


struct Owner {
    IOMemoryDescriptor *memory;                     // retained and wired by us
    uint32_t count;                                 // its pages when it was mapped: what is taken back is what was mapped, whatever the memory's length says by then
};

uint64_t numberAt(void *context, uint32_t index) { return static_cast<const uint64_t *>(context)[index]; }

}

/// The table's memory, of a kind of its own that knows how often the kext has it wired, and marks where it is made and where it comes to its end,
/// which is when the last one lets go of it. That is for a build for tests, see counted()
class BroadcomBCM2712IOMMUTable final : public IOBufferMemoryDescriptor
{
    OSDeclareDefaultStructors(BroadcomBCM2712IOMMUTable)

public:
    /// In one piece, at a multiple of 16 KiB, and below 4 GiB: the number that says where it is has no more than 31 bits in the start's second write
    /// of it. What the kernel gave is looked at in assemble()
    static BroadcomBCM2712IOMMUTable *make(uint64_t length)
    {
        BroadcomBCM2712IOMMUTable *table = OSTypeAlloc(BroadcomBCM2712IOMMUTable);
        if (table && !table->initWithPhysicalMask(kernel_task, IOOptionBits(kIODirectionInOut) | kIOMemoryPhysicallyContiguous, length, 1, 0x00000000ffffc000ull)) OSSafeReleaseNULL(table);
        if (!table) return nullptr;
        table->fCounted = length, table->fWired = 0; // what the kernel did to it while it was made does not count
        counted(1, SInt64(length));
        return table;
    }
    IOReturn prepare(IODirection forDirection = kIODirectionNone) override
    {
        const IOReturn result = IOBufferMemoryDescriptor::prepare(forDirection);
        fWired += result == kIOReturnSuccess;
        return result;
    }
    IOReturn complete(IODirection forDirection = kIODirectionNone) override
    {
        fWired--;
        return IOBufferMemoryDescriptor::complete(forDirection);
    }
    int32_t wired() const { return fWired; }        // how often the kext has it wired just now

protected:
    void free() override
    {
        if (fCounted) counted(-1, -SInt64(fCounted));
        fCounted = 0, fWired = 0;                   // what the kernel does to it from here on does not count
        IOBufferMemoryDescriptor::free();
    }

private:
    uint64_t fCounted = 0;                          // its bytes, while it is in the kext's count
    int32_t fWired = 0;
};

OSDefineMetaClassAndStructors(BroadcomBCM2712IOMMUTable, IOBufferMemoryDescriptor)


struct BroadcomBCM2712IOMMUDriver::Parts : Kernel {
    Layout layout;
    BroadcomBCM2712IOMMUTable *table = nullptr;
    uint64_t physical = 0;                          // where the table lies
    KernelMachine *machine = nullptr;
    KernelBlock *block = nullptr;
    IOMemoryMap *ranges[2] = {};                    // the block's registers and the cache unit's

    // The kext's books. Every reading and writing of them goes through these four, with the block's lock held
    Owner owner(uint64_t unit)
    {
        looked();
        return fOwners[unit];
    }
    void own(uint64_t unit, const Owner &owner)
    {
        looked();
        fOwners[unit] = owner;
    }
    uint32_t lost()
    {
        looked();
        return fLost;
    }
    void lose()
    {
        looked();
        fLost++;
    }

    /// Gives back all that this has, and says true; or nothing of it and false, if the block was written to: from the start's first write on nobody
    /// can say what the block reads, of the table and of the memory that is mapped. Before that write the block knows of nothing, and everything
    /// goes back
    bool giveBack()
    {
        if (machine && machine->fWritten) return false;
        if (block) delete block;
        block = nullptr;
        if (machine) delete machine;
        machine = nullptr;
        if (fOwners) {
            for (uint32_t unit = 0; unit < kUnits; unit++) {
                gBlock.take();
                const Owner one = owner(unit);
                own(unit, Owner());
                gBlock.give();
                if (!one.memory) continue;
                gWiring.take();
                one.memory->complete();
                gWiring.give();
                one.memory->release();
            }
            kernelMemoryBack(fOwners, kUnits * sizeof(Owner));
        }
        fOwners = nullptr;
        if (table) {
            table->complete();
            table->release();                       // its end, as nobody else has it
        }
        table = nullptr;
        OSSafeReleaseNULL(ranges[0]);
        OSSafeReleaseNULL(ranges[1]);
        return true;
    }
    ~Parts() { giveBack(); }

    /// All that a block needs, and no access to it yet. nullptr: no layout, or no memory
    static Parts *assemble(const Layout &layout)
    {
        if (!layout.known() || !gBlock.made() || !gWiring.made()) return nullptr;
        Parts *parts = new Parts;
        if (!parts) return nullptr;
        parts->layout = layout;
        parts->table = BroadcomBCM2712IOMMUTable::make(layout.length());
        IOByteCount piece = 0;
        const bool wired = parts->table && parts->table->prepare() == kIOReturnSuccess;
        parts->physical = wired ? parts->table->getPhysicalSegment(0, &piece, kIOMemoryMapperNone) : 0;
        if (parts->table && !wired) OSSafeReleaseNULL(parts->table);
        parts->fOwners = static_cast<Owner *>(kernelMemory(kUnits * sizeof(Owner)));
        bool good = wired && parts->physical && piece >= layout.length() && parts->physical % 0x4000 == 0 && parts->fOwners;
        if (good) {
            parts->ranges[0] = registers(kSoC + kBlockPlace);
            parts->ranges[1] = registers(kSoC + kCachePlace);
            good = parts->ranges[0] && parts->ranges[1];
        }
        if (good) {
            parts->machine = new HardwareMachine(reinterpret_cast<volatile uint32_t *>(parts->ranges[0]->getVirtualAddress()),
                                                 reinterpret_cast<volatile uint32_t *>(parts->ranges[1]->getVirtualAddress()));
        }
        good = good && parts->machine;
        if (good) {
            parts->machine->fTable = parts->table;
            parts->block = new KernelBlock(*parts->machine, layout);
            good = parts->block != nullptr;
        }
        if (good) return parts;
        delete parts;
        return nullptr;
    }

    /// Makes Linux's accesses of the start. False: the block did not answer as it was recorded
    bool begin()
    {
        gBlock.take();
        const bool good = block->start(static_cast<uint8_t *>(table->getBytesNoCopy()), physical);
        gBlock.give();
        return good;
    }

    /// The block, started. nullptr: no layout, no memory, or a block that did not answer as it was recorded. Nobody here gives `registers`
    template <typename... Registers> static Parts *make(const Layout &layout, Registers... registers)
    {
        Parts *parts = assemble(layout, registers...);
        if (parts && !parts->begin()) {
            delete parts;                           // of a block that was written to, this gives nothing back
            parts = nullptr;
        }
        return parts;
    }

private:
    Owner *fOwners = nullptr;                       // for each 16 KiB of addresses: the mapping that begins there, if one does
    uint32_t fLost = 0;                             // mappings of which nobody knows whether the block has them: their memory stays wired for good

    void looked()
    {
    }
};

// MARK: What it offers

IOReturn BroadcomBCM2712IOMMUDriver::map(IOMemoryDescriptor *memory, uint64_t *address)
{
    Parts *const parts = fParts;
    if (!parts || !memory || !address) return kIOReturnBadArgument;
    const uint64_t length = memory->getLength();
    if (length == 0 || length % kPage != 0 || length > uint64_t(kPages) * kPage) return kIOReturnBadArgument;
    const uint32_t count = uint32_t(length / kPage);
    uint64_t *numbers = static_cast<uint64_t *>(kernelData(count * sizeof(uint64_t)));
    if (!numbers) return kIOReturnNoMemory;
    // Wired from here until unmap(): the block reaches these pages whatever their owner does with the memory meanwhile. Wired and read without a
    // break under the wiring's lock, so that no complete() of ours, for another address of the same memory, takes the wiring away between the two
    gWiring.take();
    const bool wired = memory->prepare() == kIOReturnSuccess;
    IOReturn result = wired ? kIOReturnSuccess : kIOReturnVMError;
    addr64_t at = 0;
    IOByteCount left = 0;
    for (uint32_t index = 0; wired && index < count; index++) {
        if (left < kPage) {
            // The next piece. It must begin at a page's start and have a whole page: memory with a piece that ends inside a page is no memory of
            // whole pages
            at = memory->getPhysicalSegment(IOByteCount(index) * kPage, &left, kIOMemoryMapperNone);
            if (at == 0 || at % kPage != 0 || left < kPage) {
                result = kIOReturnBadArgument;
                break;
            }
        }
        numbers[index] = at >> 12;
        at += kPage, left -= kPage;
    }
    gWiring.give();
    bool kept = false;
    if (result == kIOReturnSuccess) {
        uint64_t mapped = 0, low = 0;
        for (uint32_t index = 0; index < count; index++) low += numbers[index] >= fLowFirst && numbers[index] - fLowFirst < fLowPages;
        gBlock.take();
        const bool was = parts->block->stuck();
        if (parts->block->map(count, numberAt, numbers, mapped)) {
            memory->retain();
            parts->own((mapped - parts->block->base()) / kUnitBytes, Owner {memory, count});
            *address = mapped;
            kept = true;
            fMapped += count, fMappedLow += low;
        } else if (parts->block->stuck()) {
            result = kIOReturnNotResponding;
            if (!was) {                             // the entries are written, and nobody knows whether the block has read them
                memory->retain();
                parts->lose();
                kept = true;
            }
        } else {
            result = kIOReturnNoResources;          // no addresses left, or a page whose number an entry cannot hold
        }
        gBlock.give();
    }
    kernelDataBack(numbers, count * sizeof(uint64_t));
    if (wired && !kept) {
        gWiring.take();
        memory->complete();
        gWiring.give();
    }
    return result;
}

IOReturn BroadcomBCM2712IOMMUDriver::unmap(uint64_t address)
{
    Parts *const parts = fParts;
    if (!parts) return kIOReturnBadArgument;
    IOMemoryDescriptor *memory = nullptr;
    IOReturn result = kIOReturnBadArgument;
    gBlock.take();
    const uint64_t base = parts->block->base();
    if (parts->block->stuck()) {
        result = kIOReturnNotResponding;
    } else if (address >= base && address - base < uint64_t(kPages) * kPage && (address - base) % kUnitBytes == 0) {
        const uint64_t unit = (address - base) / kUnitBytes;
        const Owner owner = parts->owner(unit);
        if (owner.memory) {
            if (parts->block->unmap(address, owner.count)) {
                memory = owner.memory;
                parts->own(unit, Owner());
                result = kIOReturnSuccess;
            } else {                                // it stays wired and ours, and its entry stays: the block may still reach it
                result = parts->block->stuck() ? kIOReturnNotResponding : kIOReturnInternalError;
            }
        }
    }
    const uint32_t strays = looked(parts);              // at the end of each mapping, as then the decoder is done with it
    gBlock.give();
    if (strays) warn(strays);
    if (memory) {
        gWiring.take();
        memory->complete();
        gWiring.give();
        memory->release();
    }
    return result;
}

/// With the block's lock held: has a device written to the page behind all free addresses since the last look? How many words; they are counted
uint32_t BroadcomBCM2712IOMMUDriver::looked(Parts *parts)
{
    const uint32_t strays = parts->block->strays();
    fStrays += strays;
    return strays;
}
/// Without the lock. The first few times only: whoever wants to know reads the count
void BroadcomBCM2712IOMMUDriver::warn(uint32_t strays)
{
    if (OSIncrementAtomic(&fWarned) < 8) PiError("A DEVICE WROTE OUTSIDE OF ITS MEMORY: %u words came into the page behind the free addresses. Whether it wrote elsewhere, too, is not known", strays);
}

/// The piece of memory below 1 GB, as the loader names it to the kernel: start and length, 64 bits each. Without it, or with anything else there, there is none
void BroadcomBCM2712IOMMUDriver::findLow()
{
    IORegistryEntry *chosen = IORegistryEntry::fromPath("IODeviceTree:/chosen");
    OSObject *object = chosen ? chosen->copyProperty("low-memory") : nullptr;
    OSData *piece = OSDynamicCast(OSData, object);
    uint64_t words[2] = {};
    if (piece && piece->getLength() == sizeof words) memcpy(words, piece->getBytesNoCopy(), sizeof words);
    if (words[0] % kPage == 0 && words[1] % kPage == 0) fLowFirst = words[0] / kPage, fLowPages = words[1] / kPage;
    OSSafeReleaseNULL(object);
    OSSafeReleaseNULL(chosen);
}

bool BroadcomBCM2712IOMMUDriver::serializeProperties(OSSerialize *serialize) const
{
    if (!gBlock.made()) return false;               // the registry can be read before start() has made the lock
    BroadcomBCM2712IOMMUDriver *const me = const_cast<BroadcomBCM2712IOMMUDriver *>(this);
    gBlock.take();
    const bool looks = fServes && fParts->layout.caught;
    const uint32_t now = looks ? me->looked(fParts) : 0;         // also while something is mapped, and behind a block that is stuck
    const uint32_t touched = looks ? fParts->block->touched() : 0;
    const uint64_t failed = looks ? fParts->machine->fAsked - fParts->machine->fDone : 0;
    const uint64_t mapped = fMapped, low = fMappedLow, strays = fStrays;
    gBlock.give();
    if (now) me->warn(now);
    if (looks) {                                    // absent: nobody looks, which is not the same as 0
        me->setProperty("words written outside of any mapping", strays, 64);
        me->setProperty("words in the page that the start names", touched, 32);
        me->setProperty("looks and stores that the kernel did not make", failed, 64);       // not 0: then the two above say nothing
    }
    me->setProperty("pages mapped since the start", mapped, 64);
    me->setProperty("of these in the low memory", low, 64);
    me->setProperty("pages of low memory that the tree names", fLowPages, 64);   // the kernel may have left them: then none is mapped
    return IOService::serializeProperties(serialize);
}

IOReturn BroadcomBCM2712IOMMUDriver::callPlatformFunction(const OSSymbol *functionName, bool waitForFunction, void *param1, void *param2, void *param3, void *param4)
{
    if (functionName && functionName->isEqualTo(kBroadcomBCM2712IOMMUMap)) return map(static_cast<IOMemoryDescriptor *>(param1), static_cast<uint64_t *>(param2));
    if (functionName && functionName->isEqualTo(kBroadcomBCM2712IOMMUUnmap)) return param1 ? unmap(*static_cast<uint64_t *>(param1)) : kIOReturnBadArgument;
    if (functionName && functionName->isEqualTo(kBroadcomBCM2712IOMMUBegin)) return fFound ? begin() : kIOReturnNotReady;
    return IOService::callPlatformFunction(functionName, waitForFunction, param1, param2, param3, param4);
}

void BroadcomBCM2712IOMMUDriver::free()
{
    if (fParts) delete fParts;
    fParts = nullptr;
    OSSafeReleaseNULL(fGuard);
    IOService::free();
}


// MARK: Start

bool BroadcomBCM2712IOMMUDriver::start(IOService *provider)
{
    PiLogStart();
    Layout layout;
    const BCM2712Choice::Choice choice = BCM2712Choice::choose("iommu", provider);
    const bool only = choice == BCM2712Choice::Choice::map;                 // iommu=map: all that comes before the first access, and no access. For a simulator
    if (choice == BCM2712Choice::Choice::off) return false;
    // Only the decoder's block
    OSData *reg = OSDynamicCast(OSData, provider->getProperty("reg"));
    if (!reg || !isDecodersBlock(reg->getBytesNoCopy(), reg->getLength())) {
        PiBasic("this node is not the decoder's block: left alone");
        return false;
    }
    if (!only && choice != BCM2712Choice::Choice::work) {
        BCM2712_LEFT_ALONE(provider, choice);
        return false;
    }
    layout = BroadcomBCM2712IOMMU::decoderLayout();
    if (!layout.known()) {
        PiError("the layout of the block's table is not known: the block is left alone");
        return false;
    }
    if (!IOService::start(provider)) return false;
    findLow();
    if (only) {
        Parts *parts = Parts::assemble(layout);
        IOByteCount lengths[2] = {};
        const bool good = parts && parts->ranges[0]->getPhysicalSegment(0, &lengths[0], kIOMemoryMapperNone) == kSoC + kBlockPlace && parts->ranges[0]->getLength() == kRegisters
            && parts->ranges[1]->getPhysicalSegment(0, &lengths[1], kIOMemoryMapperNone) == kSoC + kCachePlace && parts->ranges[1]->getLength() == kRegisters && !parts->machine->fWritten;
        if (parts) delete parts;
        // Two accesses to ordinary memory, for the lines that a start writes to the log
        uint32_t memory[kRegisters / 4] = {};
        memory[0x38 / 4] = 0x1234;
        HardwareMachine ordinary(memory, memory);
        ordinary.read(Where::block, 0x38);
        ordinary.write(Where::cache, 0, 1);
        PiBasic("MAP: %s; no register was touched", good ? "RIGHT, the table made, the block's registers and the cache unit's mapped" : "WRONG");
        return true;                                // and it offers nothing: registerService() is not called
    }
    // The service is offered when the guard's is there: found(). Nothing waits for it here, as this is a thread of the kernel's matching
    PiBasic("waits for the watchdog's guard");
    OSDictionary *matching = serviceMatching(kBCM2712GuardClass);
    if (matching) fNotifier = addMatchingNotification(gIOFirstMatchNotification, matching, [](void *me, void *, IOService *service, IONotifier *) {
        static_cast<BroadcomBCM2712IOMMUDriver *>(me)->found(service);
        return true;
    }, this);
    OSSafeReleaseNULL(matching);
    if (fNotifier) return true;
    IOService::stop(provider);
    return false;
}

void BroadcomBCM2712IOMMUDriver::stop(IOService *provider)
{
    if (fNotifier) fNotifier->remove();             // it waits for found(), if that is under way
    fNotifier = nullptr;
    IOService::stop(provider);
}

/// The guard's service has come: whoever needs the block can find the service, and start the block. NOTHING IS TOUCHED BEFORE SOMEBODY ASKS FOR IT
void BroadcomBCM2712IOMMUDriver::found(IOService *guard)
{
    if (!OSCompareAndSwap(0, 1, &fFound)) return;
    guard->retain();                                // given back in free()
    fGuard = guard;
    PiBasic("the decoder's block is not touched before the decoder's driver asks for it");
    registerService();
}

/// kBroadcomBCM2712IOMMUBegin: the clock on, the guard set, the block started, the guard taken back. Once: what went wrong is not tried again
IOReturn BroadcomBCM2712IOMMUDriver::begin()
{
    if (!OSCompareAndSwap(0, 1, &fAsked)) return kIOReturnBusy;
    BCM2712PiFirmware firmware;
    BCM2712PiGuard watchdog;
    watchdog.service = fGuard, watchdog.holder = this;
    BCM2712Power power(firmware, watchdog);
    const bool on = power.begin();
    for (uint32_t k = 0; const BCM2712Clock::Said *one = power.said(k); k++)
        PiDetail("the clock, question 0x%x: %s {%u, %u, %u}", one->tag, one->came ? "answered" : "NO ANSWER", one->words[0], one->words[1], one->words[2]);
    if (!on || !power.enter()) {
        PiError("%s: the block is left alone", on ? "no guard" : "the decoder's clock is not known to be on");
        return kIOReturnNotReady;
    }
    fParts = Parts::make(BroadcomBCM2712IOMMU::decoderLayout());
    if (fParts) static_cast<HardwareMachine *>(fParts->machine)->fTell = false;
    if (!power.leave()) PiError("THE WATCHDOG COULD NOT BE TAKEN BACK: this Pi will start anew");
    if (!fParts) {
        PiError("the decoder's block: not started");
        return kIOReturnNotResponding;
    }
    PiBasic("the decoder's block: started, device addresses from 0x%llx", fParts->block->base());
    gBlock.take();
    fServes = true;
    gBlock.give();
    return kIOReturnSuccess;
}
