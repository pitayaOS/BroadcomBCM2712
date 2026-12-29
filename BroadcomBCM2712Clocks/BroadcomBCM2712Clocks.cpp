//
//  BroadcomBCM2712Clocks.cpp
//  BroadcomBCM2712Clocks
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include "BroadcomBCM2712Clocks.hpp"

using Clocks::Outcome;

#define super IOService
OSDefineMetaClassAndStructors(BroadcomBCM2712Clocks, IOService)

// MARK: - The firmware

Outcome BroadcomBCM2712Clocks::Firmware::ask(uint32_t tag, uint32_t *words, uint32_t count)
{
    // Nobody waits for a function of that name: IOKit would do so for ever
    const IOReturn result = provider->callPlatformFunction(function.get(), false, reinterpret_cast<void *>(static_cast<uintptr_t>(tag)), words,
        reinterpret_cast<void *>(static_cast<uintptr_t>(count)), nullptr);
    // Busy: the firmware still owes somebody an answer, and the platform expert has waited for it in vain
    return result == kIOReturnSuccess ? Outcome::good : result == kIOReturnTimeout || result == kIOReturnBusy ? Outcome::timeout : Outcome::unsupported;
}

/// Goes on while the machine sleeps
uint64_t BroadcomBCM2712Clocks::Firmware::microseconds()
{
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_continuous_time(), &ns);
    return ns / NSEC_PER_USEC;
}

void BroadcomBCM2712Clocks::Firmware::sleep(uint64_t microseconds)
{
    IOSleep(static_cast<unsigned int>((microseconds + 999) / 1000));
}

void BroadcomBCM2712Clocks::Firmware::log(const char *text)
{
    IOLog("BroadcomBCM2712Clocks: %s\n", text);
}

void BroadcomBCM2712Clocks::Firmware::detail(const char *text) const
{
    if (logsAll) {
        log(text);
    }
}

// MARK: - The service

/// Asks the firmware nothing: that is done by the timer's thread, with the importance of an app's, as waiting for the firmware occupies a processor
bool BroadcomBCM2712Clocks::start(IOService *provider)
{
    if (!super::start(provider)) {
        return false;
    }
    uint32_t number = 0, all = 0;
    const bool isGiven = PE_parse_boot_argn("bcm2712-full-clocks", &number, sizeof(number)), isWanted = Clocks::isWanted(isGiven, number);
    PE_parse_boot_argn("bcm2712-log", &all, sizeof(all));
    _keeper = IONew(Keeper, 1);
    if (_keeper != nullptr) {
        new (_keeper) Keeper(isWanted);
        _keeper->firmware.provider = provider;
        _keeper->firmware.function.reset(OSSymbol::withCString("bcm2712-firmware"), OSNoRetain);
        _keeper->firmware.logsAll = all != 0;
    }
    _work.reset(IOWorkLoop::workLoop(), OSNoRetain);
    _timer.reset(IOTimerEventSource::timerEventSource(kIOTimerEventSourceOptionsPriorityUser, this, [](OSObject *me, IOTimerEventSource *) { static_cast<BroadcomBCM2712Clocks *>(me)->look(); }), OSNoRetain);
    if (_timer && (!_work || _work->addEventSource(_timer.get()) != kIOReturnSuccess)) {
        _timer.reset();
    }
    if (_keeper == nullptr || !_keeper->firmware.function || !_timer) {
        Firmware::log("no memory: not started");
        stop(provider);
        return false;
    }
    setProperty("Full Clocks Wanted", isWanted);
    show();
    registerService();
    _timer->setTimeoutMS(1);
    return true;
}

/// Waits for the question that is with the firmware, then gives the clocks back. Some milliseconds; 5 s with a firmware that takes almost a second for each question. Not called when macOS restarts or
/// switches off
void BroadcomBCM2712Clocks::stop(IOService *provider)
{
    if (_keeper != nullptr) {
        __atomic_store_n(&_keeper->firmware.ends, true, __ATOMIC_RELEASE);
    }
    if (_timer) {
        // Behind the gate, so after a look that runs, and what that has set is cancelled
        _work->runActionBlock(^IOReturn {
            _timer->disable();
            return kIOReturnSuccess;
        });
        _work->removeEventSource(_timer.get());
        _timer.reset();
    }
    if (_keeper != nullptr) {
        _keeper->giveBack();
    }
    super::stop(provider);
}

void BroadcomBCM2712Clocks::free()
{
    if (_keeper != nullptr) {
        _keeper->~Keeper();
        IODelete(_keeper, Keeper, 1);
    }
    super::free();
}

void BroadcomBCM2712Clocks::look()
{
    const uint64_t pause = _keeper->look();
    show();
    if (!_keeper->firmware.ending()) {
        _timer->setTimeoutMS(static_cast<UInt32>(pause / 1000));
    }
}

/// Only numbers that say nothing about which board this is
void BroadcomBCM2712Clocks::show()
{
    const Clocks::Shown &shown = _keeper->shown;
    const Clocks::Clock &arm = _keeper->arm(), &core = _keeper->core();
    const struct { const char *name; uint64_t value; } numbers[] = {
        { "ARM Largest (Hz)", arm.largest }, { "ARM Smallest (Hz)", arm.smallest }, { "ARM Last Asked (Hz)", arm.asked }, { "ARM Last Measured (Hz)", arm.measured },
        { "Core Largest (Hz)", core.largest }, { "Core Smallest (Hz)", core.smallest }, { "Core Last Asked (Hz)", core.asked }, { "Core Last Measured (Hz)", core.measured },
        { "Temperature (1/1000 C)", shown.temperature }, { "Throttled Now", shown.throttled & 0xffff }, { "Throttled Since the Start", shown.throttled >> 16 },
        { "Slowdowns", shown.slowdowns }, { "Requests", shown.requests }, { "Requests Again", shown.again }, { "Looks", shown.looks },
        { "Last Look (s since the start)", shown.lastLook / Clocks::kSecond }, { "Last Measurement (s since the start)", shown.lastMeasured / Clocks::kSecond },
        { "Questions", shown.questions }, { "Questions Without an Answer", shown.silences }, { "All Questions (us)", shown.all }, { "Longest Question (us)", shown.longest },
    };
    for (const auto &number : numbers) {
        setProperty(number.name, number.value, 64);
    }
    setProperty("State", Clocks::kStates[static_cast<uint32_t>(shown.state)]);
}
