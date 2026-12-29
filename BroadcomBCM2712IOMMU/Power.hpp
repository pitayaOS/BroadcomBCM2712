//
//  Power.hpp
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What both kexts (BroadcomBCM2712IOMMU, BroadcomBCM2712HEVC) need before they touch a register on a Pi: the decoder's clock (Clock.hpp), and
//  the guard.
//
//  THE GUARD: BroadcomBCM2712Watchdog sets the board's watchdog to run out in 15 s, and nobody sets it back (GuardCalls.h there). It is set before
//  a stretch in which hardware is touched, and taken back behind it. An access that never comes back stops the core that made it: then nobody
//  takes the guard back, and the board restarts.
//  WITHOUT THE GUARD NO REGISTER IS TOUCHED. One holder at a time: the two kexts wait for each other here, some seconds at most.
//
//  15 s and not less, also for a single picture: a thread may have to wait for its turn on a busy machine, and a Pi that is well must not restart
//  for that.
//
#pragma once
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include "Clock.hpp"

// The service: Apple's class, from which a watchdog driver is made. One that does not know the call below refuses it, and then the decoder is left alone
#define kBCM2712GuardClass "IOWatchdog"
#define kBCM2712Guard "bcm2712-guard"               // param1: milliseconds, 1 to 15000, or 0: taken back; param2: the holder

/// Sets the watchdog, or takes it back (0)
struct BCM2712Guard {
    virtual IOReturn set(uint32_t milliseconds) = 0;
};

class BCM2712Power
{
public:
    enum : uint32_t { kLimit = 15000, kPatience = 3000 };                   // milliseconds: until the board restarts; for another holder to be done
    enum : uint32_t { kGap = 3, kGapEvery = 1000 };                         // milliseconds: once in kGapEvery the guard is free for kGap, see room()

    BCM2712Power(BCM2712Clock::Firmware &firmware, BCM2712Guard &guard) : fClock(firmware), fGuard(guard) {}

    /// The clock on and slow, as it has to be before the first access
    bool begin() { return fClock.begin(); }
    /// The fast rate while a film is there, as in the recordings; else the slow one. After a fault nobody knows how the clock is, so it begins anew
    bool fast(bool wanted)
    {
        const uint32_t rate = wanted ? BCM2712Clock::kFast : BCM2712Clock::kSlow;
        return fClock.rate(rate) || (fClock.begin() && fClock.rate(rate));
    }
    bool on() const { return fClock.rate() != 0; }
    uint32_t hertz() const { return fClock.rate(); }
    /// What the firmware answered last, for the log
    const BCM2712Clock::Said *said(uint32_t number) const { return fClock.said(number); }

    /// Before a stretch in which registers are touched. False: nothing may be touched
    bool enter()
    {
        if (!on() || fInside) return false;
        room();
        IOReturn result = fGuard.set(kLimit);
        for (uint32_t waited = 0; result == kIOReturnExclusiveAccess && waited < kPatience; waited += 5) {
            IOSleep(5);
            result = fGuard.set(kLimit);
        }
        return fInside = result == kIOReturnSuccess;
    }
    /// Behind it. False: the guard could not be taken back, and the board will restart
    bool leave()
    {
        if (!fInside) return true;
        fInside = false;
        fLeft = mach_absolute_time();
        return fGuard.set(0) == kIOReturnSuccess || fGuard.set(0) == kIOReturnSuccess;
    }

private:
    BCM2712Clock::Clock fClock;
    BCM2712Guard &fGuard;
    bool fInside = false;
    uint64_t fLeft = 0, fFree = 0;                  // when the guard was last taken back here, and when it was last free for kGap at a stretch

    /// Other drivers may need the guard, too, several times a second for a few milliseconds. Between two pictures of a program that does
    /// not wait for anything it is free for microseconds only. So: if it was not free for kGap by itself within kGapEvery, it is left free here for
    /// that long. That is 3 ms of each second at the highest pace, and nothing for a film that plays at its own pace
    void room()
    {
        uint64_t every = 0, gap = 0;
        nanoseconds_to_absolutetime(uint64_t(kGap) * 1000000, &gap);
        nanoseconds_to_absolutetime(uint64_t(kGapEvery) * 1000000, &every);
        const uint64_t now = mach_absolute_time();
        if (fLeft == 0 || now - fLeft >= gap) {
            fFree = now;
        } else if (now - fFree >= every) {
            IOSleep(kGap);
            fFree = mach_absolute_time();
        }
    }
};

/// The firmware, through the kernel's platform expert, which lets only the questions pass that are on its list
struct BCM2712PiFirmware final : BCM2712Clock::Firmware {
    bool ask(uint32_t tag, uint32_t *words, uint32_t count) override
    {
        const OSSymbol *name = OSSymbol::withCString("bcm2712-firmware");
        IOService *platform = IOService::getPlatform();
        const IOReturn result = name && platform ? platform->callPlatformFunction(name, false, reinterpret_cast<void *>(uintptr_t(tag)), words, reinterpret_cast<void *>(uintptr_t(count)), nullptr)
                                                 : kIOReturnNoMemory;
        OSSafeReleaseNULL(name);
        return result == kIOReturnSuccess;
    }
};

/// The guard, through the watchdog's service (../BroadcomBCM2712Watchdog/GuardCalls.h)
struct BCM2712PiGuard final : BCM2712Guard {
    IOService *service = nullptr;                   // retained by whoever has this
    void *holder = nullptr;
    IOReturn set(uint32_t milliseconds) override
    {
        const OSSymbol *name = OSSymbol::withCString(kBCM2712Guard);
        const IOReturn result = name && service ? service->callPlatformFunction(name, false, reinterpret_cast<void *>(uintptr_t(milliseconds)), holder, nullptr, nullptr) : kIOReturnNoMemory;
        OSSafeReleaseNULL(name);
        return result;
    }
};

/// For tests without the hardware; neither kext uses it. A firmware and a guard that keep account, and go wrong if they are told to. `lie`: the
/// number of the firmware's question that is answered badly, from 1, or 0
struct BCM2712InventedPower final : BCM2712Clock::Firmware, BCM2712Guard {
    bool on = false, rated = false, held = false, refuses = false;
    uint32_t hertz = 0, asked = 0, lie = 0, sets = 0, backs = 0;
    uint64_t back = 0, since = 0, longest = 0;      // how long, at most, nobody else could have had the guard for BCM2712Power::kGap at a stretch
    BCM2712Guard *real = nullptr;                   // the watchdog's driver itself, if there is one: in a simulator it only pretends
    bool ask(uint32_t tag, uint32_t *words, uint32_t) override
    {
        const bool good = ++asked != lie;
        if (tag == 0x38001 && good) on = true;
        if (tag == 0x38002 && good && on) hertz = words[1], rated = true;
        if (tag == 0x30001) words[1] = on && rated && good;       // as was seen on a Pi: 1 only after a rate was set
        if (tag == 0x30047) words[0] = 0, words[1] = good ? 910011776 : 0;
        if (tag == 0x30002) words[1] = good ? hertz : 0;
        return true;                                // a bad answer is a lie: the call itself went well
    }
    IOReturn set(uint32_t milliseconds) override
    {
        if (milliseconds && refuses) return kIOReturnNotResponding;
        if (milliseconds && held) return kIOReturnExclusiveAccess;          // stricter than the real one: whoever sets it twice has forgotten to take it back
        if (real) {
            const IOReturn result = real->set(milliseconds);
            if (result != kIOReturnSuccess) return result;
        }
        const uint64_t now = mach_absolute_time();
        if (milliseconds) {
            uint64_t gap = 0;
            nanoseconds_to_absolutetime(uint64_t(BCM2712Power::kGap) * 1000000, &gap);
            if (back == 0 || now - back >= gap) since = now;
            sets++;
        } else {
            back = now, backs++;
            if (now - since > longest) longest = now - since;
        }
        held = milliseconds != 0;
        return kIOReturnSuccess;
    }
};
