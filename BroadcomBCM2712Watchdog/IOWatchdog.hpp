//
//  IOWatchdog.hpp
//  BroadcomBCM2712Watchdog
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Declarations of interfaces of Apple's. Our own text here is under the Apache License 2.0; CREDITS.md says where each declaration comes from.
//
//  The class in watchdog.kext of macOS 26.5 (25F71), for which Apple publishes no header. The names, the order and the size come from
//  the KDK's binary; Tools/Watchdog/check-kext.py compares each build with it.
//
//  What Apple's code does with it, read in the same binary:
//    start()             reads the boot-args, then publishProperties(), registerService(), enableWatchdog(), IOService::start().
//                        With wdt=-1 (and for kernPOST) enableWatchdog() is left out
//    stop()              disableWatchdog(), IOService::stop()
//    checkWatchdog()     panics if watchdogd has not checked in for too long. Nobody but a subclass calls it
//    extendWatchdog()    nobody calls it
//    userspaceDisableUserspaceMonitoring()
//                        what watchdogd's own call for it does: from then on userspaceCheckEnabled() says no, as with wdt=-1. It only reads its first argument. watchdogd asks
//                        that right after its start, before anything else, and ends without an error if the answer is no
//

#ifndef IOWatchdog_hpp
#define IOWatchdog_hpp

#include <IOKit/IOService.h>

struct IOExternalMethodArguments;

class IOWatchdog : public IOService
{
    OSDeclareAbstractStructors(IOWatchdog)

public:
    bool start(IOService *provider, unsigned long long timeout, unsigned long long options);    // not virtual
    void stop(IOService *provider) override;
    IOReturn newUserClient(task_t task, void *security, UInt32 type, OSDictionary *properties, IOUserClient **handler) override;

    virtual void enableWatchdog() = 0;
    virtual void disableWatchdog() = 0;
    virtual void extendWatchdog() = 0;
    virtual void publishProperties();

    void checkWatchdog();                                                                       // not virtual
    static IOReturn userspaceDisableUserspaceMonitoring(OSObject *target, void *, IOExternalMethodArguments *);

private:
    UInt8 _apple[0xf8 - sizeof(IOService)];
};

static_assert(sizeof(IOWatchdog) == 0xf8, "the size of IOWatchdog in macOS 26.5");

#endif /* IOWatchdog_hpp */
