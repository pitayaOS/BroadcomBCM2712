//
//  BroadcomBCM2712GPIO.hpp
//  BroadcomBCM2712GPIO
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The one owner of the pins that go to the Pi 5's Wi-Fi and Bluetooth chip, GPIO 24 to 35. The power lines of both, 28 and 29, are bits of the
//  same registers, and so are the pins' functions: two drivers that each read, change and write them would undo each other's work.
//
//  For other kexts, through callPlatformFunction() on this service, which registers itself once it can be used:
//
//    "bcm2712-gpio-output"   line, level (0 or 1)        the line drives this level
//    "bcm2712-pin"           pin, function, pull         function: "gpio", "sdio" or "uart"; pull: "none", "up" or "down"
//                            pin, "orig", nullptr        all of this pin as it was when this driver started. For a power line that can be on:
//                                                      to leave the chip off, drive the line low and leave it so
//
//  Numbers go in as they are, cast to void *; names as const char *. From a thread only: a lock is taken that may sleep.
//  Pass false for `waitForFunction`: IOKit would wait for ever for a call whose name is misspelled. Wait for the service instead, with a limit.
//
//    kIOReturnNotPermitted   not one of our lines
//    kIOReturnUnsupported    the pin does not have this function
//    kIOReturnBadArgument    a level, function or pull that does not exist
//
//  It cannot see who calls, and does not keep the drivers from each other's pins. It writes nothing until it is called.
//
//  In the registry: GPIO24 to GPIO35, what the registers said after the last call. "Power Button": "pressed" or "not pressed", read whenever
//  somebody asks for all of the service's properties, as ioreg does. Who asks for this one alone gets what the last one to ask for all saw.
//
//  In sleep the power button wakes the Pi (PowerButton.hpp), if the kernel has sleep and calls its drivers in it. The button's line is only read.
//
//  The device tree's node (DeviceTree/gpio.dtsi):
//    compatible          "brcm,bcm2712-gpio"
//    pin-layout          "c0" (also for C1) or "d0": the chip's stepping. Anything else, and the driver does not start
//    no-hardware         there if it has no registers (QEMU): the same, with memory in their place
//

#ifndef BroadcomBCM2712GPIO_hpp
#define BroadcomBCM2712GPIO_hpp

#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSSharedPtr.h>
#include "PowerButton.hpp"
#include "WirelessPins.hpp"

class BroadcomBCM2712GPIO : public IOService
{
    OSDeclareDefaultStructors(BroadcomBCM2712GPIO)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;
    bool serializeProperties(OSSerialize *serialize) const override;
    IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4) override;
    using IOService::callPlatformFunction;

private:
    /// Both blocks, for WirelessPins.hpp
    struct Registers {
        IOVirtualAddress pins, gpio;

        uint32_t read(WirelessPins::Block block, uint32_t offset) const;
        void write(WirelessPins::Block block, uint32_t offset, uint32_t value) const;
    };
    using Pins = WirelessPins::Pins<Registers>;

    bool readLayout(IOService *provider);
    bool mapRegisters();
    void logRegisters() const;
    void publish();
    Pins pins() const { return Pins(_registers, _layout); }

    IOReturn output(uint64_t line, uint64_t level);
    IOReturn setPin(uint64_t line, const char *function, const char *pull);

    uint32_t buttonData() const { return _registers.read(WirelessPins::Block::gpio, WirelessPins::kData); }
    IOReturn setWakeCheck(bool on);
    void startWaking();
    void stopWaking();
    static UInt32 wakeCheck(void *target);

    IOLock *_lock;                                  // around every change, and publish()
    WirelessPins::Layout _layout;
    Registers _registers;
    OSSharedPtr<IOMemoryMap> _pinsMap, _gpioMap;    // none with no-hardware
    UInt32 _memory[(WirelessPins::kPinsLength + WirelessPins::kGPIOLength) / 4];    // in their place then
    WirelessPins::State _before[WirelessPins::kCount];                              // when we started

    bool _hasButton;                                // the registers can be read, and are a Pi's
    bool _wakes;                                    // the kernel has our wakeCheck()
    PowerButton::Wake _wake;                        // for wakeCheck(), and the action before it
};

#endif /* BroadcomBCM2712GPIO_hpp */
