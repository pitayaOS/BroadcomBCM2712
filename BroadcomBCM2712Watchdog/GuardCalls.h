//
//  GuardCalls.h
//  BroadcomBCM2712Watchdog
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The guard, for other kexts. Who touches hardware that may never answer hangs on the bus, and no code gets him out of there. So he arms the
//  watchdog first and takes it back afterwards, in the same thread:
//
//      service->callPlatformFunction(kGuardCall, false, (void *)(uintptr_t)milliseconds, holder, nullptr, nullptr)
//
//      milliseconds    1 to kGuardLongest: from now on so long, also again for the same holder. 0: taken back
//      holder          any address of the caller's own, not null. There is one holder at a time
//
//  Nobody sets the counter back meanwhile, the driver itself neither: if the thread hangs, the board restarts. It works with wdt=-1, too. Not
//  from an interrupt, as the call may sleep. Who has it when the whole machine falls asleep has it for kGuardLongest from the waking on.
//
//      kIOReturnSuccess            armed, or taken back
//      kIOReturnExclusiveAccess    somebody else has it, or the machine is about to sleep: try again
//      kIOReturnNotOpen            nothing to take back
//      kIOReturnBadArgument        too long, or no holder
//      kIOReturnDeviceError        the hardware does not read back as it was set: do not touch anything. If it was to be taken back: try again, or the board restarts
//      kIOReturnUnsupported        this watchdog has no guard
//
//  The service: IOService::serviceMatching(kGuardService), Apple's class for whatever watchdog there is.
//

#ifndef GuardCalls_h
#define GuardCalls_h

#define kGuardCall "bcm2712-guard"                      ///< also a property of the service, true
#define kGuardService "IOWatchdog"
#define kGuardLongest 15000                             ///< ms

#endif /* GuardCalls_h */
