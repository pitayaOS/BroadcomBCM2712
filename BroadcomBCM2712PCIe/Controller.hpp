//
//  Controller.hpp
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The BCM2712's PCI Express controller: its link, and its windows in both directions. No kernel dependencies, for the unit tests. What it needs
//  from its surroundings is the type `Hardware`:
//
//    uint32_t read(uint32_t offset)                    the controller's registers, whole words only
//    void write(uint32_t offset, uint32_t value)       reaches the controller before it returns
//    void sleep(uint32_t milliseconds)
//    void delay(uint32_t microseconds)                 spins
//    void wrote(uint32_t offset, uint32_t before, uint32_t wanted, uint32_t now)   for the log: every register that release() changes
//
//  Registers: EDK2's port to the Raspberry Pi 5 (BSD-2-Clause-Patent), Bcm2712Pcie.h and Bcm2712PciHostBridge.c. The order of setUp() is that of its
//  PcieInitRc(). EDK2's copyright lines and licence are in CREDITS.md, "EDK2". Read on a Pi 5 under Linux the registers say what Linux's log says of the same windows; the unit tests have those values.
//

#ifndef Controller_hpp
#define Controller_hpp

#include <stdint.h>
#include "ConfigSpace.hpp"

namespace PCIe {

constexpr uint64_t kExternalLane = 0x1000110000;                        ///< The controller that the NVMe drive is on
constexpr uint64_t kControllerSize = 0xa000;
// The next one, at 0x1000120000, has RP1 behind it. Nothing here may ever touch it.

constexpr uint32_t kIdentity = 0x0000, kBcm2712RootPort = 0x271214e4;     ///< What the controller says it is, when it is out of reset
constexpr uint32_t kLinkCapabilities = 0xb8, kLinkCapabilitiesSet = 0x04dc, kLinkControl2 = 0xdc, kClass = 0x043c, kEndian = 0x0188, kPhyControl15 = 0x184c;
constexpr uint32_t kMdioAddress = 0x1100, kMdioWrite = 0x1104;
constexpr uint32_t kMiscControl = 0x4008, kRetryTimeout = 0x405c, kControl1 = 0x40a0, kBusTimeout = 0x40a8, kAxiControl = 0x416c, kHardDebug = 0x4304;
constexpr uint32_t kInterruptMaskSet = 0x4410, kInterruptMaskClear = 0x4414;
// The first only shows what the link is capable of and takes nothing (seen on a Pi); its speed is the one in the second, bits 3:0
constexpr uint32_t kLinkStatus = 0xbc;                                  ///< Upper half: speed in bits 3:0, width in 9:4
constexpr uint32_t kLinkTrains = 1u << 27;                              ///< There: the two ends have not finished
constexpr uint32_t kTrainingLimit = 1000;                               ///< Milliseconds
constexpr uint32_t kAnswerLooks = 11, kAnswerPause = 100;               ///< A drive has a second to answer. Each look at a silent one may itself take a quarter of a second,
                                                                        ///< and XNU gives up on its root drive after a minute: so not many of them
constexpr uint32_t kTries = 3;                                          ///< With generation 2. One without a link takes about 0.3 seconds, and an empty slot has to end soon
constexpr uint32_t kRest = 100;                                         ///< Milliseconds in reset between two tries
constexpr uint32_t kBuses = 0x18;                                       ///< The root port's: primary, secondary, subordinate bus
constexpr uint32_t kOneBusBelow = 0x00010100;                           ///< Bus 1 below, and only it
constexpr uint32_t kControl = 0x4064, kStatus = 0x4068, kBusControl = 0x40a4, kNoAnswer = 0x4170;
constexpr uint32_t kControlRelease = 1 << 2;                            ///< PERST# off: the drive is out of reset
constexpr uint32_t kBusControlNoErrors = 1 << 13 | 1 << 19;             ///< An access that nobody answers is not a bus error
constexpr uint32_t kLinkLimit = 200, kLinkPause = 5, kSettle = 100;     ///< Milliseconds: for the link to come up, and after it, before the first request
constexpr uint32_t kOutboundBus = 0x400c, kOutboundBaseLimit = 0x4070, kOutboundHigh = 0x4080;
constexpr uint32_t kStatusLink = 0x30;                                  ///< Data link active, and the physical link up
constexpr uint32_t kOutboundWindows = 4, kInboundWindows = 9;
constexpr uint64_t kMiB = 1 << 20;

/// `size` bytes: at `cpu` for processors and memory, at `bus` for devices
/// Whether the node's `ranges`, so many bytes long, says what this driver can do: whole entries of seven cells, and on a BCM2712 a single one. The driver opens one window for processors, the first entry's; a device that
/// got its addresses out of a second one would never be reached. With `isBlock`, QEMU's host, all of them are open already
constexpr bool areRangesUsable(uint32_t bytes, bool isBlock) { return bytes != 0 && bytes % 28 == 0 && (isBlock || bytes == 28); }

struct Window {
    uint64_t cpu = 0, bus = 0, size = 0;

    constexpr bool operator==(const Window &) const = default;
    constexpr bool isBus(uint64_t address, uint64_t length) const { return length != 0 && length <= size && address >= bus && address - bus <= size - length; }
    /// Whether any of its addresses on the bus is in [start, end); a window that wraps around counts as everywhere
    constexpr bool busMeets(uint64_t start, uint64_t end) const { return size != 0 && (bus + size < bus || (bus < end && start < bus + size)); }
};

/// The memory that the kernel may give devices to reach: its own piece, and one below it if the loader has found one (/chosen/low-memory). A window
/// towards devices may lie over neither.
struct Memory {
    uint64_t start = 0, end = 0;
    uint64_t low = 0, lowEnd = 0;                                       ///< Both 0 if there is none

    constexpr bool hasLow() const { return lowEnd != 0; }
    /// The loader's property: start and length, two little-endian numbers of 64 bits. None: no property, another size, or no length; the kernel
    /// takes none of these either. False if there is a piece that cannot be, one that wraps around or does not end below the kernel's own.
    constexpr bool setLow(const uint8_t *property, size_t size)
    {
        low = lowEnd = 0;
        if (property == nullptr || size != 16) {
            return true;
        }
        uint64_t words[2] = {};
        for (size_t i = 0; i < size; i++) {
            words[i / 8] |= static_cast<uint64_t>(property[i]) << 8 * (i % 8);
        }
        if (words[1] == 0) {
            return true;
        }
        if (words[0] >= start || words[1] > start - words[0]) {
            return false;
        }
        low = words[0];
        lowEnd = words[0] + words[1];
        return true;
    }
    constexpr bool has(uint64_t address) const { return (address >= start && address < end) || (address >= low && address < lowEnd); }
    constexpr bool isUnder(const Window &window) const { return window.busMeets(start, end) || (hasLow() && window.busMeets(low, lowEnd)); }
};

/// What tells of a fault while the drive is in use: status registers of the root port and the drive, and the controller's own word on the link
struct Watched {
    uint32_t port, below, device, link, drive, controller;

    static constexpr uint32_t kErrors = 0xf900, kDeviceErrors = 0xe;    ///< In a PCI status: parity and aborts; in a PCI Express device status, all but the next
    static constexpr uint32_t kCorrectable = 1 << 0;                    ///< In a PCI Express device status: Link.hpp counts these errors
    static constexpr uint32_t kInterruptPending = 1 << 3;               ///< In a PCI status: comes and goes with the drive's work
    static constexpr uint32_t kUnsteady = 0x6000f;                      ///< Of the controller's word: seen as 0 and as f, and 17 and 18 as 0 and 1, all else being the same and well

    /// All ones, from a drive that does not answer, count too
    constexpr bool hasError() const { return ((port | below | drive) & kErrors) != 0 || (device & kDeviceErrors) != 0; }
    /// Whether an error is there that was not at the look before: true once for each kind, and again only after a look without it
    constexpr bool hasNewError(const Watched &before) const
    {
        return (((port & ~before.port) | (below & ~before.below) | (drive & ~before.drive)) & kErrors) != 0 || (device & ~before.device & kDeviceErrors) != 0;
    }
    /// Whether nothing differs but what changes without a fault
    constexpr bool tellsTheSameAs(const Watched &other) const
    {
        return port == other.port && below == other.below && ((device ^ other.device) & ~kCorrectable) == 0 && link == other.link
            && ((drive ^ other.drive) & ~kInterruptPending) == 0 && ((controller ^ other.controller) & ~kUnsteady) == 0;
    }
    constexpr bool operator==(const Watched &) const = default;
};

/// Code for the size of an inbound window, a power of two from 4 KiB to 64 GiB; 0, which is "off", for any other size
constexpr uint32_t inboundCode(uint64_t size)
{
    if (size == 0 || (size & (size - 1)) != 0) {
        return 0;
    }
    const uint32_t log2 = 63 - static_cast<uint32_t>(__builtin_clzll(size));
    return log2 >= 12 && log2 <= 15 ? log2 - 12 + 0x1c : log2 >= 16 && log2 <= 36 ? log2 - 15 : 0;
}
constexpr uint64_t inboundSize(uint32_t code)
{
    return code >= 0x1c && code <= 0x1f ? 1ull << (code - 0x1c + 12) : code >= 1 && code <= 21 ? 1ull << (code + 15) : 0;
}

/// What says how the controller has been left: the root port's configuration space, link, windows, switches. Reading changes none of them. Left
/// out are the window to the devices' configuration space with its index, and the PHY's registers, which take a write to read.
constexpr uint16_t kTelling[] = {
    0x0000, 0x0004, 0x0008, 0x0018, 0x0020, 0x0024, 0x00ac, 0x00b4, 0x00b8, 0x00bc, 0x00dc, 0x0188, 0x043c, 0x04dc, 0x184c,
    0x4008, 0x400c, 0x4010, 0x4014, 0x4018, 0x401c, 0x4020, 0x4024, 0x4028, 0x402c, 0x4030, 0x4034, 0x4038, 0x403c, 0x4040,
    0x405c, 0x4064, 0x4068, 0x4070, 0x4074, 0x4078, 0x407c, 0x4080, 0x4084, 0x4088, 0x408c, 0x4090, 0x4094, 0x4098, 0x409c,
    0x40a0, 0x40a4, 0x40a8, 0x40ac, 0x40b0, 0x40b4, 0x40b8, 0x40d4, 0x40d8, 0x410c, 0x4110, 0x416c, 0x4170, 0x4304, 0x4400, 0x440c,
};

template <class Hardware>
class Controller {
public:
    Hardware hardware;

    enum class Released { yes, registerKeepsItsValue, noLink };
    enum class SetUp { yes, notThisController, registerKeepsItsValue, phyDoesNotAnswer, noLink, windowOverMemory, memoryOutOfReach, driveSilent };

    /// How much memory devices reach, at its own addresses, from 0: all that the controller's window can take
    static constexpr uint64_t kMemoryForDevices = 64ull << 30;

    /// The whole controller from the state in which a firmware may leave it, also one that has never touched it, as EDK2's PcieInitRc() does
    /// for the Raspberry Pi 5: the drive in reset, the PHY on with a 54 MHz reference, the bus's settings, devices reach all memory at its own
    /// addresses through BAR2, processors reach devices through `window`, then the drive out of reset and the link. What set() writes and
    /// the windows are read back; the first that is not as written ends it, with the drive in reset. Not so the PHY's registers, whose answer is the
    /// link, and the interrupts' masks, which have registers of their own to set and to clear.
    ///
    /// `memory`: what the kernel may give devices to reach, all of its pages. `speed`: the highest generation that the link may use.
    /// The firmware uses 2. After a failure it can be called again with a lower speed. Above 2 the drive must also answer.
    SetUp setUp(const Window &window, const Memory &memory, uint32_t speed = 2)
    {
        // A device's access to an address in the window towards devices goes down to them, as through any bridge, and never into memory: so the
        // window's addresses must lie outside the kernel's memory (on a Pi where they did not, writes failed and reads were lost)
        if (window.size == 0 || memory.isUnder(window)) {
            return SetUp::windowOverMemory;
        }
        if (memory.start >= memory.end || memory.end > kMemoryForDevices) {
            return SetUp::memoryOutOfReach;
        }
        if (hardware.read(kIdentity) != kBcm2712RootPort) {             // in reset, off, or something else: nothing is written
            return SetUp::notThisController;
        }
        if (!hold()) {
            return SetUp::registerKeepsItsValue;
        }
        hardware.delay(100);
        if (!set(kHardDebug, hardware.read(kHardDebug) & ~kSerdesOff)) {
            return SetUp::registerKeepsItsValue;
        }
        hardware.delay(100);
        static const uint16_t phy[][2] = { { 0x1f, 0x1600 }, { 0x16, 0x50b9 }, { 0x17, 0xbda1 }, { 0x18, 0x0094 }, { 0x19, 0x97b4 }, { 0x1b, 0x5030 }, { 0x1c, 0x5030 },
            { 0x1e, 0x0007 } };
        for (const auto &w : phy) {
            if (!phyWrite(w[0], w[1])) {
                return fail(SetUp::phyDoesNotAnswer);
            }
        }
        hardware.delay(100);
        const bool ok = set(kPhyControl15, (hardware.read(kPhyControl15) & ~0xffu) | 18)            // ns: the 54 MHz clock
            && set(kMiscControl, (hardware.read(kMiscControl) & ~(3u << 20)) | 1u << 20 | 0x1000 | 0x2000 | 0x400)   // bursts of 128; SCB on; ones for UR
            && set(kBusControl, hardware.read(kBusControl) | kBusControlNoErrors) && set(kNoAnswer, 0xffffffff)
            && set(kBusTimeout, 0x0b2d0000) && set(kRetryTimeout, 0x0aba0000)
            && set(kAxiControl, hardware.read(kAxiControl) & ~0x80u) && set(kControl1, hardware.read(kControl1) & ~0x20u)
            && set(0x402c, hardware.read(0x402c) & ~0x1fu) && set(0x403c, hardware.read(0x403c) & ~0x1fu)           // no GISB and SCB windows
            && setInboundChecked(1, { 0, 0, kMemoryForDevices }) && setOutboundChecked(0, window)
            && maskInterrupts()
            && set(kClass, (hardware.read(kClass) & 0xff000000) | 0x060400)    // a PCI-to-PCI bridge
            && set(kEndian, hardware.read(kEndian) & ~0xcu)                      // little-endian
            && aimAt(speed) && allowSpeed(speed)
            && set(kHardDebug, (hardware.read(kHardDebug) & ~(kClkreqDebug | kClkreqL1ss)) | kClkreqDebug);
        if (!ok) {
            return fail(SetUp::registerKeepsItsValue);
        }
        if (!set(kControl, hardware.read(kControl) | kControlRelease)) {
            return fail(SetUp::registerKeepsItsValue);
        }
        hardware.sleep(kSettle);
        for (uint32_t waited = 0; !isLinkUp(); waited += kLinkPause) {
            if (waited >= kLinkLimit) {
                return fail(SetUp::noLink);
            }
            hardware.sleep(kLinkPause);
        }
        // Above generation 2, both ends still agree on the signal's shape after the link is up. The drive is asked only after that.
        for (uint32_t waited = 0; speed > 2 && (hardware.read(kLinkStatus) & kLinkTrains) != 0; waited += kLinkPause) {
            if (waited >= kTrainingLimit) {
                return fail(SetUp::noLink);
            }
            hardware.sleep(kLinkPause);
        }
        hardware.sleep(kSettle);
        if (!isLinkUp()) {
            return fail(SetUp::noLink);
        }
        if (speed > 2 && !driveAnswers()) {
            return fail(SetUp::driveSilent);
        }
        return SetUp::yes;
    }

    /// One try that failed: `status` and `link` are 0x4068 and 0x00bc just before the drive went back into reset
    struct Try {
        SetUp result;
        uint32_t speed, status, link;
    };
    struct Start {
        SetUp result;
        uint32_t speed;
        uint32_t failed;                                        ///< So many tries, in `tries`
        Try tries[1 + kTries];
    };

    /// setUp(), again and again, for a Pi must start: once with a speed above 2, if that is allowed, then up to `kTries` times with 2, whatever the
    /// reason, as long as something has been written. A link sometimes does not come up and does the next time: it was seen under Linux, too,
    /// and the cause is not known. So before the last try the PHY is also switched off and on. Between two tries the drive rests in reset, and
    /// after a second one it gets its time to wake up again: who numbers the bus asks only twice. If it stays silent, that is no failure here.
    Start start(const Window &window, const Memory &memory, uint32_t speed)
    {
        Start s = {};
        const uint32_t most = speed > 2 ? 1 + kTries : kTries;
        for (s.speed = speed;; s.speed = speed > 2 ? 2 : speed) {
            _status = _link = 0;
            s.result = setUp(window, memory, s.speed);
            if (s.result == SetUp::yes) {
                if (s.failed != 0) {
                    (void)driveAnswers();
                }
                return s;
            }
            s.tries[s.failed++] = { s.result, s.speed, _status, _link };
            const bool written = s.result != SetUp::notThisController && s.result != SetUp::windowOverMemory && s.result != SetUp::memoryOutOfReach;
            if (!written || s.failed == most) {
                return s;
            }
            hold();
            if (s.failed + 1 == most) {
                const uint32_t on = hardware.read(kHardDebug) & ~kSerdesOff;
                set(kHardDebug, on | kSerdesOff);
                hardware.sleep(kRest);
                set(kHardDebug, on);
            }
            hardware.sleep(kRest);
        }
    }

    /// Lets the drive out of reset and waits for the link. Each register is read back, and the first that is not as written ends it. If there
    /// is no link in time, the drive goes back into reset.
    Released release()
    {
        if (!set(kBusControl, hardware.read(kBusControl) | kBusControlNoErrors) || !set(kNoAnswer, 0xffffffff)
            || !set(kControl, hardware.read(kControl) | kControlRelease)) {
            return Released::registerKeepsItsValue;
        }
        for (uint32_t waited = 0; !isLinkUp(); waited += kLinkPause) {
            if (waited >= kLinkLimit) {
                hold();
                return Released::noLink;
            }
            hardware.sleep(kLinkPause);
        }
        hardware.sleep(kSettle);
        return isLinkUp() ? Released::yes : Released::noLink;
    }

    /// Puts the drive into reset, as the firmware leaves it.
    bool hold() { return set(kControl, hardware.read(kControl) & ~kControlRelease); }

    /// The root port passes requests for bus 1 on to the link. The firmware leaves it without bus numbers, so that it passes none.
    bool numberBuses() { return set(kBuses, (hardware.read(kBuses) & 0xff000000) | kOneBusBelow); }

    /// A word of the configuration space of the device on the link, function 0. Ones without a link or without bus numbers: then nothing is asked.
    uint32_t readDevice(uint32_t offset)
    {
        const Place place = placeInController({ 1, 0, 0 }, offset & ~3u);
        if (!place.exists || !isLinkUp() || (hardware.read(kBuses) & 0xffffff) != kOneBusBelow) {
            return kNoDevice;
        }
        hardware.write(kWindowIndex, place.index);
        return hardware.read(place.offset);
    }

    bool isLinkUp() { return (hardware.read(kStatus) & kStatusLink) == kStatusLink; }
    uint32_t linkSpeed() { return hardware.read(kLinkStatus) >> 16 & 0xf; }            ///< PCI Express generation
    uint32_t linkWidth() { return hardware.read(kLinkStatus) >> 20 & 0x3f; }

    /// Where processors reach devices; size 0 if it is off.
    Window outbound(uint32_t i)
    {
        Window window;
        if (i >= kOutboundWindows) {
            return window;
        }
        const uint32_t low = hardware.read(kOutboundBaseLimit + 4 * i);
        const uint64_t base = static_cast<uint64_t>(hardware.read(kOutboundHigh + 8 * i) & 0xff) << 12 | (low >> 4 & 0xfff);
        const uint64_t limit = static_cast<uint64_t>(hardware.read(kOutboundHigh + 4 + 8 * i) & 0xff) << 12 | low >> 20;
        if (limit < base || limit == 0) {
            return window;
        }
        window.cpu = base * kMiB;
        window.size = (limit - base + 1) * kMiB;
        window.bus = static_cast<uint64_t>(hardware.read(kOutboundBus + 4 + 8 * i)) << 32 | hardware.read(kOutboundBus + 8 * i);
        return window;
    }

    /// Whole MiB only. False, and nothing is changed, for what does not fit.
    bool setOutbound(uint32_t i, const Window &window)
    {
        const uint64_t last = window.cpu + window.size - 1;
        if (i >= kOutboundWindows || window.size == 0 || last < window.cpu || last >> 40 != 0 || window.cpu % kMiB != 0 || window.bus % kMiB != 0
            || window.size % kMiB != 0 || window.bus + window.size - 1 < window.bus) {
            return false;
        }
        const uint64_t base = window.cpu / kMiB, limit = last / kMiB;
        change(kOutboundBaseLimit + 4 * i, 0xfff0fff0, static_cast<uint32_t>((limit & 0xfff) << 20 | (base & 0xfff) << 4));
        change(kOutboundHigh + 8 * i, 0xff, static_cast<uint32_t>(base >> 12));
        change(kOutboundHigh + 4 + 8 * i, 0xff, static_cast<uint32_t>(limit >> 12));
        hardware.write(kOutboundBus + 8 * i, static_cast<uint32_t>(window.bus));
        hardware.write(kOutboundBus + 4 + 8 * i, static_cast<uint32_t>(window.bus >> 32));
        return true;
    }

    /// Where devices reach memory; size 0 if it is off.
    Window inbound(uint32_t i)
    {
        Window window;
        if (i >= kInboundWindows) {
            return window;
        }
        const uint32_t low = hardware.read(inboundBar(i)), remap = hardware.read(inboundRemap(i));
        if (inboundSize(low & 0x1f) == 0 || (remap & 1) == 0) {
            return window;
        }
        window.size = inboundSize(low & 0x1f);
        window.bus = static_cast<uint64_t>(hardware.read(inboundBar(i) + 4)) << 32 | (low & ~0x1fu);
        window.cpu = static_cast<uint64_t>(hardware.read(inboundRemap(i) + 4) & 0xff) << 32 | (remap & 0xfffff000);
        return window;
    }

    /// The size a power of two, and both addresses multiples of it. False, and nothing is changed, for what does not fit.
    bool setInbound(uint32_t i, const Window &window)
    {
        const uint32_t code = inboundCode(window.size);
        if (i >= kInboundWindows || code == 0 || window.cpu % window.size != 0 || window.bus % window.size != 0 || window.cpu >> 40 != 0) {
            return false;
        }
        hardware.write(inboundBar(i), static_cast<uint32_t>(window.bus) | code);
        hardware.write(inboundBar(i) + 4, static_cast<uint32_t>(window.bus >> 32));
        hardware.write(inboundRemap(i), static_cast<uint32_t>(window.cpu) | 1);
        hardware.write(inboundRemap(i) + 4, static_cast<uint32_t>(window.cpu >> 32));
        return true;
    }

    /// Whether devices reach memory from `address` on, `length` bytes, at the same addresses as processors, through one window, and none of
    /// those addresses is also in a window towards devices.
    bool reachesMemory(uint64_t address, uint64_t length)
    {
        for (uint32_t i = 0; i < kOutboundWindows; i++) {
            const Window window = outbound(i);
            if (length == 0 || address + length < address || window.busMeets(address, address + length)) {
                return false;
            }
        }
        for (uint32_t i = 0; i < kInboundWindows; i++) {
            const Window window = inbound(i);
            if (window.cpu == window.bus && window.isBus(address, length)) {
                return true;
            }
        }
        return false;
    }
    /// All of the kernel's memory. This looks at all four windows as they are in the registers, also those that a firmware has left and setUp() does not set.
    bool reachesMemory(const Memory &memory)
    {
        return reachesMemory(memory.start, memory.end - memory.start) && (!memory.hasLow() || reachesMemory(memory.low, memory.lowEnd - memory.low));
    }

private:
    uint32_t _status = 0, _link = 0;                                    ///< At the last failure of setUp()

    /// What the link looked like is only there before the drive goes back into reset
    SetUp fail(SetUp why)
    {
        _status = hardware.read(kStatus);
        _link = hardware.read(kLinkStatus);
        hold();
        return why;
    }

    // What Broadcom calls BAR1, BAR2, and BAR4 to BAR10. EDK2's header does not say where BAR3 is mapped to, so it is left out.
    static constexpr uint32_t inboundBar(uint32_t i) { return i < 2 ? 0x402c + i * 8 : 0x40d4 + (i - 2) * 8; }
    static constexpr uint32_t inboundRemap(uint32_t i) { return i < 2 ? 0x40ac + i * 8 : 0x410c + (i - 2) * 8; }

    static constexpr uint32_t kSerdesOff = 1u << 27, kClkreqDebug = 1u << 1, kClkreqL1ss = 1u << 21;

    /// The PHY's registers, through MDIO. Port 0, write command 0: EDK2's PciePhyWrite()
    bool phyWrite(uint32_t reg, uint32_t value)
    {
        hardware.write(kMdioAddress, reg & 0xffff);
        (void)hardware.read(kMdioAddress);
        hardware.write(kMdioWrite, 0x80000000 | value);
        for (int i = 0; i < 10; i++) {
            if ((hardware.read(kMdioWrite) & 0x80000000) == 0) {
                hardware.wrote(kMdioAddress, reg, value, value);
                return true;
            }
            hardware.delay(10);
        }
        return false;
    }

    bool setInboundChecked(uint32_t i, const Window &w)
    {
        const uint32_t before = hardware.read(kMiscControl);
        const bool ok = setInbound(i, w) && inbound(i) == w;
        // BAR2 is the primary window: the memory's size goes into MISC_CTRL, in the same code
        return ok && (i != 1 || set(kMiscControl, (before & ~(0x1fu << 27)) | inboundCode(w.size) << 27));
    }
    bool setOutboundChecked(uint32_t i, const Window &w) { return setOutbound(i, w) && outbound(i) == w; }
    /// Nobody here takes the controller's own interrupts. Set and clear registers: a read need not give what was written, so it is not read back.
    bool maskInterrupts()
    {
        hardware.write(kInterruptMaskClear, 0xffffffff);
        hardware.write(kInterruptMaskSet, 0xffffffff);
        return true;
    }

    /// The speed that the link aims at. The register's upper half is the link's status, where bits come by themselves, and one goes when it is
    /// written: only what was meant counts.
    bool aimAt(uint32_t speed)
    {
        const uint32_t before = hardware.read(kLinkControl2), wanted = (before & ~0xfu) | speed;
        hardware.write(kLinkControl2, wanted);
        const uint32_t now = hardware.read(kLinkControl2);
        hardware.wrote(kLinkControl2, before, (now & 0xffff0000) | (wanted & 0xffff), now);
        return (now & 0xf) == speed;
    }

    /// Not written if it is already so: then the start with 2 is the one that has always worked. With 2, one that stays at 3 is no reason to give
    /// the drive up: the link aims at 2.
    bool allowSpeed(uint32_t speed)
    {
        const uint32_t now = hardware.read(kLinkCapabilitiesSet), before = hardware.read(kLinkCapabilities);
        if ((now & 0xf) == speed && (before & 0xf) == speed) {
            return true;
        }
        const bool taken = set(kLinkCapabilitiesSet, (now & ~0xfu) | speed);
        const uint32_t shown = hardware.read(kLinkCapabilities);
        hardware.wrote(kLinkCapabilities, before, (shown & ~0xfu) | speed, shown);
        return speed <= 2 || (taken && (shown & 0xf) == speed);
    }

    /// Whether the drive says what it is. The bus numbers are then as they were: numbering is up to who starts the bus.
    bool driveAnswers()
    {
        const uint32_t before = hardware.read(kBuses);
        bool answers = false;
        if (numberBuses()) {
            for (uint32_t looks = 1; !(answers = readDevice(0) != kNoDevice) && looks < kAnswerLooks; looks++) {
                hardware.sleep(kAnswerPause);
            }
        }
        return set(kBuses, before) && answers;
    }

    bool set(uint32_t offset, uint32_t value)
    {
        const uint32_t before = hardware.read(offset);
        hardware.write(offset, value);
        const uint32_t now = hardware.read(offset);
        hardware.wrote(offset, before, value, now);
        return now == value;
    }

    void change(uint32_t offset, uint32_t mask, uint32_t value) { hardware.write(offset, (hardware.read(offset) & ~mask) | value); }
};

} // namespace PCIe

#endif /* Controller_hpp */
