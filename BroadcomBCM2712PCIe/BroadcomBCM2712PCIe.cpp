//
//  BroadcomBCM2712PCIe.cpp
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include "BroadcomBCM2712PCIe.hpp"
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <pexpert/pexpert.h>
#include <os/log.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/RootDomain.h>

#define super IOPCIHostBridge
#define log(format, ...) IOLog("BroadcomBCM2712PCIe: " format "\n", ##__VA_ARGS__)
/// Each step of a start that goes well: only with the boot argument bcm2712-log=1, and when the drive is only identified
#define detail(format, ...) do { if (logsAll) { log(format, ##__VA_ARGS__); } } while (0)

/// From code that runs again and again: into the system's log only. IOLog also writes to the serial console, and whoever calls it waits for that
#define quietly(format, ...) os_log(OS_LOG_DEFAULT, "BroadcomBCM2712PCIe: " format, ##__VA_ARGS__)

static bool logsAll;

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

OSDefineMetaClassAndStructors(BroadcomBCM2712PCIe, IOPCIHostBridge)

IOService *BroadcomBCM2712PCIe::probe(IOService *provider, SInt32 *score)
{
    uint32_t all = 0;
    PE_parse_boot_argn("bcm2712-log", &all, sizeof(all));
    logsAll = all != 0;
    OSData *where = OSDynamicCast(OSData, provider->getProperty("registers"));
    if (where == nullptr || where->getLength() != 16) {
        log("the node has no `registers`");
        return nullptr;
    }
    // Behind the next controller is RP1, with USB, the network and the fan. A wrong number in the tree must not lead there.
    const UInt64 *range = static_cast<const UInt64 *>(where->getBytesNoCopy());
    if (provider->getProperty("ecam") == nullptr && (range[0] != PCIe::kExternalLane || range[1] != PCIe::kControllerSize)) {
        log("0x%llx is not the external lane's controller: left alone", range[0]);
        return nullptr;
    }
    if (provider->getProperty("look-only") != nullptr) {
        look(provider);
        return nullptr;
    }
    if (provider->getProperty("identify-only") != nullptr && provider->getProperty("ecam") == nullptr) {
        identify(provider);
        return nullptr;
    }
    return super::probe(provider, score);
}

IOMemoryMap *BroadcomBCM2712PCIe::mapRegisters(IOService *provider)
{
    const UInt64 *where = static_cast<const UInt64 *>(static_cast<OSData *>(provider->getProperty("registers"))->getBytesNoCopy());
    IOMemoryDescriptor *memory = IOMemoryDescriptor::withAddressRange(where[0], where[1], kIODirectionOutIn, nullptr);
    IOMemoryMap *map = memory != nullptr ? memory->map(kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(memory);
    return map;
}

void BroadcomBCM2712PCIe::look(IOService *provider)
{
    IOMemoryMap *map = mapRegisters(provider);
    if (map == nullptr) {
        log("the registers do not map");
        return;
    }
    log("only looking: nothing is written, and the driver does not start");
    Hardware hardware = { reinterpret_cast<volatile UInt8 *>(map->getVirtualAddress()) };
    for (UInt32 offset : PCIe::kTelling) {
        log("%04x = %08x", offset, hardware.read(offset));
        IOSleep(20);                    // the serial line gets it out, so that the log shows where a read did not come back
    }
    log("looked at %lu registers", sizeof(PCIe::kTelling) / sizeof(PCIe::kTelling[0]));
    map->release();
}

/// Called by start(), before the bridge is added to the configurator.
bool BroadcomBCM2712PCIe::configure(IOService *provider)
{
    const UInt64 *where = static_cast<const UInt64 *>(static_cast<OSData *>(provider->getProperty("registers"))->getBytesNoCopy());
    _registers = mapRegisters(provider);
    _lock = IOSimpleLockAlloc();
    if (_registers == nullptr || _lock == nullptr) {
        log("the registers do not map");
        return false;
    }
    _buses = provider->getProperty("ecam") != nullptr ? static_cast<UInt32>(where[1] >> 20) : 0;
    detail("registers at 0x%llx, %s", where[0], _buses != 0 ? "a block" : "a BCM2712's");
    OSData *speed = OSDynamicCast(OSData, provider->getProperty("max-link-speed"));
    _speedAllowed = _speedWanted = PCIe::speedAsked(speed != nullptr && speed->getLength() == 4 ? static_cast<const UInt32 *>(speed->getBytesNoCopy()) : nullptr);
    const OSData *ranges = OSDynamicCast(OSData, provider->getProperty("ranges"));
    if (const UInt32 bytes = ranges != nullptr ? ranges->getLength() : 0; !PCIe::areRangesUsable(bytes, _buses != 0)) {
        log("the node's `ranges` has %u bytes, and 28 are right, a single range: NOT STARTED, there is no drive", bytes);
        return false;
    }
    PCIe::Memory memory;
    if (!kernelMemory(memory)) {
        log("the kernel's memory is not known: not started");
        return false;
    }
    if (!rangesClearOf(provider, memory)) {
        return false;
    }
    if (_buses == 0 && !takeOver(provider, memory)) {
        return false;
    }
    if (!addRanges(provider) || !super::configure(provider)) {
        return false;
    }
    if (_buses != 0) {
        log("started, with a block of registers at 0x%llx", where[0]);          // takeOver() has said so for a BCM2712's
    }
    startWatching();
    return true;
}

/// Every second, what the root port and the drive say of errors and of the link: in the registry as "Watch", six words. The console has it when
/// there is an error at the first look, and when a new one appears; the system's log at each change that is not a matter of course, before and after. Nothing is cleared. A device's access that the root port does not take shows as "unsupported request" in its device status, an abort as a bit of a status; a link that goes down or
/// trains again, in the link's status and in the controller's own.
void BroadcomBCM2712PCIe::startWatching()
{
    _watchLoop = IOWorkLoop::workLoop();
    _watchTimer = _watchLoop != nullptr ? IOTimerEventSource::timerEventSource(this, OSMemberFunctionCast(IOTimerEventSource::Action, this, &BroadcomBCM2712PCIe::watch)) : nullptr;
    if (_watchTimer == nullptr || _watchLoop->addEventSource(_watchTimer) != kIOReturnSuccess) {
        log("watch: cannot start");
        return;
    }
    _sleepNotice = registerPrioritySleepWakeInterest(&hearOfSleep, this);
    if (_sleepNotice == nullptr) {
        log("watch: nobody tells when the computer sleeps");
    }
    setProperty("Too Many Link Errors", kOSBooleanFalse);                // somebody looks: without this BroadcomBCM2712NVMe does not let the link sleep
    _watchTimer->setTimeoutMS(1000);
}

/// From the root domain of IOKit's power management, with its lock: so nothing here takes one. Before the first driver goes to sleep, and when the last one is awake. A look that is under way is waited for. That is a fraction of a
/// millisecond, or some two seconds if it is just giving the link another speed. IOPCIFamily hears of it in the same way
IOReturn BroadcomBCM2712PCIe::hearOfSleep(void *target, void *, UInt32 type, IOService *, void *argument, vm_size_t size)
{
    BroadcomBCM2712PCIe *const me = static_cast<BroadcomBCM2712PCIe *>(target);
    const IOPMSystemCapabilityChangeParameters *const change = static_cast<const IOPMSystemCapabilityChangeParameters *>(argument);
    if (type != kIOMessageSystemCapabilityChange || change == nullptr || size < sizeof(*change)) {
        return kIOReturnSuccess;
    }
    const uint32_t flags = change->changeFlags;
    const PCIe::News news = PCIe::newsOf((flags & kIOPMSystemCapabilityWillChange) != 0, (flags & kIOPMSystemCapabilityDidChange) != 0, (change->fromCapabilities & kIOPMSystemCapabilityCPU) != 0,
        (change->toCapabilities & kIOPMSystemCapabilityCPU) != 0);
    if (news == PCIe::News::sleeps) {
        constexpr uint32_t kLongest = 3000;                             // milliseconds
        me->_pause.begin();
        for (uint32_t waited = 0; me->_pause.isBusy() && waited < kLongest; waited++) {
            IOSleep(1);
        }
    } else if (news == PCIe::News::isAwake) {
        me->_pause.end();
    }
    return kIOReturnSuccess;
}

static void logWatched(const char *when, const PCIe::Watched &w, bool isOnce = false)
{
    char text[192];
    snprintf(text, sizeof(text), "watch, %s: root port status %04x, below it %04x, device %04x, link %04x; the drive's status %04x; the controller's link %08x", when, w.port,
        w.below, w.device, w.link, w.drive, w.controller);
    if (isOnce) {
        log("%s", text);
    } else {
        quietly("%{public}s", text);
    }
}

void BroadcomBCM2712PCIe::watch(IOTimerEventSource *timer)
{
    if (!_pause.enter()) {
        timer->setTimeoutMS(1000);
        return;
    }
    if (_pause.isOver() && _link.isKnown() && !_link.begin()) {         // it clears the errors of the sleep, and the last looks. Without an answer it is looked for again, as at the start
        _linkLooks = 0;
    }
    IOPCIAddressSpace port, drive;
    port.bits = 0;
    for (UInt8 device = 0; device < 2; device++) {                  // the root port: 0:0:0 on the BCM2712, 0:1:0 in QEMU
        port.es.deviceNum = device;
        if (((configRead32(port, 0x0c) >> 16) & 0x7f) == 1) {
            break;
        }
    }
    drive.bits = 0;
    drive.es.busNum = (configRead32(port, 0x18) >> 8) & 0xff;
    UInt8 capability = configRead32(port, 0x34) & 0xfc;
    for (int i = 0; i < 16 && capability != 0 && (configRead32(port, capability) & 0xff) != 0x10; i++) {
        capability = (configRead32(port, capability) >> 8) & 0xfc;
    }
    const PCIe::Watched now = { configRead32(port, 0x04) >> 16, configRead32(port, 0x1c) >> 16, capability != 0 ? configRead32(port, capability + 0x08) >> 16 : 0,
        capability != 0 ? configRead32(port, capability + 0x10) >> 16 : 0, drive.es.busNum != 0 ? configRead32(drive, 0x04) >> 16 : 0,
        _buses == 0 ? _controller.hardware.read(PCIe::kStatus) : 0 };
    if (_hasSeen && !now.tellsTheSameAs(_seen)) {
        const bool isNewError = now.hasNewError(_seen);                 // on the console, too: the log lies on the drive that may just be lost
        logWatched("before", _seen, isNewError);
        logWatched("now", now, isNewError);
    } else if (!_hasSeen && (logsAll || now.hasError())) {
        logWatched("at first", now, true);
    }
    if (!_hasSeen || !(now == _seen)) {
        setProperty("Watch", const_cast<PCIe::Watched *>(&now), sizeof(now));
    }
    _seen = now;
    _hasSeen = true;
    if (!_link.isKnown() && now.drive != 0 && now.drive != 0xffff && _linkLooks < 5) {
        _linkLooks++;
        _link.ports = { this, { port, drive } };
        if (_link.begin()) {
            publishLink();
        } else if (_linkLooks == 5) {
            log("the link's errors cannot be counted: no registers for them");
            setProperty("Too Many Link Errors", kOSBooleanTrue);        // for whoever relies on the count: as good as too many
        }
    } else if (_link.isKnown()) {
        watchLink();
    }
    _pause.leave();
    timer->setTimeoutMS(1000);
}

/// Counts the link's errors. Above generation 2, too many of them bring it back to 2, also while macOS runs from the drive.
void BroadcomBCM2712PCIe::watchLink()
{
    using Found = PCIe::Link<Ports>::Found;
    const Found found = _link.look();
    if (found == Found::tooMany && _speedWanted > _link.kDefaultSpeed) {
        const uint32_t recent = _link.recent(), before = _link.speed();
        _speedWanted = _link.kDefaultSpeed;
        _fellBack = true;
        const bool back = _link.setSpeed(_speedWanted);
        log("link errors in %u of the last %u looks at generation %u: it goes back to %u%s; now generation %u", recent, _link.kLooks, before, _speedWanted,
            back ? "" : ", WITHOUT SUCCESS", _link.speed());
    } else if (found == Found::tooMany && !_saidErrors) {
        _saidErrors = true;
        setProperty("Too Many Link Errors", kOSBooleanTrue);            // BroadcomBCM2712NVMe looks for it
        log("link errors in %u of the last %u looks at generation %u, and there is no lower speed to go to", _link.recent(), _link.kLooks, _link.speed());
    }
    if (found != Found::nothing || _link.counts.looks % 30 == 1) {
        publishLink();
    }
}

/// The property "Link"
void BroadcomBCM2712PCIe::publishLink()
{
    static const char *const kErrors[] = { "Receiver", "Bad Packet", "Bad Link Packet", "Repeated Too Often", "Answer Late" };
    static_assert(sizeof(kErrors) / sizeof(kErrors[0]) == static_cast<int>(PCIe::LinkError::count), "one name each");
    OSDictionary *link = OSDictionary::withCapacity(20);
    if (link == nullptr) {
        return;
    }
    const auto put = [link](const char *name, uint64_t value) {
        if (OSNumber *number = OSNumber::withNumber(value, 64)) {
            link->setObject(name, number);
            number->release();
        }
    };
    put("Generation", _link.speed());
    put("Failed Tries at the Start", _triesFailed);
    put("Generation Allowed", _speedAllowed);
    put("Generation Wanted", _speedWanted);
    put("Lanes", _link.width());
    put("Sleep States, Root Port", _link.sleepStates(PCIe::End::port));      // 1: L0s, 2: L1
    put("Sleep States, Drive", _link.sleepStates(PCIe::End::drive));
    put("Looks", _link.counts.looks);
    put("Looks With Errors", _link.counts.withErrors);
    for (int end = 0; end < 2; end++) {
        for (int i = 0; i < static_cast<int>(PCIe::LinkError::count); i++) {
            if (_link.counts.errors[end][i] != 0) {
                char name[48];
                snprintf(name, sizeof(name), "%s, %s", kErrors[i], end == 0 ? "Root Port" : "Drive");
                put(name, _link.counts.errors[end][i]);
            }
        }
    }
    link->setObject("Counts the Drive's Errors", _link.countsDrive() ? kOSBooleanTrue : kOSBooleanFalse);
    link->setObject("Fell Back", _fellBack ? kOSBooleanTrue : kOSBooleanFalse);
    setProperty("Link", link);
    link->release();
}

IOReturn BroadcomBCM2712PCIe::setProperties(OSObject *properties)
{
    OSDictionary *dictionary = OSDynamicCast(OSDictionary, properties);
    OSNumber *speed = dictionary != nullptr ? OSDynamicCast(OSNumber, dictionary->getObject("Link Speed")) : nullptr;
    if (speed == nullptr || dictionary->getCount() != 1) {
        return kIOReturnUnsupported;
    }
    if (IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) != kIOReturnSuccess) {
        return kIOReturnNotPrivileged;
    }
    const uint64_t wanted = speed->unsigned64BitValue();
    if (wanted < 1 || wanted > _speedAllowed) {
        return kIOReturnBadArgument;
    }
    if (_watchLoop == nullptr) {
        return kIOReturnNotReady;
    }
    return _watchLoop->runActionBlock(^{ return changeSpeed(static_cast<uint32_t>(wanted)); });
}

/// On the work loop of watch()
IOReturn BroadcomBCM2712PCIe::changeSpeed(uint32_t speed)
{
    if (!_link.isKnown() || !_pause.enter()) {
        return kIOReturnNotReady;
    }
    _speedWanted = speed;
    _fellBack = _saidErrors = false;
    const bool back = _link.setSpeed(speed);
    log("asked for generation %u: %s, now %u", speed, back ? "trained again" : "THE LINK DID NOT COME BACK IN TIME", _link.speed());
    publishLink();
    _pause.leave();
    return back ? kIOReturnSuccess : kIOReturnTimeout;
}

/// The memory that the kernel manages, and so all that it can give a device to reach: [physBase, physBase + memSize) of the boot arguments, and
/// the loader's piece below it, /chosen/low-memory. That piece counts whether the kernel has taken it or not: nobody has to know why it did not.
/// Their layout is XNU's for arm64 (revision 2, version 2), as the Pi's loader writes them; arm64 exports no pointer to them, but it exports
/// their command line, which is at offset 108. A page that the kernel gives must lie in one of the two, or the layout is not what is thought.
bool BroadcomBCM2712PCIe::kernelMemory(PCIe::Memory &memory)
{
    constexpr size_t kCommandLineAt = 108;
    const char *line = PE_boot_args();
    if (line == nullptr) {
        return false;
    }
    const UInt8 *args = reinterpret_cast<const UInt8 *>(line) - kCommandLineAt;
    UInt16 revision = 0, version = 0;
    UInt64 base = 0, size = 0;
    memcpy(&revision, args, 2);
    memcpy(&version, args + 2, 2);
    memcpy(&base, args + 16, 8);
    memcpy(&size, args + 24, 8);
    if (revision != 2 || version != 2 || size == 0 || base + size < base || (base | size) % 4096 != 0) {
        return false;
    }
    memory.start = base;
    memory.end = base + size;
    IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    OSObject *property = chosen != nullptr ? chosen->copyProperty("low-memory") : nullptr;
    OSData *low = OSDynamicCast(OSData, property);
    const bool isPossible = memory.setLow(low != nullptr ? static_cast<const uint8_t *>(low->getBytesNoCopy()) : nullptr, low != nullptr ? low->getLength() : 0);
    OSSafeReleaseNULL(property);
    OSSafeReleaseNULL(chosen);
    if (!isPossible) {
        log("/chosen/low-memory is no piece of memory below the kernel's, 0x%llx to 0x%llx", memory.start, memory.end);
        return false;
    }
    IOBufferMemoryDescriptor *page = IOBufferMemoryDescriptor::withOptions(static_cast<IOOptionBits>(kIODirectionInOut) | kIOMemoryPhysicallyContiguous, 4096, 4096);
    const bool isOurs = page != nullptr && memory.has(page->getPhysicalAddress());
    OSSafeReleaseNULL(page);
    return isOurs;
}

/// Whether no range of the node has bus addresses in the kernel's memory. A device's access to such an address goes towards devices, as
/// through any bridge, and never into memory: a buffer there would be lost.
bool BroadcomBCM2712PCIe::rangesClearOf(IOService *provider, const PCIe::Memory &memory)
{
    OSData *data = OSDynamicCast(OSData, provider->getProperty("ranges"));
    const UInt32 count = data != nullptr ? data->getLength() / 28 : 0;
    for (UInt32 i = 0; i < count; i++) {
        const UInt32 *cells = static_cast<const UInt32 *>(data->getBytesNoCopy()) + i * 7;
        const PCIe::Window w = { static_cast<UInt64>(cells[4]) << 32 | cells[3], static_cast<UInt64>(cells[2]) << 32 | cells[1], static_cast<UInt64>(cells[6]) << 32 | cells[5] };
        if (memory.isUnder(w)) {
            const bool isLow = !w.busMeets(memory.start, memory.end);
            log("the node's range at 0x%llx on the bus, 0x%llx bytes, lies over the kernel's memory, 0x%llx to 0x%llx%s: NOT STARTED, there is no drive", w.bus, w.size,
                isLow ? memory.low : memory.start, isLow ? memory.lowEnd : memory.end, isLow ? " (/chosen/low-memory)" : "");
            return false;
        }
    }
    detail("the kernel's memory, 0x%llx to 0x%llx, is clear of the node's ranges", memory.start, memory.end);
    if (memory.hasLow()) {
        log("the kernel's low memory, 0x%llx to 0x%llx, is clear of the node's ranges", memory.low, memory.lowEnd);
    }
    return true;
}

void BroadcomBCM2712PCIe::free()
{
    if (_sleepNotice != nullptr) {
        _sleepNotice->remove();                                         // waits for hearOfSleep()
        _sleepNotice = nullptr;
    }
    if (_watchTimer != nullptr) {
        _watchTimer->cancelTimeout();
        if (_watchLoop != nullptr) {
            _watchLoop->removeEventSource(_watchTimer);
        }
    }
    OSSafeReleaseNULL(_watchTimer);
    OSSafeReleaseNULL(_watchLoop);
    OSSafeReleaseNULL(_registers);
    if (_lock != nullptr) {
        IOSimpleLockFree(_lock);
        _lock = nullptr;
    }
    super::free();
}

void BroadcomBCM2712PCIe::Hardware::wrote(uint32_t offset, uint32_t before, uint32_t wanted, uint32_t now)
{
    const bool isSpeed = offset == PCIe::kLinkCapabilities || offset == PCIe::kLinkCapabilitiesSet;       // only when it changes, so seldom
    if (logsAll || isSpeed || now != wanted) {
        log("%s %04x: %08x before, %08x wanted, %08x now%s", offset == PCIe::kLinkCapabilities ? "looked at" : "wrote", offset, before, wanted, now,
            now == wanted ? "" : ": IT KEEPS ITS OWN VALUE");
    }
}

/// What the drive says it is. It cannot reach memory: its bus mastering is off after a reset, and nobody switches it on here.
void BroadcomBCM2712PCIe::identify(IOService *provider)
{
    IOMemoryMap *map = mapRegisters(provider);
    if (map == nullptr) {
        log("the registers do not map");
        return;
    }
    logsAll = true;
    log("only identifying: the drive is let out of reset for its IDs and put back, and the driver does not start");
    PCIe::Controller<Hardware> controller = { };
    controller.hardware.base = reinterpret_cast<volatile UInt8 *>(map->getVirtualAddress());
    using Released = PCIe::Controller<Hardware>::Released;
    const Released released = controller.release();
    if (released == Released::yes) {
        log("link up, generation %u, %u lanes", controller.linkSpeed(), controller.linkWidth());
        if (!controller.numberBuses()) {
            log("stopped: the root port keeps its bus numbers");
        }
        UInt32 id = PCIe::kNoDevice;
        for (int i = 0; i < 10 && (id == PCIe::kNoDevice || (id & 0xffff) == 1); i++) {        // 1: ask again later
            IOSleep(i == 0 ? 0 : 100);
            id = controller.readDevice(0);
        }
        const UInt32 command = controller.readDevice(4);
        if (id == PCIe::kNoDevice) {
            log("the device does not answer");
        } else {
            log("the device is %04x:%04x, class %06x, command %04x: bus mastering %s", id & 0xffff, id >> 16, controller.readDevice(8) >> 8, command & 0xffff,
                (command & 4) != 0 ? "ON" : "off");
            for (UInt32 row = 0; row < 0x100; row += 0x20) {            // the header and the capabilities; only read
                UInt32 w[8];
                for (UInt32 i = 0; i < 8; i++) {
                    w[i] = controller.readDevice(row + 4 * i);
                }
                log("device %02x: %08x %08x %08x %08x %08x %08x %08x %08x", row, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
                IOSleep(20);
            }
            log("the link, seen from the root port: %08x", controller.hardware.read(PCIe::kLinkStatus));
        }
    } else {
        log("%s", released == Released::noLink ? "no link in time" : "stopped: a register is not as written");
    }
    const bool held = controller.hold();
    log("identified; the drive is %s", held ? "in reset again" : "NOT in reset");
    map->release();
}

/// The first memory range of the node: where processors reach devices, and where that is on the bus.
bool BroadcomBCM2712PCIe::nodeWindow(IOService *provider, PCIe::Window &window)
{
    OSData *data = OSDynamicCast(OSData, provider->getProperty("ranges"));
    if (data == nullptr || data->getLength() < 28) {
        return false;
    }
    const UInt32 *cells = static_cast<const UInt32 *>(data->getBytesNoCopy());     // PCI's three cells, two of the processor's, two of the size
    window = { static_cast<UInt64>(cells[4]) << 32 | cells[3], static_cast<UInt64>(cells[2]) << 32 | cells[1], static_cast<UInt64>(cells[6]) << 32 | cells[5] };
    return true;
}

bool BroadcomBCM2712PCIe::takeOver(IOService *provider, const PCIe::Memory &memory)
{
    _controller.hardware.base = reinterpret_cast<volatile UInt8 *>(_registers->getVirtualAddress());
    for (UInt32 i = 0; i < PCIe::kOutboundWindows; i++) {
        if (const PCIe::Window w = _controller.outbound(i); w.size != 0) {
            detail("processors at 0x%llx reach devices at 0x%llx, 0x%llx bytes", w.cpu, w.bus, w.size);
        }
    }
    for (UInt32 i = 0; i < PCIe::kInboundWindows; i++) {
        if (const PCIe::Window w = _controller.inbound(i); w.size != 0) {
            detail("devices at 0x%llx reach memory at 0x%llx, 0x%llx bytes", w.bus, w.cpu, w.size);
        }
    }
    PCIe::Window wanted;
    if (!nodeWindow(provider, wanted)) {
        log("the node has no memory range");
        return false;
    }
    using SetUp = PCIe::Controller<Hardware>::SetUp;
    static const char *const why[] = { "", "the controller is in reset, off, or not a BCM2712's: nothing written", "a register is not as written",
        "the PHY does not answer", "no link in time", "the node's window for devices lies over memory, where devices could not reach it: nothing written",
        "the kernel's memory is beyond what devices can reach: nothing written", "the link is up, but the drive does not answer" };
    const auto start = _controller.start(wanted, memory, _speedAllowed);
    for (UInt32 i = 0; i < start.failed; i++) {
        const auto &t = start.tries[i];
        log("try %u, generation %u: %s; the controller's status %08x, the link's %08x", i + 1, t.speed, why[static_cast<int>(t.result)], t.status, t.link);
    }
    _triesFailed = start.failed;
    if (start.speed != _speedAllowed) {
        _speedAllowed = _speedWanted = start.speed;                 // nor may anybody ask for more while macOS runs from the drive
        _fellBack = true;
    }
    if (start.result != SetUp::yes) {
        log("%s: not started; the drive is in reset", why[static_cast<int>(start.result)]);
        return false;
    }
    if (!_controller.reachesMemory(memory)) {
        log("devices do not reach all of the memory at its own addresses: not started");
        _controller.hold();
        return false;
    }
    for (UInt32 i = 0; i < PCIe::kOutboundWindows; i++) {
        if (const PCIe::Window w = _controller.outbound(i); w.size != 0) {
            detail("now processors at 0x%llx reach devices at 0x%llx, 0x%llx bytes", w.cpu, w.bus, w.size);
        }
    }
    log("link up, generation %u of %u allowed, %u lanes", _controller.linkSpeed(), _speedAllowed, _controller.linkWidth());
    return true;
}

/// The addresses that devices can get, as they see them.
bool BroadcomBCM2712PCIe::addRanges(IOService *provider)
{
    struct Range {
        IOPCIPhysicalAddress bus;       // its length is where the processor's address is
        UInt32 size[2];
    };
    static_assert(sizeof(Range) == 28, "seven cells");
    OSData *data = OSDynamicCast(OSData, provider->getProperty("ranges"));
    const UInt32 count = data != nullptr ? data->getLength() / sizeof(Range) : 0;
    bool ok = false;
    for (UInt32 i = 0; i < count; i++) {
        const Range &range = static_cast<const Range *>(data->getBytesNoCopy())[i];
        const UInt64 start = static_cast<UInt64>(range.bus.physMid) << 32 | range.bus.physLo, size = static_cast<UInt64>(range.size[1]) << 32 | range.size[0];
        const bool fits = range.bus.physHi.s.prefetch ? addBridgePrefetchableMemoryRange(start, size) : addBridgeMemoryRange(start, size, true);
        if (logsAll || !fits) {
            log("%smemory from 0x%llx, 0x%llx bytes%s", range.bus.physHi.s.prefetch ? "prefetchable " : "", start, size, fits ? "" : ": NOT ADDED");
        }
        ok = ok || fits;
    }
    if (!ok) {
        log("the node gives no memory to the devices");
    }
    return ok;
}

#pragma mark - Configuration space

UInt8 BroadcomBCM2712PCIe::lastBusNum() { return static_cast<UInt8>(_buses != 0 ? _buses - 1 : 31); }

IOPCIAddressSpace BroadcomBCM2712PCIe::getBridgeSpace()
{
    IOPCIAddressSpace space;
    space.bits = 0;
    return space;
}

/// Reads if `data` is null, and gives ones where there is no device.
template <typename T>
T BroadcomBCM2712PCIe::access(IOPCIAddressSpace space, UInt8 offset, const T *data)
{
    const PCIe::Function function = { space.es.busNum, space.es.deviceNum, space.es.functionNum };
    const UInt32 reg = (static_cast<UInt32>(space.es.registerNumExtended) << 8 | offset) & ~static_cast<UInt32>(sizeof(T) - 1);
    const PCIe::Place place = _buses != 0 ? PCIe::placeInBlock(function, reg, _buses) : PCIe::placeInController(function, reg);
    if (!place.exists) {
        return static_cast<T>(PCIe::kNoDevice);
    }
    volatile UInt8 *const base = reinterpret_cast<volatile UInt8 *>(_registers->getVirtualAddress());
    volatile T *const at = reinterpret_cast<volatile T *>(base + place.offset);
    const IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
    if (place.isWindow && !_controller.isLinkUp()) {                    // nothing is asked without a link
        IOSimpleLockUnlockEnableInterrupt(_lock, state);
        return static_cast<T>(PCIe::kNoDevice);
    }
    if (place.isWindow) {
        *reinterpret_cast<volatile UInt32 *>(base + PCIe::kWindowIndex) = place.index;
        __asm__ volatile("dsb sy" ::: "memory");
    }
    T value = 0;
    if (data != nullptr) {
        *at = *data;
    } else {
        value = *at;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
    return value;
}

UInt32 BroadcomBCM2712PCIe::configRead32(IOPCIAddressSpace space, UInt8 offset) { return access<UInt32>(space, offset, nullptr); }
UInt16 BroadcomBCM2712PCIe::configRead16(IOPCIAddressSpace space, UInt8 offset) { return access<UInt16>(space, offset, nullptr); }
UInt8 BroadcomBCM2712PCIe::configRead8(IOPCIAddressSpace space, UInt8 offset) { return access<UInt8>(space, offset, nullptr); }
void BroadcomBCM2712PCIe::configWrite32(IOPCIAddressSpace space, UInt8 offset, UInt32 data) { access(space, offset, &data); }
void BroadcomBCM2712PCIe::configWrite16(IOPCIAddressSpace space, UInt8 offset, UInt16 data) { access(space, offset, &data); }
void BroadcomBCM2712PCIe::configWrite8(IOPCIAddressSpace space, UInt8 offset, UInt8 data) { access(space, offset, &data); }

#pragma mark - Interrupts

/// IOPCIBridge asks the platform which interrupt a device's pin is, and then to give it to the device. Below a root port the question comes
/// up through its nub to us.
IOReturn BroadcomBCM2712PCIe::callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4)
{
    if (name->isEqualTo("ResolvePCIInterrupt")) {
        IOPCIDevice *bridge = OSDynamicCast(IOPCIDevice, static_cast<OSObject *>(p1));
        if (bridge == nullptr || bridge->getProvider() != this) {
            return kIOReturnUnsupported;
        }
        const UInt32 atBridge = PCIe::lineAbove(static_cast<UInt32>(reinterpret_cast<uintptr_t>(p2)), static_cast<UInt32>(reinterpret_cast<uintptr_t>(p3)));
        *static_cast<UInt32 *>(p4) = PCIe::lineAbove(bridge->getDeviceNumber(), atBridge);
        return kIOReturnSuccess;
    }
    if (name->isEqualTo("SetDeviceInterrupts")) {
        return setInterrupt(static_cast<IOService *>(p1), *static_cast<UInt32 *>(p2));
    }
    return super::callPlatformFunction(name, wait, p1, p2, p3, p4);
}

/// The nub gets the line's controller and specifier, as IOKit has made them of our node's `interrupts`.
IOReturn BroadcomBCM2712PCIe::setInterrupt(IOService *nub, UInt32 line)
{
    IOService *provider = getProvider();
    OSArray *controllers = OSDynamicCast(OSArray, provider->getProperty(gIOInterruptControllersKey));
    OSArray *specifiers = OSDynamicCast(OSArray, provider->getProperty(gIOInterruptSpecifiersKey));
    OSObject *controller = controllers != nullptr ? controllers->getObject(line) : nullptr, *specifier = specifiers != nullptr ? specifiers->getObject(line) : nullptr;
    if (controller == nullptr || specifier == nullptr) {
        log("no interrupt for line %u", line);
        return kIOReturnNoInterrupt;
    }
    OSArray *one = OSArray::withObjects(const_cast<const OSObject **>(&controller), 1), *other = OSArray::withObjects(const_cast<const OSObject **>(&specifier), 1);
    if (one != nullptr && other != nullptr) {
        nub->setProperty(gIOInterruptControllersKey, one);
        nub->setProperty(gIOInterruptSpecifiersKey, other);
        detail("%s has line %u", nub->getName(), line);
    }
    OSSafeReleaseNULL(one);
    OSSafeReleaseNULL(other);
    return kIOReturnSuccess;
}
