// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

#include "Kernel.hpp"

namespace standin {
std::atomic<uint64_t> micros { 1000000 };
std::atomic<int> objects, allocations, threads, failAt, waitsForMemory, callsWait;
std::atomic<bool> failThread, noMemory;
std::function<void()> atMalloc;
thread_local bool atInterrupt;
std::mutex logLock;
std::vector<std::string> lines, violations;

static std::string print(const char *format, va_list list)
{
    char text[400];
    vsnprintf(text, sizeof(text), format, list);
    return text;
}
void violation(const char *format, ...)
{
    va_list list;
    va_start(list, format);
    const std::string text = print(format, list);
    va_end(list);
    std::lock_guard hold(logLock);
    violations.push_back(text);
}
void mayBlock(const char *what) { if (atInterrupt) { violation("%s at the interrupt", what); } }
thread_local bool onDisksThread = false;                    // the one that kernel_thread_start() has made
bool allocationFails()
{
    mayBlock("an allocation");
    if (onDisksThread) { violation("the slot's own thread asks for memory that may have to be written to this disk first"); }
    waitsForMemory++;
    int n = failAt;
    while (n > 0 && !failAt.compare_exchange_weak(n, n - 1)) {}
    return n == 1;
}
void *allocate(size_t size)
{
    if (allocationFails()) { return nullptr; }
    allocations++;
    return calloc(1, size);
}
void release(void *memory, size_t) { allocations--; ::free(memory); }

struct Waiter { const void *event = nullptr; uint64_t deadline = 0; bool woken = false, late = false; std::condition_variable condition; };
static std::mutex waiting;
static std::condition_variable quiet;
static std::set<Waiter *> waiters;
static int running = 1;                                     // the thread that main() runs on
static thread_local Waiter mine;

void begin(int more) { std::lock_guard hold(waiting); running += more; }
static void less() { if (--running == 0) { quiet.notify_all(); } if (running < 0) { fprintf(stderr, "the stand-in has lost count of its threads\n"); abort(); } }
void idle() { std::lock_guard hold(waiting); less(); }
bool allWait(uint64_t &next)
{
    std::unique_lock hold(waiting);
    if (running) { quiet.wait_for(hold, std::chrono::microseconds(50)); }
    next = ~0ull;
    for (Waiter *waiter : waiters) { if (waiter->deadline && !waiter->woken) { next = std::min(next, waiter->deadline / 1000 + (waiter->deadline % 1000 != 0)); } }
    return running == 0;
}
static void end(Waiter *waiter, bool late) { waiter->woken = true; waiter->late = late; running++; waiter->condition.notify_all(); }
void wakeLate()
{
    std::lock_guard hold(waiting);
    for (Waiter *waiter : waiters) { if (waiter->deadline && !waiter->woken && waiter->deadline <= now()) { end(waiter, true); } }
}

/// The two halves of a wait, as assert_wait() and thread_block() have them: who is woken between them does not stop at all.
static void expect(const void *event, uint64_t deadline)
{
    std::lock_guard hold(waiting);
    if (mine.event) { violation("a thread waits for two things"); }
    mine.event = event; mine.deadline = deadline; mine.woken = mine.late = false;
    waiters.insert(&mine);
}
static wait_result_t block()
{
    std::unique_lock hold(waiting);
    if (!mine.event) { violation("a thread blocks and waits for nothing"); return 0; }
    less();
    while (!mine.woken) { mine.condition.wait(hold); }
    waiters.erase(&mine);
    mine.event = nullptr;
    return mine.late ? THREAD_TIMED_OUT : 0;
}
void wake(const void *event)
{
    std::lock_guard hold(waiting);
    for (Waiter *waiter : waiters) { if (waiter->event == event && !waiter->woken) { end(waiter, false); } }
}
bool waitFor(const void *event, uint64_t microseconds, const std::function<bool()> &done)
{
    const uint64_t deadline = now() + microseconds * 1000;
    for (;;) {
        expect(event, deadline);
        const bool is = done(), late = now() >= deadline;
        if (is || late) { wake(event); }
        block();
        if (is || late) { return is; }
    }
}
} // namespace standin

using namespace standin;
uint64_t standin_copy(uint64_t at, void *bytes, uint64_t count, bool write);        // the board's: the callers' memory is the model's

std::atomic<int> standin_modes { -1 };

std::function<void(const std::string &)> standin_logged;
void IOLog(const char *format, ...)
{
    va_list list;
    va_start(list, format);
    const std::string text = print(format, list);
    va_end(list);
    if (standin_logged) { standin_logged(text); }
    std::lock_guard hold(logLock);
    lines.push_back(text);
}
void clock_interval_to_deadline(uint32_t interval, uint32_t scale, uint64_t *deadline) { *deadline = now() + uint64_t(interval) * scale; }

void IOSleep(unsigned milliseconds)
{
    mayBlock("IOSleep()");
    static thread_local char nothing;
    expect(&nothing, now() + milliseconds * 1000000ull);
    block();
}
static int theTag;
OSMallocTag OSMalloc_Tagalloc(const char *, int) { if (allocationFails()) { return nullptr; } allocations++; return &theTag; }
void OSMalloc_Tagfree(OSMallocTag) { allocations--; }
void *OSMalloc_noblock(uint32_t size, OSMallocTag tag)
{
    if (!tag) { violation("memory without a tag"); }
    if (atMalloc) { atMalloc(); }
    if (noMemory) { return nullptr; }
    allocations++;
    return malloc(size);
}
void OSFree(void *memory, uint32_t, OSMallocTag) { allocations--; ::free(memory); }

struct State { bool pending = false; };
struct Call { void (*function)(void *, void *); void *parameter; std::shared_ptr<State> state = std::make_shared<State>(); };      // one that is freed while it runs ends by itself, as in xnu
static std::mutex calling;
thread_call_t thread_call_allocate(void (*function)(void *, void *), void *parameter) { if (allocationFails()) { return nullptr; } allocations++; return new Call { function, parameter }; }
void thread_call_free(thread_call_t call) { { std::lock_guard hold(calling); if (call->state->pending) { violation("a thread call is freed that waits"); } } allocations--; delete call; }
bool thread_call_enter(thread_call_t call)
{
    { std::lock_guard hold(calling); if (std::exchange(call->state->pending, true)) { return true; } }
    begin();
    threads++;
    std::thread([function = call->function, parameter = call->parameter, state = call->state] {
        std::this_thread::sleep_for(std::chrono::microseconds(100 + callsWait * 1000));
        bool runs;
        { std::lock_guard hold(calling); runs = std::exchange(state->pending, false); }
        if (runs) { function(parameter, nullptr); }
        threads--;
        idle();
    }).detach();
    return false;
}
bool thread_call_cancel(thread_call_t call) { std::lock_guard hold(calling); return std::exchange(call->state->pending, false); }

thread_t current_thread() { static thread_local char me; return &me; }

wait_result_t assert_wait_deadline(event_t event, int, uint64_t deadline) { expect(event, deadline); return -1; }
wait_result_t thread_block(thread_continue_t) { mayBlock("thread_block"); return block(); }
void thread_wakeup(event_t event) { wake(event); }
kern_return_t kernel_thread_start(thread_continue_t start, void *parameter, thread_t *thread)
{
    if (failThread) { return KERN_RESOURCE_SHORTAGE; }
    threads++;
    begin();
    std::thread([=] { onDisksThread = true; start(parameter, 0); threads--; idle(); }).detach();
    *thread = nullptr;
    return KERN_SUCCESS;
}

IOLock *IOLockAlloc() { if (allocationFails()) { return nullptr; } allocations++; return new IOLock; }
void IOLockFree(IOLock *lock) { allocations--; delete lock; }
void IOLockLock(IOLock *lock)
{
    mayBlock("a lock");
    if (lock->owner == std::this_thread::get_id()) { violation("a lock is taken twice"); abort(); }
    lock->mutex.lock();
    lock->owner = std::this_thread::get_id();
}
void IOLockUnlock(IOLock *lock)
{
    if (lock->owner != std::this_thread::get_id()) { violation("a lock is given back by somebody else"); }
    lock->owner = std::thread::id();
    lock->mutex.unlock();
}
int IOLockSleep(IOLock *lock, void *event, uint32_t)
{
    expect(event, 0);
    IOLockUnlock(lock);
    const int result = block();
    IOLockLock(lock);
    return result;
}
int IOLockSleepDeadline(IOLock *lock, void *event, uint64_t deadline, uint32_t)
{
    expect(event, deadline);
    IOLockUnlock(lock);
    const int result = block();
    IOLockLock(lock);
    return result;
}
void IOLockWakeup(IOLock *, void *event, bool) { wake(event); }

OSString *OSString::withCString(const char *text)
{
    if (allocationFails()) { return nullptr; }
    OSString *string = new OSString;
    string->value = text;
    return string;
}
OSArray *OSArray::withCapacity(unsigned) { return allocationFails() ? nullptr : new OSArray; }
bool OSArray::setObject(OSObject *value)
{
    if (allocationFails()) { return false; }
    value->retain();
    values.push_back(value);
    return true;
}
void OSArray::free() { for (OSObject *value : values) { value->release(); } OSObject::free(); }

OSDictionary *OSDictionary::withCapacity(unsigned) { return allocationFails() ? nullptr : new OSDictionary; }
bool OSDictionary::setObject(const char *key, OSObject *value)
{
    if (allocationFails()) { return false; }
    value->retain();
    if (OSObject *old = values[key]) { old->release(); }
    values[key] = value;
    return true;
}
std::string OSDictionary::text(const char *key) const
{
    const auto found = values.find(key);
    const OSString *string = found == values.end() ? nullptr : dynamic_cast<OSString *>(found->second);
    return string ? string->value : "(none)";
}
void OSDictionary::free() { for (auto &[key, value] : values) { value->release(); } OSObject::free(); }

IOReturn IOMemoryDescriptor::prepare()
{
    mayBlock("prepare()");
    prepares++;
    if (whilePreparing) { const IOReturn result = whilePreparing(); if (result != kIOReturnSuccess) { return result; } }
    prepared++;
    return kIOReturnSuccess;
}
void IOMemoryDescriptor::complete() { if (--prepared < 0) { violation("memory is completed that was not prepared"); } }

uint64_t IOMemoryDescriptor::readBytes(uint64_t offset, void *bytes, uint64_t count)
{
    if (prepared <= 0) { violation("memory is read that is not prepared"); }
    return offset + count > length ? 0 : standin_copy(at + offset, bytes, count, false);
}
uint64_t IOMemoryDescriptor::writeBytes(uint64_t offset, const void *bytes, uint64_t count)
{
    if (prepared <= 0) { violation("memory is written that is not prepared"); }
    return offset + count > length ? 0 : standin_copy(at + offset, const_cast<void *>(bytes), count, true);
}

bool IOService::setProperty(const char *key, const char *value)
{
    OSString *string = OSString::withCString(value);
    const bool good = string && setProperty(key, string);
    OSSafeReleaseNULL(string);
    return good;
}
bool IOService::setProperty(const char *key, bool value) { return setProperty(key, value ? "true" : "false"); }
void IOService::removeProperty(const char *key)
{
    std::lock_guard hold(propertyLock);
    const auto found = properties.find(key);
    if (found != properties.end()) { found->second->release(); properties.erase(found); }
}
OSObject *IOService::getProperty(const char *key)
{
    std::lock_guard hold(propertyLock);
    const auto found = properties.find(key);
    return found == properties.end() ? nullptr : found->second;
}
std::string IOService::word(const char *key) { const OSString *string = dynamic_cast<OSString *>(getProperty(key)); return string ? string->value : "(none)"; }
void IOService::messageClients(uint32_t type, void *argument, size_t) { mayBlock("messageClients()"); for (IOService *client : clients) { client->message(type, this, argument); } }

bool IOService::setProperty(const char *key, OSObject *value)
{
    if (allocationFails()) { return false; }
    std::lock_guard hold(propertyLock);
    value->retain();
    if (OSObject *old = properties[key]) { old->release(); }
    properties[key] = value;
    return true;
}
bool IOService::setProperty(const char *key, unsigned long long value, unsigned)
{
    if (allocationFails()) { return false; }
    std::lock_guard hold(propertyLock);
    OSNumber *number = new OSNumber;
    number->value = value;
    if (OSObject *old = properties[key]) { old->release(); }
    properties[key] = number;
    return true;
}
std::string IOService::text(const char *dictionary, const char *key) const
{
    const auto found = properties.find(dictionary);
    return found == properties.end() ? "(no dictionary)" : dynamic_cast<OSDictionary *>(found->second)->text(key);
}
uint64_t IOService::number(const char *key) const
{
    const auto found = properties.find(key);
    return found == properties.end() ? 0 : dynamic_cast<OSNumber *>(found->second)->value;
}
bool IOService::attach(IOService *provider)
{
    if (standin::onDisksThread) { violation("the slot's own thread changes the registry"); }
    if (provider->terminated) { return false; }
    retain();
    attachedTo = provider;
    std::lock_guard hold(provider->belowLock);
    provider->below.push_back(this);
    return true;
}
void IOService::detach(IOService *provider)
{
    {
        std::lock_guard hold(provider->belowLock);
        const auto found = std::find(provider->below.begin(), provider->below.end(), this);
        if (found == provider->below.end()) { violation("an object is detached that is not attached"); return; }
        provider->below.erase(found);
    }
    release();
}
bool IOService::terminate(IOOptionBits, bool byIOKit)
{
    if (byIOKit) { goesWithAbove = true; }
    if (standin::onDisksThread) { violation("the slot's own thread terminates an object"); }
    mayBlock("terminate()");
    int none = 0;
    if (!terminated.compare_exchange_strong(none, 1)) {
        if (!goesWithAbove) { violation("an object is terminated twice"); }
        return false;
    }
    IOService *provider = attachedTo;
    stop(provider);
    detach(provider);
    return true;
}
void IOService::free() { for (auto &[key, value] : properties) { value->release(); } OSObject::free(); }

IOReturn IOService::registerInterrupt(int source, OSObject *target, IOInterruptAction action, void *)
{
    std::lock_guard hold(_interrupt);
    if (refuseRegister || source != 0) { return kIOReturnNoInterrupt; }
    if (_action) { violation("an interrupt is registered twice"); }
    _target = target; _action = action; _enabled = false;
    return kIOReturnSuccess;
}
IOReturn IOService::unregisterInterrupt(int source)
{
    disableInterrupt(source);
    std::lock_guard hold(_interrupt);
    if (!_action) { violation("an interrupt is unregistered that is not registered"); }
    _action = nullptr; _target = nullptr;
    return kIOReturnSuccess;
}
IOReturn IOService::enableInterrupt(int)
{
    std::lock_guard hold(_interrupt);
    if (refuseEnable) { return kIOReturnNoInterrupt; }
    if (!_action) { violation("an interrupt is enabled that nobody handles"); }
    _enabled = true;
    return kIOReturnSuccess;
}
IOReturn IOService::disableInterrupt(int)
{
    { std::lock_guard hold(_interrupt); _enabled = false; _storm = 0; }
    if (!atInterrupt) { while (_active) { std::this_thread::yield(); } }    // as IOInterruptController
    return kIOReturnSuccess;
}
void IOService::line(bool high)
{
    if (!high) { std::lock_guard hold(_interrupt); _storm = 0; return; }
    OSObject *target;
    IOInterruptAction action;
    {
        std::lock_guard hold(_interrupt);
        if (!_action || !_enabled) { return; }
        target = _target; action = _action;
        _active = true;
    }
    interrupts++;
    bool again;
    { std::lock_guard hold(_interrupt); again = ++_storm == 100; }
    if (again) { violation("the interrupt comes again and again, since nobody masks it"); }
    atInterrupt = true;
    action(target, nullptr, this, 0);
    atInterrupt = false;
    _active = false;
}
