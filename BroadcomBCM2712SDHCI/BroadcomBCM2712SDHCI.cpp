// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

#include "BroadcomBCM2712SDHCI.hpp"

#include <IOKit/IOKitKeys.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/IOPMpowerState.h>
#include <IOKit/storage/IOBlockStorageDriver.h>
#include <IOKit/storage/IOStorageDeviceCharacteristics.h>
#include <IOKit/storage/IOStorageProtocolCharacteristics.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSString.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>

#define super IOService
OSDefineMetaClassAndStructors(BroadcomBCM2712SDHCI, IOService)
OSDefineMetaClassAndStructors(BroadcomBCM2712SDCard, IOBlockStorageDevice)

#include "Log.hpp"

namespace {

constexpr uint64_t kLargestRequest = 1024 * 1024;       ///< that macOS shall make, so that others do not wait too long behind it
constexpr uint32_t kHostStatus = 0x30;                  ///< The host's register, as in SDHost.hpp
constexpr uint32_t kLoggedAtOnce = 12, kLogSeconds = 10;
constexpr uint32_t kGlance = 250;                       ///< Milliseconds. So often the slot is looked at during a transfer that takes long, and while a card is in it that is done with,
constexpr uint32_t kLook = 1000;                        ///< so often a card is asked whether it is still there while macOS wants nothing of it,
constexpr uint32_t kLookAtEmpty = 1000;                 ///< and an empty slot is looked at,
constexpr uint32_t kLookAtNew = 500;                    ///< and one into which a card has come
constexpr uint32_t kTries = 3;                          ///< So often it is tried to find that one; its contacts may not have settled at the first time
constexpr uint32_t kSlotLines = 100;                    ///< A switch with a loose contact is not to fill the log
constexpr uint32_t kPresent = 0x24;                     ///< The host's register, as in SDHost.hpp
constexpr uint32_t kInserted = 0x40, kRemoved = 0x80;   ///< In kHostStatus: a card has come, or was taken out. Each stays until it is written back
constexpr uint32_t kWriteAtEnd = 2050000;               ///< Microseconds for what is under way when the system ends
constexpr uint32_t kEnd = 3000;                         ///< Milliseconds for all of the end
constexpr uint64_t kEject = 2500000;                    ///< Microseconds for a card that is ejected. It has confirmed all writes before; so this is only for one that is busy by itself
constexpr uint64_t kDown = 4250000;                     ///< Microseconds for what is under way when the machine goes to sleep. What ends it then may take some tenths of a second more
constexpr uint32_t kDownAtMost = 4900;                  ///< Milliseconds that setPowerState() waits for that
constexpr const char *kMark = "BroadcomBCM2712SDHCI started";   ///< On the node, from the first start in this run of macOS on
constexpr const char *kGivenUp = "ModesGivenUp";         ///< In the registry: what the log says of them
constexpr const char *kWakes = "Wakes";                 ///< In the registry: how often the machine woke with a card that was served before the sleep,
constexpr const char *kSameCard = "Same Card After Wake";       ///< and how often the card has answered then
constexpr const char *kInstaller = "AppleNANDStatus";   ///< macOS's installer waits until a service says "Ready" here

/// Off, that is, the machine sleeps; and on. Neither keeps it from going to sleep, whatever is in the slot.
enum : unsigned long { kSleeps, kAwake };
IOPMPowerState powerStates[] = { { kIOPMPowerStateVersion1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { kIOPMPowerStateVersion1, kIOPMPowerOn | kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0 } };

const char *name(SD::Found found)
{
    switch (found) {
    case SD::Found::card: return "a card";
    case SD::Found::hostDoesNotReset: return "the host does not come out of its reset";
    case SD::Found::noDMA: return "the host cannot do the DMA that is needed";
    case SD::Found::noClock: return "the host's clock does not become stable";
    case SD::Found::noCard: return "no card, or one from before SD 2.0";
    case SD::Found::noOperatingConditions: return "the card does not say its operating conditions";
    case SD::Found::notReady: return "the card does not become ready, is locked or has 2 GB or less";
    case SD::Found::stopsAnswering: return "the card stops answering";
    }
    return "?";
}

const char *name(SD::Status status)
{
    switch (status) {
    case SD::Status::ok: return "the card has not confirmed it";    // only for a write that ended well for the host
    case SD::Status::busy: return "busy";
    case SD::Status::noResponse: return "no response";
    case SD::Status::error: return "error";
    case SD::Status::timeout: return "timeout";
    case SD::Status::cardError: return "card error";
    case SD::Status::refused: return "refused";
    }
    return "?";
}

const char *name(SD::Mode mode)
{
    switch (mode) {
    case SD::Mode::defaultSpeed: return "default speed";
    case SD::Mode::highSpeed: return "high speed";
    case SD::Mode::SDR25: return "SDR25";
    case SD::Mode::DDR50: return "DDR50";
    case SD::Mode::SDR50: return "SDR50";
    case SD::Mode::SDR104: return "SDR104";
    }
    return "?";
}

const char *nameOfEnd(SD::Status status) { return status == SD::Status::ok ? "it ended well, but with something else in it" : name(status); }

/// What was seen when a mode was given up. Nothing in it tells one card from another.
void textOf(const SD::GivenUp &it, char *text, size_t size)
{
    char what[200] = "";
    switch (it.step) {
    case SD::Step::voltage: {
        static const char *const parts[] = { "the card does not agree to 1.8 V", "the command for 1.8 V failed", "the card did not hold its lines down for 1.8 V", "the host took 1.8 V back",
            "the lines did not go up again at 1.8 V" };
        snprintf(what, sizeof(what), "%s", parts[it.count < 5 ? it.count : 4]);
        break;
    }
    case SD::Step::start:
        if (it.command) {
            snprintf(what, sizeof(what), "the card works no more at 1.8 V: CMD%u failed: %s", it.command, nameOfEnd(it.result));
        } else {
            snprintf(what, sizeof(what), "the card's start at 1.8 V did not get through, though no command failed");
        }
        break;
    case SD::Step::use: snprintf(what, sizeof(what), "it had worked, and then failed too often"); break;
    case SD::Step::noTime: snprintf(what, sizeof(what), "not tried, since the time was needed for 3.3 V"); break;
    case SD::Step::offered: snprintf(what, sizeof(what), "the card does not have it"); break;
    case SD::Step::before: snprintf(what, sizeof(what), "a read at 25 MHz before it failed: %s", nameOfEnd(it.result)); break;
    case SD::Step::answer: snprintf(what, sizeof(what), it.chosen == 0xff ? "the card's answer to the switch did not come" : "the card did not switch"); break;
    case SD::Step::clock: snprintf(what, sizeof(what), "the host's clock did not become stable"); break;
    case SD::Step::tuning:
        snprintf(what, sizeof(what), "tuning: %u blocks asked for, %u came, %u of them with an error; %s", it.count, it.came, it.damaged, it.came < it.count ? "the last one never came"
            : !(it.control2 & 1u << 22) ? "the host ended it without a moment to read" : it.count < 40 ? "then the lines stayed busy, or the time was over" : "the host never ended it");
        break;
    case SD::Step::commands: snprintf(what, sizeof(what), "command %u in it failed: %s", it.count + 1, nameOfEnd(it.result)); break;
    case SD::Step::pattern: snprintf(what, sizeof(what), "pattern %u read as data failed: %s", it.count + 1, nameOfEnd(it.result)); break;
    case SD::Step::read: snprintf(what, sizeof(what), "the first read in it failed: %s", nameOfEnd(it.result)); break;
    }
    char answers[60] = "", clock[60] = "";
    if (it.has != 0xff) { snprintf(answers, sizeof(answers), it.chosen == 0xff ? "; the card has 0x%02x" : "; the card has 0x%02x, chose %u", it.has, it.chosen); }
    if (it.megahertz) { snprintf(clock, sizeof(clock), "; %u MHz asked for, divider %u", it.megahertz, (it.clock >> 8 & 0xff) | (it.clock >> 6 & 3) << 8); }
    snprintf(text, size, "%s: %s%s%s; 2Ch 0x%08x, 3Ch 0x%08x, 30h 0x%08x, 24h 0x%08x", name(it.mode), what, answers, clock, it.clock, it.control2, it.status, it.state);
}

const char *name(SD::Loss loss)
{
    switch (loss) {
    case SD::Loss::none: return "it is there";
    case SD::Loss::silent: return "it gives no answer";
    case SD::Loss::wasOut: return "it was out of the slot";
    case SD::Loss::otherCard: return "ANOTHER CARD is in the slot";
    case SD::Loss::neverEnds: return "it answers, but its transfers do not end";
    case SD::Loss::hostHangs: return "the host does not come out of its reset, so nothing is done with it any more";
    case SD::Loss::outAsleep: return "after the sleep it does not answer at its address, so it was without power";
    case SD::Loss::powerGone: return "after the sleep the host is not as it was left, so nobody knows whether the card was out";
    }
    return "?";
}

} // namespace

// MARK: Start and stop

bool BroadcomBCM2712SDHCI::init(OSDictionary *properties)
{
    if (!super::init(properties)) { return false; }
    _lock = IOLockAlloc();
    _records = IONewZero(Record, kRecords + kReserve);
    _tag = OSMalloc_Tagalloc("BroadcomBCM2712SDHCI", OSMT_DEFAULT);
    _tell = thread_call_allocate(tell, this);
    _order = IOLockAlloc();
    if (!_lock || !_records || !_tag || !_tell || !_order) { return false; }       // free() follows
    for (uint32_t i = 0; i < kRecords + kReserve; i++) {
        _records[i].ours = true;
        _records[i].next = _unused;
        _unused = &_records[i];
    }
    _free = kRecords + kReserve;
    return true;
}

void BroadcomBCM2712SDHCI::free()
{
    if (_tell) { thread_call_free(_tell); }
    if (_tag) { OSMalloc_Tagfree(_tag); }
    if (_records) { IODelete(_records, Record, kRecords + kReserve); }
    if (_order) { IOLockFree(_order); }
    if (_lock) { IOLockFree(_lock); }
    _tell = nullptr;
    _tag = nullptr;
    _records = nullptr;
    _order = _lock = nullptr;
    super::free();
}

bool BroadcomBCM2712SDHCI::start(IOService *provider)
{
    if (!super::start(provider)) { return false; }
    if (!setUp(provider)) {
        tearDown(provider);
        super::stop(provider);
        return false;
    }
    registerService();
    return true;
}

void BroadcomBCM2712SDHCI::stop(IOService *provider)
{
    tearDown(provider);
    super::stop(provider);
}

/// Each step that fails has written one line to the log.
bool BroadcomBCM2712SDHCI::setUp(IOService *provider)
{
    _provider = provider;
    // `boot-mode` says how this run of macOS began. But a card can be changed in it: so only the first start of this driver believes it, whatever that one finds.
    const bool again = provider->getProperty(kMark) != nullptr;
    if (!again && !provider->setProperty(kMark, true)) {
        LOG("no disk: no memory for its properties");
        return false;
    }
    if (!setProperty(kWakes, 0ull, 64) || !setProperty(kSameCard, 0ull, 64)) {
        LOG("no disk: no memory for its properties");
        return false;
    }
    const bool started = !again && SD::startedFromCard();
    _cards = SD::whichCards(SD::property(provider, "cards"));
    if (!_host.hardware.prepare(provider)) { return false; }
    logFound();

    _host.allowModes(allowedModes(provider));
    const SD::Found found = _host.identify();           // the host interrupts nobody then
    if (!_host.drivesPins()) { LOG("pin 3 or 4 of the slot is an input, so its power cannot be relied on: the card stays at 3.3 V"); }
    logGivenUp();
    if (_host.skipsPattern()) { LOG("the host gives CMD19 no end outside of its tuning, so the pattern was no part of the proof"); }
    // A card may be put in later, if this is a host that can work with one.
    _mayCome = found != SD::Found::hostDoesNotReset && found != SD::Found::noDMA && found != SD::Found::noClock;
    if (found != SD::Found::card && !_mayCome) {
        LOG("no disk: %s (host 0x%08x 0x%08x)", name(found), _host.capabilities(0), _host.capabilities(1));
        return false;
    }
    if (found == SD::Found::card) { takeCard(started); } else { rest(0); }
    IOReturn result = provider->registerInterrupt(0, this, interruptOccurred);
    if (result != kIOReturnSuccess) {
        LOG("no disk: the interrupt is not to be had (0x%08x)", result);
        return false;
    }
    _registered = true;
    result = provider->enableInterrupt(0);
    if (result != kIOReturnSuccess) {
        LOG("no disk: the interrupt cannot be enabled (0x%08x)", result);
        return false;
    }
    thread_t thread;
    _threadRuns = true;
    if (kernel_thread_start(threadStart, this, &thread) != KERN_SUCCESS) {
        _threadRuns = false;
        LOG("no disk: no thread");
        return false;
    }
    thread_deallocate(thread);

    // From here on macOS says when it ends, and when the machine sleeps and wakes.
    PMinit();
    provider->joinPMtree(this);
    registerPowerDriver(this, powerStates, 2);
    _power = true;
    changePowerStateTo(kAwake);
    if (!arrange(false)) { return false; }
    if (found == SD::Found::card) { logCard(true); } else { LOG("no disk yet: %s. A card that is put in shows by itself, if the slot says so", name(found)); }
    // From here on macOS may read and write.
    IOLockLock(_order);
    if (_card) { _card->registerService(); }
    IOLockUnlock(_order);
    return true;
}

/// The card that identify() has found is the one that is served from now on. `started`: the Pi was started from it. That can only be so for the one that was there at the very beginning.
void BroadcomBCM2712SDHCI::takeCard(bool started)
{
    const SD::Card &card = _host.card();
    BroadcomBCM2712SDCard::About about;
    about.number = ++_numbers;
    about.started = started;
    about.readable = _host.readable();
    about.sectors = card.sectors;
    for (uint32_t i = 0; i + 1 < sizeof(about.product) && card.product[i]; i++) { about.product[i] = card.product[i] >= ' ' && card.product[i] <= '~' ? card.product[i] : '?'; }
    snprintf(about.revision, sizeof(about.revision), "%u.%u", card.revision >> 4 & 15, card.revision & 15);
    for (uint32_t i = 0; i < sizeof(card.identity); i++) { snprintf(about.serial + 2 * i, 3, "%02x", card.identity[i]); }
    // Before there are requests for it, and before the registry says what the disk is
    const SD::Range range = SD::mayBeWritten(card, _cards, SD::isD0(), SD::property(_provider, "only-card"), SD::property(_provider, "write-range"));
    if (range.count) { _host.allowWrites(range); }
    about.writable = _host.writable();
    _host.remember();

    IOLockLock(_lock);
    _about = about;
    _takesNone = _ejecting = false;
    _afterSleep = false;
    __atomic_store_n(&_served, about.number, __ATOMIC_RELEASE);
    IOLockUnlock(_lock);
}

/// What the log says of a card. `first`: also of the host.
void BroadcomBCM2712SDHCI::logCard(bool first)
{
    const SD::Card &card = _host.card();
    const BroadcomBCM2712SDCard::About &about = _about;     // nobody else writes to it
    LOG("%s %s, %llu MiB, %s at %u MHz, %s that the Pi was started from, %s", about.product, about.revision, about.sectors / 2048, name(card.mode), card.megahertz, about.started ? "the card" : "not the card",
        about.writable.count ? "writable" : "read-only");
    if (first) { LOG("host 0x%08x 0x%08x, DMA %s", _host.capabilities(0), _host.capabilities(1), _host.hardware.usesDMA() ? "to the callers' memory" : "only to our own buffer"); }
    if (uint32_t answer; _host.stopAnswer(answer) && (first || !_host.keepsAnswer())) {
        LOG("1Ch after the first read of several blocks: 0x%08x, which is %s", answer, _host.keepsAnswer() ? "the card's answer to the host's CMD12" : "NOT the card's answer to the host's CMD12: no write will count");
    }
    if (!about.readable) { LOG("the card answers but cannot be read"); }
    if (about.writable.count) {
        LOG("blocks %llu to %llu may be written to", about.writable.first, about.writable.first + about.writable.count - 1);
    } else if (card.writeProtected) {
        LOG("the card says that it is write-protected");
    } else if (_cards == SD::Cards::all && !SD::isD0()) {
        LOG("nothing is written to any card: nobody has tried that yet on a chip that is not a D0");
    } else if (SD::property(_provider, "only-card").there || SD::property(_provider, "write-range").there) {
        LOG("only-card or write-range do not fit this card, so nothing is written to it");
    }
}

/// In which state whoever ran before has left the host and the slot. Nothing was written to a register yet, and no read here changes one.
void BroadcomBCM2712SDHCI::logFound()
{
    SD::Hardware &hardware = _host.hardware;
    uint32_t levels = 0, inputs = 0;
    hardware.readPins(levels, inputs);
    _slot.look(hardware.read(kPresent), levels, inputs);
    LOG("found: state 0x%08x, power 0x%08x, clock 0x%08x, 3Ch 0x%08x, version 0x%04x, 444h 0x%08x, 5ACh 0x%08x; pins 3, 4, 5: levels %u%u%u, inputs %u%u%u", hardware.read(0x24), hardware.read(0x28),
        hardware.read(0x2c), hardware.read(0x3c), hardware.read(0xfc) >> 16, hardware.read(0x444), hardware.read(0x5ac), levels >> 3 & 1, levels >> 4 & 1, levels >> 5 & 1, inputs >> 3 & 1,
        inputs >> 4 & 1, inputs >> 5 & 1);
}

/// The modes that may be tried, a bit for each as SD::only() gives it. The boot argument "sd-modes" says it, else the node's "modes", 4 bytes, lowest first: both are for tests,
/// and may also allow what the default holds back. Without them it goes by the chip.
uint32_t BroadcomBCM2712SDHCI::allowedModes(IOService *provider)
{
    uint32_t modes = 0;
    const char *why = "as the boot argument sd-modes says";
    if (!PE_parse_boot_argn("sd-modes", &modes, sizeof(modes))) {
        const SD::Property node = SD::property(provider, "modes");
        if (!node.there) {
            modes = SD::modesByChip(why);
        } else if (!node.bytes || node.length != 4) {
            modes = SD::kSlowModes;                     // somebody wanted to hold it back, and it cannot be read how far
            why = "as the node's modes cannot be read";
        } else {
            for (uint32_t i = 0; i < 4; i++) { modes |= uint32_t(node.bytes[i]) << i * 8; }
            why = "as the node's modes say";
        }
    }
    LOG("modes 0x%02x, %s", modes, why);
    return modes;
}

/// Undoes what setUp() has done, as far as it came. Each request that was taken has its completion before this returns, and the card is left as after power-on.
void BroadcomBCM2712SDHCI::tearDown(IOService *provider)
{
    if (_power) { PMstop(); }                           // returns when setPowerState() does not run any more
    _power = false;

    end();
    IOLockLock(_lock);
    _stopping = true;
    IOLockWakeup(_lock, &_first, true);
    while (_threadRuns) { IOLockSleep(_lock, &_threadRuns, THREAD_UNINT); }
    const bool left = _left || !_provider;
    IOLockUnlock(_lock);
    if (!left && _numbers) { _host.leave(); }           // there never was a thread

    if (_registered) {
        provider->disableInterrupt(0);                  // returns when no handler runs any more
        provider->unregisterInterrupt(0);
        _registered = false;
    }
    if (thread_call_cancel(_tell)) { __atomic_fetch_sub(&_telling, 1, __ATOMIC_ACQ_REL); }     // that one never began; another may be running
    IOLockLock(_lock);
    while (__atomic_load_n(&_telling, __ATOMIC_ACQUIRE)) { IOLockSleep(_lock, &_telling, THREAD_UNINT); }
    IOLockUnlock(_lock);
    // By now IOKit has taken their objects from macOS. Whoever still has one of them gets "no media" from it.
    OSSafeReleaseNULL(_card);
    OSSafeReleaseNULL(_startCard);
    _host.hardware.release(_host.keepsBuffer());
}

/// No request is taken any more. What is under way gets two seconds, what waits is given back, and then the slot's thread leaves the card. Waits for that, but not for ever.
void BroadcomBCM2712SDHCI::end()
{
    IOLockLock(_lock);
    if (!_threadRuns || _ending) {
        IOLockUnlock(_lock);
        return;
    }
    const bool serves = _served != 0;
    IOLockUnlock(_lock);
    const uint64_t now = _host.hardware.now();
    _host.endBy(now + (serves ? kWriteAtEnd : 0));      // before the thread may leave the card, which lifts it again. Without a card there is nothing to write, only perhaps one to be found
    uint64_t deadline;
    clock_interval_to_deadline(kEnd - 50, kMillisecondScale, &deadline);

    IOLockLock(_lock);
    _leaveBy = now + (kEnd - 100) * 1000;
    _ending = true;
    _refusal = kIOReturnNotAttached;
    IOLockWakeup(_lock, &_called, false);
    IOLockWakeup(_lock, &_served, false);
    IOLockWakeup(_lock, &_parked, false);
    IOLockWakeup(_lock, &_first, true);
    __atomic_store_n(&_hurry, 1, __ATOMIC_RELEASE);
    thread_wakeup(&_interrupted);
    while (!_left && _threadRuns) {
        if (IOLockSleepDeadline(_lock, &_left, deadline, THREAD_UNINT) == THREAD_TIMED_OUT) { break; }
    }
    const bool left = _left;
    IOLockUnlock(_lock);
    if (!left) { LOG("the card is not left yet after %u ms", kEnd - 50); }
}

/// By xnu's order the file systems are written and unmounted long before this, and nobody is asked after it.
void BroadcomBCM2712SDHCI::systemWillShutdown(IOOptionBits specifier)
{
    if (specifier == kIOMessageSystemWillPowerOff || specifier == kIOMessageSystemWillRestart) { end(); }
    super::systemWillShutdown(specifier);               // says that we are through
}

/// Going down it waits until nothing is under way, and for no request that waits; and not for ever. Coming up it waits for nothing: the slot's thread does the rest, before the next piece.
IOReturn BroadcomBCM2712SDHCI::setPowerState(unsigned long state, IOService *)
{
    bool late = false;
    IOLockLock(_lock);
    if (state == kSleeps) {
        uint64_t deadline;
        clock_interval_to_deadline(kDownAtMost, kMillisecondScale, &deadline);
        const bool again = _sleeping;
        _sleeping = _sleepDue = true;
        _restBy = _host.hardware.now() + kDown;
        _host.sleepBy(_restBy);
        __atomic_store_n(&_hurry, 1, __ATOMIC_RELEASE);
        thread_wakeup(&_interrupted);
        IOLockWakeup(_lock, &_first, true);
        while (_threadRuns && !_ending && _sleeping && !_parked && !late) { late = IOLockSleepDeadline(_lock, &_parked, deadline, THREAD_UNINT) == THREAD_TIMED_OUT && !_parked; }
        late = late && !_ending && _threadRuns && !_saidLate;
        _saidLate |= late;
        _missed |= _threadRuns && !_parked;
        if (!again) {
            _downAt = _host.hardware.now();
            _servedThen = _served;
        }
    } else {
        if (_sleeping) {
            _slept += _host.hardware.now() - _downAt;
            _wakes += _servedThen != 0;
        }
        _sleeping = false;
        IOLockWakeup(_lock, &_parked, false);
        IOLockWakeup(_lock, &_first, true);
    }
    IOLockUnlock(_lock);
    if (late) { LOG("the machine goes to sleep, and the slot is not at rest after %u ms", kDownAtMost); }
    return kIOPMAckImplied;
}

// MARK: Requests, on any thread

/// A record for a new request. If there is none and no memory for one, the caller waits for its turn: a request is not refused for that. Null: no request for this card is
/// taken any more; or there is no memory for one from inside a completion, where waiting would be for ever.
BroadcomBCM2712SDHCI::Record *BroadcomBCM2712SDHCI::take(uint32_t card)
{
    Record *record = nullptr;
    IOLockLock(_lock);
    const bool own = current_thread() == _thread;
    if (refusal(card) == kIOReturnSuccess && _free > (own ? 0 : kReserve) && (own || _tickets == _called)) {
        record = _unused;
    } else if (refusal(card) == kIOReturnSuccess) {
        IOLockUnlock(_lock);
        // Memory that is only to be had by writing other memory to a disk, perhaps to this one, must not be waited for.
        record = static_cast<Record *>(OSMalloc_noblock(sizeof(Record), _tag));
        if (record) {
            *record = Record();
            return record;
        }
        if (own) { return nullptr; }
        IOLockLock(_lock);
        // Meanwhile there may be another card, and others may wait for that one. Whoever draws a ticket behind them and leaves at once would let them miss their turn.
        if (refusal(card) != kIOReturnSuccess) {
            IOLockUnlock(_lock);
            return nullptr;
        }
        const uint32_t ticket = _tickets++;
        while ((ticket != _called || _free <= kReserve) && refusal(card) == kIOReturnSuccess) { IOLockSleep(_lock, &_called, THREAD_UNINT); }
        _called++;
        IOLockWakeup(_lock, &_called, false);
        if (refusal(card) == kIOReturnSuccess) { record = _unused; }
    }
    if (record) {
        _unused = record->next;
        _free--;
    }
    IOLockUnlock(_lock);
    return record;
}

void BroadcomBCM2712SDHCI::giveBack(Record *record)
{
    if (!record->ours) {
        OSFree(record, sizeof(Record), _tag);
        return;
    }
    IOLockLock(_lock);
    *record = Record();
    record->ours = true;
    record->next = _unused;
    _unused = record;
    _free++;
    if (_tickets != _called) { IOLockWakeup(_lock, &_called, false); }
    IOLockUnlock(_lock);
}

/// The number of the card is looked at when the request comes, when it is put into the queue, and when its turn has come. Between the first two the caller may have been held up for
/// as long as it takes to put another card in.
IOReturn BroadcomBCM2712SDHCI::send(uint32_t card, IOMemoryDescriptor *buffer, uint64_t block, uint64_t count, bool write, const IOStorageCompletion *completion)
{
    IOLockLock(_lock);
    IOReturn result = refusal(card);
    if (result == kIOReturnSuccess && write && _takesNone) { result = kIOReturnNotWritable; }
    if (result == kIOReturnSuccess) { _callers++; }
    IOLockUnlock(_lock);
    if (result != kIOReturnSuccess) { return result; }

    // Here and not on the slot's thread: this may have to read pages from a disk, and that may be this one. So it comes before the record, too, of which there are only so many.
    result = buffer->prepare();
    Record *record = result == kIOReturnSuccess ? take(card) : nullptr;
    if (record) {
        buffer->retain();
        record->memory = buffer;
        record->block = block;
        record->count = count;
        record->card = card;
        record->write = write;
        record->next = nullptr;
        if (completion) { record->completion = *completion; }
    }

    IOLockLock(_lock);
    const bool prepared = result == kIOReturnSuccess;
    if (prepared) { result = refusal(card) != kIOReturnSuccess ? refusal(card) : record ? kIOReturnSuccess : kIOReturnNoResources; }
    if (result == kIOReturnSuccess) {
        if (_last) { _last->next = record; } else { _first = record; }
        _last = record;
    }
    _callers--;
    IOLockWakeup(_lock, &_first, true);
    IOLockUnlock(_lock);
    if (result != kIOReturnSuccess && prepared) {
        buffer->complete();
        if (record) {
            buffer->release();
            giveBack(record);
        }
    }
    return result;
}

// MARK: Requests, on the slot's own thread

void BroadcomBCM2712SDHCI::threadStart(void *self, wait_result_t)
{
    static_cast<BroadcomBCM2712SDHCI *>(self)->serve();
    thread_terminate(current_thread());
}

/// One request after the other, in the order in which they came
void BroadcomBCM2712SDHCI::serve()
{
    IOLockLock(_lock);
    _thread = current_thread();
    for (;;) {
        Record *record = _first;
        // While a card is being ejected, what macOS has sent before is still done.
        const IOReturn why = _refusal != kIOReturnSuccess ? _refusal : record && record->card != _served ? kIOReturnNoMedia : kIOReturnSuccess;
        const bool ends = record && why != kIOReturnSuccess;    // that needs no hardware, so the machine only sleeps before it if the time is over
        if (_sleepDue && (!ends || _host.hardware.now() >= _restBy)) {                                    // before the next request, or the machine would wait for all that macOS wants
            IOLockUnlock(_lock);
            park(nullptr);
        } else if (record) {
            _first = record->next;
            if (!_first) { _last = nullptr; }
            IOLockUnlock(_lock);
            finish(record, why != kIOReturnSuccess ? why : transfer(*record));
        } else if (_ending && !_left) {
            const uint64_t until = _leaveBy;
            IOLockUnlock(_lock);
            leave(until);
        } else if (_ejecting && _callers == 0) {
            IOLockUnlock(_lock);
            ejectNow();
        } else if (_stopping && _callers == 0) {
            break;
        } else if (_refusal != kIOReturnSuccess || (!_served && !_mayCome)) {
            IOLockSleep(_lock, &_first, THREAD_UNINT);
            continue;
        } else {
            const bool serves = _served != 0;
            uint64_t deadline;
            // One that was ejected, or that is no use, may be exchanged within a moment.
            clock_interval_to_deadline(serves ? kLook : _tries || _slot.waits() ? kLookAtNew : _slot.mayHaveCard() ? kGlance : kLookAtEmpty, kMillisecondScale, &deadline);
            if (IOLockSleepDeadline(_lock, &_first, deadline, THREAD_UNINT) != THREAD_TIMED_OUT || _first || _ending || _sleepDue || _ejecting) { continue; }
            IOLockUnlock(_lock);
            if (serves) {
                // A card that was pulled out and put back, perhaps with other contents, is noticed by this, also if nobody wants anything of it.
                _host.check();
                logChanges(true);
            }
            lookAtSlot();
        }
        IOLockLock(_lock);
    }
    _threadRuns = false;
    IOLockWakeup(_lock, &_threadRuns, false);
    IOLockWakeup(_lock, &_parked, false);
    IOLockWakeup(_lock, &_left, false);
    IOLockWakeup(_lock, &_served, false);
    IOLockUnlock(_lock);
}

/// The machine goes to sleep, or has slept without this thread having seen it. Comes back when it is awake and the card has said whether it was out; or when the next sleep or the end
/// comes before that. `open`: a request that is not over; its piece was put off, or there are more to come.
void BroadcomBCM2712SDHCI::park(Record *open)
{
    IOLockLock(_lock);
    const bool missed = _missed;
    IOLockUnlock(_lock);
    const bool late = _host.rests(missed);
    IOLockLock(_lock);
    const bool says = late && !_saidLate && !_ending;
    _saidLate |= says;
    IOLockUnlock(_lock);
    if (says) { LOG("the machine goes to sleep, and after %u ms the card or the host is not through with what it was doing. That is done again after the sleep", uint32_t(kDown / 1000)); }

    IOLockLock(_lock);
    while (_sleeping && !_ending) {
        _parked = true;
        IOLockWakeup(_lock, &_parked, false);
        IOLockSleep(_lock, &_first, THREAD_UNINT);
    }
    _parked = _sleepDue = _saidLate = _missed = false;
    IOLockWakeup(_lock, &_parked, false);
    _host.awake(_slept, open);                          // with the lock held, for setPowerState() may come with the next sleep
    _slept = 0;
    const bool asks = _served && (open || !_ending);    // at the end leave() asks
    IOLockUnlock(_lock);
    if (asks) {
        tellLater();                                    // the count of wakes does not wait for the answer
        if (_host.ask() == SD::Status::ok) {
            IOLockLock(_lock);
            _sameCard++;
            IOLockUnlock(_lock);
            tellLater();
        }
        logChanges();
    }
}

/// Brings the card to where a card is after power-on, at 3.3 V, and the host to rest. Also if there is no card any more: then the slot is ready for the next one.
bool BroadcomBCM2712SDHCI::rest(uint64_t until)
{
    const bool atRest = _host.leave(until);
    _wasReset = true;
    const SD::Left &left = _host.left();
    // Of a slot without a card only what is not as it should be is worth a line; and not after a sleep, for then the card that is in it is looked for, however it was left.
    if (!atRest && (_served || ((left.low || left.mayStore) && !_afterSleep))) {
        LOG("the card is left at %s, %s: %s", left.low ? "1.8 V" : "3.3 V", left.powerAnew ? "its power was cut and is back" : "its power was not cut",
            left.mayStore ? "it may still be storing" : left.wentOut && left.loss == SD::Loss::none ? "it was taken out" : left.loss != SD::Loss::none ? name(left.loss) : left.asNew ? "all is well" : "it did not answer, or did not say that it is done");
    }
    return atRest;
}

/// The last thing that happens to the card
void BroadcomBCM2712SDHCI::leave(uint64_t until)
{
    rest(until);
    IOLockLock(_lock);
    _left = true;
    IOLockWakeup(_lock, &_left, false);
    IOLockWakeup(_lock, &_served, false);
    IOLockUnlock(_lock);
}

/// macOS has let go of the card, and nothing waits any more. It is left like at the end of the system. From then on nobody asks it anything, so it can be taken out without a word.
void BroadcomBCM2712SDHCI::ejectNow()
{
    const bool well = rest(_host.hardware.now() + kEject), wentOut = _host.left().wentOut;
    IOLockLock(_lock);
    if (wentOut) {                                      // before anybody has asked it: then it is lost and not ejected, and there may be another one in the slot already
        goes(_served);
    } else {
        _ejected = _served;
        _ejectedWell = well;
    }
    _ejecting = false;
    __atomic_store_n(&_served, 0, __ATOMIC_RELEASE);
    IOLockWakeup(_lock, &_called, false);
    IOLockWakeup(_lock, &_served, false);
    IOLockUnlock(_lock);
    tellLater();
    if (wentOut && _mayCome) { _tries = kTries; }
}

/// SD::Host has given the card up. All that waits for it ends with "no media", and the slot is made ready for the next one.
void BroadcomBCM2712SDHCI::lost()
{
    const SD::Loss loss = _host.loss();
    IOLockLock(_lock);
    goes(_served);
    _ejecting = false;
    __atomic_store_n(&_served, 0, __ATOMIC_RELEASE);
    IOLockWakeup(_lock, &_called, false);
    IOLockWakeup(_lock, &_served, false);
    IOLockUnlock(_lock);
    tellLater();
    if (loss == SD::Loss::hostHangs) { _mayCome = false; }
    if (!_mayCome) { return; }
    _afterSleep = loss == SD::Loss::outAsleep || loss == SD::Loss::powerGone;
    rest(_host.hardware.now() + kEject);
    // If it was exchanged quickly, the next one is in the slot already and nobody will see it come. Another card has even said who it is.
    _tries = loss == SD::Loss::wasOut || loss == SD::Loss::otherCard || _afterSleep ? kTries : 0;
}

/// Whether a card has come or gone. Costs a look at a few registers. If neither the host nor the pin follows the slot, nothing ever comes of it.
void BroadcomBCM2712SDHCI::lookAtSlot()
{
    SD::Hardware &hardware = _host.hardware;
    uint32_t levels = 0, inputs = 0;
    hardware.readPins(levels, inputs);
    const uint32_t state = hardware.read(kPresent);
    // The host remembers a removal, also one that is over before the next look. And there are hosts that do not report the next card before that is written back. While a card is served
    // this is for SD::Host to look at; otherwise nobody else does.
    bool wasOut = false;
    if (!_served) {
        const uint32_t remembered = hardware.read(kHostStatus) & (kInserted | kRemoved);
        if (remembered) { hardware.write(kHostStatus, remembered); }
        wasOut = remembered & kRemoved && !_wasReset;
        _wasReset = false;
    }
    if (_slot.look(state, levels, inputs, wasOut) && _changes < kSlotLines) {
        static const char *const says[] = { "nothing", "empty", "a card" };
        _changes++;
        LOG("the slot: the host says %s (24h 0x%08x), its switch says %s (pin 5 is %u)%s%s", says[_slot.host()], state, says[_slot.pin()], levels >> 5 & 1, wasOut ? "; the host has seen a card go" : "", _changes == kSlotLines ? ". No more lines about this" : "");
    }
    if (_served) {                                      // its own answers count, not what the switch says
        _slot.take();
        return;
    }
    if (_slot.isEmpty()) {
        _tries = 0;
        IOLockLock(_lock);
        const bool ejected = goes(_ejected);
        IOLockUnlock(_lock);
        if (ejected) { tellLater(); }                   // now its object can go, too
    }
    if (_slot.hasCome()) {
        _slot.take();
        _tries = kTries;
        _afterSleep = false;
    }
    // Not before macOS is through with the one before: people may be fast.
    if (_tries && _mayCome && !__atomic_load_n(&_telling, __ATOMIC_ACQUIRE)) {
        _tries--;
        findNext();
    }
}

/// A card has come. It never counts as the one that the Pi was started from, whichever it is.
void BroadcomBCM2712SDHCI::findNext()
{
    IOLockLock(_lock);
    const bool sleeps = _sleepDue, stops = _ending || sleeps, news = goes(_ejected);     // it cannot be that one any more
    IOLockUnlock(_lock);
    if (news) { tellLater(); }                          // whatever comes of the search, the object of that one can go
    if (sleeps) { _tries++; }
    if (stops) { return; }
    _notes = _stepsDown = _returns = 0;
    _heardRead = false;
    const SD::Found found = _host.identify();           // the end of the system cuts it short, and so does a sleep
    if (found == SD::Found::card) {
        _tries = 0;
        logGivenUp(true);
        takeCard(false);
        logCard(false);
        tellLater();
        return;
    }
    rest(_host.hardware.now() + kEject);
    if (_host.goesDown()) {                             // that was no search: it begins anew afterwards
        _tries++;
        return;
    }
    if (found == SD::Found::hostDoesNotReset) { _mayCome = false; }
    if (!_tries || !_mayCome) {
        _tries = 0;
        logGivenUp(true);
        if (!_afterSleep || found != SD::Found::noCard) { LOG("something was put into the slot, but there is no disk: %s", name(found)); }      // else the line about the card that is gone has said it
    }
}

/// The only place that ends a request. No lock is held: macOS may come with the next one from in here.
void BroadcomBCM2712SDHCI::finish(Record *record, IOReturn result)
{
    IOStorageCompletion completion = record->completion;
    const uint64_t bytes = record->done * SD::kBlockSize;
    _host.remember();                                   // macOS may hold this thread up in there, and the machine sleeps meanwhile
    record->memory->complete();
    record->memory->release();
    giveBack(record);
    if (completion.action) { completion.action(completion.target, completion.parameter, result, bytes); }
}

IOReturn BroadcomBCM2712SDHCI::transfer(Record &record)
{
    for (;;) {
        const uint64_t done = record.done, left = record.count - done;
        uint32_t hostStatus = 0;

        SD::Status result = _host.begin(record);
        const uint32_t most = SD::kBufferSize / SD::kBlockSize, count = _host.blocks() ? _host.blocks() : left < most ? uint32_t(left) : most;
        if (result == SD::Status::ok) {
            result = waitForEnd(hostStatus);
        } else if (result != SD::Status::refused) {
            hostStatus = _host.hardware.read(kHostStatus);      // for the log: end() clears it
        }
        const bool over = _host.end(record, result);
        logChanges();

        // Of a piece that only the sleep has put off there is nothing to say here. If the time for it was over, park() says so.
        const bool quiet = _host.isPutOff() && (result == SD::Status::ok || result == SD::Status::busy || _host.patience() == 0);
        if (record.done == done) {
            if (!quiet) { logFailure(record, record.block + done, count, result, hostStatus); }
        } else if (!_heardRead && !record.write) {
            _heardRead = true;
            LOG("the card at the end of the first read: 0x%08x", _host.cardStatus());
        }
        if (over) {
            if (record.done == record.count) { return kIOReturnSuccess; }
            if (_host.loss() != SD::Loss::none) { return kIOReturnNoMedia; }
            IOLockLock(_lock);
            const bool ending = _ending;
            IOLockUnlock(_lock);
            if (ending && record.write) { LOG("the end came before the card had stored a write: %llu blocks from %llu on are lost", record.count - record.done, record.block + record.done); }
            return record.write && _host.takesNoWrites() ? kIOReturnNotWritable : kIOReturnIOError;
        }
        while (_host.loss() == SD::Loss::none && sleepIsDue()) { park(&record); }
        if (_host.loss() != SD::Loss::none) { return kIOReturnNoMedia; }
        if (_host.owes()) {                             // the end has come before the card has answered
            _host.drop();
            if (record.write) { LOG("the end came before the card had stored a write: %llu blocks from %llu on are lost", record.count - record.done, record.block + record.done); }
            return kIOReturnIOError;
        }
    }
}

bool BroadcomBCM2712SDHCI::sleepIsDue()
{
    IOLockLock(_lock);
    const bool due = _sleepDue;
    IOLockUnlock(_lock);
    return due;
}

/// Each mode that was tried and given up, or that had worked and is given up now: one line in the log for each, and the same words in the registry. `anew`: this is another card, and
/// what the registry has of the one before goes, also if there is nothing to say of this one.
void BroadcomBCM2712SDHCI::logGivenUp(bool anew)
{
    const uint32_t count = _host.givenUps(), fresh = _host.notes() - _notes;
    if (!fresh && !anew) { return; }
    _notes = _host.notes();
    IOLockLock(_lock);
    for (uint32_t i = 0; i < count; i++) { _list[i] = _host.givenUp(i); }
    _listed = count;
    _tellsModes = true;
    const bool running = _threadRuns;
    IOLockUnlock(_lock);
    for (uint32_t i = fresh < count ? count - fresh : 0; i < count; i++) {
        char text[480];
        textOf(_host.givenUp(i), text, sizeof(text));
        LOG("given up: %s", text);
    }
    if (running) { tellLater(); }                       // in start() arrange() comes anyway
}

/// Needs memory that may have to be waited for, and the registry's lock. So never on the slot's own thread: macOS may have to write to this very disk to get that memory.
void BroadcomBCM2712SDHCI::publish(const SD::GivenUp *list, uint32_t count)
{
    OSArray *all = OSArray::withCapacity(count ? count : 1);
    for (uint32_t i = 0; all && i < count; i++) {
        char text[480];
        textOf(list[i], text, sizeof(text));
        OSString *string = OSString::withCString(text);
        if (string) { all->setObject(string); }
        OSSafeReleaseNULL(string);
    }
    if (all && count) { setProperty(kGivenUp, all); }       // without memory the log has it
    if (!count) { removeProperty(kGivenUp); }
    OSSafeReleaseNULL(all);
}

/// What needs memory, a lock of macOS's, or macOS itself, is done by arrange() on a thread of the kernel's.
void BroadcomBCM2712SDHCI::tellLater()
{
    __atomic_fetch_add(&_telling, 1, __ATOMIC_ACQ_REL);
    if (thread_call_enter(_tell)) { __atomic_fetch_sub(&_telling, 1, __ATOMIC_ACQ_REL); }      // one that had not begun yet does all of it
}

/// begin(), end() and check() may have found another mode, or that the card is back, or that it is gone.
/// `idle`: nothing was being read or written.
void BroadcomBCM2712SDHCI::logChanges(bool idle)
{
    if (_host.returns() != _returns) {
        _returns = _host.returns();
        LOG("the card was silent for %u ms and is back; %u times so far", _host.lastSilence(), _returns);
    }
    logGivenUp();
    if (_host.stepsDown() != _stepsDown) {
        _stepsDown = _host.stepsDown();
        const SD::StepDown &step = _host.lastStepDown();
        const char *now = name(step.to), *volts = _host.runsAt1V8() ? "1.8 V" : "3.3 V";
        if (step.why != SD::Step::use) {
            LOG("%s in %s (host 0x%08x). Now %s at %u MHz and %s; %u steps down so far", step.why == SD::Step::clock ? "the host's clock did not become stable again" : "tuning again did not work", name(step.from), step.hostStatus, now, _host.card().megahertz, volts, _stepsDown);
        } else {
            LOG("too many failures on the lines in %s (the last: host 0x%08x). Now %s at %u MHz and %s; %u steps down so far", name(step.from), step.hostStatus, now, _host.card().megahertz, volts, _stepsDown);
        }
    }
    if (_host.loss() != SD::Loss::none) {
        if (idle && !_about.started && _host.loss() == SD::Loss::wasOut) {
            LOG("the card was taken out while nothing was read or written");
        } else {
            LOG("the card is GONE: %s. Nothing is read from it or written to it any more", name(_host.loss()));
        }
        lost();
    } else if (_host.takesNoWrites() && !_host.card().writeProtected && !_takesNone) {
        LOG("the card takes no more writes. It can still be read");
        IOLockLock(_lock);
        _takesNone = true;
        IOLockUnlock(_lock);
        tellLater();
    }
}

void BroadcomBCM2712SDHCI::tell(thread_call_param_t self, thread_call_param_t)
{
    BroadcomBCM2712SDHCI *slot = static_cast<BroadcomBCM2712SDHCI *>(self);
    slot->arrange();
    IOLockLock(slot->_lock);
    __atomic_fetch_sub(&slot->_telling, 1, __ATOMIC_ACQ_REL);
    IOLockWakeup(slot->_lock, &slot->_telling, false);
    IOLockUnlock(slot->_lock);
}

/// Makes what macOS sees the same as what is in the slot, whatever has happened since the last time: takes away the object of a card that is gone, makes one for a card that has come,
/// and says what else has changed. macOS may ask any disk for something meanwhile, this one included, so the slot's own thread never does this. `shows`: macOS may use a new object at once. false: no memory for one.
bool BroadcomBCM2712SDHCI::arrange(bool shows)
{
    SD::GivenUp list[SD::Host<SD::Hardware>::kGivenUps];
    BroadcomBCM2712SDCard::About about;
    IOLockLock(_order);
    IOLockLock(_lock);
    const bool modes = _tellsModes, readOnly = _takesNone, ending = _ending;
    const uint32_t served = _served, gone = _gone, count = _listed, wakes = _wakes, sameCard = _sameCard;
    _tellsModes = false;
    about = _about;
    for (uint32_t i = 0; modes && i < count; i++) { list[i] = _list[i]; }
    IOLockUnlock(_lock);

    if (modes) { publish(list, count); }
    if (wakes != _toldWakes && setProperty(kWakes, wakes, 64)) { _toldWakes = wakes; }
    if (sameCard != _toldSame && setProperty(kSameCard, sameCard, 64)) { _toldSame = sameCard; }
    if (_card && (_card->number() <= gone || (served && _card->number() != served))) {
        if (_card->isStartCard()) {                     // macOS may have been started from it. Its object stays, as a disk without a medium
            _card->tellGone();
            _startCard = _card;
        } else {
            _card->terminate();
            _card->release();
        }
        _card = nullptr;
    }
    bool good = true;
    if (served && !_card && !ending) {
        BroadcomBCM2712SDCard *card = OSTypeAlloc(BroadcomBCM2712SDCard);
        good = card && card->initWith(this, about) && card->attach(this);
        if (good && !card->start(this)) {
            card->detach(this);
            good = false;
        }
        if (good) {
            _card = card;
            if (shows) { card->registerService(); }
        } else {
            LOG("no disk: no memory for its properties");
            OSSafeReleaseNULL(card);
        }
    }
    if (_card && _card->number() == served && readOnly) { _card->tellReadOnly(); }
    IOLockUnlock(_order);
    return good;
}

/// From begin() to the end of the piece. Interrupt and timer both end in this one wait, so there is no second end.
SD::Status BroadcomBCM2712SDHCI::waitForEnd(uint32_t &hostStatus)
{
    uint64_t deadline;
    clock_interval_to_deadline(_host.patience(), kMillisecondScale, &deadline);
    _host.arm();
    for (;;) {
        uint64_t glance;
        clock_interval_to_deadline(kGlance, kMillisecondScale, &glance);
        assert_wait_deadline(&_interrupted, THREAD_UNINT, glance < deadline ? glance : deadline);
        // An interrupt from before this wait has woken nobody; its mark is there. One from now on wakes us.
        if (__atomic_load_n(&_interrupted, __ATOMIC_ACQUIRE) || __atomic_load_n(&_hurry, __ATOMIC_ACQUIRE)) { thread_wakeup(&_interrupted); }
        thread_block(THREAD_CONTINUE_NULL);

        if (__atomic_exchange_n(&_interrupted, 0, __ATOMIC_ACQ_REL)) {
            SD::Status result = SD::Status::timeout;
            const bool ended = _host.interrupted(result, hostStatus);   // and then the host lets go of the line
            _provider->enableInterrupt(0);
            if (ended) { return result; }
        }
        if (__atomic_exchange_n(&_hurry, 0, __ATOMIC_ACQ_REL)) {        // there is less time than there was
            uint64_t earlier;
            clock_interval_to_deadline(_host.patience(), kMillisecondScale, &earlier);
            deadline = earlier < deadline ? earlier : deadline;
        }
        if (mach_absolute_time() >= deadline || _host.watchSwitch()) {      // whether the card is really gone it will say itself
            hostStatus = _host.hardware.read(kHostStatus);
            return SD::Status::timeout;
        }
    }
}

/// The line is a level: it has to be masked until the thread has asked the host.
void BroadcomBCM2712SDHCI::interruptOccurred(OSObject *self, void *, IOService *provider, int source)
{
    BroadcomBCM2712SDHCI *disk = static_cast<BroadcomBCM2712SDHCI *>(self);
    provider->disableInterrupt(source);
    __atomic_store_n(&disk->_interrupted, 1, __ATOMIC_RELEASE);
    thread_wakeup(&disk->_interrupted);
}

/// The log is itself written to a disk, perhaps to this one: so not without end.
void BroadcomBCM2712SDHCI::logFailure(const Record &record, uint64_t block, uint32_t count, SD::Status result, uint32_t hostStatus)
{
    if (mach_absolute_time() >= _logUntil) {
        if (_unlogged) { LOG("%u more failures", _unlogged); }
        _logged = _unlogged = 0;
        clock_interval_to_deadline(kLogSeconds, kSecondScale, &_logUntil);
    }
    if (_logged == kLoggedAtOnce) {
        _unlogged++;
        return;
    }
    _logged++;
    const char *why = result != SD::Status::refused ? name(result) : _host.loss() != SD::Loss::none ? "the card is gone" : _host.takesNoWrites() ? "the card takes no more writes" : name(result);
    const char *what = record.write ? "write" : "read";
    if (result == SD::Status::cardError || result == SD::Status::ok) {
        LOG("%s of %u blocks at %llu: %s, host 0x%08x, card 0x%08x", what, count, block, name(result), hostStatus, _host.cardStatus());
    } else {
        LOG("%s of %u blocks at %llu: %s, host 0x%08x", what, count, block, why, hostStatus);
    }
}

/// Waits until everything that was sent for this card is done and the card is at rest. Success also if there is nothing to eject: the card had gone before, or the system ends.
IOReturn BroadcomBCM2712SDHCI::eject(uint32_t card)
{
    IOLockLock(_lock);
    const bool here = _served == card, first = _threadRuns && refusal(card) == kIOReturnSuccess;
    if (first) {
        _ejecting = true;
        IOLockWakeup(_lock, &_first, true);
    }
    while (_ejecting && _served == card && !_left && _threadRuns) { IOLockSleep(_lock, &_served, THREAD_UNINT); }
    const bool ejected = _ejected == card, well = ejected && _ejectedWell, wasLost = here && !ejected && _gone >= card;
    IOLockUnlock(_lock);
    if (wasLost) { return kIOReturnNoMedia; }               // it went just now, and with it perhaps what was waiting
    if (first && well) { LOG("the card is ejected: all is stored, and it can be taken out"); }
    return !ejected || well ? kIOReturnSuccess : kIOReturnIOError;      // the log has said how it was left
}

// MARK: One card

#undef super
#define super IOBlockStorageDevice

/// What the registry says of the disk is by the keys of IOStorageFamily.
bool BroadcomBCM2712SDCard::initWith(BroadcomBCM2712SDHCI *slot, const About &about)
{
    if (!super::init(nullptr)) { return false; }
    _slot = slot;
    _slot->retain();
    _about = about;
    struct Pair { const char *key, *value; };
    auto set = [this](const char *key, const Pair *pairs, uint32_t count) {
        OSDictionary *dictionary = OSDictionary::withCapacity(count);
        bool good = dictionary != nullptr;
        for (uint32_t i = 0; good && i < count; i++) {
            OSString *string = OSString::withCString(pairs[i].value);
            good = string && dictionary->setObject(pairs[i].key, string);
            OSSafeReleaseNULL(string);
        }
        good = good && setProperty(key, dictionary);
        OSSafeReleaseNULL(dictionary);
        return good;
    };
    // The Mac's own disk is the card that the Pi was started from, and only if it may be written to. The installer looks for the property of its name.
    const bool own = _about.started && _about.writable.count;
    if (own && !setProperty("EmbeddedDeviceTypeRoot", true)) { return false; }
    // It can be read, as identify() has seen, and written to: that is what macOS's installer waits for.
    if (own && _about.readable && !setProperty(kInstaller, "Ready")) { return false; }
    const Pair protocol[] = { { kIOPropertyPhysicalInterconnectTypeKey, kIOPropertyPhysicalInterconnectTypeSecureDigital },
        { kIOPropertyPhysicalInterconnectLocationKey, own ? kIOPropertyInternalKey : kIOPropertyExternalKey } };
    const Pair device[] = { { kIOPropertyVendorNameKey, getVendorString() }, { kIOPropertyProductNameKey, _about.product }, { kIOPropertyProductRevisionLevelKey, _about.revision },
        { kIOPropertyProductSerialNumberKey, _about.serial }, { kIOPropertyMediumTypeKey, kIOPropertyMediumTypeSolidStateKey } };
    return set(kIOPropertyProtocolCharacteristicsKey, protocol, 2) && set(kIOPropertyDeviceCharacteristicsKey, device, 5)
        && setProperty(kIOMaximumByteCountReadKey, kLargestRequest, 64) && setProperty(kIOMaximumByteCountWriteKey, kLargestRequest, 64);
}

void BroadcomBCM2712SDCard::free()
{
    OSSafeReleaseNULL(_slot);
    super::free();
}

void BroadcomBCM2712SDCard::tellGone()
{
    removeProperty(kInstaller);
    __atomic_store_n(&_changed, true, __ATOMIC_RELEASE);
    messageClients(kIOMessageMediaStateHasChanged, reinterpret_cast<void *>(uintptr_t(kIOMediaStateOffline)));
}

void BroadcomBCM2712SDCard::tellReadOnly()
{
    if (__atomic_exchange_n(&_readOnly, true, __ATOMIC_ACQ_REL)) { return; }
    removeProperty(kInstaller);
    messageClients(kIOMessageMediaParametersHaveChanged);
}

IOReturn BroadcomBCM2712SDCard::doAsyncReadWrite(IOMemoryDescriptor *buffer, UInt64 block, UInt64 nblks, IOStorageAttributes *, IOStorageCompletion *completion)
{
    if (!buffer) { return kIOReturnBadArgument; }
    const IODirection direction = buffer->getDirection();
    if (direction != kIODirectionIn && direction != kIODirectionOut) { return kIOReturnBadArgument; }
    const bool write = direction == kIODirectionOut;
    if (!SD::Range { 0, _about.sectors }.has(block, nblks) || buffer->getLength() < nblks * SD::kBlockSize) { return kIOReturnBadArgument; }
    if (write && !_about.writable.has(block, nblks)) { return kIOReturnNotWritable; }
    return _slot->send(_about.number, buffer, block, nblks, write, completion);
}

IOReturn BroadcomBCM2712SDCard::reportBlockSize(UInt64 *blockSize)
{
    *blockSize = SD::kBlockSize;
    return kIOReturnSuccess;
}

IOReturn BroadcomBCM2712SDCard::reportMaxValidBlock(UInt64 *maxBlock)
{
    *maxBlock = _about.sectors - 1;
    return kIOReturnSuccess;
}

IOReturn BroadcomBCM2712SDCard::reportMediaState(bool *mediaPresent, bool *changedState)
{
    *mediaPresent = _slot->serves(_about.number);
    const bool changed = __atomic_exchange_n(&_changed, false, __ATOMIC_ACQ_REL);
    if (changedState) { *changedState = changed; }
    return kIOReturnSuccess;
}

/// A card that the Pi was not started from can be taken out. The family only tears down a medium before it is ejected if it says yes to both of these; else its object would stay,
/// and somebody could still read from a card that is being taken out. The card that the Pi was started from is a fixed disk.
IOReturn BroadcomBCM2712SDCard::reportRemovability(bool *isRemovable)
{
    *isRemovable = !_about.started;
    return kIOReturnSuccess;
}

IOReturn BroadcomBCM2712SDCard::reportEjectability(bool *isEjectable)
{
    *isEjectable = !_about.started;
    return kIOReturnSuccess;
}

IOReturn BroadcomBCM2712SDCard::reportWriteProtection(bool *isWriteProtected)
{
    *isWriteProtected = _about.writable.count == 0 || __atomic_load_n(&_readOnly, __ATOMIC_ACQUIRE);
    return kIOReturnSuccess;
}

char *BroadcomBCM2712SDCard::getVendorString() { return const_cast<char *>("SD"); }
char *BroadcomBCM2712SDCard::getProductString() { return _about.product; }
char *BroadcomBCM2712SDCard::getRevisionString() { return _about.revision; }
char *BroadcomBCM2712SDCard::getAdditionalDeviceInfoString() { return const_cast<char *>(""); }

// A write is over when the card has stored it, so there is nothing left to do. This driver never switches on a cache in the card.
IOReturn BroadcomBCM2712SDCard::doSynchronize(UInt64, UInt64, IOStorageSynchronizeOptions) { return kIOReturnSuccess; }
IOReturn BroadcomBCM2712SDCard::doSynchronizeCache() { return kIOReturnSuccess; }

IOReturn BroadcomBCM2712SDCard::doUnmap(IOBlockStorageDeviceExtent *, UInt32, IOStorageUnmapOptions) { return kIOReturnUnsupported; }

/// By IOStorageFamily's ejectMedia(): the medium is closed then, and if it is ejectable its object is gone already, so no request comes after this. Waits until the card is at rest.
/// Its power stays: that is the state in which it is left at the end of the system too, and which the Pi's firmware is known to start from.
/// For a disk that is not removable the family also calls this whenever the system ends. So it does nothing to the card that the Pi was started from.
IOReturn BroadcomBCM2712SDCard::doEjectMedia()
{
    return _about.started ? kIOReturnUnsupported : _slot->eject(_about.number);
}
IOReturn BroadcomBCM2712SDCard::doFormatMedia(UInt64) { return kIOReturnUnsupported; }
UInt32 BroadcomBCM2712SDCard::doGetFormatCapacities(UInt64 *, UInt32) const { return 0; }
