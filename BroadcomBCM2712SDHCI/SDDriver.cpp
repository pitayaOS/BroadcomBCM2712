// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// How SD::Host gets at the host, the slot's pins and the memory. What each call has to do: SDDriver.hpp.

#include "SDDriver.hpp"

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <kern/clock.h>
#include <libkern/OSByteOrder.h>
#include <libkern/c++/OSData.h>

#include "Log.hpp"

namespace SD {

namespace {

constexpr uint64_t kRegisters = 0x1000;                 ///< The whole page from the host's address on, and not only what the node says
constexpr uint64_t kPins = 0x107d517c00, kPinsLength = 0x40;    ///< The always-on GPIO block. Not in the node
constexpr uint32_t kPinData = 4, kPinInput = 8;         ///< Its registers for levels and directions: a bit for each of the pins 0 to 31
constexpr uint64_t kReach = 0xfffffff000;               ///< Where the buffer may lie: whole pages of 4 KiB, 40 bits

/// Registers, as the processor sees them: not in its caches, and in the order of the program
IOMemoryMap *mapped(uint64_t address, uint64_t length)
{
    IODeviceMemory *memory = IODeviceMemory::withRange(address, length);
    if (!memory) { return nullptr; }
    IOMemoryMap *map = memory->map(kIOMapInhibitCache);
    memory->release();                                  // the map holds it
    return map;
}

/// Writes back what the processor's caches have of it, and drops it from them.
bool flushed(IOMemoryDescriptor *memory, uint64_t offset, uint64_t length)
{
    return memory->performOperation(kIOMemoryIncoherentIOFlush, offset, length) == kIOReturnSuccess;
}

/// Memory of the kind that mapped() gives says that a write is done only when the device has it. This waits for that.
void arrived() { __asm__ volatile("dsb sy" ::: "memory"); }

IOMemoryDescriptor *memoryOf(Request &request) { return static_cast<MemoryRequest &>(request).memory; }

} // namespace

static Property propertyOf(IORegistryEntry *entry, const char *name)
{
    OSObject *object = entry->getProperty(name);
    if (!object) { return {}; }
    const OSData *data = OSDynamicCast(OSData, object);
    if (!data) { return { true, nullptr, 0 }; }
    return { true, static_cast<const uint8_t *>(data->getBytesNoCopy()), data->getLength() };
}

Property property(IOService *provider, const char *name) { return propertyOf(provider, name); }

bool startedFromCard()
{
    IORegistryEntry *loader = IORegistryEntry::fromPath("/chosen/bootloader", gIODTPlane);
    if (!loader) { return false; }
    const Property mode = propertyOf(loader, "boot-mode");
    const bool started = mode.bytes && mode.length == 4 && mode.bytes[0] == 0 && mode.bytes[1] == 0 && mode.bytes[2] == 0 && mode.bytes[3] == 1;
    loader->release();
    return started;
}

/// Calls `use` with the property that names the chip's step.
template <class Use> static auto withStep(Use use)
{
    IORegistryEntry *pins = IORegistryEntry::fromPath("/arm-io/gpio", gIODTPlane);
    const auto result = use(pins ? propertyOf(pins, "pin-layout") : Property());
    if (pins) { pins->release(); }
    return result;
}

uint32_t modesByChip(const char *&why) { return withStep([&](Property step) { return modesByChip(step, why); }); }
bool isD0() { return withStep([](Property step) { return isStep(step, "d0"); }); }

// MARK: Beginning and end

/// Where the processor sees the host's registers and the pins'. IOKit has no device memory for this node: nobody in this macOS makes it below arm-io. So by the device tree
/// itself: the node's `reg` and the `ranges` of the bus above it. For a simulator the node may say both addresses in `registers`.
bool Hardware::find(IOService *provider, uint64_t &host, uint64_t &pins)
{
    auto number = [](const Property &property, uint32_t i) {        // the i-th one of 64 bits, the lowest byte first
        uint64_t value = 0;
        for (uint32_t k = 0; k < 8; k++) { value |= uint64_t(property.bytes[i * 8 + k]) << k * 8; }
        return value;
    };
    const Property registers = property(provider, "registers");
    if (registers.there) {
        if (!registers.bytes || registers.length != 32) { return false; }
        host = number(registers, 0);
        pins = number(registers, 2);
        return host && pins && number(registers, 1) && number(registers, 3);
    }
    pins = kPins;
    IORegistryEntry *bus = provider->getParentEntry(gIODTPlane);
    const Property reg = property(provider, "reg"), ranges = bus ? propertyOf(bus, "ranges") : Property();
    if (!reg.bytes || reg.length < 16 || !ranges.bytes || ranges.length < 16) { return false; }
    // One entry, and this bus gives it no length: from where below the bus, and where the processor sees that.
    const uint64_t address = number(reg, 0), child = number(ranges, 0), parent = number(ranges, 1);
    if (!number(reg, 1) || address < child) { return false; }
    host = parent + (address - child);
    return host > parent && host % kRegisters == 0;
}

bool Hardware::prepare(IOService *provider)
{
    release();
    uint64_t address = 0, pins = 0;
    if (!find(provider, address, pins)) {
        LOG("no disk: the device tree does not say where the host is");
        return false;
    }
    _registers = mapped(address, kRegisters);
    if (!_registers) {
        LOG("no disk: the host's registers cannot be mapped");
        return false;
    }
    _pins = mapped(pins, kPinsLength);
    if (!_pins) {
        LOG("no disk: the slot's pins cannot be mapped");
        return false;
    }
    _host = reinterpret_cast<volatile uint8_t *>(_registers->getVirtualAddress());
    _pinBlock = reinterpret_cast<volatile uint8_t *>(_pins->getVirtualAddress());

    constexpr uint32_t size = kBufferSize + kTableSize;
    _memory = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, IOOptionBits(kIODirectionInOut) | kIOMemoryPhysicallyContiguous, size, kReach);
    if (!_memory) {
        LOG("no disk: no memory for the DMA");
        return false;
    }
    _prepared = _memory->prepare() == kIOReturnSuccess;
    if (!_prepared) {
        LOG("no disk: the memory for the DMA cannot be used");
        return false;
    }
    IOByteCount length = 0;
    _address = _memory->getPhysicalSegment(0, &length, kIOMemoryMapperNone);
    if (!_address || _address % kTableSize || length < size) {
        LOG("no disk: the memory for the DMA is not in one piece");
        return false;
    }
    _data = static_cast<uint8_t *>(_memory->getBytesNoCopy());
    if (const char *why = cachesFail()) {                   // then nothing that the DMA moves would be right
        LOG("no disk: %s", why);
        return false;
    }
    _direct = !property(provider, "no-dma").there;
    return true;
}

/// Whether the kernel's flush of the caches does what the DMA here needs. A kernel for a machine whose DMA is coherent says that it went well and does nothing (__ARM_COHERENT_IO__),
/// so it has to prove it: on our own buffer, looked at past the caches through a second mapping. Null: it does. Else what does not work.
const char *Hardware::cachesFail()
{
    constexpr uint32_t size = kBufferSize + kTableSize, count = size / 8, line = kCacheLine / 8;
    // Not a second map() of the buffer: that would change how all of it is cached. As a device's memory it gets a mapping of its own.
    IOMemoryMap *map = mapped(_address, size);
    if (!map) { return "the memory for the DMA cannot be looked at past the caches"; }
    volatile uint64_t *cached = reinterpret_cast<volatile uint64_t *>(_data), *memory = reinterpret_cast<volatile uint64_t *>(map->getVirtualAddress());
    auto word = [](uint32_t i, uint64_t round) { return (i + round * 0x100000) * 0x9e3779b97f4a7c15; };
    auto holds = [&](volatile uint64_t *where, uint64_t round) {
        bool good = true;
        for (uint32_t i = 0; i < count; i++) { good &= where[i] == word(i, round); }
        return good;
    };
    const char *why = nullptr;
    // What the processor writes has to arrive in memory; twice, since the first time might be a leftover of whoever had it before.
    for (uint64_t round = 1; round <= 2 && !why; round++) {
        for (uint32_t i = 0; i < count; i++) { cached[i] = word(i, round); }
        if (!flushed(_memory, 0, size) || !holds(memory, round)) { why = "the kernel does not write the caches back"; }
    }
    // What is changed in memory has to be seen. The caches have it as it was: holds() reads it first.
    if (!why && holds(cached, 2)) {
        for (uint32_t i = 0; i < count; i++) { memory[i] = word(i, 3); }
        arrived();
        if (!flushed(_memory, 0, size) || !holds(cached, 3)) { why = "the kernel does not drop what the caches have"; }
    } else if (!why) {
        why = "the kernel does not write the caches back";
    }
    // The same for a single line, amid a page: the kernel may take another way for little than for much.
    const uint32_t at = 5 * line;
    if (!why) {
        for (uint32_t i = at; i < at + line; i++) { cached[i] = word(i, 4); }
        bool good = flushed(_memory, at * 8, kCacheLine);
        for (uint32_t i = at; i < at + line; i++) { good &= memory[i] == word(i, 4) && cached[i] == word(i, 4); }
        for (uint32_t i = at; i < at + line; i++) { memory[i] = word(i, 5); }
        arrived();
        good &= flushed(_memory, at * 8, kCacheLine);
        for (uint32_t i = at; i < at + line; i++) { good &= cached[i] == word(i, 5); }
        if (!good) { why = "the kernel does not flush single lines of the caches"; }
    }
    map->release();
    bzero(_data, size);
    flushed(_memory, 0, size);
    return why;
}

void Hardware::release(bool keepsBuffer)
{
    if (keepsBuffer) { _memory = nullptr; }             // still retained and prepared, for good
    if (_memory && _prepared) { _memory->complete(); }
    OSSafeReleaseNULL(_memory);
    OSSafeReleaseNULL(_registers);
    OSSafeReleaseNULL(_pins);
    _host = _pinBlock = nullptr;
    _data = nullptr;
    _address = _from = 0;
    _length = 0;
    _prepared = _direct = false;
}

bool Hardware::usesDMA() const { return _direct; }

// MARK: Registers and time

uint32_t Hardware::read(uint32_t offset) { return OSReadLittleInt32(_host, offset); }

void Hardware::write(uint32_t offset, uint32_t value)
{
    OSWriteLittleInt32(_host, offset, value);
    arrived();
}

/// The register has one bit for each pin and no way to set one alone. If somebody else changes another pin between our read and our write, one of both changes is lost.
/// So the time between them is as short as it can be; and ours is looked at afterwards and done again.
void Hardware::changePins(uint32_t clear, uint32_t set)
{
    for (uint32_t i = 0; i < 10; i++) {
        const uint32_t before = OSReadLittleInt32(_pinBlock, kPinData), after = (before & ~clear) | set;
        if (after == before) { return; }
        OSWriteLittleInt32(_pinBlock, kPinData, after);
        arrived();
    }
}

void Hardware::readPins(uint32_t &levels, uint32_t &inputs)
{
    levels = OSReadLittleInt32(_pinBlock, kPinData);
    inputs = OSReadLittleInt32(_pinBlock, kPinInput);
}

void Hardware::delay(uint32_t microseconds) { IODelay(microseconds); }
void Hardware::sleep(uint32_t milliseconds) { IOSleep(milliseconds); }

uint64_t Hardware::now()
{
    uint64_t time, nanoseconds;
    clock_get_uptime(&time);
    absolutetime_to_nanoseconds(time, &nanoseconds);
    return nanoseconds / 1000;
}

// MARK: Memory

uint8_t *Hardware::buffer() { return _data; }
uint64_t Hardware::address() { return _address; }
void Hardware::flush(uint32_t offset, uint32_t length) { flushed(_memory, offset, length); }    // prepare() has seen that it works

/// Needs no memory of its own: macOS may be writing to this disk because it has none left.
uint32_t Hardware::map(Request &request, uint64_t offset, uint32_t length, Segment *segments, uint32_t capacity)
{
    if (!_direct || length == 0) { return 0; }
    IOMemoryDescriptor *memory = memoryOf(request);
    uint32_t count = 0;
    for (uint64_t at = offset, end = offset + length; at < end;) {
        IOByteCount part = 0;
        const uint64_t address = memory->getPhysicalSegment(at, &part, kIOMemoryMapperNone);
        if (!address || !part) { return 0; }
        part = part < end - at ? part : end - at;
        if (count && segments[count - 1].address + segments[count - 1].length == address) {
            segments[count - 1].length += uint32_t(part);
        } else if (count == capacity) {
            return 0;
        } else {
            segments[count++] = { address, uint32_t(part) };
        }
        at += part;
    }
    if (!flushed(memory, offset, length)) { return 0; }
    _from = offset;
    _length = length;
    return count;
}

/// The processor may have looked at the memory while the DMA changed it. Nobody has changed it by the processor: so there is nothing to write back, only to drop.
bool Hardware::unmap(Request &request)
{
    const uint32_t length = _length;
    _length = 0;
    return length == 0 || flushed(memoryOf(request), _from, length);
}

bool Hardware::copyIn(Request &request, uint64_t offset, uint32_t length) { return memoryOf(request)->readBytes(offset, _data, length) == length; }
bool Hardware::copyOut(Request &request, uint64_t offset, uint32_t length) { return memoryOf(request)->writeBytes(offset, _data, length) == length; }

uint32_t Hardware::compare(Request &request, uint64_t offset, uint32_t length)
{
    uint8_t part[kBlockSize];                           // the caller's memory has no address for the processor, and macOS may have no memory to give it one
    for (uint32_t at = 0; at < length; at += sizeof(part)) {
        const uint32_t count = length - at < sizeof(part) ? length - at : uint32_t(sizeof(part));
        if (memoryOf(request)->readBytes(offset + at, part, count) != count) { return at; }
        for (uint32_t i = 0; i < count; i++) { if (part[i] != _data[at + i]) { return at + i; } }
    }
    return length;
}

} // namespace SD
