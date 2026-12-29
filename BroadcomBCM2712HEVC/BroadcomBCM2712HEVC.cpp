//
//  BroadcomBCM2712HEVC.cpp
//  BroadcomBCM2712HEVC
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include "BroadcomBCM2712HEVC.hpp"
#include <kern/thread.h>
#include <os/overflow.h>
#include <pexpert/pexpert.h>
#include <sys/proc.h>
#include <sys/signal.h>
#include "Shared.hpp"
#include "Strips.hpp"
#include "Hardware.hpp"
#include "RecordedValues.hpp"
#include "Surface.hpp"
#include "Video.hpp"

// How our drivers print (../PiLog/PiLog.h): errors and basic lines always and on the serial port, the rest as detail
#define PI_LOG_NAME "BroadcomBCM2712HEVC"
#define PI_LOG_SHORT "hevc"
#include "../PiLog/PiLog.h"
PI_LOG_LEVEL;

using BroadcomBCM2712HEVC::Buffer;
using BroadcomBCM2712HEVC::Outcome;
using BroadcomBCM2712HEVC::Shared;
using BroadcomBCM2712HEVC::Talk;
using BroadcomBCM2712HEVC::Use;

namespace {

enum : uint32_t { kLengthSize = 2 };                // where a film's state has the bytes of the length in front of each unit (HEVCHelper/Parser/Saved.swift)

const char *const kNumberNames[kNumbers] = {
    "films started", "films not started", "frames taken", "pictures", "frames without a picture", "frames failed", "frames nobody waited for", "helper asked",
    "helper too late", "helper's answer bad", "no helper", "helpers ended", "helpers", "refused by the parser", "skipped", "refused by the core",
    "another size", "a picture is missing", "no memory", "first step never enough", "decoder stuck", "pictures not copied", "pictures that waited for a surface",
    "films on the decoder", "films ended", "jobs refused", "films left as the clock did not come", "frames without the guard",
    "surfaces made ready", "surfaces found ready", "jumps told", "jumps seen by the time",
    "strange answers", "pictures with an answer not as known", "helper asked again", "frames nobody read", "losses told", "helpers too old"
};

/// log-hevc=3: the lines before the first accesses get the time to leave by the serial port, so that the last one names the access that never came back. Without it a beginning takes some ms
[[maybe_unused]] bool tellsSlowly()
{
#if PI_LOG_MAX > 1
    return gPiLogLevel >= 3;
#else
    return false;
#endif
}

uint64_t ticks(uint64_t nanoseconds)
{
    uint64_t t;
    nanoseconds_to_absolutetime(nanoseconds, &t);
    return t;
}

IOBufferMemoryDescriptor *shared(uint32_t size)
{
    IOBufferMemoryDescriptor *memory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, IOOptionBits(kIODirectionInOut) | kIOMemoryKernelUserShared,
                                                                                   round_page(size), page_size);
    if (memory) bzero(memory->getBytesNoCopy(), memory->getLength());
    return memory;
}

constexpr uint64_t kSoC = 0x1000000000;  // where the addresses of the device tree's nodes begin
constexpr uint64_t kPlaces[2] = { kSoC + 0x800000, kSoC + 0x840000 }, kLengths[2] = { 0x10000, 0x1000 };
/// Is this the `reg` of DeviceTree/hevc.dtsi: both ranges, place and length, the low cell first?
constexpr bool isDecoders(const uint32_t (&cells)[8])
{
    for (uint32_t k = 0; k < 2; k++)
        if (cells[4 * k] != kPlaces[k] - kSoC || cells[4 * k + 1] || cells[4 * k + 2] != kLengths[k] || cells[4 * k + 3]) return false;
    return true;
}
static_assert(isDecoders({ 0x00800000, 0, 0x10000, 0, 0x00840000, 0, 0x1000, 0 }));
static_assert(!isDecoders({ 0x00840000, 0, 0x1000, 0, 0x00800000, 0, 0x10000, 0 }) && !isDecoders({ 0x00800000, 0x10, 0x10000, 0, 0x00840000, 0x10, 0x1000, 0 }));
static_assert(!isDecoders({ 0x00800000, 0, 0x20000, 0, 0x00840000, 0, 0x1000, 0 }) && !isDecoders({ 0x00005100, 0, 0x80, 0, 0x00840000, 0, 0x1000, 0 }));

/// The chip's own registers and its interrupt. Where they are is from the device tree that the Pi's firmware hands over. A simulator has no such device: there they are only mapped, and
/// the interrupt is only registered (hevc=map)
class ChipRegisters final : public Registers
{
    // The first of each kind go to the log, so that a run that stops says where: a line before the first write and before a step, with time to leave through the
    // serial port (kLeaves, in ms), and one behind a read. What is written is not told
    enum : uint32_t { kToldSteps = 4, kToldReads = 24, kLeaves = 100 };
    uint32_t fSteps = 0, fReads = 0;
    bool fWrote = false;
    const bool fTouches;
public:
    /// touches: false where there is no decoder behind the ranges (hevc=map)
    explicit ChipRegisters(bool touches = true) : fTouches(touches) {}
    ~ChipRegisters() override
    {
        if (fListens) fNub->unregisterInterrupt(0);
        OSSafeReleaseNULL(fMaps[0]);
        OSSafeReleaseNULL(fMaps[1]);
    }
    /// The two ranges, only if the node names them. The kext maps them itself: macOS 26.5 makes nothing of the `reg` of a node under arm-io (seen on a Raspberry Pi 5)
    bool map(IOService *nub)
    {
        fNub = nub;
        OSData *reg = OSDynamicCast(OSData, nub->getProperty("reg"));
        uint32_t cells[8];
        if (!reg || reg->getLength() != sizeof(cells)) return false;
        memcpy(cells, reg->getBytesNoCopy(), sizeof(cells));
        if (!isDecoders(cells)) return false;
        for (uint32_t k = 0; k < 2; k++) {
            IOMemoryDescriptor *memory = IOMemoryDescriptor::withAddressRange(kPlaces[k], kLengths[k], kIODirectionOutIn, nullptr);
            fMaps[k] = memory ? memory->map(kIOMapInhibitCache) : nullptr;
            OSSafeReleaseNULL(memory);
            IOByteCount length = 0;                 // what was mapped is asked of the map, and has to be the decoder's
            if (!fMaps[k] || fMaps[k]->getLength() != kLengths[k] || fMaps[k]->getPhysicalSegment(0, &length, kIOMemoryMapperNone) != kPlaces[k]) return false;
            fRanges[k] = reinterpret_cast<volatile uint32_t *>(fMaps[k]->getVirtualAddress());
        }
        return true;
    }
    bool listen(OSObject *owner)
    {
        if (!fEnded.begin()) return false;
        fListens = fNub->registerInterrupt(0, owner, [](OSObject *, void *me, IOService *, int) { static_cast<ChipRegisters *>(me)->came(); }, this) == kIOReturnSuccess;
        return fListens;
    }
    const char *name() const override { return "BCM2712"; }
    void write(uint32_t range, uint32_t place, uint32_t value) override
    {
        if (!within(range, place)) return;
        if (!fWrote) {
            PiDetail("the first write to the decoder: %c+0x%x", range ? 'b' : 'a', place);
            if (tellsSlowly()) IOSleep(kLeaves);
            fWrote = true;
        }
        __builtin_arm_dsb(0xe);                     // what was written to memory before is there before the decoder hears of it
        fRanges[range][place / 4] = value;
    }
    uint32_t read(uint32_t range, uint32_t place) override
    {
        const uint32_t value = within(range, place) ? fRanges[range][place / 4] : 0;
        __builtin_arm_dsb(0xd);                     // and what is read of memory after this is read after it
        if (fReads < kToldReads) {
            fReads++;
            PiDetail("read %u: %c+0x%x gave 0x%x", fReads, range ? 'b' : 'a', place, value);
        }
        return value;
    }
    void expect() override
    {
        if (++fSteps <= kToldSteps) {
            PiDetail("step %u is started next", fSteps);
            if (tellsSlowly()) IOSleep(kLeaves);
        }
        fEnded.arm();
        fNub->enableInterrupt(0);
    }
    bool wait(uint32_t milliseconds) override
    {
        const bool ended = fEnded.wait(milliseconds);
        if (!ended) fNub->disableInterrupt(0);
        if (ended && fSteps <= kToldSteps) PiDetail("step %u: its interrupt came", fSteps);
        if (!ended) {
            PiError("step %u: NO INTERRUPT in %u ms", fSteps, milliseconds);
            if (fTouches) {                         // had the decoder ended, and only its interrupt did not come? Read as after every step (0x45, 0x54); nothing is written any more
                if (tellsSlowly()) IOSleep(kLeaves);
                PiError("step %u: b+0x0 is 0x%x", fSteps, fRanges[1][0]);
            }
        }
        return ended;
    }

private:
    IOService *fNub = nullptr;
    IOMemoryMap *fMaps[2] = {};
    volatile uint32_t *fRanges[2] = {};
    Ended fEnded;
    bool fListens = false;

    static bool within(uint32_t range, uint32_t place) { return range < 2 && place % 4 == 0 && place < (range ? 0x1000u : 0x10000u); }
    /// In the interrupt. Its line stays up until the core has written to the second range, so it is off until the next step is started
    void came()
    {
        fNub->disableInterrupt(0);
        fEnded.raise();
    }
};

} // namespace

// MARK: - The service

OSDefineMetaClassAndStructors(BroadcomBCM2712HEVCDriver, IOService)

struct BroadcomBCM2712HEVCDriver::Supply {
    BCM2712PiFirmware firmware;
    BCM2712PiGuard guard;
    BCM2712Power power{firmware, guard};
    void *operator new(size_t size) { return IOMallocZero(size); }
    void operator delete(void *p, size_t size) { IOFree(p, size); }
};

/// A line for each of the firmware's last answers about the clock
void BroadcomBCM2712HEVCDriver::clockSaid()
{
    for (uint32_t k = 0; const BCM2712Clock::Said *one = fSupply->power.said(k); k++)
        PiDetail("the clock, question 0x%x: %s {%u, %u, %u}", one->tag, one->came ? "answered" : "NO ANSWER", one->words[0], one->words[1], one->words[2]);
}

/// The clock on and slow, with what the firmware said about it in the log. False: nothing may be touched
bool BroadcomBCM2712HEVCDriver::clock()
{
    const bool on = fSupply->power.begin();
    clockSaid();
    if (!on) PiError("the decoder's clock is not known to be on: the decoder is left alone");
    return on;
}

/// What the decoder said of a picture. What it says of a damaged one was not recorded, so whatever is not as in the recordings is counted, and the first of them are told
void BroadcomBCM2712HEVCDriver::answered(const BroadcomBCM2712HEVC::Answers &answers, BroadcomBCM2712HEVC::Outcome outcome, const Stream &stream)
{
    enum : uint32_t { kTold = 64 };
    if (answers.pairs == 0 || outcome == BroadcomBCM2712HEVC::Outcome::memory) return;       // the picture did not come as far as the decoder, or no memory was there for another try
    const bool odd = !answers.known();
    if (odd) add(kOdd);
    if (fSay) fSay--;
    else if (!odd || fToldOdd >= kTold) return;
    else fToldOdd++;
    PiBasic("ANSWERS%s: film %u frame %u outcome %u: after step 1 0x%x, pairs %u, a+0x74 %u, a+0x70 %u, a+0x38 0x%x, after step 2 0x%x", odd ? " NOT AS KNOWN" : "", stream.number, stream.frames - 1,
            uint32_t(outcome), answers.one, answers.pairs, answers.read74, answers.read70, answers.read38, answers.two);
}

/// Around each stretch in which the thread touches the decoder or the block. False: nothing may be touched
bool BroadcomBCM2712HEVCDriver::enter() { return !fSupply || fSupply->power.enter(); }
void BroadcomBCM2712HEVCDriver::leave()
{
    if (fSupply && !fSupply->power.leave()) {
        fEnds = true;
        PiError("THE WATCHDOG COULD NOT BE TAKEN BACK: this Pi will start anew");
    }
}

/// `come` is called once a service of this class is there, now or later. Nothing waits here
bool BroadcomBCM2712HEVCDriver::wait(const char *service, IONotifier *&notifier, void (*come)(BroadcomBCM2712HEVCDriver *, IOService *))
{
    PiBasic("waits for %s", service);
    OSDictionary *matching = serviceMatching(service);
    if (matching) notifier = addMatchingNotification(gIOFirstMatchNotification, matching, [](void *me, void *what, IOService *found, IONotifier *) {
        reinterpret_cast<void (*)(BroadcomBCM2712HEVCDriver *, IOService *)>(what)(static_cast<BroadcomBCM2712HEVCDriver *>(me), found);
        return true;
    }, this, reinterpret_cast<void *>(come));
    OSSafeReleaseNULL(matching);
    return notifier != nullptr;
}

/// The rest of the start comes when the guard's service is there (guarded()), and then the IOMMU's (found()). Nothing waits for them here: this is a thread of the
/// kernel's matching, and a wait in it has kept the IOMMU's service from starting, and macOS with it (seen in a simulator, with an earlier version).
bool BroadcomBCM2712HEVCDriver::start(IOService *provider)
{
    PiLogStart();
    using BCM2712Choice::Choice;
    fChoice = BCM2712Choice::choose("hevc", provider);
    if (fChoice == Choice::off) return false;
    ChipRegisters registers;                        // mapped, and not touched
    if (!registers.map(provider)) {
        PiBasic("this node is not the decoder's: left alone");
        return false;
    }
    if (fChoice != Choice::work && fChoice != Choice::look && fChoice != Choice::map) {
        BCM2712_LEFT_ALONE(provider, fChoice);
        return false;
    }
    if (!IOService::start(provider)) return false;
    fSupply = new Supply;
    if (fSupply && wait(kBCM2712GuardClass, fGuardNotifier, [](BroadcomBCM2712HEVCDriver *me, IOService *service) { me->guarded(service); })) return true;
    stop(provider);
    return false;
}

/// The guard's service has come. WITHOUT IT NO REGISTER IS TOUCHED, nor with a clock that is not known to be on
void BroadcomBCM2712HEVCDriver::guarded(IOService *guard)
{
    if (!OSCompareAndSwap(0, 1, &fGuarded)) return;
    if (guard) guard->retain();                     // given back in free()
    fSupply->guard.service = guard;
    fSupply->guard.holder = this;
    if (fChoice == BCM2712Choice::Choice::map) return mapped();
    if (fChoice == BCM2712Choice::Choice::look) {   // two reads that Linux was recorded to make when it starts, in its order, and no write
        ChipRegisters registers;
        if (!registers.map(getProvider())) return PiError("the decoder's registers could not be mapped");
        if (!clock()) return;
        if (!enter()) return PiError("no guard: the decoder is left alone");
        const uint32_t seen[2] = { registers.read(1, 0x0), registers.read(0, 0x3c) };
        leave();
        setProperty("b+0x0", seen[0], 32);
        setProperty("a+0x3c", seen[1], 32);
        return PiBasic("looked at two registers, 0x%x 0x%x, and the decoder is left alone", seen[0], seen[1]);
    }
    if (!wait("BroadcomBCM2712IOMMUDriver", fNotifier, [](BroadcomBCM2712HEVCDriver *me, IOService *service) { me->found(service); })) PiError("no memory: the decoder is left alone");
}

/// `hevc=map`: all that this kext does on a Pi before its first access to a register, and no access. It is for a simulator, where the ranges lead to nothing: there these steps can be
/// tried before a Pi is
void BroadcomBCM2712HEVCDriver::mapped()
{
    ChipRegisters registers(false);
    if (!registers.map(getProvider())) return PiError("MAP: WRONG, the decoder's registers could not be mapped");
    if (!registers.listen(this)) return PiError("MAP: WRONG, the decoder's interrupt could not be had");
    registers.expect();
    if (registers.wait(20)) return PiError("MAP: WRONG, an interrupt without a step");
    if (fSupply->guard.set(BCM2712Power::kLimit) != kIOReturnSuccess) return PiError("MAP: WRONG, the guard could not be set");
    if (fSupply->guard.set(0) != kIOReturnSuccess) return PiError("MAP: WRONG, the guard could not be taken back");
    // The firmware is asked only where there is none: on a Pi this would switch the clock on, and here nothing is changed. The Pi's XNU kernel has a list of the calls that it lets through. It looks
    // at the list before it looks for the firmware, and its log names a call that is not on it: so the log shows whether the list has ours (Clock.hpp), and that it refuses "off"
    if (getProvider()->getProperty("no-hardware")) {
        static const struct { uint32_t tag, count, words[3]; } calls[] = {
            { 0x38001, 2, { 11, 1 } }, { 0x30001, 2, { 11, 0 } }, { 0x38002, 3, { 11, BCM2712Clock::kSlow, 0 } }, { 0x38002, 3, { 11, BCM2712Clock::kFast, 0 } }, { 0x30002, 3, { 11, 0, 0 } }, { 0x30047, 2, { 11, 0 } } };
        uint32_t answered = 0;
        PiBasic("MAP: the clock's calls");
        for (const auto &call : calls) {
            uint32_t words[3] = { call.words[0], call.words[1], call.words[2] };
            answered += fSupply->firmware.ask(call.tag, words, call.count);
        }
        PiBasic("MAP: and one that has to be refused");
        uint32_t off[2] = { 11, 0 };
        answered += fSupply->firmware.ask(0x38001, off, 2);
        if (clock() || enter()) return PiError("MAP: WRONG, the clock is said to be on, and nobody can have switched it on");
        PiBasic("MAP: the clock's calls are over, %u answered", answered);
    }
    setProperty("mapped", kOSBooleanTrue);
    PiBasic("MAP: RIGHT, both ranges mapped, the interrupt heard, the guard set and taken back; no register was touched");
}

/// The IOMMU's service has come. WITHOUT IT THERE IS NO MACHINE: the decoder gets no address that it has not given
void BroadcomBCM2712HEVCDriver::found(IOService *iommu)
{
    if (!OSCompareAndSwap(0, 1, &fFound)) return;
    iommu->retain();                                // given back in free()
    fIOMMU = iommu;
    if (!go()) PiError("no memory: the decoder is left alone");
}

// MARK: - The first touch

/// The helper has asked for it, so macOS is up, and a note lies on the disk that the next start will find if this one ends here (HEVCHelper/Note.swift). This runs in the helper's thread. Nobody
/// else has the machine, the core or the answer's copy before kWireWorks
void BroadcomBCM2712HEVCDriver::begin(uint64_t length, uint64_t sum)
{
    const uint64_t began = mach_absolute_time();
    const char *const why = begins(length, sum);
    uint64_t took;
    absolutetime_to_nanoseconds(mach_absolute_time() - began, &took);
    if (why) {
        PiError("%s: the decoder is left alone until macOS's next start, and films are decoded by the processor", why);
        setProperty("left alone", why);
    } else {
        removeProperty("left alone");
        PiBasic("the decoder works: its first picture is right, after %llu ms", took / 1000000);
    }
    __atomic_store_n(&fBegun, UInt32(why ? kWireFailed : kWireWorks), __ATOMIC_RELEASE);
}

/// nullptr, or what went wrong
const char *BroadcomBCM2712HEVCDriver::begins(uint64_t length, uint64_t sum)
{
    const char *why = machine();
    if (why) return why;
    if (fSupply && !fSupply->power.fast(true)) {
        clockSaid();
        return "the decoder's clock did not come to its rate";
    }
    if (!enter()) {
        if (fSupply) fSupply->power.fast(false);
        return "no guard";
    }
    why = trial(length, sum);
    leave();
    if (fSupply) fSupply->power.fast(false);
    return why;
}

/// The memory unit's block, the clock, the registers and the core
const char *BroadcomBCM2712HEVCDriver::machine()
{
    if (fMachine) {                                 // only in a build for our own tests, which has one from the start
        if (!fMachine->begin()) return "no memory";
    } else {
        if (!fIOMMU || fIOMMU->callPlatformFunction(kBroadcomBCM2712IOMMUBegin, false, nullptr, nullptr, nullptr, nullptr) != kIOReturnSuccess) return "the decoder's memory unit did not start";
        if (!clock()) return "the decoder's clock is not known to be on";
        if (!enter()) return "no guard";
        ChipRegisters *const registers = new ChipRegisters;
        const bool good = registers && registers->map(getProvider()) && registers->listen(this);
        if (good) fMachine = new HardwareMachine(registers, fIOMMU);
        if (!fMachine) delete registers;
        const bool ready = fMachine && fMachine->begin() && (fCore = new Core(*fMachine)) && fCore->begin();
        leave();
        return ready ? nullptr : "no memory, no interrupt, or a memory unit that does not answer";
    }
    fCore = new Core(*fMachine);
    return fCore && fCore->begin() ? nullptr : "no memory";
}

/// One picture that the helper brings (HEVCHelper/FirstPicture.swift): it has to come out as it is known, sample by sample. With the guard set
const char *BroadcomBCM2712HEVCDriver::trial(uint64_t length, uint64_t sum)
{
    const WireTrial head = *reinterpret_cast<const WireTrial *>(fAnswer);
    const uint64_t numbers = sizeof(head), data = numbers + 4ull * head.pictureWords;
    if (length < sizeof(head) || length > uint64_t(kWireAnswerBytes) || head.magic != kWireMagic || head.zero || head.pictureWords > uint32_t(kWireMostPicture) || head.dataBytes > uint32_t(kWireMostTrial)
        || length != ((data + head.dataBytes + 3) & ~3ull)) return "the first picture is not as it has to be";
    if (!room(head.dataBytes)) return "no memory";
    bcopy(reinterpret_cast<const uint8_t *>(fAnswer) + data, fData.bytes, head.dataBytes);
    BroadcomBCM2712HEVC::Film film;
    BroadcomBCM2712HEVC::Decoded picture;
    const Outcome outcome = fCore->decode(film, fAnswer + numbers / 4, head.pictureWords, fData.address, head.dataBytes, picture);
    const char *why = nullptr;
    if (outcome != Outcome::decoded) {
        const BroadcomBCM2712HEVC::Answers &said = fCore->answers();
        PiError("the first picture, outcome %u: after step 1 0x%x, pairs %u, a+0x74 %u, a+0x70 %u, a+0x38 0x%x, after step 2 0x%x%s%s", uint32_t(outcome), said.one, said.pairs, said.read74, said.read70, said.read38,
                said.two, fMachine->fault() ? ": " : "", fMachine->fault() ? fMachine->fault() : "");
        why = "the decoder did not make its first picture";
    } else {
        const uint32_t wide = picture.shape.width, tall = picture.shape.height;
        const bool fits = !picture.shape.deep && wide && tall && wide <= kWireTrialSide && tall <= kWireTrialSide && wide % 2 == 0 && tall % 2 == 0;
        const uint64_t bytes = fits ? uint64_t(wide) * tall * 3 / 2 : 0;
        uint8_t *const rows = bytes ? static_cast<uint8_t *>(IOMallocData(bytes)) : nullptr;
        const BroadcomBCM2712HEVC::Strips luma = { wide, tall, false }, colour = { wide, tall / 2, false };
        if (!rows) {
            why = fits ? "no memory" : "the first picture is not as it has to be";
        } else if (!luma.out(picture.luma->bytes, picture.luma->length, rows, uint64_t(wide) * tall, wide)
                   || !colour.out(picture.chroma->bytes, picture.chroma->length, rows + uint64_t(wide) * tall, uint64_t(wide) * tall / 2, wide)) {
            why = "the first picture is not as it has to be";
        } else {
            const uint64_t is = wireSum(kWireSumBegins, rows, bytes);
            if (is != sum) {
                PiError("the first picture comes to 0x%llx and not to 0x%llx", is, sum);
                why = "THE DECODER'S FIRST PICTURE IS WRONG";
            }
        }
        if (rows) IOFreeData(rows, bytes);
    }
    if (!fCore->stuck()) fCore->close(film);        // of one that is stuck the memory stays, as nobody knows whether it still writes there
    return why;
}

/// The helper does not begin
void BroadcomBCM2712HEVCDriver::leaveAlone(uint64_t reason)
{
    static const char *const kWhy[kWireReasons] = {
        "THE LAST START ENDED WHILE THE DECODER BEGAN: it is left alone in this one, and the next one tries it once more",
        "TWO STARTS ENDED WHILE THE DECODER BEGAN: it stays off until the driver is installed anew, or switched on with its install.sh",
        "the helper could not write its note to the disk, without which the decoder is not touched",
        "the helper could not read its own first picture"
    };
    if (reason < 1 || reason > uint32_t(kWireReasons) || fBegun != kWireNotBegun) return;
    PiError("%s. Films are decoded by the processor", kWhy[reason - 1]);
    setProperty("left alone", kWhy[reason - 1]);
}

/// From here on programs and the helper may come, if this says so. If not, nobody can open the driver, and what was made goes with it
bool BroadcomBCM2712HEVCDriver::go()
{
    uint32_t limit = 250, patience = 600;
    PE_parse_boot_argn("hevchelp", &limit, sizeof(limit));
    PE_parse_boot_argn("hevcwait", &patience, sizeof(patience));
    PE_parse_boot_argn("hevcsay", &fSay, sizeof(fSay));
    fHelperLimit = ticks((limit < 10 ? 10 : limit > 60000 ? 60000 : limit) * 1000000ull);
    fPatience = ticks((patience > 60000 ? 60000 : patience) * 1000000ull);
    fLock = IOLockAlloc();
    fTalkLock = IOLockAlloc();
    fJobs = static_cast<Job *>(IOMallocZero(kJobs * sizeof(Job)));
    fAnswer = static_cast<int32_t *>(IOMallocData(kWireAnswerBytes));
    if (!fLock || !fTalkLock || !fJobs || !fAnswer) return false;
    // stop() ends both, the copies' last: the other one still waits for it when it ends the films
    fCopyRunning = true;
    if (kernel_thread_start([](void *me, wait_result_t) { static_cast<BroadcomBCM2712HEVCDriver *>(me)->copies(); }, this, &fCopyThread) != KERN_SUCCESS) {
        fCopyRunning = false;
        return false;
    }
    fRunning = true;
    if (kernel_thread_start([](void *me, wait_result_t) { static_cast<BroadcomBCM2712HEVCDriver *>(me)->work(); }, this, &fThread) != KERN_SUCCESS) {
        fRunning = false;
        return false;
    }
    fReady = true;                                  // before the service for VideoToolbox is there: a program may open it at once
    fVideo = OSTypeAlloc(AppleVideoToolboxParavirtualizationDriver);
    if (!fVideo || !fVideo->init() || !fVideo->attach(this) || !fVideo->start(this)) {
        PiError("the service for VideoToolbox could not be made");
        fReady = false;
        if (fVideo) fVideo->detach(this);
        OSSafeReleaseNULL(fVideo);
        return false;
    }
    PiBasic("waits for the helper, and touches nothing before; it has %u ms for an answer", limit);
    registerService();
    return true;
}

/// The thread ends when it has nothing more to do; what waited for it is forgotten.
void BroadcomBCM2712HEVCDriver::stop(IOService *provider)
{
    if (fGuardNotifier) fGuardNotifier->remove();   // each waits for what it has called, if that is under way
    if (fNotifier) fNotifier->remove();
    fGuardNotifier = fNotifier = nullptr;
    fReady = false;
    if (fLock) {
        IOLockLock(fLock);
        fStopping = true;
        IOLockWakeup(fLock, &fJobCount, false);
        while (fRunning) IOLockSleep(fLock, &fRunning, THREAD_UNINT);
        fCopyStopping = true;
        IOLockWakeup(fLock, &fCopy, false);
        while (fCopyRunning) IOLockSleep(fLock, &fCopyRunning, THREAD_UNINT);
        IOLockUnlock(fLock);
    }
    if (fThread) thread_deallocate(fThread);
    if (fCopyThread) thread_deallocate(fCopyThread);
    fThread = fCopyThread = nullptr;
    IOService::stop(provider);
}

void BroadcomBCM2712HEVCDriver::free()
{
    if (fCore && enter()) {                         // without the guard the block is not asked to take anything back: what is mapped stays
        if (fData.made() && !fCore->stuck()) fMachine->unmake(fData);
        closeLate();
        fCore->end();
        delete fCore;
        delete fMachine;
        leave();
    } else if (!fCore) {
        delete fMachine;                            // nothing was mapped yet
    }
    if (fSupply) OSSafeReleaseNULL(fSupply->guard.service);
    delete fSupply;
    OSSafeReleaseNULL(fIOMMU);
    OSSafeReleaseNULL(fVideo);
    if (fJobs) IOFree(fJobs, kJobs * sizeof(Job));
    if (fAnswer) IOFreeData(fAnswer, kWireAnswerBytes);
    if (fLock) IOLockFree(fLock);
    if (fTalkLock) IOLockFree(fTalkLock);
    IOService::free();
}

/// The helper, or a test (Test.h), which start() refuses here. Both have to be root's
IOReturn BroadcomBCM2712HEVCDriver::newUserClient(task_t itsTask, void *securityToken, UInt32 type, OSDictionary *properties, IOUserClient **handler)
{
    const uint32_t version = wireVersion(type);
    if (!version && type != kTestConnection) return kIOReturnBadArgument;       // no other refusal may say this: the helper would ask again as an old one
    if (!fReady) return kIOReturnNotReady;          // it only looks (hevc=look, hevc=map), or a service that it needs has not come
    if (IOUserClient::clientHasPrivilege(securityToken, kIOClientPrivilegeAdministrator) != kIOReturnSuccess) return kIOReturnNotPrivileged;
    // Not taken, so it is never asked, and films are macOS's own decoder's. launchd starts it again every second: said once, and counted
    if (version && version < kWireOldest) {
        PiErrorOnce(fNumbers[kHelpersTooOld], "THE HELPER IS TOO OLD: 1.0.0d%u, and this driver needs 1.0.0d%u or newer: films are left to macOS", version, uint32_t(kWireOldest));
        return kIOReturnUnsupported;
    }
    IOUserClient *client = version ? static_cast<IOUserClient *>(OSTypeAlloc(BroadcomBCM2712HEVCHelper)) : static_cast<IOUserClient *>(OSTypeAlloc(BroadcomBCM2712HEVCTest));
    if (!client || !client->initWithTask(itsTask, securityToken, type, properties)) {
        OSSafeReleaseNULL(client);
        return kIOReturnNoMemory;
    }
    if (!client->attach(this)) {
        client->release();
        return kIOReturnInternalError;
    }
    if (!client->start(this)) {                     // there is a helper already, or the machine is no test
        client->detach(this);
        client->release();
        return kIOReturnExclusiveAccess;
    }
    *handler = client;
    return kIOReturnSuccess;
}

/// "Decoder" in the registry: the numbers as they are when somebody looks
bool BroadcomBCM2712HEVCDriver::serializeProperties(OSSerialize *serialize) const
{
    if (OSDictionary *all = OSDictionary::withCapacity(kNumbers + 16)) {
        auto put = [all](const char *name, uint64_t value) {
            if (OSNumber *number = OSNumber::withNumber(value, 64)) {
                all->setObject(name, number);
                number->release();
            }
        };
        for (uint32_t i = 0; i < kNumbers; i++) put(kNumberNames[i], uint32_t(fNumbers[i]));
        put("bytes of frames that wait", uint64_t(fHeldBytes));
        put("bytes of frames in pieces", uint64_t(fGathered));
        put("stuck", fStuck);
        put("begun", fBegun);                       // 2: works; 0: not yet, or left alone; 3: went wrong (Wire.h)
        put("surfaces kept", uint64_t(fReadyCount));
        put("bytes of surfaces kept", uint64_t(fReadyBytes));
        put("clock in Hz", fSupply ? fSupply->power.hertz() : 0);
        put("driver's version", kWireVersion);                      // the n of 1.0.0d<n>
        put("helper's version", __atomic_load_n(&fToldVersion, __ATOMIC_RELAXED));      // of the newest that worked; 0: none yet
        // What a picture costs: the decoder's two steps, and the way out of its strips into the program's surface
        StepTimes times = {};
        if (works()) fMachine->times(times);
        auto time = [&put](const char *const (&names)[3], uint64_t count, uint64_t all, uint64_t longest) {
            uint64_t whole, most;
            absolutetime_to_nanoseconds(all, &whole);
            absolutetime_to_nanoseconds(longest, &most);
            put(names[0], count);
            put(names[1], whole / 1000);
            put(names[2], most / 1000);
        };
        time({ "first steps", "first steps, us in all", "first steps, us the longest" }, times.count[0], times.ticks[0], times.longest[0]);
        time({ "second steps", "second steps, us in all", "second steps, us the longest" }, times.count[1], times.ticks[1], times.longest[1]);
        time({ "copies", "copies, us in all", "copies, us the longest" }, fCopies, fCopyTicks, fCopyLongest);
        time({ "waits for a copy", "waits for a copy, us in all", "waits for a copy, us the longest" }, fSettles, fSettleTicks, fSettleLongest);
        time({ "copies of samples", "copies of samples, us in all", "copies of samples, us the longest" }, fSamples, fSampleTicks, fSampleLongest);
        if (OSString *name = OSString::withCString(works() ? fMachine->name() : "none")) {
            all->setObject("machine", name);
            name->release();
        }
        const_cast<BroadcomBCM2712HEVCDriver *>(this)->setProperty("Decoder", all);
        all->release();
    }
    return IOService::serializeProperties(serialize);
}

// MARK: - What waits for the thread

/// The job's memory is the driver's from here on, also if there is no place for it
bool BroadcomBCM2712HEVCDriver::put(const Job &job)
{
    IOLockLock(fLock);
    const bool good = !fStopping && fJobCount < kJobs && uint64_t(fHeldBytes) + job.size <= kMostHeld && !(job.stream && job.stream->closing);
    if (good) {
        fJobs[fJobCount++] = job;
        fHeldBytes += job.size;
        if (job.client) job.client->retain();
        IOLockWakeup(fLock, &fJobCount, false);
    }
    IOLockUnlock(fLock);
    if (!good) {
        if (job.bytes) IOFreeData(job.bytes, job.size);
        add(kJobsRefused);
    }
    return good;
}

bool BroadcomBCM2712HEVCDriver::begin(AppleVideoToolboxParavirtualizationUserClient *client, const uint8_t *uuid, uint64_t request, uint8_t *bytes, uint32_t size, uint32_t at,
                              uint32_t length)
{
    Job job = { Job::kStart, client, {}, request, nullptr, bytes, size, at, length, 0, 0 };
    memcpy(job.uuid, uuid, sizeof(job.uuid));
    if (at > size || length > size - at || length > kLongestRecord) {
        IOFreeData(bytes, size);
        return false;
    }
    return put(job);
}

bool BroadcomBCM2712HEVCDriver::decode(AppleVideoToolboxParavirtualizationUserClient *, const uint8_t *uuid, uint64_t ours, Stream *stream, uint8_t *bytes, uint32_t size,
                               uint32_t at, uint32_t length, uint32_t entered, uint32_t lost)
{
    Job job = { Job::kFrame, nullptr, {}, ours, stream, bytes, size, at, length, entered, lost };
    memcpy(job.uuid, uuid, sizeof(job.uuid));
    if (at > size || length > size - at || length > kWireMostData) {
        IOFreeData(bytes, size);
        return false;
    }
    if (!put(job)) return false;
    add(kFramesTaken);
    return true;
}

void BroadcomBCM2712HEVCDriver::show(Stream *stream)
{
    IOLockLock(fLock);
    if (!fStopping) stream->arrived = true;         // after that the thread ends all films itself, and this one may have gone
    IOLockWakeup(fLock, &fJobCount, false);
    IOLockUnlock(fLock);
}

void BroadcomBCM2712HEVCDriver::resume(Stream *stream, uint64_t ours)
{
    IOLockLock(fLock);
    if (!fStopping && stream->awaiting && stream->awaited == ours) {
        stream->awaiting = stream->arrived = false;
        IOLockWakeup(fLock, &fJobCount, false);
    }
    IOLockUnlock(fLock);
}

void BroadcomBCM2712HEVCDriver::close(Stream *stream)
{
    IOLockLock(fLock);
    if (!fStopping) stream->closing = true;
    IOLockWakeup(fLock, &fJobCount, false);
    IOLockUnlock(fLock);
}

/// With the lock held: the next thing to do. First a film that has ended, as its memory is wanted by others; then a picture whose surface has come; then
/// the oldest start, or else the oldest frame of a film that does not wait for a surface. Within a film the frames keep their order.
bool BroadcomBCM2712HEVCDriver::pick(Job &job)
{
    for (Stream **place = &fStreams; *place; place = &(*place)->next) {
        Stream *stream = *place;
        if (!stream->closing) continue;
        *place = stream->next;
        uint32_t kept = 0;
        for (uint32_t i = 0; i < fJobCount; i++) {
            if (fJobs[i].stream == stream) forget(fJobs[i]);
            else fJobs[kept++] = fJobs[i];
        }
        fJobCount = kept;
        job = { Job::kClose, nullptr, {}, 0, stream, nullptr, 0, 0, 0, 0, 0 };
        return true;
    }
    for (Stream *stream = fStreams; stream; stream = stream->next) {
        if (!stream->awaiting || !stream->arrived) continue;
        stream->arrived = false;
        job = { Job::kShow, nullptr, {}, stream->awaited, stream, nullptr, 0, 0, 0, 0, 0 };
        return true;
    }
    const uint32_t place = fOrder.next(fJobCount, [this](uint32_t i) { return fJobs[i].kind == Job::kStart; },
                                       [this](uint32_t i) { return fJobs[i].kind != Job::kFrame || !fJobs[i].stream->awaiting; });
    if (place < fJobCount) {
        job = fJobs[place];
        fJobCount--;
        for (uint32_t k = place; k < fJobCount; k++) fJobs[k] = fJobs[k + 1];
        return true;
    }
    return false;
}

/// A job that is over, or that nobody wants any more: its memory goes. With or without the lock
void BroadcomBCM2712HEVCDriver::forget(Job &job)
{
    if (job.bytes) IOFreeData(job.bytes, job.size);
    OSAddAtomic64(-SInt64(job.size), &fHeldBytes);
    job.bytes = nullptr;
    job.size = 0;
}

// MARK: - The thread

void BroadcomBCM2712HEVCDriver::work()
{
    IOLockLock(fLock);
    for (;;) {
        Job job;
        bool has;
        while (!(has = pick(job)) && !fStopping) IOLockSleep(fLock, &fJobCount, THREAD_UNINT);
        if (!has) break;
        IOLockUnlock(fLock);
        switch (job.kind) {
            case Job::kStart: runStart(job); break;
            case Job::kFrame: runFrame(job); break;
            case Job::kShow: present(*job.stream); break;
            case Job::kClose: end(job.stream); break;
        }
        forget(job);
        if (job.client) job.client->release();
        // Without memory for the decoder every frame would fail. So no further film is taken, and macOS decodes them
        if (!fStuck && works() && fMachine->silent()) {
            fStuck = true;
            add(kStuck);
            PiError("THE DECODER IS NOT USED AGAIN: its IOMMU does not answer any more");
        }
        IOLockLock(fLock);
    }
    // Frames of films that wait for a surface are left, and whatever films there are: their sessions are gone, or go with the driver
    for (uint32_t i = 0; i < fJobCount; i++) forget(fJobs[i]);
    fJobCount = 0;
    while (Stream *stream = fStreams) {
        fStreams = stream->next;
        IOLockUnlock(fLock);
        end(stream);
        IOLockLock(fLock);
    }
    fRunning = false;
    IOLockWakeup(fLock, &fRunning, false);
    IOLockUnlock(fLock);
    thread_terminate(current_thread());
}

/// A film's start: the helper reads its record and says whether it is ours, and how large. The program's connection has the answer from here.
void BroadcomBCM2712HEVCDriver::runStart(Job &job)
{
    Stream *stream = nullptr;                       // before the decoder has begun there is none, and the film is macOS's own decoder's
    if (!job.client->starting(job.uuid, job.ours)) {   // its session has gone, or was refused as its time was over: nobody waits for it
        add(kStartsRefused);
        IOLockLock(fLock);
        fOrder.dropped();
        IOLockUnlock(fLock);
        return;
    }
    if (!fStuck && works()) {
        const uint32_t number = ++fNextFilm;
        const Asked asked = ask({ kWireMagic, kWireStart, number, 0, 0, 0, job.length, 0 }, nullptr, job.bytes + job.at, fHelperLimit);
        if (asked.good && asked.outcome == kWireStarted && asked.numberCount == kWireStartWords && asked.stateWords) {
            const int32_t *n = asked.numbers;
            const bool sane = n[kWireCodedWidth] >= 8 && n[kWireCodedWidth] <= 4096 && n[kWireCodedHeight] >= 8 && n[kWireCodedHeight] <= 2304
                && n[kWireShownWidth] >= 2 && n[kWireShownWidth] <= n[kWireCodedWidth] && n[kWireShownHeight] >= 2 && n[kWireShownHeight] <= n[kWireCodedHeight]
                && n[kWireShownWidth] % 2 == 0 && n[kWireShownHeight] % 2 == 0 && (n[kWireDeep] == 0 || n[kWireDeep] == 1) && (n[kWireFull] == 0 || n[kWireFull] == 1);
            stream = sane ? new Stream : nullptr;
            if (stream) {
                stream->number = number;
                stream->width = uint32_t(n[kWireShownWidth]);
                stream->height = uint32_t(n[kWireShownHeight]);
                stream->deep = n[kWireDeep] != 0;
                stream->full = n[kWireFull] != 0;
                stream->client = job.client;
                memcpy(stream->uuid, job.uuid, sizeof(stream->uuid));
                if (!keep(*stream, asked)) {
                    delete stream;
                    stream = nullptr;
                }
            }
        }
    }
    // The first film that is there takes the clock up, and the last takes it down again (end()). If the firmware will not, the film is not ours, and macOS decodes it
    if (stream && fSupply && !fSupply->power.fast(true)) {
        PiError("the decoder's clock did not come to its rate: this film is left to macOS");
        clockSaid();
        add(kNoClock);
        if (stream->state) IOFreeData(stream->state, stream->stateWords * sizeof(int32_t));
        delete stream;
        stream = nullptr;
    }
    if (stream) {
        stream->client->retain();
        IOLockLock(fLock);
        stream->next = fStreams;
        fStreams = stream;
        IOLockUnlock(fLock);
        add(kStreams);
    }
    const bool taken = job.client->started(job.uuid, job.ours, stream, stream ? stream->width : 0, stream ? stream->height : 0, stream ? stream->format() : 0);
    add(taken ? kStarts : kStartsRefused);
    if (stream && !taken) close(stream);            // nobody names it: the thread ends it next
}

/// One frame, from its coded bytes to the picture in the decoder's buffers; and on into the surface, if that is there already.
void BroadcomBCM2712HEVCDriver::runFrame(Job &job)
{
    using namespace hevc;
    Stream &stream = *job.stream;
    // Those that were lost on the way here came before this one, and before its jump
    stream.lost |= job.lost;
    if (job.lost & kLostKey) stream.entered = 0;
    // A jump counts also if its first frame is not wanted any more, or the helper does not come to it: then for the next one
    if (job.entered && stream.entered != kWireEntered) stream.entered = job.entered;
    const uint32_t units = lostUnits(job.bytes + job.at, job.length, stream.stateWords > kLengthSize ? uint32_t(stream.state[kLengthSize]) : 0);
    // Only a session that has ended leaves a frame here that nobody waits for, and no other comes behind it. Were it ever otherwise, the next one would know
    if (!stream.client->working(stream.uuid, job.ours)) {
        stream.lost |= units;
        add(kFramesGone);
        return;
    }
    // What the parser would only refuse, nobody is asked for, and nobody waits
    const bool useless = !fStuck && lostUseless(stream.lost, units);
    Result result = useless ? Result::damaged : Result::failed;
    const Asked asked = fStuck || useless ? Asked{} : askFrame(stream, job);
    // What the helper made of the film counts from now on, whatever becomes of this frame. If it made nothing of it, the next one has to know what was in it
    const bool kept = asked.good && asked.stateWords && keep(stream, asked);
    if (kept) {
        if (stream.lost) add(kLossTold);
        stream.lost = 0;
    } else if (!fStuck) {
        stream.lost |= units;
        if (!useless) add(kUnread);
        // The jump was to this one. If a key picture is lost with it, that says all that the jump would, and also that something is missing. That only its time went back means nothing to another
        if (stream.entered == kWireWentBack || (units & kLostKey)) stream.entered = 0;
    }
    if (kept && stream.entered) {
        add(stream.entered == kWireEntered ? kJumps : kWentBack);
        stream.entered = 0;
    }
    if (!asked.good) {                              // counted where it was asked
    } else if (asked.stateWords && !kept) {
        add(kNoMemory);
    } else if (asked.outcome == kWireSkip && kept) {
        add(kSkipped);
        result = Result::none;
    } else if (asked.outcome != kWireDecode || !kept || asked.numberCount < Picture::words) {
        add(kRefusedByParser);
        // Broken, or made from a picture that is not there (HEVCHelper/Parser/Refusal.swift: below 200); any other answer is the helper's fault or ours
        if (asked.outcome >= kWireRefused && asked.outcome < kWireRefused + 200) result = Result::damaged;
    } else if (!enter()) {
        add(kNoGuard);
    } else if (!room(job.length)) {
        leave();
        add(kNoMemory);
    } else {
        // The surface can come while the decoder works. A picture that the film or the program does not want shown is decoded all the same: later ones refer to it
        const bool shown = asked.numbers[Picture::PicOutputFlag] != 0 && stream.client->wantsSurface(stream.uuid, job.ours);
        bcopy(job.bytes + job.at, fData.bytes, job.length);
        BroadcomBCM2712HEVC::Decoded picture;
        closeLate();
        const Outcome outcome = fCore->decode(stream.film, asked.numbers, asked.numberCount, fData.address, job.length, picture);
        leave();
        answered(fCore->answers(), outcome, stream);
        switch (outcome) {
            case Outcome::decoded:
                if (!shown) {
                    result = Result::none;
                    break;
                }
                IOLockLock(fLock);
                stream.picture = picture;
                stream.left = 2 * uint32_t(asked.numbers[Picture::conf_win_left_offset]);
                stream.top = 2 * uint32_t(asked.numbers[Picture::conf_win_top_offset]);
                stream.awaiting = true;
                stream.arrived = false;
                stream.awaited = job.ours;
                IOLockUnlock(fLock);
                present(stream);
                return;
            case Outcome::refused: add(kRefusedByCore); break;
            case Outcome::changed: add(kChanged); break;
            case Outcome::lost: add(kLost); result = Result::damaged; break;
            case Outcome::strange: add(kStrange); result = Result::damaged; break;
            case Outcome::memory: add(kNoMemory); break;
            case Outcome::never: add(kNever); break;
            case Outcome::stuck:
                add(kStuck);
                fStuck = true;
                PiError("THE DECODER IS NOT USED AGAIN: it did not answer, or not as it is known to%s%s", fMachine->fault() ? ": " : "", fMachine->fault() ? fMachine->fault() : "");
                break;
        }
    }
    add(result == Result::none ? kNoPicture : kFramesFailed);
    settle();                                       // the frame before has its answer first
    stream.client->done(stream.uuid, job.ours, result, nullptr);
}

/// The film's next frame, for the helper. The process keeps nothing that this driver has not, so if it goes before it has taken the question, the next one is asked the same, once. Not if it had
/// taken it: it may have died of it, and then the next one would, too, and launchd starts the one after that only a second later, for all films (Talk::diedOfIt).
/// One thread serves all films, so one that waits holds up the others. A frame may wait for `fPatience`, shared by the films that are open, but never less than a helper's usual time; the
/// one behind a frame that took longer than that has only the usual time. A film's start goes before all frames (pick()): so it waits for one of these at most, and has its answer in time:
/// Video.cpp refuses it after 900 ms, and VideoToolbox gives up after 1.1 s.
/// A film of which three frames in a row have each cost a helper is asked for once a second at most. That there is no helper is no film's fault, and does not count.
BroadcomBCM2712HEVCDriver::Asked BroadcomBCM2712HEVCDriver::askFrame(Stream &stream, const Job &job)
{
    const uint64_t began = mach_absolute_time();
    if (stream.guilty >= kGuilty && began - stream.failed < ticks(1000000000)) return Asked{};
    uint32_t films = 0;
    IOLockLock(fLock);
    for (const Stream *one = fStreams; one; one = one->next) films += !one->closing;
    IOLockUnlock(fLock);
    const bool patient = !stream.waited;
    const uint64_t part = fPatience / (films ? films : 1), limit = patient && part > fHelperLimit ? part : fHelperLimit;
    const WireRequest request = { kWireMagic, kWireFrame, stream.number, stream.frames++, stream.entered, stream.stateWords, job.length, stream.lost };
    Asked asked = ask(request, stream.state, job.bytes + job.at, limit);
    uint64_t took = mach_absolute_time() - began;
    if (!asked.good && asked.gone && patient && took < limit) {
        IOLockLock(fLock);
        const bool over = stream.closing || fStopping;
        IOLockUnlock(fLock);
        if (!over) {
            add(kAskedAgain);
            asked = ask(request, stream.state, job.bytes + job.at, limit - took);
            took = mach_absolute_time() - began;
        }
    }
    // One that was given only the usual time has kept it, whatever the clock says after this thread has come to run again
    stream.waited = took > fHelperLimit && !(asked.good && !patient);
    if (asked.good) stream.guilty = 0;
    if (asked.held) {
        stream.guilty += stream.guilty < kGuilty;
        stream.failed = mach_absolute_time();
    }
    return asked;
}

/// Until no copy is under way
void BroadcomBCM2712HEVCDriver::settle()
{
    IOLockLock(fLock);
    if (fCopy.surface) {
        const uint64_t began = mach_absolute_time();
        while (fCopy.surface) IOLockSleep(fLock, &fCopy, THREAD_UNINT);
        const uint64_t took = mach_absolute_time() - began;
        fSettles++, fSettleTicks += took;
        if (took > fSettleLongest) fSettleLongest = took;
    }
    IOLockUnlock(fLock);
}

/// The copies' thread. It touches no register and needs no guard
void BroadcomBCM2712HEVCDriver::copies()
{
    IOLockLock(fLock);
    for (;;) {
        // While surfaces are kept ready somebody has to look now and then whether they are still wanted
        while (!fCopy.surface && !fCopyStopping) {
            if (!fReadyCount) IOLockSleep(fLock, &fCopy, THREAD_UNINT);
            else if (IOLockSleepDeadline(fLock, &fCopy, mach_absolute_time() + ticks(kReadyFor / 4 * 1000000ull), THREAD_UNINT) == THREAD_TIMED_OUT) tidy();
        }
        if (!fCopy.surface) break;
        IOLockUnlock(fLock);
        if (fCopySlow) IOSleep(fCopySlow);
        const uint64_t began = mach_absolute_time();
        const bool good = copyOut(fCopy);
        const uint64_t took = mach_absolute_time() - began;
        fCopies++, fCopyTicks += took;
        if (took > fCopyLongest) fCopyLongest = took;
        fCopy.surface->release();
        add(good ? kPictures : kNotShown);
        if (!good) add(kFramesFailed);
        fCopy.stream->client->done(fCopy.stream->uuid, fCopy.ours, good ? Result::picture : Result::failed, fCopy.name);
        IOLockLock(fLock);
        fCopy = Copy();
        IOLockWakeup(fLock, &fCopy, false);
        tidy();                                     // another film may stand still while this one plays
    }
    fCopyRunning = false;
    IOLockWakeup(fLock, &fCopyRunning, false);
    IOLockUnlock(fLock);
    thread_terminate(current_thread());
}

/// A decoded picture on its way into its surface, if that has come. If not, the film waits: show() or resume() of the program's connection follows.
/// In every case the picture before is through: behind this the film's next one may be decoded, and only the newest is safe then.
void BroadcomBCM2712HEVCDriver::present(Stream &stream)
{
    settle();
    IOLockLock(fLock);
    const bool waits = stream.awaiting;
    const uint64_t ours = stream.awaited;
    IOLockUnlock(fLock);
    if (!waits) return;                             // given up meanwhile
    IOSurface *surface = nullptr;
    uint8_t picture[16];
    const auto has = stream.client->take(stream.uuid, ours, surface, picture);
    if (has == AppleVideoToolboxParavirtualizationUserClient::Surface::notYet) {
        add(kWaitedForSurface);
        return;
    }
    IOLockLock(fLock);
    if (has == AppleVideoToolboxParavirtualizationUserClient::Surface::there) {
        fCopy = { &stream, ours, surface, {}, stream.picture, stream.left, stream.top };
        memcpy(fCopy.name, picture, sizeof(picture));
        IOLockWakeup(fLock, &fCopy, false);
    }
    if (stream.awaited == ours) stream.awaiting = stream.arrived = false;
    IOLockUnlock(fLock);
}

/// A film's end: what it had on the decoder goes back, unless the decoder is stuck
void BroadcomBCM2712HEVCDriver::end(Stream *stream)
{
    settle();                                       // its last picture may be on its way out
    for (Ready &ready : stream->ready) letGo(ready);
    const bool guarded = enter();
    if (guarded) {
        fCore->close(stream->film);
        closeLate();
        leave();
    } else {
        add(kNoGuard);
    }
    IOLockLock(fLock);
    const bool last = fStreams == nullptr;
    IOLockUnlock(fLock);
    // Also after a decoder that is stuck: this asks the firmware, and touches no register of the decoder's
    if (last && fSupply && !fSupply->power.fast(false)) {
        PiError("the decoder's clock did not go back to its slow rate");
        clockSaid();
    }
    if (stream->state) IOFreeData(stream->state, stream->stateWords * sizeof(int32_t));
    stream->state = nullptr;
    OSSafeReleaseNULL(stream->client);
    if (guarded) {
        delete stream;
    } else {                                        // its memory on the decoder goes when the guard is to be had again: with the next frame, or the next film's end
        stream->next = fLate;
        fLate = stream;
    }
    add(kFilmsEnded);
}

/// With the guard set
void BroadcomBCM2712HEVCDriver::closeLate()
{
    while (Stream *stream = fLate) {
        fLate = stream->next;
        fCore->close(stream->film);
        delete stream;
    }
}

/// Memory for a frame's coded bytes where the decoder reads them
bool BroadcomBCM2712HEVCDriver::room(uint32_t bytes)
{
    const uint64_t whole = (uint64_t(bytes) + 0xfffff) & ~0xfffffull;
    if (fData.made() && fData.length >= whole) return true;
    if (fData.made()) fMachine->unmake(fData);
    fData = Buffer();
    return fMachine->make(whole, Use::data, fData) && fData.made() && fData.length >= whole && (fData.address & 63) == 0;
}

/// The film's state as the helper gave it, in memory of the stream's own
bool BroadcomBCM2712HEVCDriver::keep(Stream &stream, const Asked &asked)
{
    if (asked.stateWords != stream.stateWords) {
        int32_t *fresh = static_cast<int32_t *>(IOMallocData(asked.stateWords * sizeof(int32_t)));
        if (!fresh) return false;
        if (stream.state) IOFreeData(stream.state, stream.stateWords * sizeof(int32_t));
        stream.state = fresh;
        stream.stateWords = asked.stateWords;
    }
    bcopy(asked.state, stream.state, asked.stateWords * sizeof(int32_t));
    return true;
}

/// The surface goes back to whoever else has it
void BroadcomBCM2712HEVCDriver::letGo(Ready &ready)
{
    if (!ready.surface) return;
    OSAddAtomic64(-SInt64(ready.memory->getLength()), &fReadyBytes);
    OSDecrementAtomic(&fReadyCount);
    ready.map->release();
    ready.memory->complete(kIODirectionInOut);
    ready.memory->release();
    ready.surface->release();
    ready = Ready();
}

/// On the copies' thread, with the driver's lock, which is given up while a surface goes: every surface that was not used for a while. Films that have ended are not
/// among the driver's any more, end() has them for itself
void BroadcomBCM2712HEVCDriver::tidy()
{
    const uint64_t now = mach_absolute_time(), old = ticks(kReadyFor * 1000000ull);
    for (bool more = true; more;) {
        more = false;
        for (Stream *stream = fStreams; stream; stream = more ? nullptr : stream->next) {        // after `more` the film itself may have gone
            for (Ready &one : stream->ready) {
                if (!one.surface || now - one.last < old) continue;
                Ready gone = one;
                one = Ready();
                IOLockUnlock(fLock);
                letGo(gone);
                IOLockLock(fLock);
                more = true;                        // the list may be another one by now
                break;
            }
        }
    }
}

/// The surface's memory, wired and mapped: as it was kept from an earlier picture, or made so now. `once`: where it is if it is not to be kept; the caller lets it go
/// after the copy. nullptr: its memory could not be wired, or not be mapped
Ready *BroadcomBCM2712HEVCDriver::readyFor(Stream &stream, IOSurface *surface, IOMemoryDescriptor *memory, uint64_t needed, Ready &once)
{
    const uint64_t now = mach_absolute_time();
    Ready *place = nullptr, *found = nullptr;
    for (Ready &one : stream.ready) {
        if (one.surface && one.surface == surface && (one.memory != memory || one.map->getLength() < memory->getLength())) letGo(one);       // it has other memory than it had
        if (one.surface && one.surface == surface) found = &one;
        if (!one.surface && !place) place = &one;
    }
    if (found) {
        found->last = now;
        add(kFoundReady);
        return found;
    }
    const bool keeps = OSDynamicCast(IOBufferMemoryDescriptor, memory) && OSAddAtomic64(0, &fReadyBytes) + SInt64(memory->getLength()) <= SInt64(kMostReady);
    if (keeps && !place) {
        place = &stream.ready[0];
        for (Ready &one : stream.ready) if (one.last < place->last) place = &one;
        letGo(*place);
    }
    if (!keeps) place = &once;
    if (memory->prepare(kIODirectionInOut) != kIOReturnSuccess) return nullptr;                      // wires it, so that it stays for the copy
    IOMemoryMap *map = memory->createMappingInTask(kernel_task, 0, kIOMapAnywhere);
    if (!map || map->getLength() < memory->getLength()) {
        OSSafeReleaseNULL(map);
        memory->complete(kIODirectionInOut);
        return nullptr;
    }
    surface->retain();
    memory->retain();
    *place = { surface, memory, map, now };
    OSAddAtomic64(SInt64(memory->getLength()), &fReadyBytes);
    OSIncrementAtomic(&fReadyCount);
    add(kMadeReady);
    // Each page once
    uint8_t *const base = reinterpret_cast<uint8_t *>(map->getVirtualAddress());
    for (uint64_t at = 0; at < needed; at += PAGE_SIZE) {
        volatile uint8_t *const byte = base + at;
        *byte = *byte;
    }
    return place;
}

/// Out of the decoder's strips into the program's surface: the part of the picture that the film shows. Everything that the surface says of itself comes from
/// the program, so it is checked first: nothing is written outside of its memory.
bool BroadcomBCM2712HEVCDriver::copyOut(const Copy &copy)
{
    Stream &stream = *copy.stream;
    IOSurface *const surface = copy.surface;
    using BroadcomBCM2712HEVC::Strips;
    const BroadcomBCM2712HEVC::Shape &shape = copy.picture.shape;
    const uint32_t sample = stream.deep ? 2 : 1, rows[2] = { stream.height, stream.height / 2 }, width = stream.width * sample;
    if (!copy.picture.luma || !copy.picture.chroma || (shape.deep != 0) != stream.deep) return false;
    IOMemoryDescriptor *memory = surface->getMemoryDescriptor();
    bool good = memory && surface->getPixelFormat() == stream.format() && surface->getPlaneCount() == 2
        && surface->getAllocOffset() == 0 && memory->getLength() <= 0x4000000;                     // prepare() wires all of it
    uint64_t offset[2] = {}, stride[2] = {}, size[2] = {}, needed = 0;
    for (uint32_t p = 0; good && p < 2; p++) {
        offset[p] = surface->getPlaneOffset(p);
        stride[p] = surface->getPlaneBytesPerRow(p);
        uint64_t end = 0;
        good = surface->getCompressionTypeOfPlane(p) == 0 && surface->getPlaneHeight(p) >= rows[p] && stride[p] >= width && offset[p] % 2 == 0 && stride[p] % 2 == 0
            && !os_mul_overflow(stride[p], uint64_t(rows[p]), &size[p]) && !os_add_overflow(offset[p], size[p], &end)
            && end <= surface->getAllocSize() && end <= memory->getLength();
        if (end > needed) needed = end;
    }
    // A surface with much more memory than the picture needs is no good: all of it is wired while the picture is copied
    good = good && memory->getLength() <= 2 * needed + 0x100000;
    if (!good || surface->lockSurface(0, nullptr) != kIOReturnSuccess) return false;
    Ready once = {};
    const Ready *const ready = readyFor(stream, surface, memory, needed, once);
    uint8_t *const base = ready ? reinterpret_cast<uint8_t *>(ready->map->getVirtualAddress()) : nullptr;
    good = base && (!stream.deep || reinterpret_cast<uintptr_t>(base) % 2 == 0);
    if (good) {
        const Strips luma = { shape.width, shape.height, stream.deep }, colour = { shape.width / 2 * 2, shape.height / 2, stream.deep };
        const BroadcomBCM2712HEVC::Buffer &first = *copy.picture.luma, &second = *copy.picture.chroma;
        const uint64_t began = mach_absolute_time();
        if (stream.deep) {
            good = luma.out(first.bytes, first.length, copy.left, copy.top, stream.width, rows[0], reinterpret_cast<uint16_t *>(base + offset[0]), size[0] / 2, stride[0] / 2, 6)
                && colour.out(second.bytes, second.length, copy.left, copy.top / 2, stream.width, rows[1], reinterpret_cast<uint16_t *>(base + offset[1]), size[1] / 2,
                              stride[1] / 2, 6);
        } else {
            good = luma.out(first.bytes, first.length, copy.left, copy.top, stream.width, rows[0], base + offset[0], size[0], stride[0])
                && colour.out(second.bytes, second.length, copy.left, copy.top / 2, stream.width, rows[1], base + offset[1], size[1], stride[1]);
        }
        const uint64_t took = mach_absolute_time() - began;
        fSamples++, fSampleTicks += took;
        if (took > fSampleLongest) fSampleLongest = took;
    }
    letGo(once);
    surface->unlockSurface(0, nullptr);
    return good;
}

// MARK: - The helper

/// One question to the helper, and its answer in a copy of ours. Waits for the helper, but not longer than `limit`; one that is late is ended, as nothing
/// can be sent while it has the memory of a message.
BroadcomBCM2712HEVCDriver::Asked BroadcomBCM2712HEVCDriver::ask(WireRequest request, const int32_t *state, const uint8_t *data, uint64_t limit)
{
    const uint32_t stateWords = request.stateWords, dataBytes = request.dataBytes;
    Asked asked = {};
    // A helper that is not there may just be starting again: a short wait for it, whatever time it has to answer
    const uint64_t began = mach_absolute_time(), absent = ticks(250000000), deadline = began + limit, comes = began + (limit > fHelperLimit || absent > limit ? limit : absent);
    const uint32_t length = uint32_t(sizeof(WireRequest)) + 4 * stateWords + dataBytes;
    if (stateWords > uint32_t(kWireMostState) || dataBytes > uint32_t(kWireMostData)) return asked;
    add(kAsked);
    IOLockLock(fTalkLock);
    int woken = THREAD_AWAKENED;
    while (!fTalk.canSend() && woken != THREAD_TIMED_OUT) woken = IOLockSleepDeadline(fTalkLock, &fTalk, fTalk.hasHelper() ? deadline : comes, THREAD_UNINT);
    if (!fTalk.canSend()) {
        add(fTalk.hasHelper() ? kHelperLate : kNoHelper);
        if (fTalk.hasHelper()) endHelper();
        else asked.gone = true;
        IOLockUnlock(fTalkLock);
        return asked;
    }
    // One that came only now is not asked what it has no time for, and is not ended for that: launchd would start the next one only a second later
    if (mach_absolute_time() + fHelperLimit / 4 > deadline) {
        add(kNoHelper);
        asked.gone = true;
        IOLockUnlock(fTalkLock);
        return asked;
    }
    uint8_t *const message = static_cast<uint8_t *>(fHelper->fMessages->getBytesNoCopy());
    Shared::put(message, &request, sizeof(request));
    if (stateWords) Shared::put(message + sizeof(request), state, 4 * stateWords);
    if (dataBytes) Shared::put(message + sizeof(request) + 4 * stateWords, data, dataBytes);
    fAnswerBytes = 0;
    fTalk.send(length);
    IOLockWakeup(fTalkLock, fHelper, false);
    woken = THREAD_AWAKENED;
    while (fTalk.isOpen() && woken != THREAD_TIMED_OUT) woken = IOLockSleepDeadline(fTalkLock, &fTalk, deadline, THREAD_UNINT);
    if (fTalk.isOpen()) {
        // It may still be starting, and has not come to its first call: then its memory is free, and it can stay
        // It has its connection long before that call, as the decoder begins in between, and its note goes to the disk
        const bool starts = fTalk.isWaitingToBeTaken() && mach_absolute_time() - fHelper->fSince < (fHelper->fCame ? fHelperLimit : ticks(20000000000));
        asked.held = !fTalk.isWaitingToBeTaken();
        fTalk.giveUp();
        add(kHelperLate);
        if (!starts) endHelper();
    } else if (fTalk.end() == Talk::End::good && fAnswerBytes >= sizeof(WireAnswer)) {
        // The helper's own call has looked at the head of the copy: the lengths in it are the copy's
        const WireAnswer *head = reinterpret_cast<const WireAnswer *>(fAnswer);
        asked = { true, false, false, head->outcome, fAnswer + 4, fAnswer + 4 + head->pictureWords, head->pictureWords, head->stateWords };
    } else {
        const bool bad = fTalk.end() == Talk::End::bad;
        asked.held = !bad && fTalk.diedOfIt();
        asked.gone = !bad && !asked.held;
        add(bad ? kHelperBad : kNoHelper);
    }
    IOLockUnlock(fTalkLock);
    return asked;
}

/// With the lock of the talk: a helper that keeps a message for too long is killed, so that the next one can take its place.
void BroadcomBCM2712HEVCDriver::endHelper()
{
    if (!fHelper) return;
    add(kHelpersEnded);
    proc_signal(fHelper->fProcess, SIGKILL);
    fTalk.dismiss();
}

OSDefineMetaClassAndStructors(BroadcomBCM2712HEVCHelper, IOUserClient)

bool BroadcomBCM2712HEVCHelper::initWithTask(task_t owner, void *securityToken, UInt32 type, OSDictionary *properties)
{
    if (!IOUserClient::initWithTask(owner, securityToken, type, properties) || owner != current_task()) return false;
    fTask = owner;
    fProcess = proc_selfpid();
    fVersion = wireVersion(type);
    // The kernel's own lock would be held while the helper waits, and then nobody could close its connection. Ours is enough
    setProperty(kIOUserClientDefaultLockingKey, kOSBooleanFalse);
    setProperty(kIOUserClientDefaultLockingSetPropertiesKey, kOSBooleanFalse);
    setProperty(kIOUserClientDefaultLockingSingleThreadExternalMethodKey, kOSBooleanFalse);
    fMessages = shared(kWireMessageBytes);
    fAnswers = shared(kWireAnswerBytes);
    return fMessages && fAnswers;
}

bool BroadcomBCM2712HEVCHelper::start(IOService *provider)
{
    BroadcomBCM2712HEVCDriver *const driver = OSDynamicCast(BroadcomBCM2712HEVCDriver, provider);
    if (!driver || !IOUserClient::start(provider)) return false;
    IOLockLock(driver->fTalkLock);
    const bool alone = driver->fTalk.attach(this);
    if (alone) {
        driver->fHelper = this;
        fSince = mach_absolute_time();
        IOLockWakeup(driver->fTalkLock, &driver->fTalk, false);
    }
    IOLockUnlock(driver->fTalkLock);
    if (!alone) {
        IOUserClient::stop(provider);
        return false;
    }
    driver->retain();                               // a call may still be under way when it is terminated
    fDriver = driver;
    driver->add(kHelpers);
    return true;
}

/// The end of the connection, from whatever side it comes. Whoever sleeps on it wakes up.
void BroadcomBCM2712HEVCHelper::leave()
{
    if (!fDriver) return;
    IOLockLock(fDriver->fTalkLock);
    if (!fClosed) {
        fClosed = true;
        fDriver->fTalk.detach(this);
        if (fDriver->fHelper == this) fDriver->fHelper = nullptr;
        IOLockWakeup(fDriver->fTalkLock, this, false);
        IOLockWakeup(fDriver->fTalkLock, &fDriver->fTalk, false);
    }
    IOLockUnlock(fDriver->fTalkLock);
}

/// Also when the process ends, however it ends
IOReturn BroadcomBCM2712HEVCHelper::clientClose()
{
    leave();
    terminate();
    return kIOReturnSuccess;
}

bool BroadcomBCM2712HEVCHelper::willTerminate(IOService *provider, IOOptionBits options)
{
    leave();
    return IOUserClient::willTerminate(provider, options);
}

void BroadcomBCM2712HEVCHelper::free()
{
    leave();
    OSSafeReleaseNULL(fMessages);
    OSSafeReleaseNULL(fAnswers);
    OSSafeReleaseNULL(fDriver);
    IOUserClient::free();
}

IOReturn BroadcomBCM2712HEVCHelper::clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory)
{
    if (current_task() != fTask) return kIOReturnNotPermitted;
    IOBufferMemoryDescriptor *const which = type == kWireMessageMemory ? fMessages : type == kWireAnswerMemory ? fAnswers : nullptr;
    if (!which) return kIOReturnBadArgument;
    which->retain();
    *memory = which;
    *options = which == fAnswers ? 0 : IOOptionBits(kIOMapReadOnly);
    return kIOReturnSuccess;
}

IOReturn BroadcomBCM2712HEVCHelper::externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *, OSObject *, void *)
{
    static const IOExternalMethodDispatch kAll[] = {
        { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<BroadcomBCM2712HEVCHelper *>(me)->next(a); }, 2, 0, 2, 0 },
        { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<BroadcomBCM2712HEVCHelper *>(me)->begin(a); }, 2, 0, 2, 0 },
        { [](OSObject *me, void *, IOExternalMethodArguments *a) { static_cast<BroadcomBCM2712HEVCHelper *>(me)->fDriver->leaveAlone(a->scalarInput[0]); return kIOReturnSuccess; }, 1, 0, 0, 0 },
    };
    // An asynchronous call would leave us a right to its port
    if (selector >= sizeof(kAll) / sizeof(kAll[0]) || arguments->asyncWakePort != MACH_PORT_NULL) return kIOReturnBadArgument;
    if (current_task() != fTask) return kIOReturnNotPermitted;
    IOExternalMethodDispatch method = kAll[selector];
    return IOUserClient::externalMethod(selector, arguments, &method, this, nullptr);
}

/// kWireBegin. The process has given up nothing yet, and comes with nothing but what was built into it: no film's bytes. Afterwards it is root no more
IOReturn BroadcomBCM2712HEVCHelper::begin(IOExternalMethodArguments *arguments)
{
    const uint64_t length = arguments->scalarInput[0];
    if (length > uint64_t(kWireAnswerBytes) || length % 4 != 0) return kIOReturnBadArgument;
    // The first of a helper's calls: whatever it asks later is no other helper's question
    if (OSCompareAndSwap(0, 1, &fAskedBefore)) fEarlier = uint32_t(OSIncrementAtomic(&fDriver->fAsked));
    arguments->scalarOutput[1] = fEarlier;
    // Whoever comes to it first has the answer's copy to itself; the process may have more threads than one
    if (length && OSCompareAndSwap(kWireNotBegun, kWireBegins, &fDriver->fBegun)) {
        Shared::fetch(fDriver->fAnswer, fAnswers->getBytesNoCopy(), length);
        fDriver->begin(length, arguments->scalarInput[1]);
    }
    arguments->scalarOutput[0] = fDriver->fBegun;
    return fDriver->fEnds ? kIOReturnNotResponding : kIOReturnSuccess;      // then the note stays as it is, for the next start
}

/// The helper: here is my answer, what is next? Its answer is copied here, and only the copy is looked at: the process can change its own at any time.
IOReturn BroadcomBCM2712HEVCHelper::next(IOExternalMethodArguments *arguments)
{
    const uint64_t answered = arguments->scalarInput[0], length = arguments->scalarInput[1];
    // Its first call: now it has its memory and its sandbox, and works. The next one of the same version, after this one was ended, is not worth a line
    if (__atomic_exchange_n(&fDriver->fToldVersion, fVersion, __ATOMIC_RELAXED) != fVersion) PiBasic("the helper is 1.0.0d%u, the driver 1.0.0d%u", fVersion, uint32_t(kWireVersion));
    IOLock *const lock = fDriver->fTalkLock;
    Talk &talk = fDriver->fTalk;
    IOLockLock(lock);
    IOReturn result = fClosed ? kIOReturnNotOpen : kIOReturnSuccess;
    if (!fCame) fCame = true, fSince = mach_absolute_time();
    if (!fClosed) {
        switch (talk.called(this, answered)) {
            case Talk::Call::check: {
                bool good = length >= sizeof(WireAnswer) && length <= uint64_t(kWireAnswerBytes) && length % 4 == 0;
                if (good) {
                    Shared::fetch(fDriver->fAnswer, fAnswers->getBytesNoCopy(), length);
                    const WireAnswer *head = reinterpret_cast<const WireAnswer *>(fDriver->fAnswer);
                    good = head->pictureWords <= uint32_t(kWireMostPicture) && head->stateWords <= uint32_t(kWireMostState) && head->zero == 0
                        && length == sizeof(WireAnswer) + 4ull * head->pictureWords + 4ull * head->stateWords;
                }
                fDriver->fAnswerBytes = good ? uint32_t(length) : 0;
                talk.ended(good ? Talk::End::good : Talk::End::bad);
                if (!good) result = kIOReturnBadArgument;
                break;
            }
            case Talk::Call::notAsked: result = kIOReturnNotReady; break;
            case Talk::Call::late: result = kIOReturnTimeout; break;
            case Talk::Call::waits: break;
        }
        IOLockWakeup(lock, &talk, false);
    }
    if (result == kIOReturnSuccess && fWaits) result = kIOReturnBusy;      // one thread waits
    if (result == kIOReturnSuccess) {
        fWaits = true;
        int woken = THREAD_AWAKENED;
        // A signal ends the sleep, or the process could not be killed
        while (!fClosed && !talk.isWaitingToBeTaken() && woken != THREAD_INTERRUPTED) woken = IOLockSleep(lock, this, THREAD_ABORTSAFE);
        fWaits = false;
        if (fClosed) {
            result = kIOReturnNotOpen;
        } else if (talk.take(this)) {
            arguments->scalarOutput[0] = talk.number();
            arguments->scalarOutput[1] = talk.length();
        } else {
            result = kIOReturnAborted;
        }
    }
    IOLockUnlock(lock);
    return result;
}

// MARK: - For tests (Test.h). This kext refuses the connection in start()

OSDefineMetaClassAndStructors(BroadcomBCM2712HEVCTest, IOUserClient)

bool BroadcomBCM2712HEVCTest::initWithTask(task_t owner, void *securityToken, UInt32 type, OSDictionary *properties)
{
    if (!IOUserClient::initWithTask(owner, securityToken, type, properties) || owner != current_task()) return false;
    fTask = owner;
    return true;
}

bool BroadcomBCM2712HEVCTest::start(IOService *provider)
{
    BroadcomBCM2712HEVCDriver *const driver = OSDynamicCast(BroadcomBCM2712HEVCDriver, provider);
    uint64_t state[kTestStateCount];
    if (!driver || !driver->works() || driver->fMachine->test(kTestState, nullptr, state) != kIOReturnSuccess || !IOUserClient::start(provider)) return false;
    fDriver = driver;
    return true;
}

IOReturn BroadcomBCM2712HEVCTest::clientClose()
{
    terminate();
    return kIOReturnSuccess;
}

IOReturn BroadcomBCM2712HEVCTest::clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory)
{
    IOMemoryDescriptor *const log = type == kTestLogMemory && current_task() == fTask ? fDriver->fMachine->log() : nullptr;
    if (!log) return kIOReturnBadArgument;
    log->retain();
    *memory = log;
    *options = IOOptionBits(kIOMapReadOnly);
    return kIOReturnSuccess;
}

/// The guard is refused, or to be had again. Only a pretended guard could do this, and this kext has none
IOReturn BroadcomBCM2712HEVCDriver::refuse(bool refuses)
{
    (void)refuses;
    return kIOReturnUnsupported;
}

IOReturn BroadcomBCM2712HEVCTest::externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *, OSObject *, void *)
{
    static const IOExternalMethodDispatch kAll[] = {
        { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<BroadcomBCM2712HEVCTest *>(me)->fDriver->fMachine->test(kTestState, nullptr, a->scalarOutput); }, 0, 0, kTestStateCount, 0 },
        { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<BroadcomBCM2712HEVCTest *>(me)->fDriver->fMachine->test(kTestAnswer, a->scalarInput, nullptr); }, 3, 0, 0, 0 },
        { [](OSObject *me, void *, IOExternalMethodArguments *) { return static_cast<BroadcomBCM2712HEVCTest *>(me)->fDriver->fMachine->test(kTestClear, nullptr, nullptr); }, 0, 0, 0, 0 },
        { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<BroadcomBCM2712HEVCTest *>(me)->fDriver->fMachine->test(kTestFault, nullptr, static_cast<uint64_t *>(a->structureOutput)); }, 0, 0, 0, kTestFaultBytes },
        { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<BroadcomBCM2712HEVCTest *>(me)->fDriver->fMachine->test(kTestHang, a->scalarInput, nullptr); }, 1, 0, 0, 0 },
        { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<BroadcomBCM2712HEVCTest *>(me)->fDriver->fMachine->test(kTestForgive, a->scalarInput, nullptr); }, 1, 0, 0, 0 },
        { [](OSObject *me, void *, IOExternalMethodArguments *a) { return static_cast<BroadcomBCM2712HEVCTest *>(me)->fDriver->refuse(a->scalarInput[0] != 0); }, 1, 0, 0, 0 },
    };
    if (selector >= sizeof(kAll) / sizeof(kAll[0]) || arguments->asyncWakePort != MACH_PORT_NULL || current_task() != fTask) return kIOReturnBadArgument;
    IOExternalMethodDispatch method = kAll[selector];
    return IOUserClient::externalMethod(selector, arguments, &method, this, nullptr);
}
