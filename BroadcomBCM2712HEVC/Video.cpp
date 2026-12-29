//
//  Video.cpp
//  BroadcomBCM2712HEVC
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include "Video.hpp"
#include <sys/proc.h>
#include "Lists.h"
#include "Shared.hpp"
#include "Surface.hpp"

// How our drivers print (../PiLog/PiLog.h): errors and basic lines always and on the serial port, the rest as detail
#define PI_LOG_NAME "BroadcomBCM2712HEVC"
#define PI_LOG_SHORT "hevc"
#include "../PiLog/PiLog.h"

using BroadcomBCM2712HEVC::Shared;

namespace {

const uint32_t kTypes[kFirstOther] = { 'decs', 'encs', 'meps', 'jcap', 'dcap', '+dec', '-dec', 'dset', 'dcop', 'dsta', 'dsup', 'dfrm', 'dfin', 'dinv', 'Dbuf', 'Demt' };
const char *const kNames[kCounters - kFirstOther] = {
    "other", "clients made", "clients closed", "clients closed unused", "requests", "replies", "requests refused", "messages that waited",
    "messages lost", "notified again", "wrong caller", "replies too late to send", "frames given up", "replied before the surface came",
    "starts refused for want of time"
};

// VideoToolbox's numbers
enum : int32_t { kPropertyNotSupported = -12900, kDecoderBadData = -12909, kDecoderMalfunction = -12911, kDecoderNotAvailable = -12913, kNotImplemented = -12782 };

/// Whether this name is in a property list that is one string, binary or as text: it stands in either as it is. A list longer than one string needs is not looked at
bool names(const uint8_t *list, uint32_t length, const char *name)
{
    const uint32_t size = uint32_t(strlen(name));
    if (length > 512) return false;
    for (uint32_t at = 0; at + size <= length; at++)
        if (memcmp(list + at, name, size) == 0) return true;
    return false;
}
enum : uint32_t { kProtocolVersion = 6 };
// How long the process waits for a reply, less a margin: a later one would be refused, and would stop it from reading on. And how long we wait for its answers
enum : uint64_t { kReplyLimit = 1000, kFrameReplyLimit = 2000, kAnswerLimit = 5000 };
// An asynchronous frame has its reply when its surface has come, or after this time without it
enum : uint64_t { kReplyAtLast = 500 };
// A film's start that has no answer from the decoder's thread after this time is refused, while VideoToolbox still waits: the film then goes to Apple's decoder.
// Without a reply the program would have no film at all
enum : uint64_t { kStartAtLast = 900 };

/// Zeroed memory for a plain structure
template <typename T> T *make()
{
    void *p = IOMalloc(sizeof(T));
    if (p) bzero(p, sizeof(T));
    return static_cast<T *>(p);
}

template <typename T> void destroy(T *p)
{
    if (p) IOFree(p, sizeof(T));
}

uint64_t milliseconds()
{
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000;
}

uint32_t counterOf(uint32_t type)
{
    uint32_t i = 0;
    while (i < kFirstOther && kTypes[i] != type) i++;
    return i;
}

void nameOf(uint32_t counter, char text[32])
{
    if (counter < kFirstOther) {
        const uint32_t t = kTypes[counter];
        snprintf(text, 32, "%c%c%c%c", char(t >> 24), char(t >> 16), char(t >> 8), char(t));
    } else {
        strlcpy(text, kNames[counter - kFirstOther], 32);
    }
}

} // namespace

static_assert(kClientsMade == kFirstOther + 1, "kFirstOther itself counts the other types");

// MARK: - The service

OSDefineMetaClassAndStructors(AppleVideoToolboxParavirtualizationDriver, IOService)

bool AppleVideoToolboxParavirtualizationDriver::start(IOService *provider)
{
    owner = OSDynamicCast(BroadcomBCM2712HEVCDriver, provider);
    if (!owner || !IOService::start(provider)) return false;
    setProperty(kIOUserClientClassKey, "AppleVideoToolboxParavirtualizationUserClient");
    registerService();
    return true;
}

/// The counters as they are when somebody looks.
bool AppleVideoToolboxParavirtualizationDriver::serializeProperties(OSSerialize *serialize) const
{
    if (OSDictionary *all = OSDictionary::withCapacity(kCounters)) {
        for (uint32_t i = 0; i < kCounters; i++) {
            char text[32];
            nameOf(i, text);
            if (OSNumber *number = OSNumber::withNumber(uint32_t(counters[i]), 32)) {
                all->setObject(text, number);
                number->release();
            }
        }
        const_cast<AppleVideoToolboxParavirtualizationDriver *>(this)->setProperty("Counters", all);
        all->release();
    }
    return IOService::serializeProperties(serialize);
}

// MARK: - The queue

OSDefineMetaClassAndStructors(BroadcomBCM2712HEVCQueue, IOSharedDataQueue)

BroadcomBCM2712HEVCQueue *BroadcomBCM2712HEVCQueue::make(UInt32 size)
{
    BroadcomBCM2712HEVCQueue *queue = OSTypeAlloc(BroadcomBCM2712HEVCQueue);
    if (queue && !queue->initWithCapacity(size)) OSSafeReleaseNULL(queue);
    return queue;
}

/// An entry is its length, then its bytes. It is never torn in two: what does not fit before the end stands at the beginning, and the length is then at the end as well if there is
/// room for it, which tells the reader the same. head == tail is an empty queue, so an entry never reaches the head. The process can change both: they are read once, and checked.
Boolean BroadcomBCM2712HEVCQueue::enqueue(void *data, UInt32 size)
{
    const uint64_t room = getQueueSize(), needs = uint64_t(size) + sizeof(size);
    const uint64_t tail = __atomic_load_n(&dataQueue->tail, __ATOMIC_RELAXED);
    uint64_t head = __atomic_load_n(&dataQueue->head, __ATOMIC_ACQUIRE);
    if (head > room || tail > room) return false;
    uint8_t *const entries = reinterpret_cast<uint8_t *>(dataQueue->queue);
    uint64_t at = tail;
    if (tail < head) {
        if (head - tail <= needs) return false;
    } else if (room - tail < needs) {
        if (head <= needs) return false;
        if (room - tail >= sizeof(size)) Shared::put(entries + tail, &size, sizeof(size));
        at = 0;
    }
    Shared::put(entries + at, &size, sizeof(size));
    Shared::put(entries + at + sizeof(size), data, size);
    __atomic_store_n(&dataQueue->tail, UInt32(at + needs), __ATOMIC_RELEASE);
    // The reader may have emptied the queue meanwhile, and then sleeps until it is told
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    head = __atomic_load_n(&dataQueue->head, __ATOMIC_RELAXED);
    if (head == tail) sendDataAvailableNotification();
    return true;
}

// MARK: - The user client: life

OSDefineMetaClassAndStructors(AppleVideoToolboxParavirtualizationUserClient, IOUserClient)

bool AppleVideoToolboxParavirtualizationUserClient::initWithTask(task_t itsTask, void *securityToken, UInt32 type, OSDictionary *properties)
{
    if (!IOUserClient::initWithTask(itsTask, securityToken, type, properties) || itsTask != current_task()) return false;
    task = itsTask;
    pid = proc_selfpid();
    proc_selfname(name, sizeof(name));
    nextIdentifier = 0x1000;
    // Without these the kernel locks by itself, but not for a kext that needs IOSurface
    setProperty(kIOUserClientDefaultLockingKey, kOSBooleanTrue);
    setProperty(kIOUserClientDefaultLockingSetPropertiesKey, kOSBooleanTrue);
    setProperty(kIOUserClientDefaultLockingSingleThreadExternalMethodKey, kOSBooleanFalse);
    lock = IOLockAlloc();
    reminder = thread_call_allocate_with_options([](thread_call_param_t me, thread_call_param_t) { static_cast<AppleVideoToolboxParavirtualizationUserClient *>(me)->remind(); },
                                                 this, THREAD_CALL_PRIORITY_KERNEL_HIGH, THREAD_CALL_OPTIONS_ONCE);
    waiting = OSArray::withCapacity(4);
    queue = BroadcomBCM2712HEVCQueue::make(kQueueSize);
    queueMemory = queue ? queue->getMemoryDescriptor() : nullptr;
    queueMap = queueMemory ? queueMemory->createMappingInTask(task, 0, kIOMapAnywhere) : nullptr;
    return lock && reminder && waiting && queueMap;
}

bool AppleVideoToolboxParavirtualizationUserClient::start(IOService *provider)
{
    driver = OSDynamicCast(AppleVideoToolboxParavirtualizationDriver, provider);
    if (!driver || !IOUserClient::start(provider)) {
        driver = nullptr;
        return false;
    }
    driver->retain();                               // a call may still be under way when it is terminated
    owner = driver->owner;
    owner->retain();
    driver->count(kClientsMade);
    return true;
}

/// Also for a client on which nothing was ever called: the sandbox refuses a process only after start().
IOReturn AppleVideoToolboxParavirtualizationUserClient::clientClose()
{
    IOLockLock(lock);
    if (closed) {
        IOLockUnlock(lock);
        return kIOReturnSuccess;
    }
    closed = true;
    const bool unused = !buffer;
    Guest *all = guests;
    guests = nullptr;
    guestCount = 0;
    waiting->flushCollection();
    IOLockUnlock(lock);

    while (Guest *guest = all) {
        all = guest->next;
        drop(guest);
    }
    driver->count(kClientsClosed);
    if (unused) driver->count(kClientsUnused);
    terminate();
    return kIOReturnSuccess;
}

void AppleVideoToolboxParavirtualizationUserClient::free()
{
    if (port) releaseNotificationPort(port);
    if (reminder) thread_call_free(reminder);       // it is not set: it would keep this object
    while (Guest *guest = guests) {                 // clientClose() does not come if the driver is terminated
        guests = guest->next;
        drop(guest);
    }
    for (uint32_t i = 0; i < binCount; i++) bin[i]->release();
    OSSafeReleaseNULL(queueMap);
    OSSafeReleaseNULL(queueMemory);
    OSSafeReleaseNULL(queue);
    OSSafeReleaseNULL(bufferInTask);
    OSSafeReleaseNULL(bufferInKernel);
    OSSafeReleaseNULL(buffer);
    OSSafeReleaseNULL(waiting);
    if (lock) IOLockFree(lock);
    OSSafeReleaseNULL(owner);
    OSSafeReleaseNULL(driver);
    IOUserClient::free();
}

void AppleVideoToolboxParavirtualizationUserClient::drop(Guest *guest)
{
    drop(guest->session);
    destroy(guest);
}

/// A session that nobody can find any more. Its film on the decoder ends when the thread comes to it.
void AppleVideoToolboxParavirtualizationUserClient::drop(Session *session)
{
    if (!session) return;
    for (Frame &frame : session->frames) if (frame.surface) frame.surface->release();
    if (session->gathered) {
        IOFreeData(session->gathered, session->gatheredRoom);
        owner->gave(session->gatheredRoom);
    }
    if (session->stream) owner->close(session->stream);
    destroy(session);
}

// MARK: - The user client: calls

const IOExternalMethodDispatch AppleVideoToolboxParavirtualizationUserClient::kMethods[] = {
    { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<AppleVideoToolboxParavirtualizationUserClient *>(me)->setBuffer(a); }, 1, 0, 3, 0 },
    { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<AppleVideoToolboxParavirtualizationUserClient *>(me)->addGuest(static_cast<const uint8_t *>(a->structureInput)); }, 0, 16, 0, 0 },
    { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<AppleVideoToolboxParavirtualizationUserClient *>(me)->removeGuest(static_cast<const uint8_t *>(a->structureInput)); }, 0, 16, 0, 0 },
    { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<AppleVideoToolboxParavirtualizationUserClient *>(me)->send(a); }, 6, 0, 1, 0 },
    { [](OSObject *me, void *, IOExternalMethodArguments *) { return static_cast<AppleVideoToolboxParavirtualizationUserClient *>(me)->drained(); }, 0, 0, 0, 0 },
};

IOReturn AppleVideoToolboxParavirtualizationUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *,
                                                                       OSObject *, void *)
{
    // An asynchronous call would leave us a right to its port
    if (selector >= sizeof(kMethods) / sizeof(kMethods[0]) || arguments->asyncWakePort != MACH_PORT_NULL) return kIOReturnBadArgument;
    IOExternalMethodDispatch method = kMethods[selector];
    return IOUserClient::externalMethod(selector, arguments, &method, this, nullptr);
}

/// Takes the lock, unless the call must be refused. The kernel lets calls through to a client that is closed, and from any task that has the port.
IOReturn AppleVideoToolboxParavirtualizationUserClient::enter()
{
    IOLockLock(lock);
    if (!closed && current_task() == task) return kIOReturnSuccess;
    const bool wasClosed = closed;
    IOLockUnlock(lock);
    driver->count(kWrongCaller);
    return wasClosed ? kIOReturnNotOpen : kIOReturnNotPermitted;
}

/// Gives the lock back, and only then says what went wrong inside, and lets go of the surfaces that nobody needs any more.
void AppleVideoToolboxParavirtualizationUserClient::leave()
{
    const char *what = trouble;
    trouble = nullptr;
    IOSurface *old[kBin];
    const uint32_t count = binCount;
    for (uint32_t i = 0; i < count; i++) old[i] = bin[i];
    binCount = 0;
    IOLockUnlock(lock);
    for (uint32_t i = 0; i < count; i++) old[i]->release();
    if (what && driver->mayLog()) PiDetail("%s (%d): %s", name, pid, what);
}

/// With the lock held: a surface that is to go when the lock is given back. It may be the last to have it, and then its memory goes, which takes time
void AppleVideoToolboxParavirtualizationUserClient::toss(IOSurface *surface)
{
    if (!surface) return;
    if (binCount < kBin) bin[binCount++] = surface;
    else surface->release();
}

IOReturn AppleVideoToolboxParavirtualizationUserClient::registerNotificationPort(mach_port_t newPort, UInt32 type, io_user_reference_t)
{
    if (type != 0) return kIOReturnUnsupported;
    IOLockLock(lock);
    const bool good = !closed && !port;
    if (good) {
        port = newPort;
        queue->setNotificationPort(port);
        if (!queue->empty()) queue->notifyAgain();
    }
    IOLockUnlock(lock);
    return good ? kIOReturnSuccess : kIOReturnBadArgument;
}

/// The buffer in which the process writes its messages. It grows and never shrinks.
IOReturn AppleVideoToolboxParavirtualizationUserClient::setBuffer(IOExternalMethodArguments *arguments)
{
    const uint64_t wanted = arguments->scalarInput[0];
    if (wanted > kLargestBuffer) return kIOReturnNoSpace;
    IOReturn result = enter();
    if (result != kIOReturnSuccess) return result;
    const bool enough = buffer && wanted <= bufferSize;
    IOLockUnlock(lock);

    IOBufferMemoryDescriptor *memory = nullptr;
    IOMemoryMap *inTask = nullptr, *inKernel = nullptr;
    const uint32_t size = uint32_t(round_page(wanted));
    if (!enough) {
        if (!size) return kIOReturnBadArgument;
        memory = IOBufferMemoryDescriptor::inTaskWithOptions(task, IOOptionBits(kIODirectionOut) | kIOMemoryPageable | kIOMemoryKernelUserShared, size, page_size);
        inTask = memory ? memory->createMappingInTask(task, 0, kIOMapAnywhere) : nullptr;
        inKernel = memory ? memory->map() : nullptr;
    }
    result = !enough && (!inTask || !inKernel) ? kIOReturnNoMemory : enter();
    if (result == kIOReturnSuccess) {
        if (memory && (!buffer || size > bufferSize)) {
            IOBufferMemoryDescriptor *oldMemory = buffer;
            IOMemoryMap *oldInTask = bufferInTask, *oldInKernel = bufferInKernel;
            buffer = memory;
            bufferInTask = inTask;
            bufferInKernel = inKernel;
            bufferSize = size;
            memory = oldMemory;
            inTask = oldInTask;
            inKernel = oldInKernel;
        }
        arguments->scalarOutput[0] = bufferSize;
        arguments->scalarOutput[1] = bufferInTask->getAddress();
        arguments->scalarOutput[2] = queueMap->getAddress();
        IOLockUnlock(lock);
    }
    OSSafeReleaseNULL(inTask);
    OSSafeReleaseNULL(inKernel);
    OSSafeReleaseNULL(memory);
    return result;
}

AppleVideoToolboxParavirtualizationUserClient::Guest *AppleVideoToolboxParavirtualizationUserClient::find(const uint8_t *uuid) const
{
    Guest *guest = guests;
    while (guest && memcmp(guest->uuid, uuid, sizeof(guest->uuid)) != 0) guest = guest->next;
    return guest;
}

IOReturn AppleVideoToolboxParavirtualizationUserClient::addGuest(const uint8_t *uuid)
{
    Guest *fresh = make<Guest>();
    if (!fresh) return kIOReturnNoMemory;
    memcpy(fresh->uuid, uuid, sizeof(fresh->uuid));
    IOReturn result = enter();
    if (result == kIOReturnSuccess) {
        if (find(uuid)) {
        } else if (guestCount >= kGuests) {
            result = kIOReturnNoResources;
        } else {
            fresh->next = guests;
            guests = fresh;
            guestCount++;
            fresh = nullptr;
        }
        IOLockUnlock(lock);
    }
    if (fresh) drop(fresh);
    return result;
}

IOReturn AppleVideoToolboxParavirtualizationUserClient::removeGuest(const uint8_t *uuid)
{
    const IOReturn result = enter();
    if (result != kIOReturnSuccess) return result;
    Guest **place = &guests;
    while (*place && memcmp((*place)->uuid, uuid, sizeof((*place)->uuid)) != 0) place = &(*place)->next;
    Guest *guest = *place;
    if (guest) {
        *place = guest->next;
        guestCount--;
        for (unsigned int i = waiting->getCount(); i-- > 0; ) {         // it would refuse them now
            const MessageIn message = { static_cast<const uint8_t *>(static_cast<OSData *>(waiting->getObject(i))->getBytesNoCopy()), kHeadSize };
            if (memcmp(message.uuid(), uuid, sizeof(guest->uuid)) == 0) waiting->removeObject(i);
        }
    }
    IOLockUnlock(lock);
    if (guest) drop(guest);
    return kIOReturnSuccess;
}

/// The process has read what was in the queue. It stops at a message that it does not accept; then what lies behind stays, and as the queue is not
/// empty, Apple's class does not notify it of new ones either. So it is told again, unless it could not take the first one.
IOReturn AppleVideoToolboxParavirtualizationUserClient::drained()
{
    const IOReturn result = enter();
    if (result != kIOReturnSuccess) return result;
    giveUp(milliseconds());
    moveWaiting();
    if (queue->empty()) {
        sameHead = 0;                               // it goes on reading: a stop at the same place later is another one
        lastHead = ~0u;
    } else {
        const uint32_t head = queue->head();
        sameHead = head == lastHead ? sameHead + 1 : 0;
        lastHead = head;
        if (sameHead <= 2) {
            driver->count(kNotifiedAgain);
            queue->notifyAgain();
        }
    }
    leave();
    return kIOReturnSuccess;
}

/// A message of the process. It is copied once, and only the copy is looked at: the process can change its own at any time. Of a frame and of a film's start
/// all is copied, as the film's own bytes are in them; of the others the beginning is enough.
IOReturn AppleVideoToolboxParavirtualizationUserClient::send(IOExternalMethodArguments *arguments)
{
    const uint64_t length = arguments->scalarInput[0];
    IOReturn result = enter();
    if (result != kIOReturnSuccess) return result;
    IOMemoryMap *map = bufferInKernel;
    const bool fits = map && length >= kHeadSize && length <= bufferSize;
    if (fits) map->retain();
    IOLockUnlock(lock);
    if (!fits) return kIOReturnBadArgument;

    // What the head says only decides how much is copied; all else is read from the copy
    const uint8_t *const theirs = reinterpret_cast<const uint8_t *>(map->getVirtualAddress());
    uint8_t head[kHeadSize];
    Shared::fetch(head, theirs, sizeof(head));
    const MessageIn first = { head, kHeadSize };
    const uint32_t type = first.valid() ? first.type() : 0;
    const bool whole = (type == 'dfrm' && !(first.flags() & kReplyOfGuest)) || (type == 'dsta' && length <= kLongestStart);
    Brought brought = { nullptr, whole ? uint32_t(length) : length < kCopied ? uint32_t(length) : uint32_t(kCopied), nullptr, nullptr };
    brought.copy = static_cast<uint8_t *>(IOMallocData(brought.size));
    if (brought.copy) Shared::fetch(brought.copy, theirs, brought.size);
    if (!brought.copy) {
        // Were it a later piece of a frame, that frame is over: else the first piece of every later one would be refused. A first piece and a whole frame name theirs, at the beginning
        uint8_t beginning[kHeadSize + 80];
        const uint32_t some = length < sizeof(beginning) ? uint32_t(length) : uint32_t(sizeof(beginning));
        memcpy(beginning, first.bytes, kHeadSize);
        Shared::fetch(beginning + kHeadSize, theirs + kHeadSize, some - kHeadSize);
        uint64_t number;
        if (type == 'dfrm' && enter() == kIOReturnSuccess) {
            Guest *guest = find(first.uuid());
            if (guest && guest->session) {
                guest->session->lost |= kLostUnknown;
                if (!MessageIn { beginning, some }.number64(',frm', number)) guest->session->inPieces = false;
            }
            leave();
        }
        map->release();
        return kIOReturnNoMemory;
    }
    map->release();

    const MessageIn message = { brought.copy, brought.size };
    if (message.valid()) {
        const uint32_t surface = uint32_t(arguments->scalarInput[1]);
        if (message.type() == 'Dbuf' && (message.flags() & kReplyOfGuest) && surface) {
            IOSurfaceRoot *root = IOSurfaceRoot::root();
            brought.surface = root ? root->lookupSurface(surface, task) : nullptr;
        }
        if (message.type() == '+dec') brought.fresh = make<Session>();          // without one: refused
        result = enter();
        if (result == kIOReturnSuccess) {
            result = handle(message, brought);
            leave();
        }
        drop(brought.fresh);
        if (brought.surface) brought.surface->release();
    } else {
        result = kIOReturnBadArgument;
    }
    if (brought.copy) IOFreeData(brought.copy, brought.size);
    arguments->scalarOutput[0] = 0;
    return result;
}

// MARK: - Messages to the process

void AppleVideoToolboxParavirtualizationUserClient::moveWaiting()
{
    while (OSData *message = static_cast<OSData *>(waiting->getObject(0))) {
        if (!queue->enqueue(const_cast<void *>(message->getBytesNoCopy()), message->getLength())) break;
        waiting->removeObject(0);
    }
}

/// False only without memory. The list is bounded by handle(): it takes no request while many messages wait, and a request makes few.
bool AppleVideoToolboxParavirtualizationUserClient::put(const MessageOut &message)
{
    static_assert(kLongestMessage <= kLongestEntry, "the process cannot take a longer one out of the queue");
    moveWaiting();
    if (waiting->getCount() == 0 && queue->enqueue(const_cast<uint8_t *>(message.bytes), message.size)) return true;
    OSData *data = OSData::withBytes(message.bytes, message.size);
    const bool good = data && waiting->setObject(data);
    OSSafeReleaseNULL(data);
    driver->count(good ? kWaited : kOverflowed);
    return good;
}

/// Either there is a reply or the call fails, and never both: after a failed call the process does not wait, and refuses a reply.
IOReturn AppleVideoToolboxParavirtualizationUserClient::reply(const MessageOut &message)
{
    if (!put(message)) return kIOReturnNoResources;
    driver->count(kReplies);
    return kIOReturnSuccess;
}

// MARK: - Messages from the process

IOReturn AppleVideoToolboxParavirtualizationUserClient::handle(const MessageIn &message, Brought &brought)
{
    const uint32_t type = message.type(), flags = message.flags(), counter = counterOf(type);
    driver->count(counter);
    seen[counter]++;
    const uint64_t now = milliseconds();
    giveUp(now);
    Guest *guest = find(message.uuid());
    uint64_t number;
    if (!(flags & kToHostWantsReply)) {             // nobody waits for an answer: one would be refused
        Session *session = guest ? guest->session : nullptr;
        if (!session) {
        } else if (flags & kReplyOfGuest) {
            handleAnswer(*guest, message, brought);
        } else if (type == '-dec') {
            brought.fresh = session;                // dropped when the lock is given back
            guest->session = nullptr;
        } else if (type == 'dfrm' && (flags & kMorePieces)) {
            // Only the first piece says which frame it is. One from another thread, amid the pieces of a frame, is refused: later ones would not say to which they belong
            const bool first = message.number64(',frm', number);
            if (first && session->inPieces) {
                session->lost |= kLostUnknown;
                return kIOReturnNotReady;
            }
            return gather(*session, message, first);
        }
        return kIOReturnSuccess;
    }

    driver->count(kRequests);
    IOReturn result = kIOReturnBadArgument;
    moveWaiting();
    if (!guest) {
    } else if (waiting->getCount() >= kWaiting) {   // the process does not read: nothing new until it does
        result = kIOReturnNoResources;
        if (type == 'dfrm' && guest->session && !message.number64(',frm', number)) {
            guest->session->inPieces = false;       // that frame is over
            guest->session->lost |= kLostUnknown;
        } else if (type == 'dfrm' && guest->session) {
            const uint8_t *value = message.find(',sbf', '=sbf', 16);        // the mark of a jump goes to the next frame that is taken
            size_t at = 0, bytes = 0;
            if (value && BroadcomBCM2712HEVC::Atoms::entry(value, message.length(value)).reset) guest->session->entered = true;
            const bool whole = value && BroadcomBCM2712HEVC::Atoms::sample(value, message.length(value), at, bytes) && bytes <= UINT32_MAX;
            const uint32_t units = whole ? lostUnits(value + at, uint32_t(bytes), guest->session->lengthSize) : uint32_t(kLostUnknown);
            guest->session->lost |= units;
            if (units & kLostKey) guest->session->entered = false;
        }
    } else if (type == 'decs') {
        result = reply(MessageOut(message).list(',dec', kDecoders).u32(',ver', kProtocolVersion));
    } else if (type == 'encs') {
        result = reply(MessageOut(message).list(',enc', kEmptyArray).u32(',ver', kProtocolVersion));
    } else if (type == 'meps') {
        result = reply(MessageOut(message).list(',mep', kEmptyArray).u32(',ver', kProtocolVersion));
    } else if (type == 'dcap') {                    // never only an error: programs would take it for "no HEVC here"
        result = reply(MessageOut(message).list(',dca', kEmptyArray).u32(',ver', kProtocolVersion));
    } else if (type == '+dec') {
        uint32_t made = 0;
        for (Guest *other = guests; other; other = other->next) made += other->session != nullptr;
        const int32_t error = brought.fresh && !owner->stuck() && (made < kSessions || guest->session) ? 0 : kDecoderNotAvailable;
        result = reply(MessageOut(message).s32(',err', error).u32(',ver', kProtocolVersion).list(',hin', kHostInfo));
        if (!error && result == kIOReturnSuccess) {
            Session *old = guest->session;
            guest->session = brought.fresh;
            brought.fresh = old;
        }
    } else if (guest->session) {
        result = handleSession(*guest, message, brought, now);
    } else {
        result = reply(MessageOut(message).s32(',err', kNotImplemented));
    }
    if (result != kIOReturnSuccess) driver->count(kRefused);
    return result;
}

IOReturn AppleVideoToolboxParavirtualizationUserClient::handleSession(Guest &guest, const MessageIn &message, Brought &brought, uint64_t now)
{
    Session &session = *guest.session;
    switch (message.type()) {
    case 'dsta': return startSession(guest, message, brought, now);
    case 'dfrm': return addFrame(guest, message, brought, now);
    case 'dsup': return reply(MessageOut(message).s32(',err', 0).list(',sup', kSupported));
    case 'dcop': {                                  // the one that 'dsup' names: programs learn from it that no software decodes the film
        const uint8_t *key = message.find(',key', '=pls', 1);
        if (key && names(key, message.length(key), "UsingHardwareAcceleratedVideoDecoder")) return reply(MessageOut(message).s32(',err', 0).list(',val', kTrue));
        return reply(MessageOut(message).s32(',err', kPropertyNotSupported));
    }
    case 'dset': case 'dmul': return reply(MessageOut(message).s32(',err', kPropertyNotSupported));
    case 'dfin': return reply(MessageOut(message).s32(',err', 0));              // VideoToolbox itself waits for the frames
    case 'dinv': {
        if (session.invalidating) return kIOReturnNotReady;
        // After the reply VideoToolbox takes no picture any more, and waits for ever for a frame that is still open
        session.ended = true;
        bool open = false;
        for (Frame &frame : session.frames) {
            if (frame.state != Frame::kFree && frame.state != Frame::kEmitted) fail(guest, frame, now);
            open |= frame.state != Frame::kFree;
        }
        if (!open) return reply(MessageOut(message).s32(',err', 0));
        session.invalidating = true;
        session.invalidate = message.identifier();
        session.invalidateSince = now;
        return kIOReturnSuccess;
    }
    default: return reply(MessageOut(message).s32(',err', kNotImplemented));
    }
}

/// A film's start. Whether it is ours the helper says, which reads the film's record; so the reply comes later, from the decoder's thread (started()). After a
/// good start there is no way back to Apple's decoder, and pictures and thumbnails come here as well.
IOReturn AppleVideoToolboxParavirtualizationUserClient::startSession(Guest &guest, const MessageIn &message, Brought &brought, uint64_t now)
{
    Session &session = *guest.session;
    if (session.starting) return kIOReturnNotReady;
    const uint8_t *format = message.find(',fds', '=fds', BroadcomBCM2712HEVC::Atoms::kDescription);
    const uint32_t length = format ? message.length(format) : 0;
    BroadcomBCM2712HEVC::Atoms::Description description;
    uint32_t started = 0;
    for (Guest *other = guests; other; other = other->next) started += other->session && (other->session->started || other->session->starting);
    // A second start of a session that runs: no program was seen to do it, and what it would mean for the frames under way is not known
    const bool good = length && BroadcomBCM2712HEVC::Atoms::description(format, length, description) && description.codec == 'hvc1' && description.recordBytes
        && !session.started && started < kStartedSessions && !owner->stuck();
    if (!good) return reply(MessageOut(message).s32(',err', kDecoderNotAvailable));
    session.width = description.width;
    session.height = description.height;
    session.lengthSize = description.recordBytes > 21 ? (format[description.record + 21] & 3) + 1 : 0;
    const uint64_t request = message.identifier();
    uint8_t *const bytes = brought.copy;
    brought.copy = nullptr;                         // the driver's now, whatever it says: the message is not looked at again
    if (!owner->begin(this, guest.uuid, request, bytes, brought.size, uint32_t(size_t(format - message.bytes) + description.record), uint32_t(description.recordBytes)))
        return reply(MessageOut('dsta', kReplyOfHost, guest.uuid, request).s32(',err', kDecoderNotAvailable));
    session.starting = true;
    session.startRequest = request;
    session.startSince = now;
    remindAt(now + kReplyAtLast);
    return kIOReturnSuccess;
}

bool AppleVideoToolboxParavirtualizationUserClient::started(const uint8_t *uuid, uint64_t request, Stream *stream, uint32_t width, uint32_t height, uint32_t format)
{
    bool taken = false;
    IOLockLock(lock);
    Guest *guest = closed ? nullptr : find(uuid);
    Session *session = guest ? guest->session : nullptr;
    if (session && session->starting && session->startRequest == request) {
        session->starting = false;
        // The film's own headers must say what the program's description said: the surfaces are made for that size
        const bool ours = stream && width == session->width && height == session->height;
        if (milliseconds() - session->startSince >= kReplyLimit) {
            tooLate();
        } else if (!ours) {
            reply(MessageOut('dsta', kReplyOfHost, guest->uuid, request).s32(',err', kDecoderNotAvailable));
        } else {
            char text[256];                         // the format is a number in the property list
            snprintf(text, sizeof(text), "<plist><dict><key>Width</key><integer>%u</integer><key>Height</key><integer>%u</integer><key>PixelFormatType</key><integer>%u</integer>"
                     "<key>IOSurfaceProperties</key><dict/></dict></plist>", width, height, format);
            put(MessageOut('Dpba', 0, guest->uuid, 0).list(',pba', text));         // before the reply, or the buffers have no surface
            if (reply(MessageOut('dsta', kReplyOfHost, guest->uuid, request).s32(',err', 0)) == kIOReturnSuccess) {
                session->started = true;
                session->stream = stream;
                taken = true;
            }
        }
    }
    leave();
    return taken;
}

/// A piece of a frame that is longer than a message: the values of `,sbf` of all pieces, one behind the other, are its sample buffer. If a piece is refused
/// no further one comes, and what was gathered is forgotten.
IOReturn AppleVideoToolboxParavirtualizationUserClient::gather(Session &session, const MessageIn &message, bool first)
{
    if (!session.started || session.ended) return kIOReturnNotReady;
    if (first) {
        session.inPieces = true;
        session.gatheredBytes = 0;
        session.pieceFlags = 0;
        message.number64(',frm', session.pieceNumber);
        message.number(',dfl', '=u32', session.pieceFlags);
    } else if (!session.inPieces) {
        return kIOReturnBadArgument;
    }
    const uint8_t *value = message.find(',sbf', '=sbf', 1);
    const uint32_t length = value ? message.length(value) : 0;
    IOReturn result = length && length <= kLongestSample - session.gatheredBytes ? kIOReturnSuccess : kIOReturnBadArgument;
    if (result == kIOReturnSuccess && session.gatheredBytes + length > session.gatheredRoom) {
        const uint32_t room = (session.gatheredBytes + length + kPieceRoom - 1) / kPieceRoom * kPieceRoom;
        // All programs' pieces together have a bound, which is asked before any memory is
        const bool may = owner->held() < 128u << 20 && owner->takes(room);
        uint8_t *more = may ? static_cast<uint8_t *>(IOMallocData(room)) : nullptr;
        if (may && !more) owner->gave(room);
        if (more) {
            if (session.gathered) {
                memcpy(more, session.gathered, session.gatheredBytes);
                IOFreeData(session.gathered, session.gatheredRoom);
                owner->gave(session.gatheredRoom);
            }
            session.gathered = more;
            session.gatheredRoom = room;
        } else {
            result = kIOReturnNoMemory;
        }
    }
    if (result == kIOReturnSuccess) {
        memcpy(session.gathered + session.gatheredBytes, value, length);
        session.gatheredBytes += length;
    } else {
        session.inPieces = false;
        session.gatheredBytes = 0;
        session.lost |= kLostUnknown;
    }
    return result;
}

/// A frame that cannot be taken is refused by failing the call: VideoToolbox then gives it to the program with that error, and nothing stays open. After a
/// reply with an error it would still wait for a picture.
IOReturn AppleVideoToolboxParavirtualizationUserClient::addFrame(Guest &guest, const MessageIn &message, Brought &brought, uint64_t now)
{
    Session &session = *guest.session;
    const uint64_t request = message.identifier();
    uint64_t number = session.pieceNumber;
    uint32_t options = session.pieceFlags;
    uint8_t *bytes = nullptr;
    uint32_t size = 0;
    size_t at = 0, length = 0, base = 0;
    if (message.number64(',frm', number)) {         // a whole frame, perhaps from another thread, amid the pieces of one
        options = 0;
        message.number(',dfl', '=u32', options);
        const uint8_t *value = message.find(',sbf', '=sbf', 16);
        const uint32_t sample = value ? message.length(value) : 0;
        if (!sample || !BroadcomBCM2712HEVC::Atoms::sample(value, sample, at, length)) {
            session.lost |= kLostUnknown;
            return kIOReturnBadArgument;
        }
        base = size_t(value - message.bytes);
        bytes = brought.copy;
        size = brought.size;
        brought.copy = nullptr;
    } else if (!session.inPieces) {
        return kIOReturnBadArgument;
    } else {                                        // the last piece
        const IOReturn result = gather(session, message, false);
        if (result != kIOReturnSuccess) return result;
        session.inPieces = false;
        if (!BroadcomBCM2712HEVC::Atoms::sample(session.gathered, session.gatheredBytes, at, length)) {
            session.lost |= kLostUnknown;
            return kIOReturnBadArgument;
        }
        bytes = session.gathered;
        size = session.gatheredRoom;
        owner->gave(size);                          // from here on it counts among the frames that wait
        session.gathered = nullptr;
        session.gatheredBytes = session.gatheredRoom = 0;
    }
    const BroadcomBCM2712HEVC::Atoms::Entry entry = BroadcomBCM2712HEVC::Atoms::entry(bytes + base, size - base);
    session.entered |= entry.reset;
    const uint32_t entered = session.entered ? kWireEntered : BroadcomBCM2712HEVC::Atoms::before(entry.decode, session.last) ? kWireWentBack : 0;
    // If this one is not taken, the next one has to say what was in it: what lies behind it may be made from it
    const uint32_t before = session.lost;
    const uint32_t units = length <= UINT32_MAX ? lostUnits(bytes + base + at, uint32_t(length), session.lengthSize) : uint32_t(kLostUnknown);
    session.lost |= units;
    if (units & kLostKey) session.entered = false;  // a jump to a key picture that is lost: that says all, and more (runFrame())
    // From here on the bytes are the driver's, whatever it says; if they were the message's, that is not looked at again
    Frame *frame = findFrame(&session, 0, Frame::kFree);
    const bool can = session.started && !session.ended && session.stream && frame && length && length <= kWireMostData;
    const uint64_t ours = nextIdentifier++;
    if (!can) {
        IOFreeData(bytes, size);
        return !session.started || session.ended ? kIOReturnNotReady : frame ? kIOReturnBadArgument : kIOReturnNoResources;
    }
    if (!owner->decode(this, guest.uuid, ours, session.stream, bytes, size, uint32_t(base + at), uint32_t(length), entered, before)) return kIOReturnNoResources;
    session.entered = false;
    session.lost = 0;
    if (entry.decode.scale) session.last = entry.decode;
    *frame = { Frame::kWaiting, (options & 1) != 0, false, false, false, (options & 2) != 0, number, request, ours, now, now, {}, nullptr };
    remindAt(now + kReplyAtLast);
    return kIOReturnSuccess;
}

AppleVideoToolboxParavirtualizationUserClient::Frame *AppleVideoToolboxParavirtualizationUserClient::findFrame(Session *session, uint64_t ours, Frame::State state)
{
    if (session)
        for (Frame &frame : session->frames)
            if (frame.state == state && (state == Frame::kFree || frame.ours == ours)) return &frame;
    return nullptr;
}

/// For the thread: a frame that it works on, by its name there. Nothing if the client, the UUID, the session or the frame has gone meanwhile
AppleVideoToolboxParavirtualizationUserClient::Frame *AppleVideoToolboxParavirtualizationUserClient::frameOf(const uint8_t *uuid, uint64_t ours, Guest *&guest) const
{
    guest = closed ? nullptr : find(uuid);
    Session *session = guest ? guest->session : nullptr;
    if (session)
        for (Frame &frame : session->frames)
            if ((frame.state == Frame::kWaiting || frame.state == Frame::kWantsSurface) && frame.ours == ours) return &frame;
    return nullptr;
}

/// The answer to one of our messages about a frame.
void AppleVideoToolboxParavirtualizationUserClient::handleAnswer(Guest &guest, const MessageIn &message, Brought &brought)
{
    const uint64_t ours = message.identifier(), now = milliseconds();
    if (message.type() == 'Demt') {
        if (Frame *frame = findFrame(guest.session, ours, Frame::kEmitted)) finish(guest, *frame, now);
        return;
    }
    Frame *frame = message.type() == 'Dbuf' ? findFrame(guest.session, ours, Frame::kWantsSurface) : nullptr;
    if (!frame || frame->hasSurface) return;
    uint32_t error = 0;
    message.number(',err', '=s32', error);
    const uint8_t *picture = message.find(',uui', '=uui', 16);
    if (error || !picture || !brought.surface) {
        fail(guest, *frame, now);
        return;
    }
    memcpy(frame->picture, picture, sizeof(frame->picture));
    frame->surface = brought.surface;
    brought.surface = nullptr;
    frame->hasSurface = true;
    replyToFrame(guest, *frame, now);               // the program may send the next one while this one is decoded
    if (frame->decoded) owner->show(guest.session->stream);
}

bool AppleVideoToolboxParavirtualizationUserClient::working(const uint8_t *uuid, uint64_t ours)
{
    Guest *guest;
    IOLockLock(lock);
    const Frame *frame = frameOf(uuid, ours, guest);
    const bool still = frame && frame->state == Frame::kWaiting;
    IOLockUnlock(lock);
    return still;
}

bool AppleVideoToolboxParavirtualizationUserClient::starting(const uint8_t *uuid, uint64_t request)
{
    IOLockLock(lock);
    const Guest *guest = closed ? nullptr : find(uuid);
    const bool still = guest && guest->session && guest->session->starting && guest->session->startRequest == request;
    IOLockUnlock(lock);
    return still;
}

bool AppleVideoToolboxParavirtualizationUserClient::wantsSurface(const uint8_t *uuid, uint64_t ours)
{
    Guest *guest;
    IOLockLock(lock);
    Frame *frame = frameOf(uuid, ours, guest);
    const bool wants = frame && frame->state == Frame::kWaiting && !frame->quiet;
    if (wants) {
        frame->state = Frame::kWantsSurface;
        frame->since = milliseconds();
        put(MessageOut('Dbuf', kToGuestWantsReply, guest->uuid, ours).s64(',frm', frame->number));
    }
    leave();
    return wants;
}

AppleVideoToolboxParavirtualizationUserClient::Surface AppleVideoToolboxParavirtualizationUserClient::take(const uint8_t *uuid, uint64_t ours, IOSurface *&surface,
                                                                                                           uint8_t picture[16])
{
    Guest *guest;
    Surface answer = Surface::gone;
    IOLockLock(lock);
    Frame *frame = frameOf(uuid, ours, guest);
    if (frame && frame->state == Frame::kWantsSurface) {
        if (frame->hasSurface && frame->surface) {
            surface = frame->surface;
            frame->surface = nullptr;
            memcpy(picture, frame->picture, sizeof(frame->picture));
            answer = Surface::there;
        } else if (!frame->hasSurface) {
            frame->decoded = true;
            answer = Surface::notYet;
        }
    }
    IOLockUnlock(lock);
    return answer;
}

void AppleVideoToolboxParavirtualizationUserClient::done(const uint8_t *uuid, uint64_t ours, Result result, const uint8_t *picture)
{
    Guest *guest;
    IOLockLock(lock);
    if (Frame *frame = frameOf(uuid, ours, guest)) emit(*guest, *frame, result, picture, milliseconds());
    leave();
}

/// To an asynchronous frame, when its surface has come or the frame is over. Not before: the program is not to get ahead of the decoder.
void AppleVideoToolboxParavirtualizationUserClient::replyToFrame(Guest &guest, Frame &frame, uint64_t now)
{
    if (!frame.asynchronous || frame.replied) return;
    frame.replied = true;
    if (now - frame.began < kReplyLimit) reply(MessageOut('dfrm', kReplyOfHost, guest.uuid, frame.request).s32(',err', 0).u32(',inf', 0));
    else tooLate();
}

/// At least every half a second as long as frames are open or a film's start has no answer. The program takes its pictures and our messages in one thread, one after the other. If it is slow
/// with some pictures, the frame that comes after them is asked for its surface behind them, and gets it when nobody waits for its reply any more: VideoToolbox
/// gives such a frame an error. So it has its reply in time without. But then VideoToolbox waits for the frame's end, however long it takes: so frames are also
/// given up here, and not only when somebody calls.
void AppleVideoToolboxParavirtualizationUserClient::remind()
{
    IOLockLock(lock);
    const uint64_t now = milliseconds();
    uint64_t next = now + kReplyAtLast;
    bool open = false;
    reminding = false;
    giveUp(now);
    for (Guest *guest = guests; guest; guest = guest->next) {
        if (!guest->session) continue;
        if (guest->session->starting) {
            const uint64_t due = guest->session->startSince + kStartAtLast;
            if (now >= due) {                       // what the thread says later finds nobody waiting (started()), and its film ends
                guest->session->starting = false;
                driver->count(kStartsGivenUp);
                reply(MessageOut('dsta', kReplyOfHost, guest->uuid, guest->session->startRequest).s32(',err', kDecoderNotAvailable));
            } else {
                open = true;
                if (due < next) next = due;
            }
        }
        for (Frame &frame : guest->session->frames) {
            if (frame.state == Frame::kFree) continue;
            open = true;
            if (!frame.asynchronous || frame.replied) continue;
            const uint64_t due = frame.began + kReplyAtLast;
            if (now >= due) {
                driver->count(kHastened);
                replyToFrame(*guest, frame, now);
            } else if (due < next) {
                next = due;
            }
        }
    }
    if (open) remindAt(next);
    leave();
    release();
}

/// `when` in ms, or before
void AppleVideoToolboxParavirtualizationUserClient::remindAt(uint64_t when)
{
    if (reminding) return;
    uint64_t deadline;
    nanoseconds_to_absolutetime(when * 1000000, &deadline);
    reminding = true;
    retain();
    thread_call_enter_delayed(reminder, deadline);
}

void AppleVideoToolboxParavirtualizationUserClient::tooLate()
{
    driver->count(kTooLate);
    trouble = "a reply was too late to send";
}

/// Every frame that was taken needs exactly one of these, whatever became of it: with the picture, without one and without an error (the film has a frame
/// there that is not to be shown), or with an error.
void AppleVideoToolboxParavirtualizationUserClient::emit(Guest &guest, Frame &frame, Result result, const uint8_t *picture, uint64_t now)
{
    toss(frame.surface);
    frame.surface = nullptr;
    frame.state = Frame::kEmitted;
    frame.ours = nextIdentifier++;
    frame.since = now;
    replyToFrame(guest, frame, now);
    MessageOut message('Demt', kToGuestWantsReply, guest.uuid, frame.ours);
    message.s64(',frm', frame.number).s32(',err', result == Result::failed ? kDecoderMalfunction : result == Result::damaged ? kDecoderBadData : 0).u32(',inf', (frame.asynchronous ? 1 : 0) | (result == Result::none ? 2 : 0));
    if (result == Result::picture && picture) message.uuid(',uui', picture);
    put(message);
}

/// A frame that is not over yet ends with an error; and if its picture waited for a surface, its film can go on
void AppleVideoToolboxParavirtualizationUserClient::fail(Guest &guest, Frame &frame, uint64_t now)
{
    const bool waited = frame.state == Frame::kWantsSurface && frame.decoded;
    const uint64_t ours = frame.ours;
    emit(guest, frame, Result::failed, nullptr, now);
    if (waited && guest.session->stream) owner->resume(guest.session->stream, ours);
}

/// The program has the picture: now a call that waits for it may return.
void AppleVideoToolboxParavirtualizationUserClient::finish(Guest &guest, Frame &frame, uint64_t now)
{
    Session &session = *guest.session;
    frame.state = Frame::kFree;
    if (!frame.asynchronous) {
        if (now - frame.began < kFrameReplyLimit) reply(MessageOut('dfrm', kReplyOfHost, guest.uuid, frame.request).s32(',err', 0).u32(',inf', 0));
        else tooLate();
    }
    if (!session.invalidating) return;
    for (const Frame &other : session.frames) if (other.state != Frame::kFree) return;
    session.invalidating = false;
    if (now - session.invalidateSince < kReplyLimit) reply(MessageOut('dinv', kReplyOfHost, guest.uuid, session.invalidate).s32(',err', 0));
    else tooLate();
}

/// VideoToolbox does not answer every message of ours. A frame that waits for the decoder has asked for nothing yet: its turn comes, as the list before it is
/// bounded and each frame in it takes a bounded time. One whose surface has come waits for the decoder too.
void AppleVideoToolboxParavirtualizationUserClient::giveUp(uint64_t now)
{
    for (Guest *guest = guests; guest; guest = guest->next) {
        if (!guest->session) continue;
        for (Frame &frame : guest->session->frames) {
            if (now - frame.since < kAnswerLimit) continue;
            if (frame.state == Frame::kWantsSurface && !frame.hasSurface) fail(*guest, frame, now);
            else if (frame.state == Frame::kEmitted) finish(*guest, frame, now);
            else continue;
            driver->count(kGivenUp);
            trouble = "no answer about a frame for 5 s";
        }
    }
}
