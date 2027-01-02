//
//  BroadcomBCM2712Mailbox.hpp
//  BroadcomBCM2712Mailbox
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Lets apps read the Raspberry Pi 5's state from its firmware: temperature, throttling, clocks, voltages, the power chip's readings, the board's revision. What
//  they can ask is a fixed list (MailboxCalls.h), and what could identify it is hidden. Only root gets the bootloader's settings as they are, and
//  only root can change something: the firmware's flag for one start. Nothing else on the board is changed.
//
//  The questions go up to the platform expert, function "bcm2712-firmware", so that they take their turn with everybody else's. The driver
//  sits on the device tree's node "firmware", which the platform expert uses, too.
//
//  Optional in that node: supply-milliamps, what the power supply can give, if the loader knows it.
//

#ifndef BroadcomBCM2712Mailbox_hpp
#define BroadcomBCM2712Mailbox_hpp

#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSSharedPtr.h>
#include "Mailbox.hpp"

class BroadcomBCM2712Mailbox : public IOService
{
    OSDeclareDefaultStructors(BroadcomBCM2712Mailbox)

public:
    bool start(IOService *provider) override;
    void free() override;
    IOReturn newUserClient(task_t task, void *security, UInt32 type, OSDictionary *properties, IOUserClient **handler) override;

    /// For the user clients: from any thread that may sleep, many at once
    IOReturn read(uint64_t request, char *text, uint32_t room, uint32_t &length, int32_t &code, uint64_t &age);
    IOReturn readWhole(uint64_t request, char *text, uint32_t room, uint32_t &length, int32_t &code, uint64_t &age, uint32_t &flags);
    /// For root alone: whether the calling program is that is looked at here, at each call
    IOReturn readOpen(uint64_t request, char *text, uint32_t room, uint32_t &length, int32_t &code, uint64_t &age, uint32_t &flags);
    /// For root alone, too, and looked at in the same way
    IOReturn tryboot(uint64_t wanted, uint32_t &flags);
    uint32_t boardRevision() { return isInactive() ? 0 : _answers->boardRevision(); }
    uint32_t supplyMilliamps() const { return _supply; }

private:
    struct Firmware {
        struct Lock {
            IOLock *held = IOLockAlloc();
            ~Lock() { if (held != nullptr) { IOLockFree(held); } }
            bool valid() const { return held != nullptr; }
            void lock() { IOLockLock(held); }
            void unlock() { IOLockUnlock(held); }
        };
        OSSharedPtr<IOService> provider;                        // held, as a call may still wait for its turn when all is being ended
        const OSSymbol *function = nullptr;
        OSNumber *questions = nullptr, *silences = nullptr, *longest = nullptr, *total = nullptr, *times[Mailbox::kTimeClasses] = {};     // in the registry

        Mailbox::Outcome ask(uint32_t tag, uint32_t *words, uint32_t count);
        static uint64_t microseconds();
        static void sleep(uint64_t microseconds) { IOSleep(static_cast<unsigned int>((microseconds + 999) / 1000)); }
        static bool callerIsRoot();
        static void wipe(void *at, size_t size) { memset_s(at, size, 0, size); }    // memset() may be left out by the compiler where nobody reads the memory again
        static bool wait(Lock &lock, const void *event, uint64_t until);
        static void wake(Lock &lock, const void *event) { IOLockWakeup(lock.held, const_cast<void *>(event), false); }
    };
    using Answers = Mailbox::Answers<Firmware>;

    Answers *_answers;
    OSSharedPtr<const OSSymbol> _function;
    OSSharedPtr<OSNumber> _questions, _silences, _longest, _total, _times[Mailbox::kTimeClasses];
    uint32_t _supply;
};

/// One for each app that has the service open. It keeps nothing, so there is nothing to give back when the app ends.
class BroadcomBCM2712MailboxUserClient : public IOUserClient
{
    OSDeclareDefaultStructors(BroadcomBCM2712MailboxUserClient)

public:
    bool start(IOService *provider) override;
    IOReturn clientClose() override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *dispatch, OSObject *target, void *reference) override;

private:
    static IOReturn interface(OSObject *target, void *reference, IOExternalMethodArguments *arguments);
    static IOReturn read(OSObject *target, void *reference, IOExternalMethodArguments *arguments);
    static IOReturn readWhole(OSObject *target, void *reference, IOExternalMethodArguments *arguments);
    static IOReturn readOpen(OSObject *target, void *reference, IOExternalMethodArguments *arguments);
    static IOReturn tryboot(OSObject *target, void *reference, IOExternalMethodArguments *arguments);
    static IOReturn board(OSObject *target, void *reference, IOExternalMethodArguments *arguments);

    OSSharedPtr<BroadcomBCM2712Mailbox> _mailbox;               // our provider, held: a call may still wait for its turn when both are being ended
};

#endif /* BroadcomBCM2712Mailbox_hpp */
