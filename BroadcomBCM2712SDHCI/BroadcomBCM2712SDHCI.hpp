// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// The SD card in the slot of a Raspberry Pi 5 as a disk of macOS. BroadcomBCM2712SDHCI is the slot: it has the host, the queue of requests, and the one thread that does all of the
// work, by means of SD::Host. BroadcomBCM2712SDCard is one card in it, and what IOStorageFamily talks to. Each card that is put in gets an object of its own, also the same one once
// more. So a request that macOS has sent for one card can never reach the next one, however long it was held up on its way.

#ifndef BroadcomBCM2712SDHCI_hpp
#define BroadcomBCM2712SDHCI_hpp

#include <IOKit/IOLocks.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/OSMalloc.h>

#include "SDDriver.hpp"
#include "SDHost.hpp"

class BroadcomBCM2712SDHCI;

/// One card, from when it was found until it is taken out
class BroadcomBCM2712SDCard : public IOBlockStorageDevice {
    OSDeclareDefaultStructors(BroadcomBCM2712SDCard)

public:
    struct About {
        uint32_t number = 0;                            ///< Each card gets its own, from 1 on. All requests for it have it
        bool started = false;                           ///< The Pi was started from this card. One that it was not started from can be ejected and taken out
        bool readable = false;                          ///< Some blocks were read from it
        uint64_t sectors = 0;
        SD::Range writable;
        char product[8] = {}, revision[8] = {}, serial[31] = {};
    };

    /// false: no memory for its properties
    bool initWith(BroadcomBCM2712SDHCI *slot, const About &about);
    void free() override;
    uint32_t number() const { return _about.number; }
    bool isStartCard() const { return _about.started; }
    /// The card is gone. macOS is told, and the object stays: only for the card that the Pi was started from.
    void tellGone();
    /// It takes no more writes, and macOS is told.
    void tellReadOnly();

    IOReturn doAsyncReadWrite(IOMemoryDescriptor *buffer, UInt64 block, UInt64 nblks, IOStorageAttributes *attributes, IOStorageCompletion *completion) override;

    IOReturn reportBlockSize(UInt64 *blockSize) override;
    IOReturn reportMaxValidBlock(UInt64 *maxBlock) override;
    IOReturn reportMediaState(bool *mediaPresent, bool *changedState = nullptr) override;
    IOReturn reportRemovability(bool *isRemovable) override;
    IOReturn reportEjectability(bool *isEjectable) override;
    IOReturn reportWriteProtection(bool *isWriteProtected) override;
    char *getVendorString() override;
    char *getProductString() override;
    char *getRevisionString() override;
    char *getAdditionalDeviceInfoString() override;
    IOReturn doSynchronize(UInt64 block, UInt64 nblks, IOStorageSynchronizeOptions options = 0) override;
    IOReturn doSynchronizeCache() override;
    IOReturn doUnmap(IOBlockStorageDeviceExtent *extents, UInt32 extentsCount, IOStorageUnmapOptions options = 0) override;
    IOReturn doEjectMedia() override;
    IOReturn doFormatMedia(UInt64 byteCapacity) override;
    UInt32 doGetFormatCapacities(UInt64 *capacities, UInt32 capacitiesMaxCount) const override;

private:
    BroadcomBCM2712SDHCI *_slot = nullptr;              ///< Held for as long as this object lives, which may be long after the card and even the slot are gone
    About _about;
    bool _changed = false, _readOnly = false;           ///< Only with atomic operations: the medium has gone, and nobody has asked since; and what tellReadOnly() has said
};

/// The slot
class BroadcomBCM2712SDHCI : public IOService {
    OSDeclareDefaultStructors(BroadcomBCM2712SDHCI)

public:
    bool init(OSDictionary *properties = nullptr) override;
    void free() override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void systemWillShutdown(IOOptionBits specifier) override;
    IOReturn setPowerState(unsigned long state, IOService *device) override;

    // For the cards, on any thread. `card` is the number of the one that asks; it may be gone.
    bool serves(uint32_t card) const { return __atomic_load_n(&_served, __ATOMIC_ACQUIRE) == card; }
    IOReturn send(uint32_t card, IOMemoryDescriptor *buffer, uint64_t block, uint64_t count, bool write, const IOStorageCompletion *completion);
    IOReturn eject(uint32_t card);

private:
    /// A request of macOS's, from the moment it is taken until its completion
    struct Record : SD::MemoryRequest {
        IOStorageCompletion completion = {};
        Record *next = nullptr;
        uint32_t card = 0;                              ///< whose blocks these are
        bool ours = false;                              ///< one of _records, not allocated for this request
    };
    static constexpr uint32_t kRecords = 256;           ///< So many requests need no memory, and are never held up
    static constexpr uint32_t kReserve = 32;            ///< and these are only for what macOS asks for from inside a completion

    bool setUp(IOService *provider);
    void tearDown(IOService *provider);
    void end();
    void logFound();
    uint32_t allowedModes(IOService *provider);

    Record *take(uint32_t card);
    void giveBack(Record *record);
    /// Whether requests for this card are taken; and if not, why. With the lock held
    IOReturn refusal(uint32_t card) const { return _refusal != kIOReturnSuccess ? _refusal : card != _served || _ejecting ? kIOReturnNoMedia : kIOReturnSuccess; }

    // On the slot's own thread; and in start(), before there is one
    void takeCard(bool started);
    void logCard(bool first);
    bool rest(uint64_t until);
    void lookAtSlot();
    // Only on that thread
    static void threadStart(void *self, wait_result_t);
    void serve();
    IOReturn transfer(Record &record);
    void park(Record *open);
    bool sleepIsDue();
    void leave(uint64_t until);
    void ejectNow();
    void findNext();
    void lost();
    /// `card` will never be served again: arrange() may take its object away. With the lock held. true: that was not known yet
    bool goes(uint32_t card) { return card > _gone && (_gone = card); }
    SD::Status waitForEnd(uint32_t &hostStatus);
    void finish(Record *record, IOReturn result);
    void logChanges(bool idle = false);
    void logGivenUp(bool anew = false);
    void tellLater();
    void logFailure(const Record &record, uint64_t block, uint32_t count, SD::Status result, uint32_t hostStatus);

    // At the interrupt
    static void interruptOccurred(OSObject *self, void *, IOService *provider, int source);

    // On a thread of the kernel's; and in start()
    static void tell(thread_call_param_t self, thread_call_param_t);
    bool arrange(bool shows = true);
    void publish(const SD::GivenUp *list, uint32_t count);

    SD::Host<SD::Hardware> _host;                       ///< Only for start() before there is the thread, then only for the thread
    IOService *_provider = nullptr;
    SD::Cards _cards = SD::Cards::neverWritten;         ///< What the node lets us do with which card

    IOLock *_lock = nullptr;                            ///< Protects what follows, up to _thread
    Record *_records = nullptr, *_unused = nullptr;     ///< All of them, and those that nobody has
    uint32_t _free = 0;                                 ///< How many nobody has
    uint32_t _tickets = 0, _called = 0;                 ///< Those who wait for a record get it in the order in which they came
    Record *_first = nullptr, *_last = nullptr;         ///< The requests that wait
    uint32_t _callers = 0;                              ///< Threads that are in send()
    IOReturn _refusal = kIOReturnSuccess;               ///< Not success: no request is done any more, for whatever card, and why
    uint32_t _served = 0;                               ///< The card whose requests are done. 0: there is none. Written with the lock held, and read without it as well
    BroadcomBCM2712SDCard::About _about;                ///< That card
    bool _takesNone = false;                            ///< It takes no more writes
    uint32_t _gone = 0;                                 ///< Up to this one all cards were taken out or are lost. It is only ever raised, by goes()
    bool _stopping = false;                             ///< The thread has to end
    bool _ending = false, _left = false;                ///< The system ends, or this driver: the card has to be left, and has been
    uint64_t _leaveBy = 0;                              ///< When that has to be over, by SD::Hardware's time. Written before _ending
    bool _ejecting = false;                             ///< macOS has let go of the card: what is waiting is done, and then it is left
    uint32_t _ejected = 0;                              ///< The last card that was ejected,
    bool _ejectedWell = false;                          ///< and whether it was left as after power-on
    bool _sleeping = false, _parked = false;            ///< The machine sleeps, or is about to; and the thread rests for it
    bool _sleepDue = false;                             ///< The thread has not been through the last sleep yet, also if the machine is awake again
    bool _saidLate = false;                             ///< The log has it that this sleep did not wait for all
    bool _missed = false;                               ///< The machine slept before the thread was ready for it
    uint64_t _restBy = 0;                               ///< When it has to be, by SD::Hardware's time
    uint32_t _servedThen = 0;                           ///< _served when the machine went to sleep
    uint32_t _wakes = 0, _sameCard = 0;                 ///< For the registry: wakes with a card that was served before the sleep, and its answers then
    uint64_t _downAt = 0, _slept = 0;                   ///< By SD::Hardware's time: since when the machine sleeps, and for how long it has without the thread having counted it
    bool _threadRuns = false;
    uint32_t _telling = 0;                              ///< Calls of tell() that are under way
    bool _tellsModes = false;                           ///< The next one has to put _list into the registry
    SD::GivenUp _list[SD::Host<SD::Hardware>::kGivenUps];       ///< What SD::Host has of modes that were given up
    uint32_t _listed = 0;
    thread_t _thread = nullptr;                         ///< The slot's own. Only written before there are requests

    IOLock *_order = nullptr;                           ///< For arrange(): one at a time. Never taken with _lock held, nor on the slot's own thread. Protects what follows, up to _toldSame
    BroadcomBCM2712SDCard *_card = nullptr;             ///< The object of the card that macOS sees
    BroadcomBCM2712SDCard *_startCard = nullptr;        ///< That of the card that the Pi was started from, once that one is gone

    uint32_t _toldWakes = 0, _toldSame = 0;             ///< What the registry has of _wakes and _sameCard. Protected by _order as well

    OSMallocTag _tag = nullptr;                         ///< For records beyond kRecords
    thread_call_t _tell = nullptr;
    uint32_t _hurry = 0;                                ///< The thread has to look anew how long it may wait for the piece under way. Only with atomic operations
    uint32_t _interrupted = 0;                          ///< An interrupt came, and its source is masked. Only with atomic operations
    bool _registered = false;                           ///< the interrupt's handler
    bool _power = false;                                ///< PMinit() was called. Only for start() and stop()

    // Only for the thread
    SD::SlotWatch _slot;
    uint32_t _numbers = 0;                              ///< Cards so far
    bool _mayCome = false;                              ///< A card that is put in later is wanted
    uint32_t _tries = 0;                                ///< So often the card that has come may still be looked for
    bool _afterSleep = false;                           ///< since the one before is gone by a sleep: perhaps there is none
    uint32_t _changes = 0;                              ///< Lines about the slot
    bool _wasReset = false;                             ///< The host, since the last look at the slot. That may have looked like a card that is taken out
    bool _heardRead = false;                            ///< The line after the first good read of this card is written
    uint32_t _notes = 0;                                ///< of SD::Host, that log and registry have
    uint32_t _stepsDown = 0;                            ///< of SD::Host, that the log has
    uint32_t _returns = 0;                              ///< the same
    uint32_t _logged = 0, _unlogged = 0;                ///< Failures since _logSince
    uint64_t _logUntil = 0;
};

#endif /* BroadcomBCM2712SDHCI_hpp */
