//
//  BroadcomBCM2712PCIe.hpp
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  A PCI Express host of the BCM2712 as the top of a PCI domain, for Apple's IOPCIFamily: the external lane of the Raspberry Pi 5, where its
//  NVMe drive is. NOT the lane that RP1 is on: the firmware leaves that one running, and other drivers reach RP1 through it.
//
//  It sets up the whole controller itself, as EDK2 does for the Pi 5, whatever the firmware has left: also when it never touched this lane, as
//  when the Pi starts from its SD card. The window for processors is the node's `ranges`; devices reach all memory at its own addresses.
//
//  The device tree's node. It is at the top of the tree and not under arm-io, whose `ranges` IOKit would apply to every address here:
//    compatible        "brcm,bcm2712-pcie"
//    registers         physical address and size of the controller, 64 bits each, the low half first. Only the external lane's is taken
//    look-only         the driver logs the controller's registers, changes nothing, and does not start
//    identify-only     the driver lets the drive out of reset, reads its IDs, puts it back into reset, and does not start
//    max-link-speed    the highest generation allowed, 1 to 3; absent: 2
//    ecam              for QEMU: `registers` is a block with 4 KiB for each function instead
//    ranges            what a device's addresses are to a processor: PCI's three cells, two for the processor's address, two for the size
//    #address-cells    3
//    #size-cells       2
//    interrupts        INTA to INTD, levels
//

#ifndef BroadcomBCM2712PCIe_hpp
#define BroadcomBCM2712PCIe_hpp

#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include "ConfigSpace.hpp"
#include "Controller.hpp"
#include "IOPCIHostBridge.hpp"
#include "Link.hpp"
#include "Pause.hpp"

class BroadcomBCM2712PCIe : public IOPCIHostBridge {
    OSDeclareDefaultStructors(BroadcomBCM2712PCIe)

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool configure(IOService *provider) override;
    void free() override;
    /// "Link Speed", from 1 to what the node allows, asked by an administrator: trains the link again. For measurements.
    IOReturn setProperties(OSObject *properties) override;
    /// macOS 27 and its SDK have one for IOPCIBridge, which macOS 26 does not have: without this one here the kext would link to it, and fit only 27. IOPCIFamily itself asks
    /// for it only in the tests that its own debugging commands run.
    IOWorkLoop *getWorkLoop() const override { return IOService::getWorkLoop(); }
    IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4) override;

    IODeviceMemory *ioDeviceMemory() override { return nullptr; }        // no I/O space
    UInt8 firstBusNum() override { return 0; }
    UInt8 lastBusNum() override;
    IOPCIAddressSpace getBridgeSpace() override;

    UInt32 configRead32(IOPCIAddressSpace space, UInt8 offset) override;
    UInt16 configRead16(IOPCIAddressSpace space, UInt8 offset) override;
    UInt8 configRead8(IOPCIAddressSpace space, UInt8 offset) override;
    void configWrite32(IOPCIAddressSpace space, UInt8 offset, UInt32 data) override;
    void configWrite16(IOPCIAddressSpace space, UInt8 offset, UInt16 data) override;
    void configWrite8(IOPCIAddressSpace space, UInt8 offset, UInt8 data) override;

private:
    /// What Controller.hpp asks for
    struct Hardware {
        volatile UInt8 *base;

        uint32_t read(uint32_t offset) { return *reinterpret_cast<volatile UInt32 *>(base + offset); }
        void write(uint32_t offset, uint32_t value)
        {
            *reinterpret_cast<volatile UInt32 *>(base + offset) = value;
            __asm__ volatile("dsb sy" ::: "memory");
        }
        void sleep(uint32_t milliseconds) { IOSleep(milliseconds); }
        void delay(uint32_t microseconds) { IODelay(microseconds); }
        void wrote(uint32_t offset, uint32_t before, uint32_t wanted, uint32_t now);
    };

    /// What Link.hpp asks for: the configuration spaces of the root port and of the drive
    struct Ports {
        BroadcomBCM2712PCIe *bridge;
        IOPCIAddressSpace space[2];

        IOPCIAddressSpace at(PCIe::End end, uint32_t offset) const
        {
            IOPCIAddressSpace s = space[static_cast<int>(end)];
            s.es.registerNumExtended = offset >> 8;
            return s;
        }
        uint32_t read(PCIe::End end, uint32_t offset) { return bridge->configRead32(at(end, offset), static_cast<UInt8>(offset)); }
        void write16(PCIe::End end, uint32_t offset, uint16_t value) { bridge->configWrite16(at(end, offset), static_cast<UInt8>(offset), value); }
        void write32(PCIe::End end, uint32_t offset, uint32_t value) { bridge->configWrite32(at(end, offset), static_cast<UInt8>(offset), value); }
        void sleep(uint32_t milliseconds) { IOSleep(milliseconds); }
    };

    template <typename T> T access(IOPCIAddressSpace space, UInt8 offset, const T *data);
    static void look(IOService *provider);
    static void identify(IOService *provider);
    static IOMemoryMap *mapRegisters(IOService *provider);
    bool takeOver(IOService *provider, const PCIe::Memory &memory);
    static bool kernelMemory(PCIe::Memory &memory);
    bool rangesClearOf(IOService *provider, const PCIe::Memory &memory);
    static bool nodeWindow(IOService *provider, PCIe::Window &window);
    bool addRanges(IOService *provider);
    IOReturn setInterrupt(IOService *nub, UInt32 line);
    void startWatching();
    void watch(IOTimerEventSource *timer);
    void watchLink();
    static IOReturn hearOfSleep(void *target, void *, UInt32 type, IOService *, void *argument, vm_size_t size);
    void publishLink();
    IOReturn changeSpeed(uint32_t speed);

    PCIe::Controller<Hardware> _controller;
    IOMemoryMap *_registers;
    IOSimpleLock *_lock;                ///< The index register and what it shows belong together
    UInt32 _buses;                      ///< In the block; 0 for the BCM2712's own controller
    IOWorkLoop *_watchLoop;
    IOTimerEventSource *_watchTimer;
    PCIe::Pause _pause;                 ///< While the computer sleeps
    IONotifier *_sleepNotice;
    PCIe::Watched _seen;                ///< What watch() saw last
    bool _hasSeen;
    PCIe::Link<Ports> _link;
    UInt32 _triesFailed;                ///< Until the link was up at the start
    UInt32 _speedAllowed, _speedWanted; ///< Generations: by the node; now, after a fallback or by setProperties()
    UInt32 _linkLooks;                  ///< watch() has tried to find the link's registers so often
    bool _saidErrors, _fellBack;
};

#endif /* BroadcomBCM2712PCIe_hpp */
