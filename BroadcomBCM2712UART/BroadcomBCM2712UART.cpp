//
//  BroadcomBCM2712UART.cpp
//  BroadcomBCM2712UART
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include "BroadcomBCM2712UART.hpp"

#define super IOService
#define LOG(format, ...) IOLog("BroadcomBCM2712UART: " format "\n", ##__VA_ARGS__)

OSDefineMetaClassAndStructors(BroadcomBCM2712UART, IOService)

namespace {

struct Time {
    uint64_t nanoseconds() const
    {
        uint64_t ns;
        absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
        return ns;
    }
    void delay(uint32_t microseconds) const { IODelay(microseconds); }
};

uint32_t number(const IOService *provider, const char *name, uint32_t otherwise)
{
    const OSData *data = OSDynamicCast(OSData, provider->getProperty(name));
    return data != nullptr && data->getLength() == 4 ? *static_cast<const uint32_t *>(data->getBytesNoCopy()) : otherwise;
}

/// `reg` would need a platform that makes device memory of it; for nodes like this one it does not.
OSSharedPtr<IOMemoryMap> mapRegisters(const IOService *provider, uint32_t least)
{
    const OSData *data = OSDynamicCast(OSData, provider->getProperty("registers"));
    if (data == nullptr || data->getLength() != 16) {
        return nullptr;
    }
    const auto *range = static_cast<const uint64_t *>(data->getBytesNoCopy());
    if (range[1] < least) {
        return nullptr;
    }
    const OSSharedPtr<IOMemoryDescriptor> memory(IOMemoryDescriptor::withAddressRange(range[0], range[1], kIODirectionOutIn, nullptr), OSNoRetain);
    return OSSharedPtr<IOMemoryMap>(memory ? memory->map(kIOMapInhibitCache) : nullptr, OSNoRetain);
}

constexpr uint64_t kPatience = 500 * NSEC_PER_MSEC;     // for bytes that have to leave before the rate changes, or before it becomes quiet

} // namespace

uint32_t BroadcomBCM2712UART::Registers::read(uint32_t number) const
{
    const IOVirtualAddress at = base + (number << shift);
    return bytes ? *reinterpret_cast<volatile uint8_t *>(at) : *reinterpret_cast<volatile uint32_t *>(at);
}

void BroadcomBCM2712UART::Registers::write(uint32_t number, uint32_t value) const
{
    const IOVirtualAddress at = base + (number << shift);
    if (bytes) {
        *reinterpret_cast<volatile uint8_t *>(at) = static_cast<uint8_t>(value);
    } else {
        *reinterpret_cast<volatile uint32_t *>(at) = value;
    }
}

// MARK: - Start and stop

bool BroadcomBCM2712UART::start(IOService *provider)
{
    if (!super::start(provider)) {
        return false;
    }
    if (!prepare(provider)) {
        stop(provider);
        return false;
    }
    registerService();
    return true;
}

bool BroadcomBCM2712UART::prepare(IOService *provider)
{
    const uint32_t clock = number(provider, "clock-frequency", 0), width = number(provider, "reg-io-width", 4), shift = number(provider, "reg-shift", 2);
    int type = 0;
    if (clock == 0 || !((width == 1 && shift <= 2) || (width == 4 && shift == 2)) || provider->getInterruptType(0, &type) != kIOReturnSuccess ||
        !(type & kIOInterruptTypeLevel)) {
        LOG("the node must have clock-frequency, registers of 1 or 4 bytes that do not overlap, and an interrupt that is a level: not started");
        return false;
    }
    _map = mapRegisters(provider, 8 << shift);
    _control = IOLockAlloc();
    _lock = IOSimpleLockAlloc();
    if (!_map || _control == nullptr || _lock == nullptr) {
        LOG("no lock, or cannot map the node's `registers`");
        return false;
    }
    const Registers registers = { _map->getVirtualAddress(), shift, width == 1 };
    _port = IONew(Port, 1);
    if (_port == nullptr) {
        return false;
    }
    new (_port) Port(registers, clock);
    if (!examine(clock, provider->getProperty("emulated") != nullptr)) {
        return false;
    }
    _workLoop.reset(IOWorkLoop::workLoop(), OSNoRetain);
    if (!_workLoop) {
        LOG("no thread");
        return false;
    }
    _source.reset(IOFilterInterruptEventSource::filterInterruptEventSource(this, OSMemberFunctionCast(IOInterruptEventSource::Action, this, &BroadcomBCM2712UART::tell),
        OSMemberFunctionCast(IOFilterInterruptEventSource::Filter, this, &BroadcomBCM2712UART::interruptOccurred), provider, 0), OSNoRetain);
    if (!_source || _workLoop->addEventSource(_source.get()) != kIOReturnSuccess) {
        LOG("no interrupt");
        _source.reset();
        return false;
    }
    return true;
}

/// What a UART this is, is not documented. So the driver looks, and does not start on one with which it would lose bytes or stand still.
bool BroadcomBCM2712UART::examine(uint32_t clock, bool emulated)
{
    const UART::Found f = _port->found();
    Time time;
    const UART::Examination e = _port->examine(time);
    const char *const wrong = !e.there ? "in loopback nothing comes back: no UART there, or its clock stands still"
        : !e.modemLines ? "CTS does not follow RTS in loopback"
        : !e.roomInTime ? "the interrupt for more bytes to send does not come when the FIFO is empty"
        : emulated ? nullptr
        : !UART::isNear(e.clock, clock) ? "its clock is not the node's"
        : !e.automatic ? "the bit for automatic flow control does not stay as it is written"
        : nullptr;
    uint32_t logAll = 0;
    if (wrong != nullptr || (PE_parse_boot_argn("bcm2712-log", &logAll, sizeof(logAll)) && logAll != 0)) {
        LOG("found: enable %02x, cause %02x, line %02x, modem %02x, line status %02x, modem status %02x, divisor %u", f.enable, f.cause, f.line, f.modem,
            f.lineStatus, f.modemStatus, f.divisor);
    }
    LOG("%s%sFIFOs of %u and %u bytes, clock %u.%02u MHz by its bytes, %u by the node; flow control %s%s", wrong != nullptr ? wrong : "ready",
        wrong != nullptr ? ". NOT STARTED: " : ": ", e.receiveDepth, e.sendDepth, e.clock / 1'000'000, e.clock / 10'000 % 100, clock / 1'000'000,
        e.automatic ? "by itself" : "NOT THERE", e.holds ? "" : "; RTS CANNOT BE HELD OFF");
    setProperty("Clock", e.clock, 32);
    setProperty("ReceiveFIFO", e.receiveDepth, 32);
    setProperty("SendFIFO", e.sendDepth, 32);
    setProperty("FlowControl", e.automatic);
    setProperty("HoldRTS", e.holds);
    return wrong == nullptr;
}

/// Also after a start that failed halfway. IOKit has told the clients before; whoever calls nevertheless gets an error.
void BroadcomBCM2712UART::stop(IOService *provider)
{
    if (_control != nullptr) {
        IOLockLock(_control);
        _stopped = true;
        IOLockUnlock(_control);
    }
    if (_open) {
        close();
    }
    if (_source) {
        _source->disable();
        _workLoop->removeEventSource(_source.get());
        _source.reset();
    }
    super::stop(provider);
}

void BroadcomBCM2712UART::free()
{
    if (_port != nullptr) {
        IODelete(_port, Port, 1);
    }
    if (_lock != nullptr) {
        IOSimpleLockFree(_lock);
    }
    if (_control != nullptr) {
        IOLockFree(_control);
    }
    _workLoop.reset();
    _map.reset();
    _pins.reset();
    super::free();
}

// MARK: - The interrupt and the callback

/// In the interrupt, which is on only while the port is open. True: IOKit is to keep it off until the thread has run. Not needed as a rule, since its
/// cause is gone.
bool BroadcomBCM2712UART::interruptOccurred(IOFilterInterruptEventSource *source)
{
    IOSimpleLockLock(_lock);
    const bool good = _open && _port->service();
    if (good && _port->events() != 0) {
        source->signalInterrupt();              // with the lock: it only counts, and two that count at once could lose one
    }
    IOSimpleLockUnlock(_lock);
    return !good;
}

/// On the work loop's thread.
void BroadcomBCM2712UART::tell(IOInterruptEventSource *, int)
{
    const IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
    const uint32_t events = _open ? _port->takeEvents() : 0;
    const UARTCallback callback = _callback;
    void *const context = _context;
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
    if (events & kUARTFailed) {
        _source->disable();
        LOG("its interrupt does not end, or is another's (`interrupts` in the node): off until it is opened again");
    }
    if (events != 0 && callback != nullptr) {
        callback(context, events);
    }
}

// MARK: - The calls

template <class Work>
IOReturn BroadcomBCM2712UART::withPort(Work work)
{
    const IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
    const bool open = _open;
    const IOReturn result = open ? work(*_port) : kIOReturnNotOpen;
    if (open && _port->events() != 0) {
        _source->signalInterrupt();
    }
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
    return result;
}

IOReturn BroadcomBCM2712UART::callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4)
{
    const auto count = [](void *p) {
        const auto n = reinterpret_cast<uintptr_t>(p);
        return n > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(n);
    };
    if (name->isEqualTo(kUARTSend)) {
        const auto taken = static_cast<uint32_t *>(p3);
        return p1 == nullptr || taken == nullptr ? kIOReturnBadArgument : withPort([&](Port &port) {
            *taken = port.send(static_cast<const uint8_t *>(p1), count(p2));
            return port.failed() ? kIOReturnDeviceError : kIOReturnSuccess;
        });
    }
    if (name->isEqualTo(kUARTReceive)) {
        const auto given = static_cast<uint32_t *>(p3);
        return p1 == nullptr || given == nullptr ? kIOReturnBadArgument : withPort([&](Port &port) {
            *given = port.receive(static_cast<uint8_t *>(p1), count(p2));
            return kIOReturnSuccess;
        });
    }
    if (name->isEqualTo(kUARTState)) {
        return p1 == nullptr ? kIOReturnBadArgument : withPort([&](Port &port) {
            *static_cast<UARTState *>(p1) = port.state();
            return kIOReturnSuccess;
        });
    }
    if (name->isEqualTo(kUARTFlush)) {
        const uint32_t which = count(p1);
        return which == 0 || which > (kUARTFlushReceived | kUARTFlushSend) ? kIOReturnBadArgument : withPort([&](Port &port) {
            if (which & kUARTFlushReceived) {
                port.flushReceived();
            }
            if (which & kUARTFlushSend) {
                port.flushSend();
            }
            return kIOReturnSuccess;
        });
    }
    if (name->isEqualTo(kUARTHold)) {
        const uint32_t off = count(p1);
        return off > 1 ? kIOReturnBadArgument : withPort([&](Port &port) {
            return port.failed() ? kIOReturnDeviceError : port.hold(off == 1) ? kIOReturnSuccess : kIOReturnUnsupported;
        });
    }
    if (name->isEqualTo(kUARTLook)) {
        return look(static_cast<uint8_t *>(p1), count(p2), static_cast<uint32_t *>(p3));
    }
    if (name->isEqualTo(kUARTQuiet)) {
        const uint32_t on = count(p1);
        return on > 1 ? kIOReturnBadArgument : whenSent([&](Port &port) { return port.setQuiet(on == 1); });
    }
    if (name->isEqualTo(kUARTRate)) {
        return setRate(count(p1));
    }
    if (name->isEqualTo(kUARTOpen)) {
        return open(count(p1), reinterpret_cast<UARTCallback>(p2), p3);
    }
    if (name->isEqualTo(kUARTClose)) {
        return close();
    }
    return super::callPlatformFunction(name, wait, p1, p2, p3, p4);
}

IOReturn BroadcomBCM2712UART::open(uint32_t rate, UARTCallback callback, void *context)
{
    if (callback == nullptr) {
        return kIOReturnBadArgument;
    }
    IOLockLock(_control);
    IOReturn result = _stopped ? kIOReturnOffline : _open ? kIOReturnExclusiveAccess : kIOReturnSuccess;
    if (result == kIOReturnSuccess) {
        for (uint32_t turn = 0; turn < 20 && !_port->idle(); turn++) {  // the last byte before a close; nobody else uses the port now
            IOSleep(1);
        }
        const IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
        _open = _port->open(rate);
        _callback = callback;
        _context = context;
        IOSimpleLockUnlockEnableInterrupt(_lock, state);
        result = _open ? setPins(true) : kIOReturnUnsupported;          // only now: TXD rests and RTS is on
        if (_open && result != kIOReturnSuccess) {
            LOG("cannot have the pins (%#x): not opened", result);
            withPort([&](Port &port) {
                port.close();
                _open = false;
                return kIOReturnSuccess;
            });
        }
    }
    if (result == kIOReturnSuccess) {
        setProperty("Rate", rate, 32);
        _source->enable();
    }
    IOLockUnlock(_control);
    return result;
}

IOReturn BroadcomBCM2712UART::close()
{
    IOLockLock(_control);
    UARTState last = {};
    IOReturn result = _open ? kIOReturnSuccess : kIOReturnNotOpen;
    if (result == kIOReturnSuccess) {
        const IOReturn pins = setPins(false);                           // first, so that nothing drives a chip that has no power
        if (pins != kIOReturnSuccess) {
            LOG("the pins do not go back (%#x)", pins);
        }
        withPort([&](Port &port) {
            last = port.state();
            port.close();
            port.takeEvents();
            _open = false;
            return kIOReturnSuccess;
        });
        removeProperty("Rate");
        _workLoop->runActionBlock(^{                                    // a callback that runs has ended when this gets its turn
            _source->disable();
            return kIOReturnSuccess;
        });
        if (last.overruns != 0 || last.framingErrors != 0 || last.breaks != 0) {
            LOG("closed after %llu bytes in and %llu out, with %u overruns, %u framing errors and %u breaks", last.received, last.sent, last.overruns,
                last.framingErrors, last.breaks);
        }
    }
    IOLockUnlock(_control);
    return result;
}

/// In the machine's sleep, on the only core that runs, with interrupts off: nothing here waits, prints, asks for memory, signals a thread or changes the
/// interrupts. The lock is free there. Everybody takes it with interrupts off and lets go of it before they are on again, and until then no core stops.
IOReturn BroadcomBCM2712UART::look(uint8_t *out, uint32_t room, uint32_t *count)
{
    if (count != nullptr) {
        *count = 0;
    }
    if (out == nullptr || count == nullptr) {
        return kIOReturnBadArgument;
    }
    if (!IOSimpleLockTryLock(_lock)) {
        return kIOReturnBusy;
    }
    IOReturn result = kIOReturnNotOpen;
    if (_open) {
        result = kIOReturnNotPermitted;
        if (_port->isQuiet()) {
            *count = _port->look(out, room);
            result = _port->failed() ? kIOReturnDeviceError : kIOReturnSuccess;     // whoever ends the quiet has the callback called
        }
    }
    IOSimpleLockUnlock(_lock);
    return result;
}

/// Without _control: a callback may call it while close() waits for that callback.
template <class Change>
IOReturn BroadcomBCM2712UART::whenSent(Change change)
{
    IOReturn result;
    for (const uint64_t end = Time().nanoseconds() + kPatience;; IOSleep(1)) {      // a sleep may be longer: the clock counts, not the turns
        const bool last = Time().nanoseconds() >= end;
        result = withPort([&](Port &port) {
            switch (change(port)) {
            case Port::Change::done: return kIOReturnSuccess;
            case Port::Change::busy: return kIOReturnTimeout;
            case Port::Change::impossible: return kIOReturnUnsupported;
            case Port::Change::failed: return kIOReturnDeviceError;
            }
        });
        if (result != kIOReturnTimeout || last) {
            break;
        }
    }
    return result;
}

IOReturn BroadcomBCM2712UART::setRate(uint32_t rate)
{
    const IOReturn result = whenSent([&](Port &port) { return port.setRate(rate); });
    if (result == kIOReturnSuccess) {
        setProperty("Rate", rate, 32);
    }
    return result;
}

/// RTS, CTS, TXD and RXD. The inputs have pull-ups: without a chip they rest.
IOReturn BroadcomBCM2712UART::setPins(bool uart)
{
    if (!_pins) {
        const OSSharedPtr<OSDictionary> matching(serviceMatching("BroadcomBCM2712GPIO"), OSNoRetain);
        _pins.reset(matching ? waitForMatchingService(matching.get(), 5ull * NSEC_PER_SEC) : nullptr, OSNoRetain);
        if (!_pins) {
            return kIOReturnNoDevice;
        }
    }
    static constexpr struct { uintptr_t pin; const char *pull; } pins[] = { { 24, "none" }, { 25, "up" }, { 26, "none" }, { 27, "up" } };
    IOReturn result = kIOReturnSuccess;
    for (const auto &p : pins) {
        const IOReturn one = _pins->callPlatformFunction("bcm2712-pin", false, reinterpret_cast<void *>(p.pin), const_cast<char *>(uart ? "uart" : "orig"),
            const_cast<char *>(uart ? p.pull : nullptr), nullptr);
        if (one != kIOReturnSuccess) {
            result = one;
            if (uart) {
                setPins(false);
                break;
            }
        }
    }
    return result;
}
