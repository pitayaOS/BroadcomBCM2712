//
//  BroadcomBCM2712GPIO.cpp
//  BroadcomBCM2712GPIO
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include "BroadcomBCM2712GPIO.hpp"

#define super IOService
#define LOG(format, ...) IOLog("BroadcomBCM2712GPIO: " format "\n", ##__VA_ARGS__)

OSDefineMetaClassAndStructors(BroadcomBCM2712GPIO, IOService)

using namespace WirelessPins;

namespace {

/// The kernel's name for what it calls at the end of the way into sleep, on a service that has a property of this name
constexpr const char *kSleepAction = "IOPlatformSleepAction";

constexpr const char *kPullNames[] = { "no pull", "pull down", "pull up", "pull 3" };

OSSharedPtr<IOMemoryMap> mapBlock(uint64_t address, uint64_t length)
{
    const OSSharedPtr<IOMemoryDescriptor> memory(IOMemoryDescriptor::withAddressRange(address, length, kIODirectionOutIn, nullptr), OSNoRetain);
    return OSSharedPtr<IOMemoryMap>(memory ? memory->map(kIOMapInhibitCache) : nullptr, OSNoRetain);
}

bool isEqual(const char *text, const char *other)
{
    return text != nullptr && strncmp(text, other, strlen(other) + 1) == 0;
}

} // namespace

uint32_t BroadcomBCM2712GPIO::Registers::read(Block block, uint32_t offset) const
{
    return *reinterpret_cast<volatile uint32_t *>((block == Block::pins ? pins : gpio) + offset);
}

/// The barrier makes a write reach the block before the next step, which may be a driver's waiting time.
void BroadcomBCM2712GPIO::Registers::write(Block block, uint32_t offset, uint32_t value) const
{
    *reinterpret_cast<volatile uint32_t *>((block == Block::pins ? pins : gpio) + offset) = value;
    __asm__ volatile("dsb sy");
}

bool BroadcomBCM2712GPIO::start(IOService *provider)
{
    if (!super::start(provider)) {
        return false;
    }
    if (!readLayout(provider)) {
        LOG("the node's pin-layout must be c0 or d0: not started");
        return false;
    }
    _lock = IOLockAlloc();
    const bool hardware = provider->getProperty("no-hardware") == nullptr;
    if (_lock == nullptr || (hardware && !mapRegisters())) {
        LOG("no lock, or cannot map the registers");
        return false;
    }
    if (!hardware) {
        const auto memory = reinterpret_cast<IOVirtualAddress>(_memory);
        _registers = { memory, memory + kPinsLength };
    }
    for (uint32_t i = 0; i < kCount; i++) {
        _before[i] = pins().state(kFirst + i);
    }
    LOG("pins as on %s%s", _layout == Layout::c0 ? "C0 and C1" : "D0", hardware ? "" : ", no hardware");
    logRegisters();
    publish();
    if (hardware) {
        __atomic_store_n(&_hasButton, true, __ATOMIC_RELEASE);      // the registry could be read since before start()
        startWaking();
    }
    registerService();                              // last: it looks for kSleepAction
    return true;
}

void BroadcomBCM2712GPIO::stop(IOService *provider)
{
    stopWaking();
    super::stop(provider);
}

void BroadcomBCM2712GPIO::free()
{
    stopWaking();
    if (_lock != nullptr) {
        IOLockFree(_lock);
    }
    super::free();
}

bool BroadcomBCM2712GPIO::readLayout(IOService *provider)
{
    const OSData *data = OSDynamicCast(OSData, provider->getProperty("pin-layout"));
    const char *name = data != nullptr && data->getLength() == 3 ? static_cast<const char *>(data->getBytesNoCopy()) : nullptr;
    _layout = isEqual(name, "d0") ? Layout::d0 : Layout::c0;
    return isEqual(name, "c0") || isEqual(name, "d0");
}

bool BroadcomBCM2712GPIO::mapRegisters()
{
    _pinsMap = mapBlock(kPinsAddress, kPinsLength);
    _gpioMap = mapBlock(kGPIOAddress, kGPIOLength);
    if (!_pinsMap || !_gpioMap) {
        return false;
    }
    _registers = { _pinsMap->getVirtualAddress(), _gpioMap->getVirtualAddress() };
    return true;
}

/// The registers with our pins in them, as the driver found them.
void BroadcomBCM2712GPIO::logRegisters() const
{
    const Field first = functionField(_layout, kFirst), second = functionField(_layout, kLast);
    const Field pull = pullField(_layout, kFirst), lastPull = pullField(_layout, kLast);
    const auto pin = [this](uint32_t offset) { return _registers.read(Block::pins, offset); };
    const auto gpio = [this](uint32_t offset) { return _registers.read(Block::gpio, offset); };
    LOG("found: functions %#x: %08x, %#x: %08x; pulls %#x: %08x, %#x: %08x", first.offset, pin(first.offset), second.offset, pin(second.offset),
        pull.offset, pin(pull.offset), lastPull.offset, pin(lastPull.offset));
    LOG("found: data %08x %08x, input %08x %08x", gpio(kData), gpio(kBankLength + kData), gpio(kInput), gpio(kBankLength + kInput));
}

void BroadcomBCM2712GPIO::publish()
{
    for (uint32_t line = kFirst; line <= kLast; line++) {
        const State now = pins().state(line);
        char key[8], function[16], text[64];
        snprintf(key, sizeof(key), "GPIO%u", line);
        snprintf(function, sizeof(function), "function %u", now.function);
        const char *name = now.function == number(_layout, line, Function::sdio) ? "sdio" : now.function == number(_layout, line, Function::uart) ? "uart" : function;
        if (now.function == 0) {
            snprintf(text, sizeof(text), "gpio, %s, %s %s", kPullNames[now.pull], now.input ? "input" : "output", now.level ? "high" : "low");
        } else {
            snprintf(text, sizeof(text), "%s, %s", name, kPullNames[now.pull]);
        }
        setProperty(key, text);
    }
}

IOReturn BroadcomBCM2712GPIO::callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4)
{
    const uint64_t line = reinterpret_cast<uintptr_t>(p1);
    if (name->isEqualTo("bcm2712-gpio-output")) {
        return output(line, reinterpret_cast<uintptr_t>(p2));
    }
    if (name->isEqualTo("bcm2712-pin")) {
        return setPin(line, static_cast<const char *>(p2), static_cast<const char *>(p3));
    }
    if (_wakes && name->isEqualTo(kSleepAction)) {
        _wake.sleepBegins();
        return kIOReturnSuccess;
    }
    return super::callPlatformFunction(name, wait, p1, p2, p3, p4);
}

/// Here, and not in publish(): nothing tells us of a press. The registry holds none of its locks while it calls this.
bool BroadcomBCM2712GPIO::serializeProperties(OSSerialize *serialize) const
{
    if (__atomic_load_n(&_hasButton, __ATOMIC_ACQUIRE)) {
        const_cast<BroadcomBCM2712GPIO *>(this)->setProperty("Power Button", PowerButton::isPressed(buttonData()) ? "pressed" : "not pressed");
    }
    return super::serializeProperties(serialize);
}

/// The kernel keeps the name for its log. Our function's address goes in as the compiler makes it: the kernel calls it as a plain C function.
IOReturn BroadcomBCM2712GPIO::setWakeCheck(bool on)
{
    IOService *platform = getPlatform();
    return platform->callPlatformFunction("bcm2712-wake-check", false, reinterpret_cast<void *>(&wakeCheck), this,
        reinterpret_cast<void *>(static_cast<uintptr_t>(on)), const_cast<char *>("power button"));
}

void BroadcomBCM2712GPIO::startWaking()
{
    const IOReturn result = setWakeCheck(true);
    _wakes = result == kIOReturnSuccess;
    if (_wakes) {
        setProperty(kSleepAction, 1000, 32);        // a place among the other services' actions: any will do
        LOG("the power button wakes the Pi from sleep");
    } else if (result != kIOReturnUnsupported) {    // that is a kernel without sleep
        LOG("the power button does not wake the Pi from sleep: %#x", result);
    }
}

void BroadcomBCM2712GPIO::stopWaking()
{
    if (_wakes) {
        setWakeCheck(false);
        _wakes = false;
    }
}

/// In sleep, every 30 ms, on the first core with interrupts off, while all else stands still: no lock, no log, no memory but our own.
UInt32 BroadcomBCM2712GPIO::wakeCheck(void *target)
{
    auto *const self = static_cast<BroadcomBCM2712GPIO *>(target);
    return self->_wake.look(self->buttonData()) ? 1 : 0;      // 1: a person
}

IOReturn BroadcomBCM2712GPIO::output(uint64_t line, uint64_t level)
{
    if (!isOurs(line)) {
        return kIOReturnNotPermitted;
    }
    if (level > 1) {
        return kIOReturnBadArgument;
    }
    IOLockLock(_lock);
    pins().drive(static_cast<uint32_t>(line), level == 1);
    publish();
    IOLockUnlock(_lock);
    return kIOReturnSuccess;
}

IOReturn BroadcomBCM2712GPIO::setPin(uint64_t line, const char *function, const char *pull)
{
    if (!isOurs(line)) {
        return kIOReturnNotPermitted;
    }
    const auto pin = static_cast<uint32_t>(line);
    const bool back = isEqual(function, "orig");
    Function wanted = Function::gpio;
    Pull wantedPull = Pull::none;
    if (isEqual(function, "sdio")) {
        wanted = Function::sdio;
    } else if (isEqual(function, "uart")) {
        wanted = Function::uart;
    } else if (!back && !isEqual(function, "gpio")) {
        return kIOReturnBadArgument;
    }
    if (isEqual(pull, "up")) {
        wantedPull = Pull::up;
    } else if (isEqual(pull, "down")) {
        wantedPull = Pull::down;
    } else if (!isEqual(pull, "none") && !(back && pull == nullptr)) {
        return kIOReturnBadArgument;
    }
    if (back && pull != nullptr) {                  // it has its own
        return kIOReturnBadArgument;
    }

    IOLockLock(_lock);
    bool done = true;
    if (back) {
        pins().restore(pin, _before[pin - kFirst]);
    } else {
        done = pins().set(pin, wanted, wantedPull);
    }
    publish();
    IOLockUnlock(_lock);
    return done ? kIOReturnSuccess : kIOReturnUnsupported;
}
