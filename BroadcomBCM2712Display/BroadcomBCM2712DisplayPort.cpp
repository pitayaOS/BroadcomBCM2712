//
//  BroadcomBCM2712DisplayPort.cpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include "BroadcomBCM2712DisplayPort.hpp"

#define super IOService
OSDefineMetaClassAndAbstractStructors(BroadcomBCM2712DisplayPort, IOService)

bool BroadcomBCM2712DisplayPort::init(OSDictionary *properties)
{
    _lock = IOSimpleLockAlloc();
    _ways = Display::Ways::of(arguments(), false, false, Display::Places::known);
    return super::init(properties) && _lock != nullptr;
}

void BroadcomBCM2712DisplayPort::free()
{
    OSSafeReleaseNULL(_next);
    if (_lock != nullptr) {
        IOSimpleLockFree(_lock);
    }
    super::free();
}

void BroadcomBCM2712DisplayPort::listen(IOInterruptEventSource *listener)
{
    const IOInterruptState interrupts = IOSimpleLockLockDisableInterrupt(_lock);
    _listener = listener;
    IOSimpleLockUnlockEnableInterrupt(_lock, interrupts);
}

uint32_t BroadcomBCM2712DisplayPort::takeEvents()
{
    const IOInterruptState interrupts = IOSimpleLockLockDisableInterrupt(_lock);
    const uint32_t events = _events;
    _events = 0;
    IOSimpleLockUnlockEnableInterrupt(_lock, interrupts);
    return events;
}

void BroadcomBCM2712DisplayPort::forgetWake()
{
    const IOInterruptState interrupts = IOSimpleLockLockDisableInterrupt(_lock);
    _events &= ~static_cast<uint32_t>(kAwake);
    IOSimpleLockUnlockEnableInterrupt(_lock, interrupts);
}

void BroadcomBCM2712DisplayPort::tell(uint32_t events)
{
    const IOInterruptState interrupts = IOSimpleLockLockDisableInterrupt(_lock);
    _events |= events;
    if (_listener != nullptr) {
        _listener->interruptOccurred(nullptr, nullptr, 0);
    }
    IOSimpleLockUnlockEnableInterrupt(_lock, interrupts);
}

void BroadcomBCM2712DisplayPort::registerAfterUs(BroadcomBCM2712DisplayPort *next)
{
    next->retain();
    const IOInterruptState interrupts = IOSimpleLockLockDisableInterrupt(_lock);
    _next = next;
    IOSimpleLockUnlockEnableInterrupt(_lock, interrupts);
}

void BroadcomBCM2712DisplayPort::displayHasStarted()
{
    const IOInterruptState interrupts = IOSimpleLockLockDisableInterrupt(_lock);
    BroadcomBCM2712DisplayPort *next = _next;
    _next = nullptr;                                    // a display that starts here once more finds nothing left to do
    IOSimpleLockUnlockEnableInterrupt(_lock, interrupts);
    if (next != nullptr) {
        next->registerService();
        next->release();
    }
}

Display::Arguments BroadcomBCM2712DisplayPort::arguments()
{
    Display::Arguments given;
    PE_parse_boot_argn("bcm2712-display-modes", &given.modes, sizeof(given.modes));
    PE_parse_boot_argn("bcm2712-display-port", &given.port, sizeof(given.port));
    PE_parse_boot_argn("bcm2712-display-plug", &given.plug, sizeof(given.plug));
    PE_parse_boot_argn("bcm2712-display-queue", &given.queue, sizeof(given.queue));
    PE_parse_boot_argn("bcm2712-display-pointer", &given.pointer, sizeof(given.pointer));
    PE_parse_boot_argn("bcm2712-display-straight", &given.straight, sizeof(given.straight));
    PE_parse_boot_argn("bcm2712-display-fill", &given.fill, sizeof(given.fill));
    PE_parse_boot_argn("bcm2712-display-two", &given.two, sizeof(given.two));
    PE_parse_boot_argn("bcm2712-display-screens", &given.screens, sizeof(given.screens));
    return given;
}
