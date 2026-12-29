//
//  BroadcomBCM2712IOMMU.hpp
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The kext for one IOMMU block of the BCM2712: the decoder's, at 0x10_0000_5100, and no other. What it offers is small on purpose: a device
//  address for these pages, and to take it back. The table then leads the device behind the block to these pages, and from every address that
//  nobody was given to one page of this kext's own; a word that is written there is counted ("words written outside of any mapping" in the
//  registry). So a driver should go through it and not past it. Whether the block keeps to its table for every address is not known.
//
//  How another kext uses it, without linking against this one: it finds the service (class BroadcomBCM2712IOMMUDriver) and calls
//
//      service->callPlatformFunction(kBroadcomBCM2712IOMMUBegin, false, nullptr, nullptr, nullptr, nullptr);       // once: nothing is touched before it
//      uint64_t address = 0;
//      service->callPlatformFunction(kBroadcomBCM2712IOMMUMap, false, memory, &address, nullptr, nullptr);
//      ...
//      service->callPlatformFunction(kBroadcomBCM2712IOMMUUnmap, false, &address, nullptr, nullptr, nullptr);
//
//  memory: an IOMemoryDescriptor of whole pages of 4096 bytes, at most 768 MiB less the 16 KiB that stay free above it, mapped as a whole and in
//  its own order; of several ranges if each is whole pages. It is wired and kept by this kext from map to unmap, also when its owner lets go of
//  it meanwhile: the block reaches the pages for that long. The same memory may be mapped more than once, and by two threads at once. Both calls
//  may sleep. They are not for an interrupt.
//
//  WHAT THE CALLER MUST NOT DO while memory is mapped, and what this kext cannot notice:
//    - point the descriptor elsewhere (IOSubMemoryDescriptor::initSubRange and the like) or change its length. The kext keeps the descriptor, not
//      the pages: the block would go on reaching the pages of before, which nobody keeps or wires any more, and unmap would let go of pages that
//      were never mapped.
//    - call prepare() or complete() on it from another thread while one of the two calls runs for it or for memory that is made of it. Apple's
//      header says that prepare() is not thread safe. The kext makes its own prepare(), its reading of the pages and its complete() one at a
//      time, under a lock of its own; the owner's calls it cannot make wait.
//  It wires with the descriptor's own direction.
//
//  kIOReturnNotResponding: the block did not answer as in the recordings. It is not touched again, every later call fails, and what is mapped
//  stays mapped and wired for good, as nobody can say any more what the block reaches.
//
#pragma once
#include <IOKit/IOService.h>

#define kBroadcomBCM2712IOMMUBegin "BroadcomBCM2712IOMMUBegin"    // switches the clock on and starts the block. If it fails there is no block until macOS's next start
#define kBroadcomBCM2712IOMMUMap   "BroadcomBCM2712IOMMUMap"        // param1: IOMemoryDescriptor *; param2: uint64_t *, the device address of its first byte
#define kBroadcomBCM2712IOMMUUnmap "BroadcomBCM2712IOMMUUnmap"      // param1: uint64_t *, an address that kBroadcomBCM2712IOMMUMap gave

class IOMemoryDescriptor;

class BroadcomBCM2712IOMMUDriver : public IOService
{
    OSDeclareDefaultStructors(BroadcomBCM2712IOMMUDriver)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;
    using IOService::callPlatformFunction;          // the one that takes the name as a C string, which ends in this one
    IOReturn callPlatformFunction(const OSSymbol *functionName, bool waitForFunction, void *param1, void *param2, void *param3, void *param4) override;

    IOReturn map(IOMemoryDescriptor *memory, uint64_t *address);
    IOReturn unmap(uint64_t address);
    bool serializeProperties(OSSerialize *serialize) const override;    // with the two counts below, as they are then

    struct Parts;

private:
    Parts *fParts = nullptr;                        // the block with what belongs to it. Set once, by begin()
    // How many pages map() has mapped since the start, and how many of them lie in the piece of memory below 1 GB that the loader may have found
    // for macOS besides its own (/chosen/low-memory; no piece: length 0; one that the kernel did not take: no page of it ever comes here).
    // Counts only: no address leaves the kext. With the block's lock
    uint64_t fLowFirst = 0, fLowPages = 0;          // the piece, in pages. Set once, before the service can be found
    uint64_t fMapped = 0, fMappedLow = 0;
    void findLow();
    // With a table whose free addresses all lead to one page of ours (Layout::caught): how many words a device wrote there since the start. With
    // the block's lock
    uint64_t fStrays = 0;
    volatile SInt32 fWarned = 0;
    bool fServes = false;                           // fParts stays as it is from now on. Set once, by begin()
    uint32_t looked(Parts *parts);
    void warn(uint32_t strays);
    IONotifier *fNotifier = nullptr;                // for the guard's service (Power.hpp)
    IOService *fGuard = nullptr;                    // retained, once it has come
    volatile UInt32 fFound = 0, fAsked = 0;
    void found(IOService *guard);
    IOReturn begin();                               // kBroadcomBCM2712IOMMUBegin

};
