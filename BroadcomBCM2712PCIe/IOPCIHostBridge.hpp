//
//  IOPCIHostBridge.hpp
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Declarations of interfaces of Apple's. Our own text here is under the Apache License 2.0; CREDITS.md says where each declaration comes from.
//
//  Apple's class for the top of a PCI domain, in IOPCIFamily, the same in macOS 26.5 (25F71), 26.7.5 (25G450) and 27.3.1 (26C91). Its superclass IOPCIBridge has a public header, this one
//  has not. Apple exports the class, and its own PCIe drivers are subclasses of it too. What is here are names, order and size, as they are in
//  the KDK's binary; Tools/PCIe/check-kext.py compares them with it at every build that has ../Shared and Apple's Kernel Debug Kit (KDK).
//
//  What its code does: probe() makes the domain's shared data, start() adds the bridge to the configurator, which finds the devices and gives
//  them addresses out of the ranges that configure() has added, and publishes them.
//

#ifndef IOPCIHostBridge_hpp
#define IOPCIHostBridge_hpp

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Winconsistent-missing-override"
#pragma clang diagnostic ignored "-Woverloaded-virtual"
#pragma clang diagnostic ignored "-Wdocumentation"
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/pci/IOPCIBridge.h>

class IOPCIHostBridgeData;

class IOPCIHostBridge : public IOPCIBridge {
    OSDeclareDefaultStructors(IOPCIHostBridge)

public:
    bool start(IOService *provider) override;
    void free() override;
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool configure(IOService *provider) override;

    IOPCIHostBridgeData *bridgeData;
    uint32_t _domainId;

protected:
    // Apple has these two in its header, so that they are not exported.
    IOReturn setLinkSpeed(tIOPCILinkSpeed, bool) override { return kIOReturnUnsupported; }
    IOReturn getLinkSpeed(tIOPCILinkSpeed *) override { return kIOReturnUnsupported; }

private:
    IONotifier *_publishNotifier;
};
static_assert(sizeof(IOPCIHostBridge) == 0xb8, "not the size that Apple's has");

#pragma clang diagnostic pop

#endif /* IOPCIHostBridge_hpp */
