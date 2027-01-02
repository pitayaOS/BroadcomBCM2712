//
//  BroadcomBCM2712NVMe.cpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include "BroadcomBCM2712NVMe.hpp"
#include "AppleNVMeRequest.hpp"
#include "Firmware.hpp"
#include <IOKit/IOBSD.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <IOKit/storage/IOMedia.h>
#include <ptrauth.h>
#include <sys/mount.h>
#include <sys/vnode.h>

#define log(format, ...) IOLog("BroadcomBCM2712NVMe: " format "\n", ##__VA_ARGS__)

using NVMe::Plan;
static_assert(NVMe::kStore == kIOMemoryIncoherentIOStore && NVMe::kFlush == kIOMemoryIncoherentIOFlush);

/// Apple's timer that looks for old commands. No more of it than is called here: CheckForTimeout() switches it off before it calls CommandTimeout()
class AppleNVMeRequestTimer : public IOTimerEventSource {
public:
    uint64_t EnableRequestTimer(bool on);
};

static uint64_t uptime()
{
    uint64_t now, nanoseconds;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &nanoseconds);
    return nanoseconds;
}

#pragma mark - Memory for both sides

OSDefineMetaClassAndStructors(BroadcomBCM2712NVMeBuffer, AppleNVMeBuffer)

/// As AppleNVMeBuffer::Create() does it without a mapper, but not cached. Normal memory, not device memory: it is cleared with bzero.
BroadcomBCM2712NVMeBuffer *BroadcomBCM2712NVMeBuffer::create(unsigned int size, unsigned int alignment)
{
    if (size == 0 || alignment == 0 || (alignment & (alignment - 1)) != 0) {
        return nullptr;
    }
    BroadcomBCM2712NVMeBuffer *buffer = OSTypeAlloc(BroadcomBCM2712NVMeBuffer);
    if (buffer == nullptr || !buffer->init()) {
        OSSafeReleaseNULL(buffer);
        return nullptr;
    }
    IOBufferMemoryDescriptor *memory = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,
        IOOptionBits(kIODirectionInOut) | kIOMemoryPhysicallyContiguous | kIOMapWriteCombineCache, size, ~static_cast<mach_vm_address_t>(alignment - 1));
    if (memory == nullptr || memory->prepare() != kIOReturnSuccess) {
        OSSafeReleaseNULL(memory);
        buffer->release();
        return nullptr;
    }
    bzero(memory->getBytesNoCopy(), size);
    buffer->_memory = memory;                       // free() completes and releases it
    buffer->_size = size;
    buffer->_alignment = alignment;
    buffer->_physical = memory->getPhysicalAddress();
    return buffer;
}

#pragma mark - The driver

OSDefineMetaClassAndStructors(BroadcomBCM2712NVMe, IONVMeController)

/// For macOS's installer, and nobody else reads it (libramrod of 26.5, ramrod_wait_for_internal_media): it looks for the first service that says `AppleNANDStatus`, every 3 s and for ever. "Ready" lets it go on to the mark
/// of BroadcomBCM2712NVMeInternal; "Error" ends it, with the text of the second key. Apple's own drivers say the same on a Mac. So it is said when the drive has really come up, and taken back when it is given up
static void tellInstaller(IOService *service, const char *trouble)
{
    service->setProperty("AppleNANDStatus", trouble == nullptr ? "Ready" : "Error");
    if (trouble != nullptr) {
        service->setProperty("AppleNANDFailureData", trouble);
    }
}

bool BroadcomBCM2712NVMe::start(IOService *provider)
{
    _ledger = IONewZero(NVMe::Ledger<kCommands>, 1);
    _work = IONewZero(Work, kCommands);
    _lock = IOSimpleLockAlloc();
    uint32_t all = 0;
    PE_parse_boot_argn("bcm2712-log", &all, sizeof(all));
    _logsAll = all != 0;
    _logsBeats = (all & 2) != 0;
    if (_ledger == nullptr || _work == nullptr || _lock == nullptr) {
        log("no memory");
        return false;
    }
    IOPCIDevice *const port = portAbove(provider);
    if (port != nullptr && (port->configRead16(kIOPCIConfigCommand) & kIOPCICommandBusLead) == 0) {
        port->setBusLeadEnable(true);                   // keepOut() may have taken it, and nobody else gives it back
    }
    const bool ok = IONVMeController::start(provider);
    if (ok) {
        log("started: queues and %u lists of pages are not cached, data is cleaned and flushed", _lists);
        tellInstaller(this, nullptr);
        publishCounts();
        publishAges();
        _drive = OSDynamicCast(IOPCIDevice, provider);
        if (_drive != nullptr) {
            _drive->retain();
        }
        letLinkSleep(provider);
        _beatLoop = IOWorkLoop::workLoop();
        _beat = _beatLoop != nullptr ? IOTimerEventSource::timerEventSource(this, OSMemberFunctionCast(IOTimerEventSource::Action, this, &BroadcomBCM2712NVMe::beat)) : nullptr;
        if (_beat != nullptr && _beatLoop->addEventSource(_beat) == kIOReturnSuccess) {
            nextBeat(_beat);
        }
    } else {
        log("Apple's driver does not start");
    }
    return ok;
}

/// Waits for a beat that is under way
void BroadcomBCM2712NVMe::endBeats()
{
    if (_beat != nullptr) {
        _beat->cancelTimeout();
        _beatLoop->removeEventSource(_beat);
    }
    OSSafeReleaseNULL(_beat);
    OSSafeReleaseNULL(_beatLoop);
    if (_lock != nullptr) {                             // that none comes any more is no standstill
        IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
        _pulse.asked = 0;
        IOSimpleLockUnlockEnableInterrupt(_lock, state);
    }
}

void BroadcomBCM2712NVMe::nextBeat(IOTimerEventSource *timer)
{
    IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
    _pulse.ask(uptime());
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
    timer->setTimeoutMS(2000);
}

/// Nobody could take the link's sleep back when this driver is gone
void BroadcomBCM2712NVMe::stop(IOService *provider)
{
    endBeats();
    _sleep.takeBack();
    IONVMeController::stop(provider);
}

void BroadcomBCM2712NVMe::free()
{
    endBeats();
    OSSafeReleaseNULL(_sleep.link.drive);
    OSSafeReleaseNULL(_sleep.link.port);
    OSSafeReleaseNULL(_drive);
    for (OSNumber *&number : _numbers) {
        OSSafeReleaseNULL(number);
    }
    for (auto &kind : _ageNumbers) {
        for (OSNumber *&number : kind) {
            OSSafeReleaseNULL(number);
        }
    }
    if (_ledger != nullptr) {
        IODelete(_ledger, NVMe::Ledger<kCommands>, 1);
    }
    if (_work != nullptr) {
        IODelete(_work, Work, kCommands);
    }
    if (_lock != nullptr) {
        IOSimpleLockFree(_lock);
        _lock = nullptr;
    }
    IONVMeController::free();
}

/// The Pi's own drive is an internal one. Only its place is said: `built-in` on the PCI device would say it, too, but then Apple's driver panics when a drive fails, instead of taking it
/// away. The namespaces copy it from here afterwards, and macOS's file system, diskutil and Finder go by it. `bcm2712-nvme-external=1` leaves it as Apple's driver has it.
uint64_t BroadcomBCM2712NVMe::SetNVMeProperties()
{
    const uint64_t result = IONVMeController::SetNVMeProperties();
    uint32_t external = 0;
    PE_parse_boot_argn("bcm2712-nvme-external", &external, sizeof(external));
    if (external == 0) {
        setProperty("Physical Interconnect Location", "Internal");
    }
    return result;
}

/// The lists of pages come from the pool of requests, which has an allocator of its own that does not ask AllocateNVMeBuffer(). The controller
/// can name another one, in two fields that are empty in IONVMeController: an object, and a function that gets it.
uint64_t BroadcomBCM2712NVMe::AllocateResources()
{
    struct Allocator {
        OSObject *owner;
        void *action;
    };
    Allocator *const allocator = reinterpret_cast<Allocator *>(reinterpret_cast<uintptr_t>(this) + kAllocator);
    if (allocator->owner != nullptr || allocator->action != nullptr) {
        log("Apple's driver is not as expected: no place for the allocator");
        return kIOReturnUnsupported;
    }
    allocator->owner = this;
    allocator->action = ptrauth_auth_and_resign(reinterpret_cast<void *>(&allocateList), ptrauth_key_function_pointer, 0, ptrauth_key_function_pointer, kAllocatorType);
    _lists = 0;
    const uint64_t result = IONVMeController::AllocateResources();
    if (static_cast<IOReturn>(result) == kIOReturnSuccess && _lists == 0) {
        log("Apple's driver is not as expected: its lists of pages would be cached");
        ReleaseResources();
        return kIOReturnUnsupported;
    }
    return result;
}

AppleNVMeBuffer *BroadcomBCM2712NVMe::allocateList(OSObject *owner, unsigned int size, unsigned int alignment, IOMapper *)
{
    static_cast<BroadcomBCM2712NVMe *>(owner)->_lists++;
    return BroadcomBCM2712NVMeBuffer::create(size, alignment);
}

AppleNVMeBuffer *BroadcomBCM2712NVMe::AllocateNVMeBuffer(unsigned int size, unsigned int alignment)
{
    return BroadcomBCM2712NVMeBuffer::create(size, alignment);
}

AppleNVMeBuffer *BroadcomBCM2712NVMe::AllocateNVMeQueue(unsigned int size, unsigned short, unsigned char)
{
    return BroadcomBCM2712NVMeBuffer::create(size, 0x1000);             // as Apple's
}

#pragma mark - Commands

uint64_t BroadcomBCM2712NVMe::SetPendingRequest(unsigned int command, AppleNVMeRequest *request)
{
    IODMACommand *dma = reinterpret_cast<IODMACommand *>(request);      // its superclass, and the only one
    IOMemoryDescriptor *callers = const_cast<IOMemoryDescriptor *>(dma->getMemoryDescriptor());
    Work work = { };
    Plan plan = Plan::none;
    bool isCopy = false;
    bool toMemory = false;
    if (callers != nullptr && dma->getPreparedOffsetAndLength(&work.offset, &work.length) == kIOReturnSuccess && work.length != 0) {
        toMemory = (callers->getDirection() & kIODirectionIn) != 0;
        isCopy = NVMe::choose(work, dma->getIOMemoryDescriptor(), callers);
        if (isCopy) {                                                   // in pages of its own
            plan = NVMe::plan(toMemory, 0, 0, work.length);
        } else {
            IOByteCount run;
            const uint64_t first = callers->getPhysicalSegment(work.offset, &run, kIOMemoryMapperNone);
            const uint64_t last = callers->getPhysicalSegment(work.offset + work.length - 1, &run, kIOMemoryMapperNone);
            plan = NVMe::plan(toMemory, first, last + 1, work.length);
        }
        work.memory->retain();
    }
    work.kind = NVMe::kindOf(request->field<uint16_t>(AppleNVMeRequest::kQueue), work.memory != nullptr ? work.length : 0, toMemory);
    if (plan == Plan::shared && _ledger->shared < 4) {                  // beat() tells of the others
        log("%llu bytes to be read share a cache line with others: THESE OR THE OTHERS ARE AT RISK", work.length);
    }
    const Plan cleaned = NVMe::clean(work, plan);
    work.request = request;
    clock_get_uptime(&work.since);
    uint64_t begun;
    absolutetime_to_nanoseconds(work.since, &begun);
    IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
    const bool ok = _ledger->begin(command, cleaned);
    if (ok) {
        work.around = _slow.begin(work.kind, begun);
        _work[command] = work;
        _copies += isCopy;
    }
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
    if (!ok) {
        panic("BroadcomBCM2712NVMe: command %u begins a second time, or there is no such number", command);     // its data could not be cared for
    }
    return IONVMeController::SetPendingRequest(command, request);
}

uint64_t BroadcomBCM2712NVMe::ClearPendingRequest(unsigned int command, AppleNVMeRequest *request, NVMeResetPersistentMappingsFlags_t flags)
{
    Work work = { };
    uint64_t ended, age, now;
    clock_get_uptime(&ended);
    absolutetime_to_nanoseconds(ended, &now);
    const uint8_t number = request == nullptr ? 0 : static_cast<uint8_t>(request->field<uint32_t>(AppleNVMeRequest::kWord0));
    const uint64_t block = request == nullptr ? 0 : static_cast<uint64_t>(request->field<uint32_t>(AppleNVMeRequest::kWord11)) << 32 | request->field<uint32_t>(AppleNVMeRequest::kWord10);
    const bool isGood = request != nullptr && request->field<IOReturn>(AppleNVMeRequest::kResult) == kIOReturnSuccess;
    IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
    const Plan plan = _ledger->end(command);
    if (command < kCommands) {
        work = _work[command];
        _work[command] = { };
    }
    if (work.since != 0) {
        absolutetime_to_nanoseconds(NVMe::openFor(ended, work.since), &age);
        _change.ended(work.kind == NVMe::Kind::admin, isGood);
        _ages.add(work.kind, age);
        _slow.end(work.kind, work.around, now, age, work.length, block, number);
        if (_takes) {
            _taken++;
            _takenOld += age > NSEC_PER_SEC;
        }
    }
    if (_logsBeats && plan != Plan::none) {
        const Counts counts = this->counts();
        if (counts.open == 0) {
            _quiet = counts;
        }
    }
    IOSimpleLockUnlockEnableInterrupt(_lock, state);

    return NVMe::flushAnd(work, plan, [&] { return IONVMeController::ClearPendingRequest(command, request, flags); });
}

#pragma mark - The last look

/// CheckForTimeout(), Apple's action for the timer, has switched the timer off and found this command. It runs on a thread of the kernel's for timers, not on
/// the work loop's own, but with the same gate closed as an interrupt's handler. So that may be called from here, and no command can end beside it. What the other verdicts mean is in Rescue.hpp.
uint64_t BroadcomBCM2712NVMe::CommandTimeout(AppleNVMeRequest *request)
{
    IOPCIDevice *const drive = OSDynamicCast(IOPCIDevice, getProvider());
    uint32_t command = kCommands;
    uint64_t since = 0;
    IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
    for (uint32_t i = 0; i < kCommands; i++) {
        const Work &work = _work[i];
        if (work.since != 0 && work.request == request) {
            command = i;
            since = work.since;
        }
    }
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
    if (_gaveUp || drive == nullptr || drive->isInactive() || (GetPanickedState() & 1) != 0 || command == kCommands) {
        return IONVMeController::CommandTimeout(request);
    }

    struct Drive {
        BroadcomBCM2712NVMe *driver;
        IOPCIDevice *device;
        uint32_t command;
        uint64_t since;
        const char *interrupt;
        uint32_t status;
        bool failed()
        {
            const bool answers = device->extendedConfigRead32(0) != 0xffffffff;
            interrupt = !answers ? "not known: the drive is silent" : (driver->ReadRegister32(0xc) & 1) != 0 ? "masked" : "not masked";
            status = answers ? static_cast<uint32_t>(driver->ReadRegister32(0x1c)) : 0xffffffff;
            return status != 0xffffffff && (status & 2) != 0;
        }
        void takeAnswers()
        {
            set(true);
            driver->HandleInterruptRequest(nullptr, 1);         // both completion queues; it does not use its arguments, and takes the mask off at its end
            set(false);
        }
        void set(bool takes)
        {
            IOInterruptState state = IOSimpleLockLockDisableInterrupt(driver->_lock);
            if (takes) {
                driver->_taken = driver->_takenOld = 0;
            }
            driver->_takes = takes;
            IOSimpleLockUnlockEnableInterrupt(driver->_lock, state);
        }
        bool gone() { return driver->_gaveUp; }
        bool ended()                                            // or begun anew, as Apple's driver does it after some errors
        {
            IOInterruptState state = IOSimpleLockLockDisableInterrupt(driver->_lock);
            const bool ended = driver->_work[command].since != since;
            IOSimpleLockUnlockEnableInterrupt(driver->_lock, state);
            return ended;
        }
        uint64_t now() { return uptime(); }
        uint64_t standstillOver(uint64_t now)
        {
            IOInterruptState state = IOSimpleLockLockDisableInterrupt(driver->_lock);
            driver->_pulse.look(now);
            const uint64_t over = driver->_pulse.over;
            IOSimpleLockUnlockEnableInterrupt(driver->_lock, state);
            return over;
        }
        uint64_t waitingSince()
        {
            uint64_t first = 0;
            IOInterruptState state = IOSimpleLockLockDisableInterrupt(driver->_lock);
            for (uint32_t i = 0; i < kCommands; i++) {
                const Work &work = driver->_work[i];
                if (work.since != 0 && work.tooOld != 0 && (first == 0 || work.tooOld < first)) {
                    first = work.tooOld;
                }
            }
            IOSimpleLockUnlockEnableInterrupt(driver->_lock, state);
            return first;
        }
    } it = { this, drive, command, since, "", 0 };

    uint64_t now, age;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(NVMe::openFor(now, since), &age);
    const NVMe::Look look = NVMe::lastLook(it);

    // After the verdict, so that the log's slow line does not come between the look and what follows from it
    now = uptime();
    state = IOSimpleLockLockDisableInterrupt(_lock);
    _pulse.look(now);
    const NVMe::Pulse pulse = _pulse;
    const uint32_t taken = _taken, takenOld = _takenOld;
    if (look.verdict != NVMe::Verdict::gone) {          // then most have ended without an answer
        _answersTaken += taken;
    }
    if (look.verdict == NVMe::Verdict::answered) {
        _rescues++;
    } else if (look.verdict == NVMe::Verdict::wait) {
        _moreTimes++;
        if (_work[command].tooOld == 0) {
            _work[command].tooOld = now;
        }
    } else {
        _gaveUp = true;
    }
    IOSimpleLockUnlockEnableInterrupt(_lock, state);

    uint64_t result = 0;
    switch (look.verdict) {
        case NVMe::Verdict::answered: checkAgain(10 * NVMe::kMillisecond); break;       // for other old commands
        case NVMe::Verdict::wait: checkAgain(look.more); break;
        case NVMe::Verdict::giveUp: result = IONVMeController::CommandTimeout(request); break;
        case NVMe::Verdict::gone: break;                // the request may belong to somebody else by now, and Apple's driver has switched the timer off for good
    }
    char beats[80];                                     // short, or another line comes in between on the serial line
    if (pulse.over != 0) {
        snprintf(beats, sizeof(beats), "last standstill %llu ms, over for %llu ms", pulse.length / NVMe::kMillisecond, NVMe::openFor(now, pulse.over) / NVMe::kMillisecond);
    } else {
        strlcpy(beats, "no standstill", sizeof(beats));
    }
    char said[80];
    if (look.verdict == NVMe::Verdict::wait) {
        snprintf(said, sizeof(said), "no answer, %llu ms more after a standstill", look.more / NVMe::kMillisecond);
    } else {
        strlcpy(said, look.verdict == NVMe::Verdict::answered ? "ANSWERED, BUT NOT TAKEN: the disk stays" : look.verdict == NVMe::Verdict::gone
            ? "the drive has failed, Apple's driver has given the disk up meanwhile" : "no answer, the disk is given up", sizeof(said));
    }
    log("last look: command %u, %llu ms old: %s. %u %s, %u over a second old. Interrupt %s, CSTS %x, %s", command, age / NVMe::kMillisecond, said, taken,
        look.verdict == NVMe::Verdict::gone ? "commands ended" : "answers taken", takenOld,
        it.interrupt, it.status, beats);
    return result;
}

/// Only Apple's FatalHandling() and its handler for interrupts call this, and nothing takes it back
uint64_t BroadcomBCM2712NVMe::SetFatalState(bool fatal)
{
    _gaveUp = true;
    if (fatal) {
        keepOut();
        IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
        const NVMe::Way lost = _change.lostOnTheWay();
        IOSimpleLockUnlockEnableInterrupt(_lock, state);
        if (lost != NVMe::Way::none) {                  // else the computer would stand there, without its disk, until somebody pulls the plug
            panic("BroadcomBCM2712NVMe: the drive %s. macOS runs from it and cannot go on without it, so the computer restarts",
                lost == NVMe::Way::up ? "did not come back from sleep" : "stopped answering while the computer went to sleep");
        }
        tellInstaller(this, "the drive does not answer any more, and was given up");
    }
    return IONVMeController::SetFatalState(fatal);
}

#pragma mark - The sleep of the computer

/// On a thread of its own, without a lock, and before anything is asked of the drive. IOKit calls for it only when the drive's state changes, and what getPowerState() gives is still the state before
uint64_t BroadcomBCM2712NVMe::ThreadEntry()
{
    const bool goesUp = getPowerState() != static_cast<UInt32>(GetActivePowerState()), runs = !goesUp && runsMacOS();
    IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
    _change.begin(goesUp, runs, _gaveUp);
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
    if (!goesUp) {
        setProperty("macOS Runs From It", runs);
    }
    return IONVMeController::ThreadEntry();             // at its end it gives this object back, and the next change may have begun already: nothing after it
}


/// The disk that is at "/" has its name in the kernel's list of what is mounted, and is somewhere below this driver, or it is not. Nothing is read from a drive. macOS has its swap files in the same container as its root
bool BroadcomBCM2712NVMe::runsMacOS()
{
    const vnode_t root = vfs_rootvnode();
    if (root == nullptr) {
        return false;
    }
    char mounted[64];
    strlcpy(mounted, vfs_statfs(vnode_mount(root))->f_mntfromname, sizeof(mounted));
    vnode_put(root);
    IORegistryIterator *all = IORegistryIterator::iterateOver(this, gIOServicePlane, kIORegistryIterateRecursively);
    bool found = false;
    for (int tries = 0; all != nullptr && !found && tries < 5; tries++) {
        all->reset();
        while (IORegistryEntry *const entry = found ? nullptr : all->getNextObject()) {
            OSObject *name = OSDynamicCast(IOMedia, entry) != nullptr ? entry->copyProperty(kIOBSDNameKey) : nullptr;
            const OSString *const disk = OSDynamicCast(OSString, name);
            found = disk != nullptr && NVMe::isMountedFrom(mounted, disk->getCStringNoCopy());
            OSSafeReleaseNULL(name);
        }
        if (all->isValid()) {                           // else the registry has changed meanwhile, and the rest was not seen
            break;
        }
    }
    OSSafeReleaseNULL(all);
    return found;
}

IOPCIDevice *BroadcomBCM2712NVMe::portAbove(IOService *drive)
{
    IOService *const bridge = drive->getProvider();
    return bridge != nullptr ? OSDynamicCast(IOPCIDevice, bridge->getProvider()) : nullptr;
}

/// The drive is given up: right after this Apple's driver ends all commands with an error and gives their memory back, and clears the lists of their pages, but it never stops the drive, which still has them in its queue. One
/// that goes on after a minute would read and write memory that is somebody else's by then: write what lies there onto its old blocks, or a page's list of zeros' worth to address 0. On a Mac the translator stands before that,
/// and here is none. So the drive loses its right to touch memory first. What it had sent before arrives before the answer to the second question. Its registers can still be read
void BroadcomBCM2712NVMe::keepOut()
{
    IOPCIDevice *const drive = OSDynamicCast(IOPCIDevice, getProvider());
    if (drive == nullptr || drive->isInactive()) {
        return;
    }
    UInt16 command = drive->configRead16(kIOPCIConfigCommand);
    if (command != 0xffff) {
        if ((command & kIOPCICommandBusLead) != 0) {                          // else it has lost it already
            drive->setBusLeadEnable(false);
            const UInt16 after = drive->configRead16(kIOPCIConfigCommand);
            log("the drive is given up, and may %s memory any more (command register %04x)", after != 0xffff && (after & kIOPCICommandBusLead) != 0 ? "STILL TOUCH" : "not touch", after);
        }
        return;
    }
    // It does not answer here either. If the link is down it has to forget all by the standard; but it may be up, and the drive go on after a while as if nothing had been. So the port above it lets nothing of it through any
    // more, by the same bit of its own. Told all the same, in case it listens
    IOPCIDevice *const port = portAbove(drive);
    drive->configWrite16(kIOPCIConfigCommand, kIOPCICommandMemorySpace);
    if (port != nullptr) {
        port->setBusLeadEnable(false);
    }
    const UInt16 above = port != nullptr ? port->configRead16(kIOPCIConfigCommand) : 0xffff;
    log("the drive is given up and silent: %s (the port's command register %04x)", above != 0xffff && (above & kIOPCICommandBusLead) == 0 ? "the port above it lets it touch no memory any more" :
        "IT COULD NOT BE KEPT OUT OF THE MEMORY", above);
}

/// CheckForTimeout() goes on by itself from there: if no command is too old then, its next look is as far away as usual
void BroadcomBCM2712NVMe::checkAgain(uint64_t nanoseconds)
{
    AppleNVMeRequestTimer *const timer = *reinterpret_cast<AppleNVMeRequestTimer **>(reinterpret_cast<uintptr_t>(this) + kRequestTimer);
    timer->EnableRequestTimer(true);
    timer->setTimeoutMS(static_cast<UInt32>(nanoseconds / NVMe::kMillisecond) + 1);
    if (getProvider()->isInactive()) {                  // Apple's driver has switched the timer off for good, or will do it after this
        DisableTimers();
    }
}

BroadcomBCM2712NVMe::Counts BroadcomBCM2712NVMe::counts() const
{
    const NVMe::Ledger<kCommands> &l = *_ledger;
    return { l.cleaned, l.flushed, l.done, l.wrong, _copies, l.shared, l.open };
}

/// The property "Counts": a dictionary whose numbers beat() brings up to date.
void BroadcomBCM2712NVMe::publishCounts()
{
    static const char *const kNumberNames[] = { "Cleaned", "Flushed", "Ended", "Open", "Wrong", "Copied", "At Risk", "Oldest Open (ms)", "Times Over a Second",
        "Old: Drive Silent", "Old: Not Answered", "Old: Not Delivered", "Old: Not Taken",
        "Rescues", "Rescues: Answers Taken", "Rescues: More Time Given", "Late Beats", "Latest Beat (ms)", "Beats" };      // the last one is written last: if it has moved, the others are of now
    static_assert(sizeof(kNumberNames) / sizeof(kNumberNames[0]) == kNumbers, "one name each");
    OSDictionary *dictionary = OSDictionary::withCapacity(kNumbers);
    for (uint32_t i = 0; dictionary != nullptr && i < kNumbers; i++) {
        _numbers[i] = OSNumber::withNumber(0ull, 64);
        if (_numbers[i] != nullptr) {
            dictionary->setObject(kNumberNames[i], _numbers[i]);
        }
    }
    if (dictionary != nullptr) {
        setProperty("Counts", dictionary);
    }
    OSSafeReleaseNULL(dictionary);
}

/// The property "Ages": for each kind of command how many took how long. beat() brings the numbers up to date.
void BroadcomBCM2712NVMe::publishAges()
{
    static const char *const kKindNames[] = { "No Data", "Read", "Write or Trim", "Administrator's" };
    static_assert(sizeof(kKindNames) / sizeof(kKindNames[0]) == NVMe::Ages::kKinds, "one name each");
    OSDictionary *all = OSDictionary::withCapacity(NVMe::Ages::kKinds);
    for (uint32_t k = 0; all != nullptr && k < NVMe::Ages::kKinds; k++) {
        OSDictionary *kind = OSDictionary::withCapacity(NVMe::Ages::kBins + 1);
        for (uint32_t i = 0; kind != nullptr && i <= NVMe::Ages::kBins; i++) {
            char name[24];
            if (i < NVMe::Ages::kBins - 1) {
                snprintf(name, sizeof(name), "Under %u ms", NVMe::Ages::kLimits[i]);
            } else {
                strlcpy(name, i == NVMe::Ages::kBins ? "Longest (us)" : "Longer", sizeof(name));
            }
            _ageNumbers[k][i] = OSNumber::withNumber(0ull, 64);
            if (_ageNumbers[k][i] != nullptr) {
                kind->setObject(name, _ageNumbers[k][i]);
            }
        }
        if (kind != nullptr) {
            all->setObject(kKindNames[k], kind);
        }
        OSSafeReleaseNULL(kind);
    }
    if (all != nullptr) {
        setProperty("Ages", all);
    }
    OSSafeReleaseNULL(all);
}

/// "Slow Commands": the last reads and commands of the administrator's that took 10 ms and longer, the oldest first, and what the drive had to do besides. The state of rest is reckoned from our table; the drive is not asked
void BroadcomBCM2712NVMe::publishSlow(const NVMe::Slow &slow)
{
    uint64_t table[NVMe::kPowerStates] = { };
    const bool knowsRest = _restOurs && NVMe::restTable(_powerStates, _restLimit, table) != 0;
    OSArray *all = OSArray::withCapacity(NVMe::Slow::kKept);
    for (uint32_t i = 0; all != nullptr && i < slow.kept(); i++) {
        const NVMe::SlowRead &read = slow[i];
        char text[288], what[64], rest[24] = "";
        if (knowsRest && read.around.idle != 0) {
            snprintf(rest, sizeof(rest), ", rest %u", NVMe::restsIn(table, _powerStates.count, read.around.idle));
        }
        if (read.kind == NVMe::Kind::admin) {
            snprintf(what, sizeof(what), "administrator's command %02x, words 10 and 11 %08x %08x", read.command, static_cast<uint32_t>(read.block), static_cast<uint32_t>(read.block >> 32));
        } else {
            snprintf(what, sizeof(what), "read at block %llu", read.block);
        }
        const auto open = [&read](NVMe::Kind kind) { return read.around.open[static_cast<uint32_t>(kind)]; };
        snprintf(text, sizeof(text), "at %llu ms: %llu us, %s, %llu bytes; open then: %u reads, %u writes, %u flushes, %u administrator's; %llu ended meanwhile; idle before: %llu us%s", read.at / 1000000, read.took / 1000,
            what, read.bytes, open(NVMe::Kind::read), open(NVMe::Kind::write), open(NVMe::Kind::noData), open(NVMe::Kind::admin), read.passed, read.around.idle / 1000, rest);
        if (OSString *line = OSString::withCString(text)) {
            all->setObject(line);
            line->release();
        }
    }
    if (all != nullptr) {
        setProperty("Slow Commands", all);
        setProperty("Slow Commands Since the Start", slow.count(), 64);
        _slowTold = slow.count();
    }
    OSSafeReleaseNULL(all);
}

/// Three reads of the drive, only while a command is old. Its registers are there: Apple's driver gives them back only in stop(), and the beats end before.
void BroadcomBCM2712NVMe::lookAtOld(uint32_t command, uint64_t since)
{
    struct Drive {
        BroadcomBCM2712NVMe *driver;
        uint32_t command;
        uint64_t since;
        uint32_t identity() { return driver->_drive->extendedConfigRead32(0); }
        uint16_t status() { return driver->_drive->extendedConfigRead16(6); }
        uint32_t mask() { return static_cast<uint32_t>(driver->ReadRegister32(0xc)); }
        void rest() { IOSleep(5); }
        bool stillOpen()
        {
            IOInterruptState state = IOSimpleLockLockDisableInterrupt(driver->_lock);
            const bool open = driver->_work[command].since == since;
            IOSimpleLockUnlockEnableInterrupt(driver->_lock, state);
            return open;
        }
    } drive = { this, command, since };
    const NVMe::Held why = _drive != nullptr ? NVMe::whyHeld(drive) : NVMe::Held::count;
    if (why != NVMe::Held::count) {
        _held[static_cast<int>(why)]++;
    }
}

/// Apple's own call for it, IONVMeController::SetPcieASPMState(), is only for drives behind Thunderbolt. The states below L1 stay off: this chip's controller is not set up for them.
void BroadcomBCM2712NVMe::letLinkSleep(IOService *provider)
{
    uint32_t argument = 0;
    const bool hasArgument = PE_parse_boot_argn("bcm2712-link-sleep", &argument, sizeof(argument));
    const OSData *node = OSDynamicCast(OSData, provider->getProperty("link-sleep", gIOServicePlane));      // of the host's node, far above the drive
    _sleepAsked = NVMe::sleepAsked(hasArgument ? &argument : nullptr, node != nullptr && node->getLength() == 4 ? static_cast<const uint32_t *>(node->getBytesNoCopy()) : nullptr);
    if (_sleepAsked == 0) {
        return;
    }
    IOPCIDevice *drive = OSDynamicCast(IOPCIDevice, provider);
    IOService *bridge = provider->getProvider();
    IOPCIDevice *port = bridge != nullptr ? OSDynamicCast(IOPCIDevice, bridge->getProvider()) : nullptr;
    IOByteCount express = 0, portExpress = 0;
    if (drive == nullptr || port == nullptr || drive->extendedFindPCICapability(kIOPCICapabilityIDPCIExpress, &express) == 0
        || port->extendedFindPCICapability(kIOPCICapabilityIDPCIExpress, &portExpress) == 0) {
        log("the link cannot sleep: no PCI Express capability at one of its ends");
        return;
    }
    if (getProperty("Too Many Link Errors", gIOServicePlane) == nullptr) {
        log("the link does not sleep: nobody counts its errors. BroadcomBCM2712PCIe does");
        return;
    }
    const uint32_t bears = drive->extendedConfigRead32(express + 4), driveLink = drive->extendedConfigRead32(express + 0xc), portLink = port->extendedConfigRead32(portExpress + 0xc);
    const uint32_t wanted = NVMe::bearable(_sleepAsked, bears, driveLink, portLink);
    if (wanted != _sleepAsked) {
        log("the drive does not bear the way back from sleep: asked for %u, %u is left (0x%x, 0x%x, 0x%x)", _sleepAsked, wanted, bears, driveLink, portLink);
    }
    drive->retain();                                                    // beat() may still run when Apple's driver has let go of it
    port->retain();
    _sleep.link = { drive, port, this, express, portExpress, kIOReturnSuccess };
    const uint32_t states = _sleep.begin(wanted);
    if (states != 0) {
        log("the link sleeps when the drive has nothing to do: %s%s", states & 1 ? "L0s " : "", states & 2 ? "L1" : "");
    } else {
        log("the link does not sleep: asked for %u, the drive offers %u and the port %u, not on at both; setASPMState gives 0x%x%s", _sleepAsked, driveLink >> 10 & NVMe::kSleepStates,
            portLink >> 10 & NVMe::kSleepStates, _sleep.link.result, _sleep.states != 0 ? "; ONE END STILL HAS IT ON" : "");
    }
    publishSleep();
}

/// The property "Link Sleep"
void BroadcomBCM2712NVMe::publishSleep()
{
    static const char *const kWhy[] = { "No", "Slow Commands", "Link Errors", "Not at Both Ends" };
    OSDictionary *dictionary = OSDictionary::withCapacity(3);
    if (dictionary == nullptr) {
        return;
    }
    for (int i = 0; i < 2; i++) {
        if (OSNumber *number = OSNumber::withNumber(i == 0 ? _sleepAsked : _sleep.states, 32)) {
            dictionary->setObject(i == 0 ? "Asked" : "In Use", number);
            number->release();
        }
    }
    if (OSString *why = OSString::withCString(kWhy[static_cast<int>(_sleep.why)])) {
        dictionary->setObject("Given Up", why);
        why->release();
    }
    setProperty("Link Sleep", dictionary);
    dictionary->release();
}

/// Every 2 s, on a work loop of its own: the counts go to the registry. The log hears only of what is wrong, and of each thing once: counts that do not
/// match; data at risk; and commands under way for longer than a second, with the oldest of them, and again only after there was none. A completion
/// that never came shows by its number and age. With the boot argument bcm2712-log=2 (or 3) there is a line every minute even when all is well: a
/// machine whose cores are all held up shows by these lines stopping; and the counts as they were when no command was under way last, if they are new, since then they must match. The
/// log goes to the serial port, 87 us for each character: whoever ends a command must not write there: a line of
/// 100 characters would make it 8.7 ms late.
void BroadcomBCM2712NVMe::beat(IOTimerEventSource *timer)
{
    uint64_t now, oldest = 0, oldestSince = 0;
    uint32_t open = 0, late = 0, which = 0;
    IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
    const uint64_t stood = _pulse.begin(uptime());
    clock_get_uptime(&now);
    for (uint32_t i = 0; i < kCommands; i++) {
        const uint64_t since = _work[i].since;
        if (since == 0) {
            continue;
        }
        open++;
        uint64_t age;
        absolutetime_to_nanoseconds(NVMe::openFor(now, since), &age);
        late += age > NSEC_PER_SEC;
        if (age > oldest) {
            oldest = age;
            oldestSince = since;
            which = i;
        }
    }
    const Counts counts = this->counts(), quiet = _quiet;
    const NVMe::Ages ages = _ages;
    const NVMe::Pulse pulse = _pulse;
    const bool hasSlow = _slow.count() != _slowTold;
    const NVMe::Slow slow = hasSlow ? _slow : NVMe::Slow { };
    const uint64_t rescues = _rescues, answersTaken = _answersTaken, moreTimes = _moreTimes;
    const bool changes = _change.isUnderWay();
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
    if (stood != 0) {
        log("this beat comes %llu ms after the one before: a standstill, or the clock jumped. %u commands open, the oldest for %llu ms", stood / NVMe::kMillisecond, open,
            oldest / NVMe::kMillisecond);
    }
    _lateBeats += late != 0;
    if (oldest >= NVMe::kOld) {
        lookAtOld(which, oldestSince);
    }
    _beats++;
    const uint64_t values[kNumbers] = { counts.cleaned, counts.flushed, counts.done, open, counts.wrong, counts.copies, counts.shared, oldest / 1000000, _lateBeats,
        _held[0], _held[1], _held[2], _held[3], rescues, answersTaken, moreTimes, pulse.late, pulse.longest / NVMe::kMillisecond, _beats };
    for (uint32_t k = 0; k < NVMe::Ages::kKinds; k++) {
        for (uint32_t i = 0; i <= NVMe::Ages::kBins; i++) {
            if (_ageNumbers[k][i] != nullptr) {
                _ageNumbers[k][i]->setValue(i < NVMe::Ages::kBins ? ages.ended[k][i] : ages.longest[k] / 1000);
            }
        }
    }
    for (uint32_t i = 0; i < kNumbers; i++) {
        if (_numbers[i] != nullptr) {
            _numbers[i]->setValue(values[i]);
        }
    }
    if (hasSlow) {
        publishSlow(slow);
    }
    if ((counts.wrong != 0 && !_saidWrong) || (counts.shared != 0 && !_saidShared)) {
        _saidWrong = counts.wrong != 0;
        _saidShared = counts.shared != 0;
        say(counts);
    }
    if (quiet.done != _saidDone) {                                      // stays 0 without _logsBeats
        _saidDone = quiet.done;
        say(quiet);
    }
    const uint32_t states = _sleep.states;
    const NVMe::Wake wake = changes ? NVMe::Wake::no : _sleep.look(late != 0, linkHasErrors());     // what takes long around a sleep of the computer says nothing about the link's, or the drive's rest
    if (wake != NVMe::Wake::no) {
        log("the link does not sleep any more until the next start: %s%s", wake == NVMe::Wake::slowCommands ? "commands take over a second" : "too many errors on it",
            _sleep.states != 0 ? "; THE DRIVE DOES NOT TAKE THAT YET" : "");
    }
    if (wake != NVMe::Wake::no || _sleep.states != states) {
        publishSleep();
    }
    if (_restDoubt.look(_restOurs, late != 0, stood != 0, changes)) {            // now they have ended, and the drive takes commands
        _restGivenUp = true;
        log("the drive rests as its maker wants it until the next start: commands took over a second");
        changeRest(NVMe::kMakersRest);
    }
    const bool isNews = (late != 0) != _saidLate;
    _saidLate = late != 0;
    if (isNews && late == 0) {
        log("no command is old any more; %u open", open);
    }
    if ((isNews && late != 0) || (_logsBeats && _beats % 30 == 0)) {
        log("beat: %u open, %u for over a second; the oldest, %u, for %llu ms; old so far: drive silent %llu, not answered %llu, not delivered %llu, not taken %llu", open, late, which,
            oldest / 1000000, _held[0], _held[1], _held[2], _held[3]);
    }
    nextBeat(timer);
}

void BroadcomBCM2712NVMe::say(const Counts &counts)
{
    log("%llu commands with data cleaned, %llu of them flushed; %llu ended, %u open, %llu wrong; %llu copied, %llu at risk", counts.cleaned, counts.flushed, counts.done,
        counts.open, counts.wrong, counts.copies, counts.shared);
}

#pragma mark - The drive's rest

uint64_t BroadcomBCM2712NVMe::ProcessIdentifyData(NVMeIdentifyControllerStruct *data)
{
    _powerStates = NVMe::powerStates(reinterpret_cast<const uint8_t *>(data));
    return IONVMeController::ProcessIdentifyData(data);
}

uint64_t BroadcomBCM2712NVMe::InitializeNVMe(bool polled)
{
    const uint64_t result = IONVMeController::InitializeNVMe(polled);
    if (!polled && static_cast<IOReturn>(result) == kIOReturnSuccess) {         // polled: for a panic's last words
        setRest(true);
    }
    return result;
}

IOReturn BroadcomBCM2712NVMe::setProperties(OSObject *properties)
{
    const OSDictionary *const dictionary = OSDynamicCast(OSDictionary, properties);
    const OSNumber *const limit = dictionary != nullptr ? OSDynamicCast(OSNumber, dictionary->getObject("Drive Rest")) : nullptr;
    if (limit == nullptr) {
        return IONVMeController::setProperties(properties);
    }
    if (IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) != kIOReturnSuccess) {
        return kIOReturnNotPrivileged;
    }
    _restGivenUp = false;
    return changeRest(limit->unsigned32BitValue()) ? kIOReturnSuccess : kIOReturnUnsupported;
}

/// While the drive is at work. No lock is held over the commands: they wait for the drive's power, and InitializeNVMe(), which brings that back, comes here, too. So who comes in between is seen
/// at the end of setRest().
bool BroadcomBCM2712NVMe::changeRest(uint32_t limit)
{
    IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
    _restLimit = limit;
    _hasRestLimit = true;
    const bool knows = _knowsMakers;
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
    return knows && setRest(false);
}

static constexpr uint8_t kTableFeature = NVMe::kRestFeature;

/// One command, sent as Apple's GetSMARTData() sends its own, and waited for. `select`, for a question: 0 the setting now, 1 the maker's. Never the bit that makes a drive keep a setting.
IOReturn BroadcomBCM2712NVMe::restFeature(bool sets, bool waits, uint32_t select, uint64_t *table, uint32_t *word)
{
    IOBufferMemoryDescriptor *const memory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, static_cast<IOOptionBits>(sets ? kIODirectionOut : kIODirectionIn) | kIOMemoryPhysicallyContiguous, PAGE_SIZE, PAGE_SIZE);
    if (memory == nullptr) {
        return kIOReturnNoMemory;
    }
    bzero(memory->getBytesNoCopy(), PAGE_SIZE);
    if (sets) {
        memcpy(memory->getBytesNoCopy(), table, NVMe::kRestTableSize);
    }
    IOReturn result = memory->prepare();
    if (result != kIOReturnSuccess) {
        memory->release();
        return result;
    }
    AppleNVMeRequest *const request = TakeRequest(waits ? 1 : 3);      // 3 as Apple's own in InitializeNVMe(), where nobody may wait for the drive's power
    if (request == nullptr) {
        result = kIOReturnNoResources;
    } else {
        if (sets) {
            request->BuildCommandSetFeaturesCommon(kTableFeature);
            request->field<uint32_t>(AppleNVMeRequest::kWord11) = *word;
        } else {
            request->BuildCommandGetFeatures(kTableFeature);
        }
        request->field<uint32_t>(AppleNVMeRequest::kWord10) = kTableFeature | (sets ? 0 : select << 8);
        result = request->setMemoryDescriptor(memory, false);
        if (result == kIOReturnSuccess) {
            request->field<IOMemoryDescriptor *>(AppleNVMeRequest::kMemory) = memory;
            result = request->prepare(0, NVMe::kRestTableSize, true, true);
            if (result == kIOReturnSuccess) {
                result = request->GenerateIOVMSegments(0, NVMe::kRestTableSize);
                if (result == kIOReturnSuccess) {
                    request->field<IOService *>(AppleNVMeRequest::kOwner) = this;
                    result = ProcessSyncNVMeRequest(request);
                    if (result == kIOReturnSuccess && !sets) {
                        *word = request->field<uint32_t>(AppleNVMeRequest::kAnswer);
                    }
                }
                request->complete(true, true);
            }
        }
        ReturnRequest(request);
    }
    memory->complete();
    if (result == kIOReturnSuccess && !sets) {
        memcpy(table, memory->getBytesNoCopy(), NVMe::kRestTableSize);
    }
    memory->release();
    return result;
}

/// `isReset`: at the start, and when its power comes back. A drive has its maker's table then; but there may be one that keeps ours over a sleep, so it is asked for its maker's only once, at the start, before it has ever had ours. (After an error Apple's driver resets nothing: it gives the drive up.) Whatever fails here: the drive works as it did without this.
bool BroadcomBCM2712NVMe::setRest(bool isReset)
{
    const NVMe::PowerStates &states = _powerStates;
    if (!states.goesByItself) {
        if (isReset) {
            setProperty("Drive's Rest", "the drive has no table for it, nothing is set");
            if (_logsAll) {
                log("the drive has no table for its rest: %u power states, nothing is set", states.count);
            }
        }
        return false;
    }
    uint64_t makers[NVMe::kPowerStates], table[NVMe::kPowerStates], now[NVMe::kPowerStates];
    uint32_t word = 0;
    if (NVMe::asksForMakers(isReset, _knowsMakers)) {
        const IOReturn result = restFeature(false, false, 0, makers, &word);
        if (result != kIOReturnSuccess) {
            log("the drive does not tell its table for its rest: %x", result);
            return false;
        }
        IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
        memcpy(_makersTable, makers, sizeof(makers));
        _makersRests = (word & 1) != 0;
        _knowsMakers = true;
        _restOurs = false;
        if (!_hasRestLimit) {
            _restLimit = NVMe::kUsualRest;
            PE_parse_boot_argn("bcm2712-drive-rest", &_restLimit, sizeof(_restLimit));
            _hasRestLimit = true;
        }
        IOSimpleLockUnlockEnableInterrupt(_lock, state);
    }
    bool again;
    do {
        IOInterruptState state = IOSimpleLockLockDisableInterrupt(_lock);
        const uint32_t limit = _restLimit;
        const bool rests = _makersRests, was = _restOurs;
        memcpy(makers, _makersTable, sizeof(makers));
        IOSimpleLockUnlockEnableInterrupt(_lock, state);
        const bool ours = limit != NVMe::kMakersRest && NVMe::restTable(states, limit, table) != 0;
        if (!ours) {
            memcpy(table, makers, sizeof(table));
        }
        if (NVMe::writesTable(ours, was)) {             // else the maker's is there already, and stays
            word = ours || rests;
            const IOReturn result = restFeature(true, !isReset, 0, table, &word);
            if (result != kIOReturnSuccess) {
                log("the drive does not take another table for its rest: %x", result);
                return false;
            }
        }
        const IOReturn result = restFeature(false, !isReset, 0, now, &word);
        if (result != kIOReturnSuccess) {
            log("the drive does not tell what it has set for its rest: %x", result);
            return false;
        }
        if (memcmp(now, table, sizeof(now)) != 0 || (word & 1) != (ours || rests)) {
            log("the drive has another table for its rest than the one it was given");
        }
        state = IOSimpleLockLockDisableInterrupt(_lock);
        _restOurs = ours;
        again = _restLimit != limit;
        IOSimpleLockUnlockEnableInterrupt(_lock, state);
        publishRest(now, (word & 1) != 0, limit, ours);
    } while (again);
    return true;
}

/// The drive's states, the maker's table and the one in use go to the log and to the registry
void BroadcomBCM2712NVMe::publishRest(const uint64_t *table, bool isOn, uint32_t limit, bool ours)
{
    OSDictionary *const dictionary = OSDictionary::withCapacity(6);
    if (dictionary == nullptr) {
        return;
    }
    const auto put = [dictionary](const char *name, const char *text) {
        if (OSString *const string = OSString::withCString(text)) {
            dictionary->setObject(name, string);
            string->release();
        }
    };
    const auto describe = [](const uint64_t *of, bool on, char *text, size_t size) {
        size_t used = 0;
        text[0] = 0;
        for (uint32_t i = 0; on && i < NVMe::kPowerStates && used < size; i++) {
            if (NVMe::restState(of[i]) != 0) {
                used += static_cast<size_t>(snprintf(text + used, size - used, "%s%u to %u after %u ms", used != 0 ? ", " : "", i, NVMe::restState(of[i]), NVMe::restAfter(of[i])));
            }
        }
        if (used == 0) {
            strlcpy(text, "none", size);
        }
    };
    char text[256];
    size_t used = 0;
    text[0] = 0;
    for (uint32_t i = 0; i < _powerStates.count && used < sizeof(text); i++) {
        const NVMe::PowerState &state = _powerStates.state[i];
        used += static_cast<size_t>(snprintf(text + used, sizeof(text) - used, "%s%u%s %u/%u us", i != 0 ? ", " : "", i, state.rests ? " rests" : "", state.in, state.back));
    }
    put("Power States", text);
    if (_logsAll) {
        log("the drive's power states, way in/back: %s", text);
    }
    describe(_makersTable, _makersRests, text, sizeof(text));
    put("Maker's Table", text);
    if (_logsAll) {
        log("the maker's table for its rest: %s", text);
    }
    describe(table, isOn, text, sizeof(text));
    put("Table", text);
    if (ours) {
        log("the drive's rest, at most %u us in or back: %s", limit, text);
    } else {
        log("the drive's rest as the maker wants it: %s", text);
    }
    put("Made By", ours ? "this driver" : "the drive's maker");
    if (OSNumber *const number = OSNumber::withNumber(limit, 32)) {
        dictionary->setObject("Limit (us)", number);
        number->release();
    }
    if (_restGivenUp) {
        put("Given Up", "commands took over a second");
    }
    setProperty("Drive's Rest", dictionary);
    dictionary->release();
}

#pragma mark - A drive that was refused

OSDefineMetaClassAndStructors(BroadcomBCM2712NVMeRefused, IOService)

/// IOKit starts it only after the driver has refused in its probe() or its start(). So nothing is said in probe(), which is called for every drive
bool BroadcomBCM2712NVMeRefused::start(IOService *provider)
{
    if (!IOService::start(provider)) {                  // it never says no; if it did, the drive would still have to stay here
        log("IOService's start() has said no");
    }
    log("THE DRIVE AT %s IS NOT USED: this driver has refused it, and Apple's would damage its data on this computer. The lines before say why", provider->getName());
    tellInstaller(this, "BroadcomBCM2712NVMe has refused this drive; the kernel's log says why");
    return true;
}

#pragma mark - The Mac's own storage

OSDefineMetaClassAndStructors(BroadcomBCM2712NVMeInternal, IOService)

IOService *BroadcomBCM2712NVMeInternal::probe(IOService *provider, SInt32 *)
{
    constexpr const char *kMark = "EmbeddedDeviceTypeRoot";
    uint32_t external = 0;
    PE_parse_boot_argn("bcm2712-nvme-external", &external, sizeof(external));
    if (external != 0 || OSDynamicCast(IOBlockStorageDevice, provider) == nullptr || OSDynamicCast(BroadcomBCM2712NVMe, provider->getProvider()) == nullptr || provider->getProperty(kMark) != nullptr) {
        return nullptr;
    }
    provider->setProperty(kMark, kOSBooleanTrue);
    log("%s is marked as this Mac's own storage", provider->getName());
    return nullptr;
}

#pragma mark - The partition with the Pi's firmware

OSDefineMetaClassAndStructors(BroadcomBCM2712NVMeFirmware, IOService)

IOService *BroadcomBCM2712NVMeFirmware::probe(IOService *provider, SInt32 *)
{
    constexpr const char *kMark = "autodiskmount";      // diskarbitrationd looks for it at the partition and above
    IOMedia *const media = OSDynamicCast(IOMedia, provider);
    uint32_t mounts = 0, external = 0;
    PE_parse_boot_argn("bcm2712-firmware-mounts", &mounts, sizeof(mounts));
    PE_parse_boot_argn("bcm2712-nvme-external", &external, sizeof(external));
    if (media == nullptr || mounts != 0 || external != 0 || media->getProperty(kMark) != nullptr) {
        return nullptr;
    }
    IOService *above = media;
    while (above != nullptr && OSDynamicCast(BroadcomBCM2712NVMe, above) == nullptr) {
        above = above->getProvider();
    }
    const uint64_t block = media->getPreferredBlockSize();
    if (above == nullptr || block < 512 || block > 65536 || media->getSize() < block) {
        return nullptr;
    }
    IOBufferMemoryDescriptor *first = IOBufferMemoryDescriptor::withCapacity(block, kIODirectionIn);
    if (first != nullptr && media->open(this, 0, kIOStorageAccessReader)) {
        UInt64 got = 0;
        const IOReturn result = media->read(this, 0, first, nullptr, &got);
        media->close(this);
        if (result == kIOReturnSuccess && got == block && NVMe::isFirmware(static_cast<const uint8_t *>(first->getBytesNoCopy()))) {
            media->setProperty(kMark, kOSBooleanFalse);
            log("the partition with the Pi's firmware is not mounted by itself");
        }
    }
    OSSafeReleaseNULL(first);
    return nullptr;
}
