//
//  BroadcomBCM2712Watchdog.cpp
//  BroadcomBCM2712Watchdog
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <kern/clock.h>
#include "BroadcomBCM2712Watchdog.hpp"
#include "GuardCalls.h"
#include "WatchdogHardware.h"

#define super IOWatchdog
using WatchdogChoice::Way;
#define Hardware WatchdogHardware<Registers>
#define PI_LOG_NAME "BroadcomBCM2712Watchdog"
#define PI_LOG_SHORT "watchdog"
#include "../PiLog/PiLog.h"
PI_LOG_LEVEL;

OSDefineMetaClassAndStructors(BroadcomBCM2712Watchdog, IOWatchdog)

namespace {

/// The PM block, by the Pi 5's device tree: the chip's 0x10_0000_0000 and the node's 0x7d200000. One page of 16 KB; the block itself is smaller
constexpr IOPhysicalAddress kBlock = 0x107d200000;
constexpr IOByteCount kBlockLength = 0x4000;

/// What stands in for the registers when there are none (QEMU)
constexpr uint32_t kControl = 0x1c, kCounter = 0x24, kTicks = 0xfffff, kTicksASecond = 65536, kChoice = 0x30, kWhole = 0x20;

} // namespace

uint32_t BroadcomBCM2712Watchdog::Registers::read(uint32_t offset) const
{
    if (driver->_registers) {
        return *reinterpret_cast<volatile uint32_t *>(driver->_registers->getVirtualAddress() + offset);
    }
    if (offset == kCounter) {
        UInt64 now, left = 0;
        clock_get_uptime(&now);
        if (now < driver->_standInEnd) {
            absolutetime_to_nanoseconds(driver->_standInEnd - now, &left);
        }
        return static_cast<uint32_t>(left * kTicksASecond / NSEC_PER_SEC);
    }
    return offset == kControl ? driver->_standInControl : 0;
}

/// The barrier makes a write reach the block before the kernel goes on, or hangs
void BroadcomBCM2712Watchdog::Registers::write(uint32_t offset, uint32_t value) const
{
    if (driver->_registers) {
        *reinterpret_cast<volatile uint32_t *>(driver->_registers->getVirtualAddress() + offset) = value;
        __asm__ volatile("dsb sy");
        return;
    }
    if (offset == kCounter) {
        UInt64 length;
        nanoseconds_to_absolutetime(static_cast<UInt64>(value & kTicks) * NSEC_PER_SEC / kTicksASecond, &length);
        clock_absolutetime_interval_to_deadline(length, &driver->_standInEnd);
    } else if (offset == kControl) {
        driver->_standInControl = value & 0xffffff;
    }
    if ((driver->_standInControl & kChoice) == kWhole) {
        driver->_standInTimer->wakeAtTime(driver->_standInEnd);
    } else {
        driver->_standInTimer->cancelTimeout();
    }
}

bool BroadcomBCM2712Watchdog::start(IOService *provider)
{
    PiLogStart();
    int64_t number = 0, noIOKit = 0;                                    // as Apple's class reads them
    const bool hasNumber = PE_parse_boot_argn("wdt", &number, sizeof(number)), hasNoIOKit = PE_parse_boot_argn("-wdt-no-iokit", &noIOKit, sizeof(noIOKit));
    _way = WatchdogChoice::way(hasNumber, number, hasNoIOKit);
    if (provider->getProperty("no-hardware") == nullptr && !mapRegisters()) {
        PiError("cannot map the registers");
        return false;
    }
    _workLoop = OSSharedPtr<IOWorkLoop>(IOWorkLoop::workLoop(), OSNoRetain);
    _timer = OSSharedPtr<IOTimerEventSource>(
        IOTimerEventSource::timerEventSource(this, OSMemberFunctionCast(IOTimerEventSource::Action, this, &BroadcomBCM2712Watchdog::tick)),
        OSNoRetain);
    if (!_workLoop || !_timer || _workLoop->addEventSource(_timer.get()) != kIOReturnSuccess) {
        PiError("no timer");
        return false;
    }
    if (!_registers) {
        _standInTimer = OSSharedPtr<IOTimerEventSource>(
            IOTimerEventSource::timerEventSource(this, OSMemberFunctionCast(IOTimerEventSource::Action, this, &BroadcomBCM2712Watchdog::ranOut)),
            OSNoRetain);
        if (!_standInTimer || _workLoop->addEventSource(_standInTimer.get()) != kIOReturnSuccess) {
            PiError("no timer");
            return false;
        }
    }
    publishInherited();
    setProperty(kGuardCall, true);
    // See setProperties(). A number, since watchdogd matches on 1 and not on true.
    setProperty("IOPMUPrimary", 1, 32);

    // Calls publishProperties(), registers the service, and calls enableWatchdog() unless wdt=-1 is there.
    if (!super::start(provider, 0, 0)) {
        PiError("Apple's class does not start");
        return false;
    }
    PiBasic("%s, %s", _registers ? "BCM2712 watchdog" : "no hardware",
            _way != Way::off && !_on ? "not switched on, as Apple's class wants it (boot-arg kernPOST)" : WatchdogChoice::said(_way, hasNumber, number));
    return true;
}

void BroadcomBCM2712Watchdog::free()
{
    IOTimerEventSource *const timers[] = { _timer.get(), _standInTimer.get() };
    for (IOTimerEventSource *timer : timers) {
        if (timer != nullptr) {
            timer->cancelTimeout();
            if (_workLoop) {
                _workLoop->removeEventSource(timer);
            }
        }
    }
    super::free();
}

bool BroadcomBCM2712Watchdog::mapRegisters()
{
    const OSSharedPtr<IOMemoryDescriptor> memory(
        IOMemoryDescriptor::withAddressRange(kBlock, kBlockLength, kIODirectionOutIn, nullptr), OSNoRetain);
    if (memory) {
        _registers = OSSharedPtr<IOMemoryMap>(memory->map(kIOMapInhibitCache), OSNoRetain);
    }
    return static_cast<bool>(_registers);
}

void BroadcomBCM2712Watchdog::publishInherited()
{
    _leastTimeLeft = UINT32_MAX;
    if (_registers) {
        const Registers registers { this };
        const uint32_t resetStatus = Hardware::resetStatus(registers), left = Hardware::left(registers);
        const bool wasOn = WatchdogChoice::stopWhatIsLeft<Hardware>(registers);     // before a line of the log takes its milliseconds. Ours begins later, with a full time
        setProperty("ResetStatus", resetStatus, 32);
        PiDetail("RSTS %#x, the watchdog was %s, %u ms left", resetStatus, wasOn ? "on" : "off", left);
        if (wasOn) {
            PiBasic("the firmware had left the watchdog on: stopped");
        }
    }
}

/// Before the service is registered, so before watchdogd can ask. With wdt=-1 nothing here is news to Apple's class
void BroadcomBCM2712Watchdog::publishProperties()
{
    super::publishProperties();
    if (_way == Way::macOSToo) {
        return;
    }
    const IOReturn result = userspaceDisableUserspaceMonitoring(this, nullptr, nullptr);
    if (result != kIOReturnSuccess) {
        PiError("Apple's class does not let go of macOS: %#x", result);
    }
    const char *const names[] = { "PanicWatchdogEnabled", "IOKitQuiesceWatchdogEnabled", "ShutdownWatchdogEnabled" };
    for (const char *name : names) {
        setProperty(name, false);
    }
}

void BroadcomBCM2712Watchdog::noteTimeLeft(UInt32 milliseconds)
{
    if (milliseconds < _leastTimeLeft) {
        if (_leastTimeLeft == UINT32_MAX) {
            PiBasic("%u ms left at the first pat", milliseconds);
        }
        _leastTimeLeft = milliseconds;
        setProperty("LeastTimeLeft", milliseconds, 32);
    }
}

/// watchdogd insists on a primary power chip where it can leave the stage of the boot, and crashes without one.
/// This service says it is one, and keeps the number in the registry: nothing on the Pi asks for it.
IOReturn BroadcomBCM2712Watchdog::setProperties(OSObject *properties)
{
    OSDictionary *dictionary = OSDynamicCast(OSDictionary, properties);
    if (OSNumber *const test = dictionary != nullptr ? OSDynamicCast(OSNumber, dictionary->getObject("GuardTest")) : nullptr) {
        const IOReturn isRoot = IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator);
        return isRoot != kIOReturnSuccess ? isRoot : guard(test->unsigned64BitValue(), &_hasGuarded);
    }
    OSObject *stage = dictionary != nullptr ? dictionary->getObject("IOPMUBootStage") : nullptr;
    if (stage == nullptr) {
        return kIOReturnUnsupported;
    }
    setProperty("IOPMUBootStage", stage);
    return kIOReturnSuccess;
}

// All that follows goes through the work loop: a tick that is under way on another core must not pat after the watchdog was switched off, since
// nothing would pat after it, and the board would reset 16 s later. Nor must it pat after somebody has armed the guard.

/// Apple's class calls it at the start, unless wdt=-1 is there
void BroadcomBCM2712Watchdog::enableWatchdog()
{
    if (_way == Way::off) {
        return;
    }
    _workLoop->runActionBlock(^IOReturn {
        _on = true;
        pat();
        _timer->setTimeoutMS(kPeriod);
        return kIOReturnSuccess;
    });
    PiBasic("on");
}

void BroadcomBCM2712Watchdog::disableWatchdog()
{
    _workLoop->runActionBlock(^IOReturn {
        _on = false;
        _timer->cancelTimeout();
        if (_holder == nullptr) {
            rest();
        }
        return kIOReturnSuccess;
    });
    PiBasic("off");
}

void BroadcomBCM2712Watchdog::extendWatchdog()
{
    _workLoop->runActionBlock(^IOReturn {
        if (_on) {
            pat();
        }
        return kIOReturnSuccess;
    });
}

void BroadcomBCM2712Watchdog::pat()
{
    if (_holder == nullptr) {
        static_assert(3 * kPeriod < Hardware::kLongest);     // two pats may be missed
        Hardware::run(Registers { this }, Hardware::kLongest);
    }
}

/// As it is without a guard
void BroadcomBCM2712Watchdog::rest()
{
    if (_on) {
        Hardware::run(Registers { this }, Hardware::kLongest);
    } else {
        Hardware::stop(Registers { this });
    }
}

/// The check comes first: if user space is stuck, it panics, and the board resets with what is left of the last pat's time. For the kernel only there is none: a panic is not the answer to a slow macOS.
void BroadcomBCM2712Watchdog::tick(IOTimerEventSource *timer)
{
    if (_on) {
        if (_way == Way::macOSToo) {
            checkWatchdog();
        }
        const UInt32 left = Hardware::left(Registers { this });
        const bool isMine = _holder == nullptr;
        pat();
        timer->setTimeoutMS(kPeriod);
        if (isMine) {
            noteTimeLeft(left);
        }
    }
}

// The guard

IOReturn BroadcomBCM2712Watchdog::callPlatformFunction(const OSSymbol *name, bool wait, void *milliseconds, void *holder, void *third, void *fourth)
{
    if (name != nullptr && name->isEqualTo(kGuardCall)) {
        return guard(reinterpret_cast<uintptr_t>(milliseconds), holder);
    }
    return super::callPlatformFunction(name, wait, milliseconds, holder, third, fourth);
}

IOReturn BroadcomBCM2712Watchdog::guard(uint64_t milliseconds, void *holder)
{
    if (holder == nullptr || milliseconds > kGuardLongest) {
        return kIOReturnBadArgument;
    }
    return _workLoop->runActionBlock(^IOReturn { return guardInside(static_cast<UInt32>(milliseconds), holder); });
}

IOReturn BroadcomBCM2712Watchdog::guardInside(UInt32 milliseconds, void *holder)
{
    const Registers registers { this };
    if (_holder != nullptr && _holder != holder) {
        return kIOReturnExclusiveAccess;
    }
    if (milliseconds == 0) {
        if (_holder == nullptr) {
            return kIOReturnNotOpen;
        }
        rest();
        if (Hardware::isOn(registers) != _on) {
            PiError("the guard cannot be taken back");              // the holder keeps it, so that it can try again
            return kIOReturnDeviceError;
        }
        _holder = nullptr;
        return kIOReturnSuccess;
    }
    Hardware::run(registers, milliseconds);
    const UInt32 left = Hardware::left(registers);
    if (!Hardware::isOn(registers) || left > milliseconds || (milliseconds >= 100 && left < milliseconds / 2)) {
        PiError("the guard does not read back: %u ms asked for, %u left", milliseconds, left);
        _holder = nullptr;
        rest();
        return kIOReturnDeviceError;
    }
    _holder = holder;
    if (!_hasGuarded) {
        _hasGuarded = true;
        PiBasic("the guard is armed for the first time, %u ms", milliseconds);
    }
    return kIOReturnSuccess;
}

/// Without registers only. The holder is let go, so that a test can go on
void BroadcomBCM2712Watchdog::ranOut(IOTimerEventSource *)
{
    const bool wasGuarded = _holder != nullptr;
    _holder = nullptr;
    _standInControl = 0;
    setProperty("RanOut", ++_ranOut, 32);
    PiError("%s RAN OUT: a Pi would restart now", wasGuarded ? "the guard" : "the watchdog");
}
