//
//  Hardware.hpp
//  BroadcomBCM2712HEVC
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The machine below the core (Decoder.hpp): memory that the decoder reaches through its IOMMU block (BroadcomBCM2712IOMMU), what the processor's caches need before
//  and after a step, and the time that a step may take. The registers and the interrupt themselves are behind a small class of their own (Registers). Here they are the
//  chip's (ChipRegisters, in BroadcomBCM2712HEVC.cpp); a build for our tests, which is not in this repository, has a pretended decoder in their place.
//
//  THE DECODER GETS NO ADDRESS THAT THE IOMMU'S KEXT HAS NOT GIVEN. Without that kext there is no machine, and nothing here can make an address by itself.
//
//  Caches: the device tree that the Pi's firmware hands over does not mark the decoder as coherent, so it does not see the processor's caches. What we have written is
//  stored to memory before a step begins, and what the decoder has written is read from memory: the processor's copies of it are thrown away first. The processor never
//  writes to a picture after it was made, so no copy of ours can fall onto the decoder's work later. On a Raspberry Pi 5 this was enough: with an earlier version of this
//  driver all 4,338 pictures of 158 test films were the same as a reference decoder's, to the last bit.
//
#pragma once
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <kern/sched_prim.h>
#include "../BroadcomBCM2712IOMMU/BroadcomBCM2712IOMMU.hpp"
#include "../BroadcomBCM2712IOMMU/Power.hpp"
#include "BroadcomBCM2712HEVC.hpp"

/// The end of a step: raised by the interrupt, waited for by the driver's thread, which has a time limit
class Ended
{
public:
    ~Ended() { if (fLock) IOSimpleLockFree(fLock); }
    bool begin() { return (fLock = IOSimpleLockAlloc()) != nullptr; }
    /// From here on only a new raise() counts
    void arm() { set(false); }
    /// In the interrupt, or from any thread
    void raise() { set(true); }
    /// False: it did not come in this time
    bool wait(uint32_t milliseconds)
    {
        uint64_t until = 0;
        clock_interval_to_deadline(milliseconds, 1000000, &until);
        for (bool late = false;;) {                 // the look and the going to sleep are one thing under the lock, so no interrupt can fall between them
            const IOInterruptState state = IOSimpleLockLockDisableInterrupt(fLock);
            const bool came = fCame;
            if (!came && !late) assert_wait_deadline(&fCame, THREAD_UNINT, until);
            IOSimpleLockUnlockEnableInterrupt(fLock, state);
            if (came || late) return came;
            late = thread_block(THREAD_CONTINUE_NULL) == THREAD_TIMED_OUT;          // then once more a look, and no more
        }
    }

private:
    IOSimpleLock *fLock = nullptr;
    bool fCame = false;                             // with the lock

    void set(bool came)
    {
        const IOInterruptState state = IOSimpleLockLockDisableInterrupt(fLock);
        fCame = came;
        if (came) thread_wakeup(&fCame);
        IOSimpleLockUnlockEnableInterrupt(fLock, state);
    }
};

/// The decoder's registers and its interrupt
class Registers
{
public:
    virtual ~Registers() = default;
    virtual const char *name() const = 0;
    virtual const char *fault() const { return nullptr; }
    virtual void write(uint32_t range, uint32_t place, uint32_t value) = 0;
    virtual uint32_t read(uint32_t range, uint32_t place) = 0;
    virtual void expect() = 0;                      ///< a step is about to be started: only an interrupt from here on is its end
    virtual bool wait(uint32_t milliseconds) = 0;   ///< for that interrupt
    // For the pretended decoder of our tests, which has to know of the memory. The chip needs none of it
    virtual bool made(uint32_t, IOMemoryDescriptor *, uint64_t) { return true; }    ///< memory number n is there, and the core asked for so many bytes of it. False: no room for it
    virtual void gone(uint32_t, uint64_t) {}        ///< it is about to be released, and was at this device address (0: never at one)
    virtual void stored(uint32_t, const uint8_t *, uint64_t) {}             ///< it was stored from the processor's caches to memory
    virtual void loaded(uint32_t, uint8_t *, uint64_t) {}                   ///< the processor will see it as it is in memory
    virtual IOMemoryDescriptor *log() { return nullptr; }
    virtual IOReturn test(uint32_t, const uint64_t *, uint64_t *) { return kIOReturnUnsupported; }

    void *operator new(size_t size) { return IOMallocZero(size); }
    void operator delete(void *p, size_t size) { IOFree(p, size); }
};

class HardwareMachine final : public KernelMachine
{
public:
    // The longest first step in the recordings took 26.5 ms, the longest second step 15.2 ms. The 500 ms (kPatience) are our own choice
    enum : uint32_t { kPatience = 500, kLive = 512 };
    struct Live {
        BroadcomBCM2712HEVC::Buffer buffer;                 // as the core has it
        IOBufferMemoryDescriptor *memory;
        BroadcomBCM2712HEVC::Use use;
    };

    /// Has the registers from here on. iommu: retained
    HardwareMachine(Registers *registers, IOService *iommu) : fRegisters(registers), fIOMMU(iommu) { iommu->retain(); }
    /// What a decoder that is stuck may still reach stays as it is, for good: mapped, wired and nobody else's
    ~HardwareMachine() override
    {
        for (Live &one : fLive) {
            if (!one.buffer.made() || fStuck) continue;
            BroadcomBCM2712HEVC::Buffer buffer = one.buffer;
            unmake(buffer);
        }
        delete fRegisters;
        fIOMMU->release();
    }
    bool begin() override { return true; }
    const char *name() const override { return fRegisters->name(); }
    const char *fault() const override { return fStuck && !fRegisters->fault() ? "a step had no end in its time" : fRegisters->fault(); }
    bool silent() const override { return fSilent; }
    IOMemoryDescriptor *log() override { return fRegisters->log(); }
    IOReturn test(uint32_t call, const uint64_t *in, uint64_t *out) override
    {
        const IOReturn result = fRegisters->test(call, in, out);
        if (result == kIOReturnSuccess && call == kTestState) out[kTestBuffers] = uint64_t(fCount), out[kTestBytes] = uint64_t(fBytes);
        return result;
    }
    void times(StepTimes &times) const override { times = fTimes; }

    bool make(uint64_t bytes, BroadcomBCM2712HEVC::Use use, BroadcomBCM2712HEVC::Buffer &buffer) override
    {
        const uint64_t whole = round_page(bytes);
        uint32_t place = 0;
        while (place < kLive && fLive[place].buffer.made()) place++;
        if (place == kLive || whole < bytes || whole == 0) return false;
        IOBufferMemoryDescriptor *memory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionInOut, whole, page_size);
        if (!memory) return false;
        uint64_t address = 0;
        // All 0, and so in memory, before the decoder can reach it: what was in these pages before is nobody's business, and no old copy of ours may fall onto a picture
        bzero(memory->getBytesNoCopy(), whole);
        if (!fRegisters->made(place, memory, bytes)) {
            memory->release();
            return false;
        }
        store(place, memory);
        const IOReturn mapped = fIOMMU->callPlatformFunction(kBroadcomBCM2712IOMMUMap, false, memory, &address, nullptr, nullptr);
        fSilent |= mapped == kIOReturnNotResponding;
        if (mapped != kIOReturnSuccess || address == 0) {
            fRegisters->gone(place, 0);
            memory->release();                      // if the block has fallen silent, its kext keeps this memory
            return false;
        }
        buffer.address = address;
        buffer.bytes = static_cast<uint8_t *>(memory->getBytesNoCopy());
        buffer.length = whole;
        buffer.owner = memory;
        fLive[place] = { buffer, memory, use };
        OSIncrementAtomic(&fCount);
        OSAddAtomic64(SInt64(whole), &fBytes);
        return true;
    }

    void unmake(BroadcomBCM2712HEVC::Buffer &buffer) override
    {
        const uint32_t place = named(buffer.address);
        if (place < kLive) {
            Live &one = fLive[place];
            uint64_t address = one.buffer.address;
            // If the block does not take it back, the decoder may still reach these pages: they stay ours for good
            const IOReturn unmapped = fIOMMU->callPlatformFunction(kBroadcomBCM2712IOMMUUnmap, false, &address, nullptr, nullptr, nullptr);
            fSilent |= unmapped == kIOReturnNotResponding;
            if (unmapped == kIOReturnSuccess) {
                OSDecrementAtomic(&fCount);
                OSAddAtomic64(-SInt64(one.buffer.length), &fBytes);
                fRegisters->gone(place, one.buffer.address);
                one.memory->release();
                one = Live();
            }
        }
        buffer = BroadcomBCM2712HEVC::Buffer();
    }

    void write(uint32_t range, uint32_t place, uint32_t value) override
    {
        const bool one = range == 0 && place == 0x6c, two = range == 0 && place == 0x8010;
        if (range == 0 && place >= 0x8018 && place <= 0x8024) {             // where the picture goes: two of these four are addresses (>> 6)
            const uint32_t at = named(uint64_t(value) << 6);
            if (at < kLive && fLive[at].use == BroadcomBCM2712HEVC::Use::luma) fPicture[0] = at + 1;
            if (at < kLive && fLive[at].use == BroadcomBCM2712HEVC::Use::chroma) fPicture[1] = at + 1;
        }
        if (one) {                                  // the list, and the film's bytes that it leads to
            for (uint32_t k = 0; k < kLive; k++)
                if (fLive[k].buffer.made() && (fLive[k].use == BroadcomBCM2712HEVC::Use::list || fLive[k].use == BroadcomBCM2712HEVC::Use::data)) store(k, fLive[k].memory);
        }
        if (one || two) {
            fStep = one ? 1 : 2;
            fRegisters->expect();
            fBegan = mach_absolute_time();
        }
        fRegisters->write(range, place, value);
    }
    uint32_t read(uint32_t range, uint32_t place) override { return fRegisters->read(range, place); }

    bool wait() override
    {
        if (fStep == 0 || fStuck || !fRegisters->wait(kPatience)) {
            fStuck = true;
            return false;
        }
        const uint64_t took = mach_absolute_time() - fBegan;
        const uint32_t step = fStep - 1;
        fTimes.count[step]++, fTimes.ticks[step] += took;
        if (took > fTimes.longest[step]) fTimes.longest[step] = took;
        if (fStep == 2) {
            for (uint32_t &picture : fPicture) {
                if (picture) load(picture - 1);
                picture = 0;
            }
        }
        fStep = 0;
        return true;
    }

private:
    Registers *fRegisters;
    IOService *fIOMMU;
    Live fLive[kLive] = {};
    uint32_t fPicture[2] = {};                      // where the picture of the step to come goes: the place in fLive, and one more
    uint32_t fStep = 0;                             // that was started: 1 or 2
    uint64_t fBegan = 0;
    bool fSilent = false;                               // the IOMMU's block has fallen silent: nothing can be mapped any more
    bool fStuck = false;
    StepTimes fTimes = {};
    SInt32 fCount = 0;                              // these two are for Test.h, and read by another thread
    SInt64 fBytes = 0;

    uint32_t named(uint64_t address) const
    {
        for (uint32_t k = 0; k < kLive; k++) if (fLive[k].buffer.made() && fLive[k].buffer.address == address) return k;
        return kLive;
    }
    void store(uint32_t place, IOBufferMemoryDescriptor *memory)
    {
        memory->performOperation(kIOMemoryIncoherentIOStore, 0, memory->getLength());
        fRegisters->stored(place, static_cast<const uint8_t *>(memory->getBytesNoCopy()), memory->getLength());
    }
    void load(uint32_t place)
    {
        IOBufferMemoryDescriptor *memory = fLive[place].memory;
        memory->performOperation(kIOMemoryIncoherentIOFlush, 0, memory->getLength());
        fRegisters->loaded(place, static_cast<uint8_t *>(memory->getBytesNoCopy()), memory->getLength());
    }
};
