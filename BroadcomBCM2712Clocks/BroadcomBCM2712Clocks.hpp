//
//  BroadcomBCM2712Clocks.hpp
//  BroadcomBCM2712Clocks
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Keeps the Raspberry Pi 5's processor at its full clock, if the boot argument bcm2712-full-clocks=1 asks for it. Without that it only reads. Either way
//  the registry shows the clocks, the temperature and whether the firmware slows the board down.
//
//  The firmware runs at the full clock for up to 60 s after the board's start, and then at the lowest until a system asks for more. The driver asks for the largest
//  rate that the firmware names, with the platform expert's function "bcm2712-firmware", beside BroadcomBCM2712Mailbox on the same node, "firmware". Clocks.hpp says when.
//
//  There is no user client and no property that can be set: no app gets a way to a clock.
//

#ifndef BroadcomBCM2712Clocks_hpp
#define BroadcomBCM2712Clocks_hpp

#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/c++/OSSharedPtr.h>
#include "Clocks.hpp"

class BroadcomBCM2712Clocks : public IOService
{
    OSDeclareDefaultStructors(BroadcomBCM2712Clocks)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

private:
    struct Firmware {
        IOService *provider = nullptr;                          ///< Ours, until stop() ends
        OSSharedPtr<const OSSymbol> function;
        bool ends = false;                                      ///< Atomic
        bool logsAll = false;                                   ///< The boot argument bcm2712-log

        Clocks::Outcome ask(uint32_t tag, uint32_t *words, uint32_t count);
        static uint64_t microseconds();
        static void sleep(uint64_t microseconds);
        bool ending() const { return __atomic_load_n(&ends, __ATOMIC_ACQUIRE); }
        static void log(const char *text);
        void detail(const char *text) const;
    };
    using Keeper = Clocks::Keeper<Firmware>;

    void look();
    void show();

    Keeper *_keeper;
    OSSharedPtr<IOWorkLoop> _work;                              ///< Only the looks run on it, so its gate is held as long as the firmware takes
    OSSharedPtr<IOTimerEventSource> _timer;
};

#endif /* BroadcomBCM2712Clocks_hpp */
