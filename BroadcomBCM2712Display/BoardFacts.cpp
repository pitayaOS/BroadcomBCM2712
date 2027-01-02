//
//  BoardFacts.cpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include <IOKit/IOCatalogue.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSContainers.h>
#include "BoardFacts.hpp"

namespace {

using Display::Board, Display::Chip;

constexpr const char *kMetal = "MetalPluginName";             // what a driver for a GPU has in its personality, and so in the registry

const char *bytesOf(const OSData *data) { return data != nullptr ? static_cast<const char *>(data->getBytesNoCopy()) : nullptr; }
uint32_t sizeOf(const OSData *data) { return data != nullptr ? data->getLength() : 0; }

/// Calls `visit` with each node beside the driver's own, until it says true
template <typename Visit>
bool anyBeside(IOService *provider, Visit visit)
{
    IORegistryEntry *const chip = provider->getParentEntry(gIODTPlane);
    OSIterator *all = chip != nullptr ? chip->getChildIterator(gIODTPlane) : nullptr;
    bool isFound = false;
    while (OSObject *const next = !isFound && all != nullptr ? all->getNextObject() : nullptr) {
        if (auto *const node = OSDynamicCast(IORegistryEntry, next)) {
            isFound = visit(node);
        }
    }
    OSSafeReleaseNULL(all);
    return isFound;
}

/// If nodes contradict each other nobody knows
Chip chipByTree(IOService *provider)
{
    Chip chip = Chip::unknown;
    bool isDoubtful = false;
    anyBeside(provider, [&](IORegistryEntry *node) {
        OSObject *value = node->copyProperty("pin-layout");
        const auto *const data = OSDynamicCast(OSData, value);
        if (data != nullptr) {
            const Chip said = Board::chipOf(bytesOf(data), sizeOf(data));
            isDoubtful = isDoubtful || (chip != Chip::unknown && said != chip);
            chip = said;
        }
        OSSafeReleaseNULL(value);
        return false;
    });
    return isDoubtful ? Chip::unknown : chip;
}

/// Held, or null
IORegistryEntry *copyNodeNamed(IOService *provider, const OSString *name)
{
    IORegistryEntry *found = nullptr;
    if (name != nullptr) {
        anyBeside(provider, [&](IORegistryEntry *node) {
            OSObject *value = node->copyProperty("compatible");
            const auto *const data = OSDynamicCast(OSData, value);
            const bool is = Board::hasName(bytesOf(data), sizeOf(data), name->getCStringNoCopy());
            OSSafeReleaseNULL(value);
            if (is) {
                node->retain();
                found = node;
            }
            return is;
        });
    }
    return found;
}

/// The node of the graphics chip, if the catalogue has a driver for it that offers Metal. The catalogue has the drivers of the whole kernel collection before the first one is started, so this driver need not wait for that one.
/// Apple's drivers for GPUs of other Macs are in it, too; their nodes are not in the tree. Held, or null
IORegistryEntry *copyGraphicsNode(IOService *provider)
{
    OSDictionary *wanted = OSDictionary::withCapacity(1);
    OSString *kind = OSString::withCString("IOPlatformDevice");
    SInt32 generation = 0;
    OSOrderedSet *drivers = wanted != nullptr && kind != nullptr && wanted->setObject("IOProviderClass", kind) ? gIOCatalogue->findDrivers(wanted, &generation) : nullptr;
    IORegistryEntry *node = nullptr;
    for (unsigned i = 0; drivers != nullptr && node == nullptr && i < drivers->getCount(); i++) {
        const auto *const driver = OSDynamicCast(OSDictionary, drivers->getObject(i));
        if (driver == nullptr || driver->getObject(kMetal) == nullptr) {
            continue;
        }
        const OSObject *const names = driver->getObject("IONameMatch");
        const auto *const several = OSDynamicCast(OSArray, names);
        node = copyNodeNamed(provider, OSDynamicCast(OSString, names));
        for (unsigned k = 0; several != nullptr && node == nullptr && k < several->getCount(); k++) {
            node = copyNodeNamed(provider, OSDynamicCast(OSString, several->getObject(k)));
        }
    }
    OSSafeReleaseNULL(drivers);
    OSSafeReleaseNULL(kind);
    OSSafeReleaseNULL(wanted);
    return node;
}

/// Whether a driver that offers Metal is at this node, and what it says: GraphicsWait::sees()
bool hasDriver(IORegistryEntry *node, int &says)
{
    OSIterator *all = node->getChildIterator(gIOServicePlane);
    bool isThere = false;
    while (OSObject *const next = all != nullptr ? all->getNextObject() : nullptr) {
        auto *const driver = OSDynamicCast(IOService, next);
        OSObject *metal = driver != nullptr ? driver->copyProperty(kMetal) : nullptr;
        if (metal != nullptr) {
            OSObject *said = driver->copyProperty("GPUDrawsWindowServer");
            const auto *const word = OSDynamicCast(OSBoolean, said);
            isThere = true;
            says = word != nullptr ? word->isTrue() : says;
            OSSafeReleaseNULL(said);
        }
        OSSafeReleaseNULL(metal);
    }
    OSSafeReleaseNULL(all);
    return isThere;
}

/// The property of a node, of at least so many bytes, for `is` to look at. False if it is not there
template <typename Is>
bool hasProperty(const char *path, const char *name, uint32_t least, Is is)
{
    IORegistryEntry *node = IORegistryEntry::fromPath(path, gIODTPlane);
    OSObject *value = node != nullptr ? node->copyProperty(name) : nullptr;
    const auto *const data = OSDynamicCast(OSData, value);
    const bool result = data != nullptr && data->getLength() >= least && is(bytesOf(data), sizeOf(data));
    OSSafeReleaseNULL(value);
    OSSafeReleaseNULL(node);
    return result;
}

} // namespace

bool Display::isRecovery()
{
    return hasProperty("/chosen", "osenvironment", 1, [](const char *text, uint32_t bytes) { return Board::hasName(text, bytes, "recoveryos"); });
}

bool Display::isAfterInstalling()
{
    return Board::isAfterInstallation(PE_boot_args());
}

Board Display::boardFacts(IOService *provider)
{
    Board board;
    board.chip = chipByTree(provider);
    IORegistryEntry *graphics = copyGraphicsNode(provider);
    board.hasGraphics = graphics != nullptr;
    OSSafeReleaseNULL(graphics);
    board.isAfterInstalling = isAfterInstalling();
    board.isRecovery = isRecovery();
    const auto hasSize = [](const char *place, uint32_t) {
        uint64_t size = 0;
        memcpy(&size, place + 8, sizeof(size));         // 0: the loader has left the place empty
        return size != 0;
    };
    board.isInMemory = hasProperty("/chosen/memory-map", "RAMDisk", 16, hasSize) || hasProperty("/chosen/memory-map", "PiDisk", 16, hasSize);          // the second is planckBoot's name for Recovery's disk
    board.hasRegion = hasProperty("/vram", "reg", 12, [](const char *place, uint32_t) {
        uint32_t size = 0;
        memcpy(&size, place + 8, sizeof(size));
        return size != 0;
    });
    return board;
}

Display::Graphics Display::graphicsSays(IOService *provider)
{
    GraphicsWait wait;
    for (;;) {
        IORegistryEntry *node = copyGraphicsNode(provider);             // anew each time: the kernel puts a service in the place of the tree's entry
        auto *const service = OSDynamicCast(IOService, node);
        int says = -1;
        const bool isQuiet = service != nullptr && (service->getState() & kIOServiceMatchedState) != 0 && service->getBusyState() == 0;       // before the look for its driver, which could end in between
        const bool isThere = service != nullptr && hasDriver(service, says), isOver = wait.sees(isQuiet, isThere, says);
        OSSafeReleaseNULL(node);
        if (isOver) {
            return wait.answer();
        }
        IOSleep(GraphicsWait::kMilliseconds);
    }
}
