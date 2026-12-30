// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

#include "Board.hpp"

Board *theBoard;
#define HOLD std::lock_guard hold(theBoard->lock)
static SDModel &model() { return theBoard->model; }

Board::Board()
{
    theBoard = this;
    node->above = arm;
    setTree("reg", { 0, 0xf0, 0xff, 0, 0, 0, 0, 0, 0, 0x10, 0, 0, 0, 0, 0, 0 });
    setTree("ranges", { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10, 0, 0, 0 }, arm);
    clock = std::thread([this] { run(); });
}
Board::~Board()
{
    running = false;
    clock.join();
    if (hosts || pins || buffers || prepared || windows) { standin::violation("something is left of SD::Hardware"); }
    if (node->count() != 1) { standin::violation("the node is still held"); }
    node->release();
    arm->release();
    loader->release();
    gpio->release();
    theBoard = nullptr;
}
const IORegistryPlane *gIODTPlane = reinterpret_cast<const IORegistryPlane *>(1);
IOService *IOService::fromPath(const char *path, const IORegistryPlane *plane)
{
    IOService *found = plane != gIODTPlane ? nullptr : !strcmp(path, "/chosen/bootloader") ? theBoard->loader : !strcmp(path, "/arm-io/gpio") && !theBoard->noGpio ? theBoard->gpio : nullptr;
    if (found) { found->retain(); }
    return found;
}
void Board::setTree(const char *name, std::vector<uint8_t> bytes, IOService *where)
{
    OSData *data = new OSData;
    data->value = std::move(bytes);
    (where ? where : node)->setProperty(name, data);
    data->release();
}

void Board::run()
{
    uint64_t since = 0;
    bool losing = false;
    unsigned given = 0;                                     // false interrupts since time went on last
    while (running) {
        uint64_t next;
        const bool idle = standin::allWait(next);
        bool comes, strikes = false, amid = false;
        {
            HOLD;
            const uint64_t time = standin::now();
            const bool high = model.line();
            if (!high) { since = 0; losing = false; }
            else if (!since) { since = time; losing = lose > 0 && lose-- > 0; }
            comes = high && !deaf && !losing && time - since >= late;
            amid = model.signals() != 0;
            strikes = idle && !comes && given < noise && node->canInterrupt();      // all wait, so nothing of the disk runs until it comes
            if (idle && !strikes && !(comes && node->canInterrupt())) {
                given = 0;
                const uint64_t event = model.next();
                if (event != ~0ull) { next = std::min(next, start + event); }
                if (high && !deaf && !losing && !comes) { next = std::min(next, (since + late) / 1000 + 1); }
                if (next != ~0ull && next > standin::micros) { model.advance(next - standin::micros); }
                publish();
                if (look) { look(); }
            }
        }
        if (strikes) {
            const unsigned before = node->interrupts;
            node->line(true);
            (amid ? falseAmid : falseElse) += node->interrupts - before;
            given++;
        }
        node->line(comes);
        standin::wakeLate();
    }
}

// MARK: What IOKit's stand-in needs of the board

void IODelay(unsigned microseconds) { HOLD; model().advance(microseconds); theBoard->publish(); }

IODeviceMemory *IODeviceMemory::withRange(uint64_t address, uint64_t size)
{
    if (standin::allocationFails()) { return nullptr; }
    IODeviceMemory *memory = new IODeviceMemory;
    memory->physical = address;
    memory->size = size;
    return memory;
}
IOMemoryMap *IODeviceMemory::map(IOOptionBits options)
{
    if (options != kIOMapInhibitCache) { standin::violation("registers are mapped with a cache"); }
    if (standin::allocationFails()) { return nullptr; }
    HOLD;
    if (theBoard->failMap && --theBoard->failMap == 0) { return nullptr; }
    if (physical == theBoard->bufferAt) {
        theBoard->windows++;
        IOMemoryMap *window = new IOMemoryMap;
        window->memory = model().behindTheCaches();
        window->size = size;
        return window;
    }
    (physical == theBoard->hostAt ? theBoard->hosts : theBoard->pins)++;
    if (physical == theBoard->hostAt) { theBoard->reach = size; }
    IOMemoryMap *map = new IOMemoryMap;
    map->physical = physical;
    map->size = size;
    return map;
}
void IOMemoryMap::free()
{
    if (memory) { HOLD; theBoard->windows--; } else { HOLD; if (theBoard->node->canInterrupt()) { standin::violation("the registers go while the interrupt may still come"); } (physical == theBoard->hostAt ? theBoard->hosts : theBoard->pins)--; }
    OSObject::free();
}

uint32_t OSReadLittleInt32(const volatile void *base, uint64_t offset)
{
    standin::mayBlock("the hardware is used");
    HOLD;
    const uint64_t address = uint64_t(base) + offset;
    if (theBoard->look) { theBoard->look(); }
    uint32_t value = ~0u;
    if (address >= theBoard->hostAt && address < theBoard->hostAt + theBoard->reach && theBoard->hosts) { theBoard->reads++; value = model().read(uint32_t(address - theBoard->hostAt)); }
    else if (address == theBoard->pinsAt + 4 && theBoard->pins) { value = model().simulator ? ~0u : model().readPins(); }
    else if (address == theBoard->pinsAt + 8 && theBoard->pins) { value = model().simulator ? ~0u : model().pinInputs; }
    else { standin::violation("a read at 0x%llx, where nothing is mapped", (unsigned long long)address); }
    theBoard->publish();
    return value;
}
void OSWriteLittleInt32(volatile void *base, uint64_t offset, uint32_t value)
{
    HOLD;
    const uint64_t address = uint64_t(base) + offset;
    if (address >= theBoard->hostAt && address < theBoard->hostAt + theBoard->reach && theBoard->hosts) { model().write(uint32_t(address - theBoard->hostAt), value); }
    else if (address == theBoard->pinsAt + 4 && theBoard->pins) { if (!model().simulator) { model().writePins(value); } }
    else { standin::violation("a write at 0x%llx, where nothing is mapped", (unsigned long long)address); }
    theBoard->publish();
}
void OSSynchronizeIO() {}

uint64_t standin_copy(uint64_t at, void *bytes, uint64_t count, bool write)
{
    HOLD;
    uint8_t *memory = &model().caller.cpu[at];
    if (write) { memcpy(memory, bytes, count); } else { memcpy(bytes, memory, count); }
    return count;
}
uint64_t IOMemoryDescriptor::getPhysicalSegment(uint64_t offset, IOByteCount *count, IOOptionBits options)
{
    if (prepared <= 0) { standin::violation("memory is used that is not prepared"); }
    if (options != kIOMemoryMapperNone) { standin::violation("not the physical address"); }
    *count = 0;
    if (offset >= length) { return 0; }
    if (pieces.empty()) {
        *count = std::min(length - offset, SDModel::kPage - (at + offset) % SDModel::kPage);
        return SDModel::callerAddress(at + offset);
    }
    for (auto &[address, size] : pieces) {
        if (offset < size) { *count = size - offset; return address + offset; }
        offset -= size;
    }
    return 0;
}
/// The host sees the memory from the first time on that it was flushed, up to the second.
IOReturn IOMemoryDescriptor::performOperation(IOOptionBits options, uint64_t offset, uint64_t count)
{
    if (options != kIOMemoryIncoherentIOFlush || offset + count > length || prepared <= 0) { standin::violation("the wrong flush"); }
    if (flushing != kIOReturnSuccess) { return flushing; }
    if (!pieces.empty()) { flushes.push_back({ offset, count }); return kIOReturnSuccess; }
    HOLD;
    if (!theBoard->mapped) {
        model().map(at + offset, count);
        theBoard->mapped = this;
        theBoard->maps++;
    } else {
        if (theBoard->mapped != this || model().mappedFrom != at + offset || model().mappedTo != at + offset + count) { standin::violation("other memory is given back than was made ready"); }
        model().unmap();
        theBoard->mapped = nullptr;
    }
    return kIOReturnSuccess;
}

IOBufferMemoryDescriptor *IOBufferMemoryDescriptor::inTaskWithPhysicalMask(standin_task_t, IOOptionBits options, uint64_t size, uint64_t mask)
{
    if (!(options & kIOMemoryPhysicallyContiguous) || mask & 0xfff || size != SDModel::kAll) { standin::violation("the wrong memory for the DMA"); }
    if (standin::allocationFails()) { return nullptr; }
    HOLD;
    theBoard->buffers++;
    IOBufferMemoryDescriptor *memory = new IOBufferMemoryDescriptor;
    memory->length = size;
    theBoard->buffer = memory;
    return memory;
}
void *IOBufferMemoryDescriptor::getBytesNoCopy() { return model().buffer(); }
uint64_t IOBufferMemoryDescriptor::getPhysicalSegment(uint64_t offset, IOByteCount *count, IOOptionBits) { *count = theBoard->bufferInOnePiece ? length - offset : 0x4000; return theBoard->bufferAt + offset; }
IOReturn IOBufferMemoryDescriptor::performOperation(IOOptionBits options, uint64_t offset, uint64_t count)
{
    if (options != kIOMemoryIncoherentIOFlush) { standin::violation("the wrong flush"); }
    HOLD;
    if (theBoard->bufferFlushes != kIOReturnSuccess) { return theBoard->bufferFlushes; }
    switch (theBoard->flushes) {
    case Board::nothing: return kIOReturnSuccess;           // as a kernel that is built for a machine whose DMA is coherent
    case Board::onlyWrites: {                               // back to memory, and the caches keep it
        std::vector<uint8_t> kept(model().buffer() + offset, model().buffer() + offset + count);
        if (memcmp(kept.data(), theBoard->before.data() + offset, count) == 0) { return kIOReturnSuccess; }
        theBoard->before.assign(model().buffer(), model().buffer() + length);
        model().flush(offset, count);
        memcpy(model().buffer() + offset, kept.data(), count);
        return kIOReturnSuccess;
    }
    case Board::firstPage: count = std::min<uint64_t>(count, SDModel::kPage); break;
    case Board::onlyMuch: if (count < 4096) { return kIOReturnSuccess; } break;
    case Board::right: break;
    }
    model().flush(offset, count);
    return kIOReturnSuccess;
}
IOReturn IOBufferMemoryDescriptor::prepare() { HOLD; if (!theBoard->bufferPrepares) { return kIOReturnVMError; } theBoard->prepared++; return kIOReturnSuccess; }
void IOBufferMemoryDescriptor::complete() { HOLD; if (--theBoard->prepared < 0) { standin::violation("the buffer is completed twice"); } }
void IOBufferMemoryDescriptor::free() { { HOLD; if (theBoard->mapped) { standin::violation("the buffer goes while memory is mapped"); } theBoard->buffers--; } OSObject::free(); }
