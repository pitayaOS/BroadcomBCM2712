//
//  BroadcomBCM2712Mailbox.cpp
//  BroadcomBCM2712Mailbox
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include "BroadcomBCM2712Mailbox.hpp"

#define LOG(format, ...) IOLog("BroadcomBCM2712Mailbox: " format "\n", ##__VA_ARGS__)

using Mailbox::Outcome;

// MARK: - The service

#define super IOService
OSDefineMetaClassAndStructors(BroadcomBCM2712Mailbox, IOService)

/// One at a time, so the counters need no more
Outcome BroadcomBCM2712Mailbox::Firmware::ask(uint32_t tag, uint32_t *words, uint32_t count)
{
    questions->addValue(1);
    const uint64_t began = microseconds();
    // Nobody waits for a function of that name: IOKit would do so for ever
    const IOReturn result = provider->callPlatformFunction(function, false, reinterpret_cast<void *>(static_cast<uintptr_t>(tag)), words,
        reinterpret_cast<void *>(static_cast<uintptr_t>(count)), nullptr);
    const uint64_t took = microseconds() - began;
    if (took > longest->unsigned64BitValue()) {
        longest->setValue(took);
    }
    total->addValue(static_cast<SInt64>(took));
    times[Mailbox::timeClass(took)]->addValue(1);
    // Busy: the firmware still owes somebody an answer, and the platform expert has waited for it in vain
    if (result == kIOReturnTimeout || result == kIOReturnBusy) {
        silences->addValue(1);
        return Outcome::timeout;
    }
    return result == kIOReturnSuccess ? Outcome::good : Outcome::unsupported;
}

uint64_t BroadcomBCM2712Mailbox::Firmware::microseconds()
{
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_continuous_time(), &ns);
    return ns / NSEC_PER_USEC;
}

/// The rights of the program that makes the call, as they are now: a call runs on the caller's own thread, so the current task is the caller's, and what it was when it opened the connection does not matter. The kernel compares the
/// effective user of the whole process with 0; that a thread of root's has taken on another user for itself does not count
bool BroadcomBCM2712Mailbox::Firmware::callerIsRoot()
{
    return IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) == kIOReturnSuccess;
}

/// The kernel's deadlines are on a clock that stands still while the machine sleeps, ours goes on: so what is left is what counts
bool BroadcomBCM2712Mailbox::Firmware::wait(Lock &lock, const void *event, uint64_t until)
{
    const uint64_t now = microseconds();
    if (now >= until) {
        return false;
    }
    AbsoluteTime left, deadline;
    nanoseconds_to_absolutetime((until - now) * NSEC_PER_USEC, &left);
    clock_absolutetime_interval_to_deadline(left, &deadline);
    return IOLockSleepDeadline(lock.held, const_cast<void *>(event), deadline, THREAD_UNINT) != THREAD_TIMED_OUT;
}

bool BroadcomBCM2712Mailbox::start(IOService *provider)
{
    if (!super::start(provider)) {
        return false;
    }
    _function.reset(OSSymbol::withCString("bcm2712-firmware"), OSNoRetain);
    _questions.reset(OSNumber::withNumber(0ull, 64), OSNoRetain);
    _silences.reset(OSNumber::withNumber(0ull, 64), OSNoRetain);
    _longest.reset(OSNumber::withNumber(0ull, 64), OSNoRetain);
    _total.reset(OSNumber::withNumber(0ull, 64), OSNoRetain);
    bool counts = _total != nullptr;
    for (OSSharedPtr<OSNumber> &number : _times) {
        number.reset(OSNumber::withNumber(0ull, 64), OSNoRetain);
        counts = counts && number != nullptr;
    }
    _answers = IONew(Answers, 1);
    if (_answers != nullptr) {
        new (_answers) Answers();
    }
    if (_answers == nullptr || !_answers->valid() || !_function || !_questions || !_silences || !_longest || !counts) {
        LOG("no memory: not started");
        stop(provider);
        return false;
    }
    _answers->firmware.provider.reset(provider, OSRetain);
    _answers->firmware.function = _function.get();
    _answers->firmware.questions = _questions.get();
    _answers->firmware.silences = _silences.get();
    _answers->firmware.longest = _longest.get();
    _answers->firmware.total = _total.get();
    for (uint32_t i = 0; i < Mailbox::kTimeClasses; i++) {
        _answers->firmware.times[i] = _times[i].get();
    }

    char version[Mailbox::kTextRoom];
    uint32_t length = 0;
    int32_t code = 0;
    uint64_t age = 0;
    uint32_t flags = 0;                                         // a version that is cut is no reason to stay away
    const Outcome outcome = _answers->readWhole(kMailboxFirmwareVersion, version, sizeof(version) - 1, length, code, age, flags);
    if (outcome != Outcome::good) {
        LOG("the firmware %s: not started", outcome == Outcome::timeout ? "does not answer" : "answers no texts");
        stop(provider);
        return false;
    }
    version[length] = 0;
    for (char *c = version; *c != 0; c++) {
        *c = *c >= ' ' && *c <= '~' ? *c : ' ';                 // three lines
    }
    const uint32_t revision = _answers->boardRevision();
    const OSData *supply = OSDynamicCast(OSData, provider->getProperty("supply-milliamps"));
    _supply = supply != nullptr && supply->getLength() == 4 ? *static_cast<const uint32_t *>(supply->getBytesNoCopy()) : 0;

    setProperty("Questions", _questions.get());
    setProperty("Questions Without an Answer", _silences.get());
    setProperty("Longest Question (us)", _longest.get());
    setProperty("All Questions (us)", _total.get());
    static const char *const names[Mailbox::kTimeClasses] = { "Questions under 1 ms", "Questions under 5 ms", "Questions under 10 ms", "Questions under 30 ms", "Questions of 30 ms and more" };
    for (uint32_t i = 0; i < Mailbox::kTimeClasses; i++) {      // each question counts once, in the first that fits
        setProperty(names[i], _times[i].get());
    }
    setProperty(kIOUserClientClassKey, "BroadcomBCM2712MailboxUserClient");
    LOG("started: board %x, firmware %s", revision, version);
    registerService();
    return true;
}

void BroadcomBCM2712Mailbox::free()
{
    if (_answers != nullptr) {
        _answers->~Answers();
        IODelete(_answers, Answers, 1);
    }
    super::free();
}

IOReturn BroadcomBCM2712Mailbox::newUserClient(task_t task, void *security, UInt32 type, OSDictionary *properties, IOUserClient **handler)
{
    return type == 0 ? super::newUserClient(task, security, type, properties, handler) : kIOReturnUnsupported;
}

static IOReturn resultOf(Outcome outcome)
{
    switch (outcome) {
    case Outcome::good: return kIOReturnSuccess;
    case Outcome::badArgument: return kIOReturnBadArgument;
    case Outcome::noSpace: return kIOReturnNoSpace;
    case Outcome::unsupported: return kIOReturnUnsupported;
    case Outcome::timeout: return kIOReturnTimeout;
    case Outcome::notPrivileged: return kIOReturnNotPrivileged;
    case Outcome::notPermitted: return kIOReturnNotPermitted;
    case Outcome::ioError: return kIOReturnIOError;
    }
}

IOReturn BroadcomBCM2712Mailbox::read(uint64_t request, char *text, uint32_t room, uint32_t &length, int32_t &code, uint64_t &age)
{
    return isInactive() ? kIOReturnNotReady : resultOf(_answers->read(request, text, room, length, code, age));
}

IOReturn BroadcomBCM2712Mailbox::readWhole(uint64_t request, char *text, uint32_t room, uint32_t &length, int32_t &code, uint64_t &age, uint32_t &flags)
{
    return isInactive() ? kIOReturnNotReady : resultOf(_answers->readWhole(request, text, room, length, code, age, flags));
}

IOReturn BroadcomBCM2712Mailbox::readOpen(uint64_t request, char *text, uint32_t room, uint32_t &length, int32_t &code, uint64_t &age, uint32_t &flags)
{
    return isInactive() ? kIOReturnNotReady : resultOf(_answers->readOpen(request, text, room, length, code, age, flags));
}

IOReturn BroadcomBCM2712Mailbox::tryboot(uint64_t wanted, uint32_t &flags)
{
    return isInactive() ? kIOReturnNotReady : resultOf(_answers->tryboot(wanted, flags));
}

// MARK: - The user client

#undef super
#define super IOUserClient
OSDefineMetaClassAndStructors(BroadcomBCM2712MailboxUserClient, IOUserClient)

bool BroadcomBCM2712MailboxUserClient::start(IOService *provider)
{
    _mailbox.reset(OSDynamicCast(BroadcomBCM2712Mailbox, provider), OSRetain);
    if (!_mailbox || !super::start(provider)) {
        return false;
    }
    // Any app may open it; what is for root alone is looked at with each call. IOKit lets calls run side by side, and lets the client go only when none runs any more
    setProperty(kIOUserClientEntitlementsKey, kOSBooleanFalse);
    setProperty(kIOUserClientDefaultLockingKey, kOSBooleanTrue);
    setProperty(kIOUserClientDefaultLockingSetPropertiesKey, kOSBooleanFalse);  // it takes none, and with the lock another process could hold up this one's calls
    setProperty(kIOUserClientDefaultLockingSingleThreadExternalMethodKey, kOSBooleanFalse);
    return true;
}

/// Also when the app has ended, however it did.
IOReturn BroadcomBCM2712MailboxUserClient::clientClose()
{
    terminate();
    return kIOReturnSuccess;
}

IOReturn BroadcomBCM2712MailboxUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *, OSObject *, void *)
{
    // The function; scalars in, bytes in, scalars out, bytes out
    static const IOExternalMethodDispatch calls[] = {
        { interface, 0, 0, 2, 0 },
        { read, 1, 0, 2, kIOUCVariableStructureSize },
        { board, 0, 0, 2, 0 },
        { readWhole, 1, 0, 3, kIOUCVariableStructureSize },
        { readOpen, 1, 0, 3, kIOUCVariableStructureSize },
        { tryboot, 1, 0, 1, 0 },
    };
    static_assert(sizeof(calls) / sizeof(calls[0]) == kMailboxSelectors);
    if (selector >= kMailboxSelectors) {
        return kIOReturnUnsupported;
    }
    if (arguments->asyncWakePort != MACH_PORT_NULL) {           // there is nothing to wait for
        return kIOReturnBadArgument;
    }
    IOExternalMethodDispatch call = calls[selector];
    return super::externalMethod(selector, arguments, &call, this, nullptr);
}

IOReturn BroadcomBCM2712MailboxUserClient::interface(OSObject *, void *, IOExternalMethodArguments *arguments)
{
    arguments->scalarOutput[0] = kMailboxVersion;
    arguments->scalarOutput[1] = kMailboxRequests;
    return kIOReturnSuccess;
}

IOReturn BroadcomBCM2712MailboxUserClient::read(OSObject *target, void *, IOExternalMethodArguments *arguments)
{
    if (arguments->structureOutputDescriptor != nullptr) {      // a buffer of more than 4096 bytes comes another way
        return kIOReturnBadArgument;
    }
    uint32_t length = 0;
    int32_t code = 0;
    uint64_t age = 0;
    const IOReturn result = static_cast<BroadcomBCM2712MailboxUserClient *>(target)->_mailbox->read(arguments->scalarInput[0],
        static_cast<char *>(arguments->structureOutput), arguments->structureOutputSize, length, code, age);
    if (result == kIOReturnSuccess) {
        arguments->structureOutputSize = length;
        arguments->scalarOutput[0] = static_cast<uint32_t>(code);
        arguments->scalarOutput[1] = age;
    }
    return result;
}

IOReturn BroadcomBCM2712MailboxUserClient::readWhole(OSObject *target, void *, IOExternalMethodArguments *arguments)
{
    if (arguments->structureOutputDescriptor != nullptr) {      // as above
        return kIOReturnBadArgument;
    }
    uint32_t length = 0, flags = 0;
    int32_t code = 0;
    uint64_t age = 0;
    const IOReturn result = static_cast<BroadcomBCM2712MailboxUserClient *>(target)->_mailbox->readWhole(arguments->scalarInput[0],
        static_cast<char *>(arguments->structureOutput), arguments->structureOutputSize, length, code, age, flags);
    if (result == kIOReturnSuccess) {
        arguments->structureOutputSize = length;
        arguments->scalarOutput[0] = static_cast<uint32_t>(code);
        arguments->scalarOutput[1] = age;
        arguments->scalarOutput[2] = flags;
    }
    return result;
}

/// The text goes from the driver's message into IOKit's reply, and nowhere else
IOReturn BroadcomBCM2712MailboxUserClient::readOpen(OSObject *target, void *, IOExternalMethodArguments *arguments)
{
    if (arguments->structureOutputDescriptor != nullptr) {      // as above
        return kIOReturnBadArgument;
    }
    uint32_t length = 0, flags = 0;
    int32_t code = 0;
    uint64_t age = 0;
    const IOReturn result = static_cast<BroadcomBCM2712MailboxUserClient *>(target)->_mailbox->readOpen(arguments->scalarInput[0],
        static_cast<char *>(arguments->structureOutput), arguments->structureOutputSize, length, code, age, flags);
    if (result == kIOReturnSuccess) {
        arguments->structureOutputSize = length;
        arguments->scalarOutput[0] = static_cast<uint32_t>(code);
        arguments->scalarOutput[1] = age;
        arguments->scalarOutput[2] = flags;
    }
    return result;
}

IOReturn BroadcomBCM2712MailboxUserClient::tryboot(OSObject *target, void *, IOExternalMethodArguments *arguments)
{
    uint32_t flags = 0;
    const IOReturn result = static_cast<BroadcomBCM2712MailboxUserClient *>(target)->_mailbox->tryboot(arguments->scalarInput[0], flags);
    if (result == kIOReturnSuccess) {
        arguments->scalarOutput[0] = flags;
    }
    return result;
}

IOReturn BroadcomBCM2712MailboxUserClient::board(OSObject *target, void *, IOExternalMethodArguments *arguments)
{
    BroadcomBCM2712Mailbox *mailbox = static_cast<BroadcomBCM2712MailboxUserClient *>(target)->_mailbox.get();
    arguments->scalarOutput[0] = mailbox->boardRevision();
    arguments->scalarOutput[1] = mailbox->supplyMilliamps();
    return kIOReturnSuccess;
}
