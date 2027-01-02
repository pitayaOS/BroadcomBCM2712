// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// A small stand-in for the parts of the kernel and of IOKit that the class uses, with real threads. It is strict: what the kernel would answer with a panic or a
// hang is a violation. Its time is pretended: it stands still while a thread has something to do, but for what each look at a register takes, and jumps to the next thing that
// will happen when all of them wait. So a test of a minute takes some milliseconds, and nothing depends on how fast this Mac is.

#ifndef Kernel_hpp
#define Kernel_hpp

#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <mach/kern_return.h>
#include <IOKit/IOReturn.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOMessage.h>

namespace standin {
void violation(const char *format, ...) __attribute__((format(printf, 1, 2)));
extern std::atomic<uint64_t> micros;                        ///< The time
inline uint64_t now() { return micros * 1000; }             ///< in nanoseconds
void begin(int more = 1);                                   ///< So many more threads have something to do
void idle();                                                ///< One less
bool allWait(uint64_t &next);                               ///< Whether nobody has anything to do, and when the next wait ends; ~0: never
void wakeLate();                                            ///< Ends the waits whose time has come
/// Waits until `done`, which somebody makes true before they wake `event`, or for so long; false: too long
bool waitFor(const void *event, uint64_t microseconds, const std::function<bool()> &done);
void wake(const void *event);
/// Lets so much time pass for everybody
inline void nap(uint64_t microseconds) { static thread_local char nothing; waitFor(&nothing, microseconds, [] { return false; }); }
/// While it lives, this thread waits for something that the stand-in does not know, like the end of another thread.
struct Idle { Idle() { idle(); } ~Idle() { begin(); } };
/// A thread of a test's
struct Thread {
    std::thread thread;
    template <class F> explicit Thread(F f) { begin(); thread = std::thread([f] { f(); idle(); }); }
    Thread(Thread &&) = default;
    void join() { Idle wait; thread.join(); }
};
extern std::atomic<int> objects, allocations, threads;      ///< that there are
extern std::function<void()> atMalloc;                      ///< Called by OSMalloc_noblock() before it looks for memory
extern std::atomic<bool> noMemory;                          ///< for those who do not wait for it
extern std::atomic<int> waitsForMemory;                     ///< Times that somebody asked for memory in a way that may wait, since a test set it to 0
extern std::atomic<int> failAt;                             ///< The how-many-th allocation from now on fails; 0: none
extern std::atomic<bool> failThread;
extern std::atomic<int> callsWait;                          ///< So long, in our milliseconds, a thread call waits before it begins
extern thread_local bool atInterrupt;
bool allocationFails();
void *allocate(size_t size);
void release(void *memory, size_t size);
extern std::mutex logLock;
extern std::vector<std::string> lines, violations;
void mayBlock(const char *what);
}

// MARK: Memory, log and clock

extern std::function<void(const std::string &)> standin_logged;     ///< Called with each line
void IOLog(const char *format, ...) __attribute__((format(printf, 1, 2)));
#define IONewZero(type, count) (static_cast<type *>(standin::allocate(sizeof(type) * (count))))
#define IODelete(pointer, type, count) standin::release(pointer, sizeof(type) * (count))
void clock_interval_to_deadline(uint32_t interval, uint32_t scale, uint64_t *deadline);
#define mach_absolute_time standin::now
inline void clock_get_uptime(uint64_t *time) { *time = standin::now(); }
inline void absolutetime_to_nanoseconds(uint64_t time, uint64_t *nanoseconds) { *nanoseconds = time; }
void IODelay(unsigned microseconds);
void IOSleep(unsigned milliseconds);

using OSMallocTag = int *;
#define OSMT_DEFAULT 0
OSMallocTag OSMalloc_Tagalloc(const char *name, int flags);
void OSMalloc_Tagfree(OSMallocTag tag);
void *OSMalloc_noblock(uint32_t size, OSMallocTag tag);
void OSFree(void *memory, uint32_t size, OSMallocTag tag);

extern std::atomic<int> standin_modes;                      ///< The boot argument "sd-modes"; -1: there is none
inline bool PE_parse_boot_argn(const char *name, void *value, int size)
{
    if (standin_modes < 0 || strcmp(name, "sd-modes") || size != 4) { return false; }
    const uint32_t modes = uint32_t(int(standin_modes));
    memcpy(value, &modes, 4);
    return true;
}

// MARK: Threads and waiting

using event_t = void *;
using wait_result_t = int;
using thread_continue_t = void (*)(void *, wait_result_t);
using standin_thread_t = const void *;
#define thread_t standin_thread_t
enum { THREAD_UNINT = 0 };
#undef THREAD_TIMED_OUT
#define THREAD_TIMED_OUT 1
#undef THREAD_CONTINUE_NULL
#define THREAD_CONTINUE_NULL nullptr
#define assert_wait_deadline standin_assert_wait_deadline
#define thread_block standin_thread_block
#define thread_wakeup standin_thread_wakeup
#define kernel_thread_start standin_kernel_thread_start
#define thread_terminate standin_thread_terminate
#define thread_deallocate standin_thread_deallocate
#define current_thread standin_current_thread
wait_result_t assert_wait_deadline(event_t event, int, uint64_t deadline);
wait_result_t thread_block(thread_continue_t);
void thread_wakeup(event_t event);
kern_return_t kernel_thread_start(thread_continue_t start, void *parameter, thread_t *thread);
thread_t current_thread();
inline void thread_terminate(thread_t) {}                   // the function returns right after it
inline void thread_deallocate(thread_t) {}

using thread_call_param_t = void *;
using standin_call_t = struct Call *;
#define thread_call_t standin_call_t
#define thread_call_allocate standin_thread_call_allocate
#define thread_call_free standin_thread_call_free
#define thread_call_enter standin_thread_call_enter
#define thread_call_cancel standin_thread_call_cancel
thread_call_t thread_call_allocate(void (*function)(thread_call_param_t, thread_call_param_t), thread_call_param_t parameter);
void thread_call_free(thread_call_t call);
bool thread_call_enter(thread_call_t call);
bool thread_call_cancel(thread_call_t call);

struct IOLock { std::mutex mutex; std::atomic<std::thread::id> owner; };
IOLock *IOLockAlloc();
void IOLockFree(IOLock *lock);
void IOLockLock(IOLock *lock);
void IOLockUnlock(IOLock *lock);
int IOLockSleep(IOLock *lock, void *event, uint32_t);
int IOLockSleepDeadline(IOLock *lock, void *event, uint64_t deadline, uint32_t);
void IOLockWakeup(IOLock *lock, void *event, bool oneThread);

// MARK: Objects

class OSObject {
public:
    OSObject() { standin::objects++; }
    void retain() { _count++; }
    void release() { if (--_count == 0) { free(); } }
    int count() const { return _count; }
    virtual void free() { delete this; }
protected:
    virtual ~OSObject() { standin::objects--; }
private:
    std::atomic<int> _count { 1 };
};
#define OSSafeReleaseNULL(object) do { if (object) { (object)->release(); (object) = nullptr; } } while (0)
#define OSDynamicCast(type, object) dynamic_cast<type *>(object)
#define OSDeclareDefaultStructors(name) public: name(); private:
#define OSDefineMetaClassAndStructors(name, parent) name::name() {}
#define OSTypeAlloc(name) (standin::allocationFails() ? nullptr : new name)

struct OSString : OSObject {
    std::string value;
    static OSString *withCString(const char *text);
};
struct OSData : OSObject {
    std::vector<uint8_t> value;
    const void *getBytesNoCopy() const { return value.data(); }
    uint32_t getLength() const { return uint32_t(value.size()); }
};
struct OSNumber : OSObject {
    uint64_t value = 0;
};
struct OSArray : OSObject {
    std::vector<OSObject *> values;
    static OSArray *withCapacity(unsigned);
    bool setObject(OSObject *value);
    unsigned getCount() const { return unsigned(values.size()); }
    void free() override;
};
struct OSDictionary : OSObject {
    std::map<std::string, OSObject *> values;
    static OSDictionary *withCapacity(unsigned);
    bool setObject(const char *key, OSObject *value);
    std::string text(const char *key) const;
    void free() override;
};

enum IODirection { kIODirectionNone = 0, kIODirectionIn = 1, kIODirectionOut = 2, kIODirectionInOut = 3 };
using IOOptionBits = uint32_t;
using IOByteCount = uint64_t;
enum { kIOMemoryMapperNone = 0x800, kIOMemoryPhysicallyContiguous = 0x10, kIOMemoryIncoherentIOFlush = 1 };
using standin_task_t = int;
#define kernel_task standin_task_t(1)

/// Memory of a caller's: a part of SDModel::caller, or lying where a test says
struct IOMemoryDescriptor : OSObject {
    uint64_t at = 0, length = 0;
    IODirection direction = kIODirectionIn;
    std::vector<std::pair<uint64_t, uint64_t>> pieces;      ///< Not empty: this is where it lies, address and length, and not in the model
    std::vector<std::pair<uint64_t, uint64_t>> flushes;     ///< of memory that is not in the model
    std::atomic<int> prepared { 0 }, prepares { 0 };
    std::function<IOReturn()> whilePreparing;
    IOReturn flushing = kIOReturnSuccess;                   ///< What the caches say
    IODirection getDirection() const { return direction; }
    uint64_t getLength() const { return length; }
    virtual IOReturn prepare();
    virtual void complete();
    virtual uint64_t getPhysicalSegment(uint64_t offset, IOByteCount *length, IOOptionBits options);
    virtual IOReturn performOperation(IOOptionBits options, uint64_t offset, uint64_t length);
    uint64_t readBytes(uint64_t offset, void *bytes, uint64_t length);
    uint64_t writeBytes(uint64_t offset, const void *bytes, uint64_t length);
};
struct IOBufferMemoryDescriptor : IOMemoryDescriptor {
    static IOBufferMemoryDescriptor *inTaskWithPhysicalMask(standin_task_t, IOOptionBits options, uint64_t size, uint64_t mask);
    void *getBytesNoCopy();
    uint64_t getPhysicalSegment(uint64_t offset, IOByteCount *length, IOOptionBits options) override;
    IOReturn performOperation(IOOptionBits options, uint64_t offset, uint64_t length) override;
    IOReturn prepare() override;
    void complete() override;
    void free() override;
};
struct IOMemoryMap : OSObject {
    uint64_t physical = 0, size = 0;
    uint8_t *memory = nullptr;                              ///< Not null: it is no register but memory, seen past the caches
    uint64_t getVirtualAddress() const { return memory ? reinterpret_cast<uint64_t>(memory) : physical; }   ///< the tests' registers lie where the machine has them
    void free() override;
};
struct IODeviceMemory : OSObject {
    uint64_t physical = 0, size = 0;
    static IODeviceMemory *withRange(uint64_t address, uint64_t size);
    uint64_t getPhysicalAddress() const { return physical; }
    IOMemoryMap *map(IOOptionBits options);
};
struct IORegistryPlane;
extern const IORegistryPlane *gIODTPlane;
uint32_t OSReadLittleInt32(const volatile void *base, uint64_t offset);
void OSWriteLittleInt32(volatile void *base, uint64_t offset, uint32_t value);
void OSSynchronizeIO();

using IOPMPowerFlags = unsigned long;
struct IOPMPowerState { unsigned long version; IOPMPowerFlags capabilityFlags, outputPowerCharacter, inputPowerRequirement; unsigned long staticPower, stateOrder, powerToAttain, timeToAttain, settleUpTime, timeToLower, settleDownTime, powerDomainBudget; };
enum { kIOPMPowerStateVersion1 = 1, kIOPMPowerOn = 2, kIOPMDeviceUsable = 0x8000, kIOPMPreventSystemSleep = 0x10, kIOPMPreventIdleSleep = 0x40, kIOPMAckImplied = 0 };

class IOService;
using IOInterruptAction = void (*)(OSObject *target, void *refCon, IOService *nub, int source);

/// Also the node of the device tree, the provider: then it has an interrupt, which is a level.
class IOService : public OSObject {
public:
    static IOService *fromPath(const char *path, const IORegistryPlane *plane);
    virtual bool init(OSDictionary * = nullptr) { return true; }
    virtual bool start(IOService *) { started++; return true; }
    virtual void stop(IOService *) { stopped++; }
    /// The objects below this one, as in the registry: each is held for as long as it is there.
    bool attach(IOService *provider);
    void detach(IOService *provider);
    /// What IOKit does with an object whose device is gone: it is stopped and taken out of the registry. Whoever holds it may still call it.
    /// `byIOKit`: since what is above it goes. That may happen while the driver does it as well, and IOKit does it once.
    bool terminate(IOOptionBits = 0, bool byIOKit = false);
    std::vector<IOService *> below;
    IOService *attachedTo = nullptr;
    std::mutex belowLock;
    std::atomic<int> terminated { 0 };
    std::atomic<bool> goesWithAbove { false };
    void registerService() { registered++; }
    virtual void systemWillShutdown(IOOptionBits) { acknowledged++; }
    virtual IOReturn setPowerState(unsigned long, IOService *) { return kIOPMAckImplied; }
    virtual IOReturn message(uint32_t, IOService *, void *) { return kIOReturnSuccess; }
    void PMinit() { if (inPowerPlane) { standin::violation("PMinit() twice"); } inPowerPlane = 1; }
    void joinPMtree(IOService *driver) { if (driver->inPowerPlane != 1) { standin::violation("joinPMtree() before PMinit()"); } driver->inPowerPlane = 2; }
    void registerPowerDriver(IOService *driver, IOPMPowerState *states, unsigned long count) { if (inPowerPlane != 2 || driver != this) { standin::violation("registerPowerDriver() before joinPMtree()"); } givenStates = states; powerStateCount = count; }
    void changePowerStateTo(unsigned long state) { powerState = state; if (!asleep) { setPowerState(state, this); } }
    /// The whole machine sleeps and wakes: what a driver asks for meanwhile it only gets afterwards.
    IOReturn sleepNow() { asleep = true; return setPowerState(0, this); }
    IOReturn wakeUp() { asleep = false; return setPowerState(powerState, this); }
    std::atomic<bool> asleep { false };
    void PMstop() { inPowerPlane = 0; givenStates = nullptr; }
    void messageClients(uint32_t type, void *argument = nullptr, size_t = 0);
    std::vector<IOService *> clients;                       ///< Who hears of its messages
    std::atomic<int> acknowledged { 0 };
    int inPowerPlane = 0;
    IOPMPowerState *givenStates = nullptr;
    unsigned long powerStateCount = 0, powerState = 0;
    IODeviceMemory *getDeviceMemoryWithIndex(unsigned) { return nullptr; }      ///< as below arm-io, where nobody makes it
    IOService *above = nullptr;                             ///< in the device tree
    IOService *getParentEntry(const IORegistryPlane *plane) { if (plane != gIODTPlane) { standin::violation("another plane"); } return above; }
    bool setProperty(const char *key, OSObject *value);
    bool setProperty(const char *key, unsigned long long value, unsigned bits);
    bool setProperty(const char *key, const char *value);
    bool setProperty(const char *key, bool value);
    void removeProperty(const char *key);
    OSObject *getProperty(const char *key);
    std::string word(const char *key);                      ///< Of a string; "(none)"
    std::mutex propertyLock;
    std::string text(const char *dictionary, const char *key) const;
    uint64_t number(const char *key) const;
    void free() override;
    int started = 0, stopped = 0, registered = 0;
    std::map<std::string, OSObject *> properties;

    IOReturn registerInterrupt(int source, OSObject *target, IOInterruptAction action, void * = nullptr);
    IOReturn unregisterInterrupt(int source);
    IOReturn enableInterrupt(int source);
    IOReturn disableInterrupt(int source);
    /// The line is high: calls the handler if it may.
    void line(bool high);
    bool handled() { std::lock_guard hold(_interrupt); return _action != nullptr; }
    bool canInterrupt() { std::lock_guard hold(_interrupt); return _action && _enabled; }
    bool refuseRegister = false, refuseEnable = false;
    std::atomic<unsigned> interrupts { 0 };

private:
    std::mutex _interrupt;
    OSObject *_target = nullptr;
    IOInterruptAction _action = nullptr;
    bool _enabled = false;
    unsigned _storm = 0;
    std::atomic<bool> _active { false };
};

using IORegistryEntry = IOService;                          // but for fromPath(), which is below

// MARK: Storage

using UInt32 = uint32_t;
using UInt64 = unsigned long long;
constexpr uint32_t kIOMessageMediaStateHasChanged = 0xe0010001, kIOMessageMediaParametersHaveChanged = 0xe0010002;
enum { kIOMediaStateOffline = 0, kIOMediaStateOnline = 1 };
struct IOStorageAttributes {};
using IOStorageCompletionAction = void (*)(void *target, void *parameter, IOReturn status, UInt64 actualByteCount);
struct IOStorageCompletion { void *target; IOStorageCompletionAction action; void *parameter; };
struct IOBlockStorageDeviceExtent { UInt64 blockStart, blockCount; };
using IOStorageSynchronizeOptions = uint32_t;
using IOStorageUnmapOptions = uint32_t;

class IOBlockStorageDevice : public IOService {
public:
    virtual IOReturn doEjectMedia() = 0;
    virtual IOReturn doFormatMedia(UInt64) = 0;
    virtual UInt32 doGetFormatCapacities(UInt64 *, UInt32) const = 0;
    virtual IOReturn doSynchronizeCache() = 0;
    virtual char *getVendorString() = 0;
    virtual char *getProductString() = 0;
    virtual char *getRevisionString() = 0;
    virtual char *getAdditionalDeviceInfoString() = 0;
    virtual IOReturn reportBlockSize(UInt64 *) = 0;
    virtual IOReturn reportEjectability(bool *) = 0;
    virtual IOReturn reportMaxValidBlock(UInt64 *) = 0;
    virtual IOReturn reportMediaState(bool *, bool * = nullptr) = 0;
    virtual IOReturn reportRemovability(bool *) = 0;
    virtual IOReturn reportWriteProtection(bool *) = 0;
    virtual IOReturn doAsyncReadWrite(IOMemoryDescriptor *, UInt64, UInt64, IOStorageAttributes *, IOStorageCompletion *) = 0;
    virtual IOReturn doUnmap(IOBlockStorageDeviceExtent *, UInt32, IOStorageUnmapOptions = 0) = 0;
    virtual IOReturn doSynchronize(UInt64, UInt64, IOStorageSynchronizeOptions = 0) = 0;
};

#endif /* Kernel_hpp */
