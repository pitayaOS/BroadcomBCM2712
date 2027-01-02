//
//  BroadcomBCM2712Watchdog.hpp
//  BroadcomBCM2712Watchdog
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The Raspberry Pi 5's hardware watchdog for Apple's watchdog.kext, which has the logic and the user client of watchdogd. This class
//  adds the hardware and the periodic work: every 4 s a pat. The board resets about 16 s after the last one, so a kernel that hangs is reset, also
//  one that hangs in its panic; after a panic that ends well the kernel restarts the board by itself.
//
//  There are three ways (WatchdogChoice.h):
//    no boot argument    the kernel only. watchdogd hears, as Apple's class says it with wdt=-1, that nothing is to be watched, and ends without an error. A slow macOS is not reset
//    -wdt-no-iokit alone, or wdt= with another number than -1
//                        macOS too: before each pat checkWatchdog(), which panics when user space has stopped checking in. With a number that has no 8 in it Apple's class does not look, and it is the kernel only
//    wdt=-1              off. The driver is there for the answer to watchdogd, and for the guard
//
//  While the watchdog is on, a kernel that is halted over SWD is also reset.
//
//  While the whole machine sleeps the kernel sets the counter back (WatchdogSleep.h). Once it is awake the pats go on.
//
//  The guard (GuardCalls.h): another kext arms the watchdog around a touch of hardware that may never answer, and nobody sets the counter back
//  until it is taken back.
//
//  In the registry:
//    ResetStatus         the block's RSTS when the driver started: what reset the board last
//    LeastTimeLeft       ms that were left at the latest of all pats so far, the kernel's in sleep too; 0 if the watchdog was found switched off
//    bcm2712-guard       true: there is a guard
//    SetBackInSleep      how often the kernel set the counter back in the last sleep. Not there before the first
//    RanOut              without registers only: how often a Pi would have been reset
//
//  Root can set GuardTest to a number of milliseconds: the guard is armed and not taken back, and a healthy board has to restart.
//
//  The device tree's node (DeviceTree/wdt.dtsi):
//    compatible          "brcm,bcm2712-pm"
//    no-hardware         there if it has no registers (QEMU): two numbers and a clock stand in for them
//

#ifndef BroadcomBCM2712Watchdog_hpp
#define BroadcomBCM2712Watchdog_hpp

#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/c++/OSSharedPtr.h>
#include "IOWatchdog.hpp"
#include "WatchdogChoice.h"
#include "WatchdogHardware.h"
#include "WatchdogSleep.h"

class BroadcomBCM2712Watchdog : public IOWatchdog
{
    OSDeclareDefaultStructors(BroadcomBCM2712Watchdog)

public:
    // IOService
    bool start(IOService *provider) override;
    void free() override;
    IOReturn setProperties(OSObject *properties) override;
    IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *milliseconds, void *holder, void *, void *) override;
    using IOService::callPlatformFunction;

    // IOWatchdog
    void enableWatchdog() override;
    void disableWatchdog() override;
    void extendWatchdog() override;
    void publishProperties() override;

private:
    static constexpr UInt32 kPeriod = 4000;         // ms

    bool mapRegisters();
    void publishInherited();
    void noteTimeLeft(UInt32 milliseconds);
    void pat();
    void rest();
    IOReturn fallAsleep();
    IOReturn wakeUp();
    static UInt32 feed(void *driver);
    IOReturn askInSleep(bool on);
    static bool writesImage();
    IOReturn guard(uint64_t milliseconds, void *holder);
    IOReturn guardInside(UInt32 milliseconds, void *holder);
    void tick(IOTimerEventSource *timer);
    void ranOut(IOTimerEventSource *timer);

    /// The PM block, for WatchdogHardware.h, or what stands in for it
    struct Registers {
        BroadcomBCM2712Watchdog *driver;

        uint32_t read(uint32_t offset) const;
        void write(uint32_t offset, uint32_t value) const;
    };
    friend struct Registers;

    OSSharedPtr<IOMemoryMap> _registers;            // none with no-hardware
    OSSharedPtr<IOTimerEventSource> _standInTimer;  // none with registers, as the three that follow
    UInt32 _standInControl;
    UInt64 _standInEnd;                             // when its counter is at 0
    UInt32 _ranOut;
    OSSharedPtr<IOWorkLoop> _workLoop;
    OSSharedPtr<IOTimerEventSource> _timer;
    WatchdogChoice::Way _way;                       // from start() on
    bool _on;                                       // changes on the work loop only, as do the registers and the holder
    void *_holder;                                  // the guard's; null: nobody
    bool _hasGuarded;
    WatchdogSleep<WatchdogHardware<Registers>> _sleep;
    UInt32 _leastTimeLeft;                          // ms
};

#endif /* BroadcomBCM2712Watchdog_hpp */
