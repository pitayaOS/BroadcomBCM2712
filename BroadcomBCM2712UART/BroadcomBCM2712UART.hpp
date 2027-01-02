//
//  BroadcomBCM2712UART.hpp
//  BroadcomBCM2712UART
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The serial port to the Pi 5's Bluetooth chip, for that chip's driver, which calls it by name: see UARTCalls.hpp. It is no serial port of macOS's:
//  what macOS sees is up to the driver above.
//
//  Bytes move between the UART and the two queues in the interrupt itself, so that they do not wait for a thread. Only the callback runs on one. The
//  pins, GPIO 24 to 27, are set through BroadcomBCM2712GPIO; the chip's power line belongs to its driver.
//
//  The device tree's node (DeviceTree/uarta.dtsi):
//    compatible          "brcm,bcm7271-uart"
//    registers           their address for the processor and their length, 8 bytes each
//    interrupts          a level
//    clock-frequency     Hz
//    reg-shift, reg-io-width     for QEMU, whose 8250 has registers of one byte, side by side: 0 and 1. Without them 2 and 4, as on the Pi
//    emulated            for QEMU too, where bytes take no time and RTS does not go off by itself: without this property the driver insists on both
//
//  In the registry: what the examination at the start has seen (Clock, ReceiveFIFO, SendFIFO, FlowControl, HoldRTS), and Rate while it is open.
//

#ifndef BroadcomBCM2712UART_hpp
#define BroadcomBCM2712UART_hpp

#include <IOKit/IOFilterInterruptEventSource.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/c++/OSSharedPtr.h>
#include "UART.hpp"

class BroadcomBCM2712UART : public IOService
{
    OSDeclareDefaultStructors(BroadcomBCM2712UART)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;
    IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4) override;
    using IOService::callPlatformFunction;

private:
    struct Registers {
        IOVirtualAddress base;
        uint32_t shift;
        bool bytes;

        uint32_t read(uint32_t number) const;
        void write(uint32_t number, uint32_t value) const;
    };
    using Port = UART::Port<Registers>;

    bool prepare(IOService *provider);
    bool examine(uint32_t clock, bool emulated);

    IOReturn open(uint32_t rate, UARTCallback callback, void *context);
    IOReturn close();
    IOReturn setRate(uint32_t rate);
    IOReturn look(uint8_t *out, uint32_t room, uint32_t *count);
    IOReturn setPins(bool uart);

    /// Runs `work` on the port with its lock, if it is open, and has the callback called if there is something to tell.
    template <class Work>
    IOReturn withPort(Work work);
    /// `change` is done once all has been sent. Waits for that, and sleeps meanwhile.
    template <class Change>
    IOReturn whenSent(Change change);
    bool interruptOccurred(IOFilterInterruptEventSource *source);
    void tell(IOInterruptEventSource *source, int count);

    OSSharedPtr<IOMemoryMap> _map;
    OSSharedPtr<IOWorkLoop> _workLoop;
    OSSharedPtr<IOFilterInterruptEventSource> _source;
    OSSharedPtr<IOService> _pins;               // BroadcomBCM2712GPIO, from the first open on
    IOLock *_control;                           // around open and close. A callback must not take it, as close waits for that
    bool _stopped;                              // no open any more

    IOSimpleLock *_lock;                        // around everything below; taken in the interrupt too, so only with interrupts off: see look()
    Port *_port;
    bool _open;
    UARTCallback _callback;
    void *_context;
};

#endif /* BroadcomBCM2712UART_hpp */
