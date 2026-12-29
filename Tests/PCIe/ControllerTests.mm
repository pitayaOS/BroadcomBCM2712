//
//  ControllerTests.mm
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Controller.hpp against a model that has the registers and sends addresses through them, as EDK2's code for the Pi 5 describes them. The
//  model shares no constant with the driver; keep it so. Where a Pi has shown itself different, the model follows the Pi, and says so there.
//

#import <XCTest/XCTest.h>
#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "../../BroadcomBCM2712PCIe/Controller.hpp"

namespace {

struct Model {
    std::map<uint32_t, uint32_t> registers;
    std::set<uint32_t> written;
    std::vector<std::pair<uint32_t, uint32_t>> writes;          ///< In order
    unsigned faults = 0;
    // The link and the drive
    uint32_t now = 0, trains = 20, outOfReset = 0;              ///< Milliseconds; trains: how long the link takes, 0 if it never comes
    uint32_t stuck = ~0u;                                       ///< A register that does not take what is written
    bool apart = false;                                         ///< 0x00b8 does not show what 0x04dc says
    uint32_t deafAbove = 4;                                     ///< With a higher generation the link comes up, but the drive's answers do not come through
    bool staysAtThree = false;                                  ///< 0x04dc, once it has been 3
    uint32_t wakes = 0;                                         ///< Milliseconds after the link that the drive needs for its first answer, generation 2
    uint32_t heldAt = 0, shortestRest = ~0u;                    ///< The drive's time in reset, where it had been out of it before
    bool wasOut = false;
    bool equalizes() const { return fastest > 2 && deafAbove > 2 && shapes < 1000; }          ///< At 8 GT/s
    bool hasDrive = false;
    uint32_t misses = 0, outs = 0;                              ///< So many times the link does not come; how often the drive came out of reset
    bool needsPhyOff = false, phyWasOff = false;                ///< No link until the PHY has been off after a try
    bool phyByFirmware = true;                                  ///< Else the PHY works only once it is on and has its settings
    std::vector<std::pair<uint32_t, uint32_t>> phy;             ///< What went to it through MDIO
    // The PHY's waits, in microseconds. EDK2's code has 100 each time and does not say what for; whether a real PHY needs all of them is not known, so whoever takes one out has to say why here
    uint32_t spun = 0;                                          ///< Of the millisecond that has begun
    uint64_t heldSince = 0, phyOnSince = 0, phyToldAt = 0;      ///< The drive went into reset; the PHY was switched on; its last setting. 0: before all this, or never
    bool tooSoon(uint64_t since) const { return since != 0 && micros() < since + 100; }
    static constexpr uint64_t kTakes = 35;
    uint64_t micros() const { return now * 1000ull + spun; }
    bool phyBusy() const { return (get(0x4304) & (1u << 27)) != 0 || (phyToldAt != 0 && micros() < phyToldAt + kTakes); }    ///< With the last setting; 35: more than one look, and well within the driver's patience
    bool powered = true;                                        ///< Out of reset: else every register reads 0 and takes nothing
    unsigned asked = 0;                                         ///< Requests to the drive

    bool phyReady() const
    {
        static const std::vector<std::pair<uint32_t, uint32_t>> wanted = { { 0x1f, 0x1600 }, { 0x16, 0x50b9 }, { 0x17, 0xbda1 }, { 0x18, 0x0094 }, { 0x19, 0x97b4 },
            { 0x1b, 0x5030 }, { 0x1c, 0x5030 }, { 0x1e, 0x0007 } };
        return phyByFirmware || ((get(0x4304) & (1u << 27)) == 0 && phy.size() >= wanted.size() && std::equal(wanted.rbegin(), wanted.rend(), phy.rbegin()) && (get(0x184c) & 0xff) == 18);
    }
    uint32_t shapes = 0;                                        ///< Milliseconds that the link still trains after it is up, above generation 2
    bool training() const { return link() && (get(0xdc) & 0xf) > 2 && now < outOfReset + trains + shapes; }
    uint32_t fastest = 4;                                       ///< With a higher generation allowed there is no link
    bool link() const { return hasDrive && trains != 0 && outs > misses && (!needsPhyOff || phyWasOff) && (get(0xdc) & 0xf) <= fastest && (get(0x4064) & 4) && phyReady() && now >= outOfReset + trains; }
    uint32_t read(uint32_t offset)
    {
        if (!powered) {
            return 0;
        }
        if (offset == 0x1104) {                                 // done soon, but only with the PHY on
            return get(offset) & (phyBusy() ? ~0u : 0x7fffffffu);
        }
        if (!hasDrive) {
            return get(offset);
        }
        if (offset == 0xbc) {
            return (get(offset) & ~0x0800'0000u) | (training() ? 0x0800'0000 : 0);
        }
        if (offset == 0x4068) {
            return (get(offset) & ~0x34u) | (link() ? 0x30 : 0) | (get(0x4064) & 4);      // bit 2 is this model's alone
        }
        if (offset >= 0x8000 && offset < 0x9000) {
            asked++;
            if ((get(0x18) & 0xffffff) != 0x010100) {               // the root port passes nothing without its bus numbers
                return 0xffffffff;
            }
            faults += !link() || now < outOfReset + trains + ((get(0xdc) & 0xf) > 2 ? shapes : 0) + 100 || get(0x9000) != 0x100000;     // without a link, or too soon after it
            if ((get(0xdc) & 0xf) > deafAbove || ((get(0xdc) & 0xf) <= 2 && now < outOfReset + trains + wakes)) {
                now += 250;                                         // the controller's own time limit, as EDK2 has it
                return 0xffffffff;
            }
            static const std::map<uint32_t, uint32_t> drive = { { 0x8000, 0xa80c144d }, { 0x8004, 0x00100000 }, { 0x8008, 0x01080200 } };
            const auto found = drive.find(offset);
            return found == drive.end() ? 0 : found->second;
        }
        return get(offset);
    }

    uint32_t get(uint32_t offset) const
    {
        const auto found = registers.find(offset);
        const uint32_t own = found == registers.end() ? 0 : found->second;
        return offset == 0xb8 && !apart ? (own & ~0xfu) | (get(0x4dc) & 0xf) : own;
    }

    /// What a processor's access to `cpu` is on the bus
    std::optional<uint64_t> out(uint64_t cpu) const
    {
        for (uint32_t i = 0; i < 4; i++) {
            const uint32_t limits = get(0x4070 + i * 4);
            const uint64_t first = (uint64_t(get(0x4080 + i * 8) % 256) * 4096 + (limits / 16) % 4096) * 1048576;
            const uint64_t last = (uint64_t(get(0x4084 + i * 8) % 256) * 4096 + limits / 1048576) * 1048576 + 1048575;
            if (last > 1048575 && cpu >= first && cpu <= last) {
                return cpu - first + (uint64_t(get(0x4010 + i * 8)) << 32) + get(0x400c + i * 8);
            }
        }
        return std::nullopt;
    }

    /// Whether `bus` is in the window through which processors reach devices: a device's access to it goes down to devices, as a bridge
    /// does, and never into memory (seen on a Pi: writes failed with "Data Transfer Error" and reads lost their data in that GiB)
    bool towardsDevices(uint64_t bus) const
    {
        for (uint32_t i = 0; i < 4; i++) {
            const uint32_t limits = get(0x4070 + i * 4);
            const uint64_t first = (uint64_t(get(0x4080 + i * 8) % 256) * 4096 + (limits / 16) % 4096) * 1048576;
            const uint64_t last = (uint64_t(get(0x4084 + i * 8) % 256) * 4096 + limits / 1048576) * 1048576 + 1048575;
            const uint64_t start = (uint64_t(get(0x4010 + i * 8)) << 32) + get(0x400c + i * 8);
            if (last > 1048575 && last >= first && bus >= start && bus <= start + (last - first)) {
                return true;
            }
        }
        return false;
    }

    /// Where in memory a device's access to `bus` lands
    std::optional<uint64_t> in(uint64_t bus) const
    {
        if (towardsDevices(bus)) {
            return std::nullopt;
        }
        static const uint32_t bars[] = { 0x402c, 0x4034, 0x40d4, 0x40dc, 0x40e4, 0x40ec, 0x40f4, 0x40fc, 0x4104 };
        static const uint32_t remaps[] = { 0x40ac, 0x40b4, 0x410c, 0x4114, 0x411c, 0x4124, 0x412c, 0x4134, 0x413c };
        for (int i = 0; i < 9; i++) {
            const uint32_t low = get(bars[i]), code = low % 32, remap = get(remaps[i]);
            const uint64_t size = code >= 28 ? 4096ull << (code - 28) : code >= 1 && code <= 21 ? 32768ull << code : 0;
            const uint64_t start = (uint64_t(get(bars[i] + 4)) << 32) + low - code;
            if (size != 0 && remap % 2 == 1 && bus / size == start / size) {
                return (uint64_t(get(remaps[i] + 4) % 256) << 32) + (remap / 4096) * 4096ull + bus % size;
            }
        }
        return std::nullopt;
    }
};

struct Surroundings {
    Model *model = nullptr;
    uint32_t read(uint32_t offset) { model->faults += offset % 4 != 0 || offset >= 0x9310; return model->read(offset); }
    void write(uint32_t offset, uint32_t value)
    {
        model->faults += offset % 4 != 0 || offset >= 0x9310;
        if (!model->powered) {
            return;
        }
        const uint32_t before = model->get(offset);
        if (offset == 0x1104 && (value & 0x80000000) && !(model->get(0x4304) & (1u << 27))) {
            model->faults += model->phyBusy() || model->tooSoon(model->phyOnSince);         // before the PHY has taken the last one, or is ready at all
            model->phy.emplace_back(model->get(0x1100) & 0xffff, value & 0xffff);
            model->phyToldAt = model->micros();
        }
        if (offset == 0x4304 && !(value & (1u << 27))) {
            model->faults += model->tooSoon(model->heldSince);                              // the drive has to be in reset for a while first
            model->phyOnSince = before & (1u << 27) ? model->micros() : model->phyOnSince;
        }
        model->faults += offset == 0x184c && model->phyToldAt != 0 && model->tooSoon(model->phyToldAt + Model::kTakes);     // its clock's period, before it has settled with what it took
        if (offset == 0x4064 && !(value & 4) && (before & 4)) {
            model->heldSince = model->micros();
        }
        if (offset == 0x4064 && (value & 4) && !(model->get(offset) & 4)) {
            model->outOfReset = model->now;
            model->outs++;
            if (model->wasOut) {
                model->shortestRest = std::min(model->shortestRest, model->now - model->heldAt);
            }
            model->wasOut = true;
            if ((model->get(0xdc) & 0xf) > 2) {                                 // how the two ends agreed on the signal's shape
                model->registers[0xdc] |= model->equalizes() ? 0x001e0000 : 0x00200000;
            }
        }
        if (offset == 0x4064 && !(value & 4) && (model->get(offset) & 4)) {
            model->heldAt = model->now;
        }
        if (offset == 0x4304 && (value & (1u << 27)) && model->outs != 0) {
            model->phyWasOff = true;
            model->faults += (model->get(0x4064) & 4) != 0;                     // never under a drive that is out of reset
            model->phy.clear();
            model->phyByFirmware = false;
        }
        // 0x00b8, what the link is capable of, takes nothing: a Pi kept 00655812 when 00655813 was written. Its speed is that of
        // 0x04dc: 2 in both as the firmware leaves them, 3 in both under Linux at 8 GT/s, on two Pis
        if (offset == 0xdc && offset != model->stuck) {                                                   // upper half: PCI Express's Link Status 2. Bit 5 goes when 1 is written, the others only show
            const uint32_t old = model->get(offset);
            model->registers[offset] = (old & 0xffff0000 & ~(value & 0x00200000)) | (value & 0xffff);
        } else if (offset != model->stuck && offset != 0xb8 && !(offset == 0x4dc && model->staysAtThree && (model->get(offset) & 0xf) == 3)) {
            model->registers[offset] = value;
        }
        model->written.insert(offset);
        model->writes.emplace_back(offset, value);
    }
    void sleep(uint32_t milliseconds) { model->now += milliseconds; }
    void delay(uint32_t microseconds)
    {
        model->spun += microseconds;
        model->now += model->spun / 1000;
        model->spun %= 1000;
    }
    void wrote(uint32_t, uint32_t, uint32_t, uint32_t) { }
};

struct Machine {
    Model model;
    PCIe::Controller<Surroundings> controller;
    Machine() { controller.hardware.model = &model; }
};

constexpr uint64_t operator""_GiB(unsigned long long n) { return n << 30; }
constexpr uint64_t operator""_MiB(unsigned long long n) { return n << 20; }

} // namespace

using PCIe::Window;

@interface ControllerTests : XCTestCase
@end

@implementation ControllerTests

- (void)testOutboundWindowsLeadWhereTheyShould
{
    const Window windows[] = {
        { 0x1b'8000'0000, 0x8000'0000, 0x7ff0'0000 },           // below 4 GiB on the bus, for what has 32 bits only
        { 0x18'0000'0000, 0x4'0000'0000, 12_GiB },              // crosses a multiple of 4 GiB
        { 0x1b'0000'0000, 0, 0x10'0000 },                       // one MiB
        { 0xff'fff0'0000, 0x1234'0000'0000, 0x10'0000 },        // the last there is
    };
    for (uint32_t i = 0; i < 4; i++) {
        Machine m;
        m.model.registers = { { 0x4070 + 4 * i, 0x000f000f }, { 0x4080 + 8 * i, 0xabcdef00 }, { 0x4084 + 8 * i, 0x12345600 } };
        for (const Window &w : windows) {
            XCTAssertTrue(m.controller.setOutbound(i, w));
            XCTAssertTrue(m.controller.outbound(i) == w);
            for (uint64_t at : { uint64_t(0), uint64_t(4), w.size / 2, w.size - 1 }) {
                XCTAssertEqual(m.model.out(w.cpu + at).value_or(~0ull), w.bus + at);
            }
            XCTAssertFalse(m.model.out(w.cpu - 1).has_value());
            XCTAssertFalse(m.model.out(w.cpu + w.size).has_value());
        }
        XCTAssertEqual(m.model.get(0x4070 + 4 * i) & 0xf000f, 0x000f000fu);        // bits that are not the window's
        XCTAssertEqual(m.model.get(0x4080 + 8 * i) >> 8, 0xabcdefu);
        XCTAssertEqual(m.model.get(0x4084 + 8 * i) >> 8, 0x123456u);
        XCTAssertEqual(m.model.written.size(), 5u);
        XCTAssertEqual(m.model.faults, 0u);
    }
}

- (void)testInboundWindowsLeadWhereTheyShould
{
    const Window windows[] = { { 0, 0, 8_GiB }, { 0, 0, 16_GiB }, { 0, 0x10'0000'0000, 64_GiB }, { 4_GiB, 4_GiB, 4_GiB }, { 0x10'0013'0000, 0xff'ffff'f000, 0x1000 },
        { 0x8000, 0x10000, 0x8000 }, { 0x1'0000, 0x3'0000, 0x1'0000 } };
    for (uint32_t i = 0; i < 9; i++) {
        for (const Window &w : windows) {
            Machine m;
            XCTAssertTrue(m.controller.setInbound(i, w));
            XCTAssertTrue(m.controller.inbound(i) == w);
            for (uint64_t at : { uint64_t(0), w.size / 2, w.size - 1 }) {
                XCTAssertEqual(m.model.in(w.bus + at).value_or(~0ull), w.cpu + at);
            }
            XCTAssertFalse(m.model.in(w.bus + w.size).has_value());
            XCTAssertEqual(m.model.written.size(), 4u);
            XCTAssertEqual(m.model.faults, 0u);
        }
    }
}

- (void)testHowManyRangesTheNodeMayHave
{
    for (uint32_t bytes = 0; bytes <= 120; bytes++) {
        XCTAssertEqual(PCIe::areRangesUsable(bytes, false), bytes == 28, @"%u", bytes);
        XCTAssertEqual(PCIe::areRangesUsable(bytes, true), bytes == 28 || bytes == 56 || bytes == 84 || bytes == 112, @"%u", bytes);
    }
}

- (void)testRefusesWindowsThatCannotBe
{
    Machine m;
    const Window out[] = { { }, { 0x80000, 0, 0x10'0000 }, { 0, 0x80000, 0x10'0000 }, { 0, 0, 0x18'0000 }, { 0xff'fff0'0000, 0, 0x20'0000 }, { 0x100'0000'0000, 0, 0x10'0000 },
        { 0, ~0ull - 0xf'ffff, 0x20'0000 } };
    for (const Window &w : out) {
        XCTAssertFalse(m.controller.setOutbound(0, w));
    }
    const Window in[] = { { }, { 0, 0, 12_GiB }, { 0, 0, 0x800 }, { 0, 0, 128_GiB }, { 0x1000, 0, 0x2000 }, { 0, 4_GiB, 8_GiB }, { 0x100'0000'0000, 0, 0x1000 } };
    for (const Window &w : in) {
        XCTAssertFalse(m.controller.setInbound(0, w));
    }
    XCTAssertFalse(m.controller.setOutbound(4, { 0, 0, 0x10'0000 }));
    XCTAssertFalse(m.controller.setInbound(9, { 0, 0, 0x1000 }));
    XCTAssertTrue(m.model.written.empty());
}

- (void)testEverySizeHasItsCode
{
    XCTAssertEqual(PCIe::inboundCode(0x1000), 0x1cu);
    XCTAssertEqual(PCIe::inboundCode(0x8000), 0x1fu);
    XCTAssertEqual(PCIe::inboundCode(0x10000), 1u);
    XCTAssertEqual(PCIe::inboundCode(64_GiB), 21u);
    for (uint32_t code = 0; code < 32; code++) {
        const uint64_t size = PCIe::inboundSize(code);
        XCTAssertEqual(size != 0, (code >= 1 && code <= 21) || code >= 28);
        XCTAssertTrue(size == 0 || PCIe::inboundCode(size) == code);
    }
}

- (void)testWindowsThatAreOff
{
    Machine m;
    for (uint32_t i = 0; i < 10; i++) {
        XCTAssertEqual(m.controller.outbound(i).size, 0u);
        XCTAssertEqual(m.controller.inbound(i).size, 0u);
    }
    m.model.registers = { { 0x4034, 18 } };                     // a size, but not let through
    XCTAssertEqual(m.controller.inbound(1).size, 0u);
    XCTAssertFalse(m.controller.reachesMemory(0, 1));
    XCTAssertTrue(m.model.written.empty());
}

/// Whether a drive can reach all of the memory decides about copies.
- (void)testWhatMemoryDevicesReach
{
    Machine m;
    XCTAssertTrue(m.controller.setInbound(0, { 0, 0, 4_GiB }));
    XCTAssertTrue(m.controller.reachesMemory(0, 4_GiB));
    XCTAssertFalse(m.controller.reachesMemory(0, 4_GiB + 1));
    XCTAssertFalse(m.controller.reachesMemory(4_GiB, 1));
    XCTAssertFalse(m.controller.reachesMemory(5, ~0ull));
    XCTAssertTrue(m.controller.setInbound(0, { 0, 0x10'0000'0000, 64_GiB }));   // all of it, but elsewhere
    XCTAssertFalse(m.controller.reachesMemory(0, 1));
    XCTAssertTrue(m.controller.setInbound(3, { 0, 0, 8_GiB }));
    XCTAssertTrue(m.controller.reachesMemory(0x80000, 8_GiB - 0x80000));
}

- (void)testTheLink
{
    Machine m;
    XCTAssertFalse(m.controller.isLinkUp());
    m.model.registers = { { 0x4068, 0x10 }, { 0xbc, 0x1012'0000 } };
    XCTAssertFalse(m.controller.isLinkUp());                    // the wires only
    m.model.registers[0x4068] = 0xb0;
    XCTAssertTrue(m.controller.isLinkUp());
    XCTAssertEqual(m.controller.linkSpeed(), 2u);
    XCTAssertEqual(m.controller.linkWidth(), 1u);
    XCTAssertTrue(m.model.written.empty());
}

/// The registers of a Pi 5 as Linux had set them up, against the windows that it named. For processors: from 0x1b80000000 to 0x80000000 on the bus, up to 0x1bffffffff, and from 0x1800000000 to
/// 0x400000000, up to 0x1b7fffffff. For devices: from 0x1000000000 to 0, 64 GiB, and from 0xfffffff000 to 0x1000131000, 4 KiB. The link: 8 GT/s, one lane
- (void)testARealPi
{
    Machine m;
    m.model.registers = { { 0xbc, 0x10130042 }, { 0x4008, 0x00263480 }, { 0x400c, 0x80000000 }, { 0x4014, 0 }, { 0x4018, 4 }, { 0x402c, 0x15 }, { 0x4030, 0x10 },
        { 0x4034, 0xfffff01c }, { 0x4038, 0xff }, { 0x4068, 0x0003e0b0 }, { 0x4070, 0xfff08000 }, { 0x4074, 0x7ff00000 }, { 0x4080, 0x1b }, { 0x4084, 0x1b }, { 0x4088, 0x18 },
        { 0x408c, 0x1b }, { 0x40ac, 1 }, { 0x40b4, 0x00131001 }, { 0x40b8, 0x10 } };
    const Window memory = { 0x1b'8000'0000, 0x8000'0000, 0x8000'0000 }, more = { 0x18'0000'0000, 0x4'0000'0000, 0x3'8000'0000 };
    const Window all = { 0, 0x10'0000'0000, 64_GiB }, messages = { 0x10'0013'1000, 0xff'ffff'f000, 0x1000 };
    XCTAssertTrue(m.controller.outbound(0) == memory);
    XCTAssertTrue(m.controller.outbound(1) == more);
    XCTAssertTrue(m.controller.inbound(0) == all);
    XCTAssertTrue(m.controller.inbound(1) == messages);
    for (uint32_t i = 2; i < 9; i++) {
        XCTAssertEqual(m.controller.outbound(i).size, 0u);
        XCTAssertEqual(m.controller.inbound(i).size, 0u);
    }
    XCTAssertTrue(m.controller.isLinkUp());
    XCTAssertEqual(m.controller.linkSpeed(), 3u);
    XCTAssertEqual(m.controller.linkWidth(), 1u);
    XCTAssertFalse(m.controller.reachesMemory(0, 8_GiB));       // it does, but at other addresses
    XCTAssertTrue(m.controller.setInbound(0, { 0, 0, 64_GiB }));
    XCTAssertFalse(m.controller.reachesMemory(0, 8_GiB));       // and now at its own, but 2 GiB to 4 GiB is also the window towards devices
    XCTAssertTrue(m.controller.reachesMemory(0, 2_GiB));
}

/// The same Pi as its firmware leaves it to a kernel that it has started from RAM.
- (void)testWhatTheFirmwareLeaves
{
    Machine m;
    m.model.registers = { { 0xbc, 0x90110000 }, { 0x4008, 0xa8003000 }, { 0x400c, 0x80000000 }, { 0x4034, 0x15 }, { 0x4064, 0 }, { 0x4068, 0x0001e080 }, { 0x4070, 0x3ff00000 },
        { 0x4074, 0x10 }, { 0x4078, 0x10 }, { 0x407c, 0x10 }, { 0x4080, 0x18 }, { 0x4084, 0x18 }, { 0x40ac, 1 }, { 0x40b4, 1 } };
    const Window memory = { 0x18'0000'0000, 0x8000'0000, 0x4000'0000 }, all = { 0, 0, 64_GiB };
    XCTAssertFalse(m.controller.isLinkUp());                    // the drive is held in reset
    XCTAssertTrue(m.controller.outbound(0) == memory);
    for (uint32_t i = 1; i < 4; i++) {
        XCTAssertEqual(m.controller.outbound(i).size, 0u);
    }
    XCTAssertEqual(m.controller.inbound(0).size, 0u);
    XCTAssertTrue(m.controller.inbound(1) == all);
    XCTAssertFalse(m.controller.reachesMemory(0, 8_GiB));       // at the same addresses, but 2 GiB to 3 GiB is also the window towards devices
    XCTAssertTrue(m.controller.reachesMemory(0, 2_GiB));
    XCTAssertTrue(m.controller.reachesMemory(3_GiB, 5_GiB));
    XCTAssertEqual(m.model.in(0x1'2345'6789).value_or(0), 0x1'2345'6789ull);
    XCTAssertEqual(m.model.out(0x18'0000'0010).value_or(0), 0x8000'0010ull);
    uint64_t lost = 0;                                          // a device misses the GiB of memory that the window towards devices covers
    for (uint64_t at = kMemoryStart; at < kMemoryEnd; at += 1_MiB) {
        lost += !m.model.in(at).has_value();
    }
    XCTAssertEqual(lost, 1024u);
}

/// From what the firmware leaves to a link: three registers, in this order, and nothing else of the controller.
- (void)testLetsTheDriveOutOfReset
{
    using Controller = PCIe::Controller<Surroundings>;
    const std::map<uint32_t, uint32_t> firmware = { { 0x40a4, 0x00080000 }, { 0x4170, 0xdeaddead }, { 0x4064, 0 }, { 0x4068, 0x0001e080 }, { 0xbc, 0x90110000 } };
    const std::vector<std::pair<uint32_t, uint32_t>> three = { { 0x40a4, 0x00082000 }, { 0x4170, 0xffffffff }, { 0x4064, 4 } };
    for (uint32_t trains : { 1, 20, 195 }) {
        Machine m;
        m.model.registers = firmware;
        m.model.hasDrive = true;
        m.model.trains = trains;
        XCTAssertEqual(m.controller.readDevice(0), 0xffffffffu);        // nothing is asked without a link
        XCTAssertEqual(m.model.asked, 0u);
        XCTAssertTrue(m.model.writes.empty());
        XCTAssertEqual(m.controller.release(), Controller::Released::yes, @"%u ms", trains);
        XCTAssertTrue(m.model.writes == three);
        XCTAssertEqual(m.controller.readDevice(0), 0xffffffffu);        // as on the Pi: no bus numbers, so no request
        XCTAssertEqual(m.model.asked, 0u);
        XCTAssertTrue(m.controller.numberBuses());
        XCTAssertEqual(m.model.get(0x18), 0x00010100u);
        XCTAssertEqual(m.controller.readDevice(0), 0xa80c144du);
        XCTAssertEqual(m.controller.readDevice(4) & 4, 0u);
        XCTAssertEqual(m.controller.readDevice(8) >> 8, 0x010802u);
        XCTAssertEqual(m.controller.readDevice(0x1000), 0xffffffffu);
        XCTAssertTrue(m.controller.hold());
        XCTAssertEqual(m.model.get(0x4064), 0u);
        XCTAssertEqual(m.controller.readDevice(0), 0xffffffffu);
        XCTAssertEqual(m.model.faults, 0u);
        for (auto [offset, value] : m.model.writes) {
            XCTAssertTrue(offset == 0x40a4 || offset == 0x4170 || offset == 0x4064 || offset == 0x18 || offset == 0x9000, @"%#x", offset);
        }
    }
}

- (void)testWithoutALinkTheDriveGoesBackIntoReset
{
    Machine m;
    m.model.registers = { { 0x40a4, 0x00080000 }, { 0x4170, 0xdeaddead } };
    m.model.hasDrive = true;
    m.model.trains = 0;
    XCTAssertEqual(m.controller.release(), PCIe::Controller<Surroundings>::Released::noLink);
    XCTAssertEqual(m.model.get(0x4064), 0u);
    XCTAssertEqual(m.model.asked, 0u);
    XCTAssertEqual(m.model.now, 200u);                          // the limit
}

/// A register that does not take its value ends it there: what comes after is not written.
- (void)testStopsAtTheFirstRegisterThatIsNotAsWritten
{
    const uint32_t order[] = { 0x40a4, 0x4170, 0x4064 };
    for (size_t i = 0; i < 3; i++) {
        Machine m;
        m.model.registers = { { 0x40a4, 0x00080000 }, { 0x4170, 0xdeaddead } };
        m.model.hasDrive = true;
        m.model.stuck = order[i];
        XCTAssertEqual(m.controller.release(), PCIe::Controller<Surroundings>::Released::registerKeepsItsValue);
        XCTAssertEqual(m.model.writes.size(), i + 1);
        XCTAssertEqual(m.model.asked, 0u);
        XCTAssertFalse(m.model.get(0x4064) & 4);
    }
}

/// A Pi that starts from its SD card: its firmware never touches this lane, so there is no window either way. Before setUp() nothing may be asked of a device.
- (void)testAControllerThatTheFirmwareHasNotSetUp
{
    Machine m;
    m.model.hasDrive = true;
    for (uint32_t i = 0; i < 9; i++) {
        XCTAssertEqual(m.controller.outbound(i).size, 0u);
        XCTAssertEqual(m.controller.inbound(i).size, 0u);
    }
    XCTAssertFalse(m.controller.reachesMemory(0, 8_GiB));
    XCTAssertEqual(m.controller.readDevice(0), 0xffffffffu);
    XCTAssertEqual(m.model.asked, 0u);
    XCTAssertTrue(m.model.writes.empty());
}

/// The firmware states that the bridge has met or may meet, and the drive's link and answers after the set-up. A model of the chip, so these
/// show the order and the values; whether the chip agrees, only the Pi can show.
static const std::map<uint32_t, uint32_t> kNothing = { { 0x0000, 0x271214e4 }, { 0x4304, 0x08000000 } };          // never touched: the PHY off
static const std::map<uint32_t, uint32_t> kFirmwareWithDrive = { { 0x0000, 0x271214e4 }, { 0xb8, 0x00655812 }, { 0xbc, 0x90110000 }, { 0xdc, 0x00010002 }, { 0x4dc, 0x00315a12 }, { 0x4008, 0xa8003000 }, { 0x400c, 0x80000000 },
    { 0x4034, 0x15 }, { 0x4068, 0x0001e080 }, { 0x4070, 0x3ff00000 }, { 0x4074, 0x10 }, { 0x4078, 0x10 }, { 0x407c, 0x10 }, { 0x4080, 0x18 }, { 0x4084, 0x18 },
    { 0x40a4, 0x00080000 }, { 0x40ac, 1 }, { 0x40b4, 1 }, { 0x4170, 0xdeaddead }, { 0x4304, 0x00200080 } };
static const std::map<uint32_t, uint32_t> kLinux = { { 0x0000, 0x271214e4 }, { 0x18, 0x00010100 }, { 0xb8, 0x0064c813 }, { 0xdc, 0x401f0003 }, { 0x4dc, 0x00315a13 }, { 0x4008, 0x00263480 }, { 0x400c, 0x80000000 }, { 0x4018, 4 },
    { 0x402c, 0x15 }, { 0x4030, 0x10 }, { 0x4034, 0xfffff01c }, { 0x4038, 0xff }, { 0x4064, 4 }, { 0x4070, 0xfff08000 }, { 0x4074, 0x7ff00000 }, { 0x4080, 0x1b },
    { 0x4084, 0x1b }, { 0x4088, 0x18 }, { 0x408c, 0x1b }, { 0x40a4, 0x00082000 }, { 0x40ac, 1 }, { 0x40b4, 0x00131001 }, { 0x40b8, 0x10 }, { 0x4170, 0xffffffff },
    { 0x4304, 0x00110080 } };
static const Window kWindowInLowMemory = { 0x18'0000'0000, 0x0400'0000, 0x0400'0000 };          // below the kernel's memory on the bus
static constexpr uint64_t kMemoryStart = 0x4300'0000, kMemoryEnd = 8ull << 30;        // the kernel's, as the Pi's loader gives it
static constexpr PCIe::Memory kMemory = { kMemoryStart, kMemoryEnd };
static constexpr PCIe::Memory kWithLow = { kMemoryStart, kMemoryEnd, 0x0020'0000, 0x3a00'0000 };     // and the piece that the loader finds below it
static const Window kNodeWindow = { 0x18'0000'0000, 0x3c00'0000, 0x0400'0000 };           // between the two
static const Window kOverMemory = { 0x18'0000'0000, 0x8000'0000, 0x4000'0000 };          // over the kernel's memory: writes fail and reads are lost

- (void)testSetsUpTheControllerFromAnyState
{
    using SetUp = PCIe::Controller<Surroundings>::SetUp;
    for (const auto *state : { &kNothing, &kFirmwareWithDrive, &kLinux }) {
        Machine m;
        m.model.registers = *state;
        m.model.hasDrive = true;
        m.model.phyByFirmware = state != &kNothing;
        m.model.now = 1000;
        XCTAssertEqual(m.controller.setUp(kWindowInLowMemory, kMemory), SetUp::yes);
        XCTAssertTrue(m.controller.isLinkUp());
        XCTAssertTrue(m.controller.outbound(0) == kWindowInLowMemory);
        XCTAssertTrue(m.controller.reachesMemory(kMemoryStart, kMemoryEnd - kMemoryStart));
        XCTAssertFalse(m.controller.reachesMemory(0, 8_GiB));                       // the window towards devices is below the kernel's memory
        XCTAssertEqual(m.model.in(0x1'2345'6780).value_or(0), 0x1'2345'6780ull);      // a device's access lands where it means
        XCTAssertEqual(m.model.out(0x18'0000'0040).value_or(0), 0x0400'0040ull);
        for (uint32_t i = 0; i < 9; i++) {                                           // no other window leads into memory
            const Window w = m.controller.inbound(i);
            XCTAssertTrue(w.size == 0 || i == 1, @"window %u is open", i);
        }
        XCTAssertEqual(m.model.get(0x4008) >> 27, 21u);                             // the memory's size, 64 GiB
        XCTAssertEqual(m.model.get(0x4304) & (1u << 27), 0u);
        XCTAssertEqual(m.model.get(0xdc) & 0xf, 2u);
        XCTAssertEqual(m.model.get(0x043c) & 0xffffff, 0x060400u);
        XCTAssertTrue(m.controller.numberBuses());
        XCTAssertEqual(m.controller.readDevice(0), 0xa80c144du);
        XCTAssertEqual(m.model.faults, 0u);
        bool heldFirst = false;                                                      // the drive goes into reset before anything else is changed
        for (auto [offset, value] : m.model.writes) {
            if (offset == 0x4064) {
                heldFirst = (value & 4) == 0;
                break;
            }
        }
        XCTAssertTrue(heldFirst);
    }
}

/// With generation 3 allowed, and again with 2 when that gives no link: the second time ends as if there had been no first.
- (void)testTheSpeedThatIsAllowed
{
    using SetUp = PCIe::Controller<Surroundings>::SetUp;
    for (const auto *state : { &kNothing, &kFirmwareWithDrive, &kLinux }) {
        Machine good, bad, plain;
        for (Machine *m : { &good, &bad, &plain }) {
            m->model.registers = *state;
            m->model.hasDrive = true;
            m->model.now = 1000;
        }
        XCTAssertEqual(good.controller.setUp(kWindowInLowMemory, kMemory, 3), SetUp::yes);
        XCTAssertEqual(good.model.get(0xdc) & 0xf, 3u);
        XCTAssertEqual(good.model.get(0xb8) & 0xf, 3u);
        XCTAssertEqual(good.model.get(0x4dc), state == &kNothing ? 3u : 0x00315a13u);  // the rest of it as it was
        XCTAssertGreaterThan(good.model.asked, 0u);
        XCTAssertEqual(good.model.get(0x18), state == &kLinux ? 0x00010100u : 0u);     // the bus numbers too
        bad.model.fastest = 2;
        XCTAssertEqual(bad.controller.setUp(kWindowInLowMemory, kMemory, 3), SetUp::noLink);
        XCTAssertFalse(bad.model.get(0x4064) & 4);
        XCTAssertEqual(bad.controller.setUp(kWindowInLowMemory, kMemory, 2), SetUp::yes);
        XCTAssertEqual(plain.controller.setUp(kWindowInLowMemory, kMemory), SetUp::yes);
        bad.model.registers[0xdc] &= 0xffff;                                         // the upper half is history
        plain.model.registers[0xdc] &= 0xffff;
        XCTAssertTrue(bad.model.registers == plain.model.registers);
        for (uint32_t shapes : { 1u, 90u, 400u, 900u, 5000u }) {                     // it trains on after it is up: the drive is asked 100 ms after that, or it is no link
            Machine m;
            m.model.registers = *state;
            m.model.hasDrive = true;
            m.model.shapes = shapes;
            const uint32_t before = m.model.now;
            const SetUp result = m.controller.setUp(kWindowInLowMemory, kMemory, 3);
            XCTAssertEqual(result, shapes < 1000 ? SetUp::yes : SetUp::noLink, @"%u ms", shapes);
            XCTAssertEqual((m.model.get(0x4064) & 4) != 0, shapes < 1000);
            XCTAssertLessThan(m.model.now - before, 2000u);
            if (result == SetUp::yes) {
                XCTAssertTrue(m.controller.numberBuses());
                XCTAssertEqual(m.controller.readDevice(0), 0xa80c144du);
            }
            XCTAssertEqual(m.model.faults, 0u, @"%u ms", shapes);
        }
        XCTAssertEqual(good.model.faults + bad.model.faults + plain.model.faults, 0u);
    }
}

/// Whatever goes wrong with 3, the Pi starts with 2, and as if 3 had never been tried. What also goes wrong with 2 ends with the drive in reset.
- (void)testAnyFailureWithThreeIsFollowedByTwo
{
    using SetUp = PCIe::Controller<Surroundings>::SetUp;
    const struct {
        const char *what;
        void (*spoil)(Model &);
        SetUp first;
    } cases[] = {
        { "the speed not taken", [](Model &m) { m.stuck = 0x4dc; }, SetUp::registerKeepsItsValue },
        { "the speed not shown", [](Model &m) { m.apart = true; m.registers[0xb8] = 0x00655812; }, SetUp::registerKeepsItsValue },
        { "no link", [](Model &m) { m.fastest = 2; }, SetUp::noLink },
        { "it trains without end", [](Model &m) { m.shapes = 5000; }, SetUp::noLink },
        { "no answer", [](Model &m) { m.deafAbove = 2; }, SetUp::driveSilent },
        { "no bus numbers", [](Model &m) { m.stuck = 0x18; }, SetUp::driveSilent },
        { "no link, and the speed's register stays at 3", [](Model &m) { m.fastest = 2; m.staysAtThree = true; }, SetUp::noLink },
        { "no answer, and a drive that wakes slowly", [](Model &m) { m.deafAbove = 2; m.wakes = 900; }, SetUp::driveSilent },
        { "no answer, and none with 2 either", [](Model &m) { m.deafAbove = 0; }, SetUp::driveSilent },
    };
    for (const auto *state : { &kNothing, &kFirmwareWithDrive }) {
        Machine plain;
        plain.model.registers = *state;
        plain.model.hasDrive = true;
        XCTAssertEqual(plain.controller.setUp(kWindowInLowMemory, kMemory), SetUp::yes);
        XCTAssertEqual(plain.model.asked, 0u);
        for (const auto &c : cases) {
            Machine m;
            m.model.registers = *state;
            m.model.hasDrive = true;
            m.model.phyByFirmware = state != &kNothing;                                 // the second try must set it up as well as the first
            c.spoil(m.model);
            const auto start = m.controller.start(kWindowInLowMemory, kMemory, 3);
            XCTAssertEqual(start.tries[0].result, c.first, @"%s", c.what);
            XCTAssertEqual(start.result, SetUp::yes, @"%s", c.what);
            XCTAssertEqual(start.speed, 2u, @"%s", c.what);
            XCTAssertTrue(m.controller.isLinkUp(), @"%s", c.what);
            for (auto [offset, value] : m.model.registers) {
                if (offset == 0x9000 || offset == m.model.stuck || ((m.model.staysAtThree || m.model.stuck == 0x4dc) && (offset == 0x4dc || offset == 0xb8))) {
                    continue;                                                           // which request comes next, written before each; and what cannot be as wanted
                }
                const uint32_t mask = offset == 0xdc ? 0xffff : ~0u;                    // its upper half is history
                XCTAssertEqual(m.model.get(offset) & mask, (offset == 0xb8 && m.model.apart ? value : plain.model.get(offset)) & mask, @"%s: %#x", c.what, offset);
            }
            XCTAssertGreaterThanOrEqual(m.model.shortestRest, 100u, @"%s", c.what);
            XCTAssertLessThan(m.model.now, 10'000u, @"%s", c.what);                      // XNU waits a minute for its drive, and has other things to do in it
            if (m.model.deafAbove != 0 && m.model.stuck != 0x18) {                       // who comes next asks only twice: the drive must be awake
                XCTAssertTrue(m.controller.numberBuses());
                XCTAssertEqual(m.controller.readDevice(0), 0xa80c144du, @"%s", c.what);
            }
            XCTAssertEqual(m.model.faults, 0u, @"%s", c.what);
        }
        Machine dead;
        dead.model.registers = *state;
        dead.model.hasDrive = true;
        dead.model.trains = 0;
        const auto start = dead.controller.start(kWindowInLowMemory, kMemory, 3);
        XCTAssertTrue(start.failed == 4 && start.tries[0].result == SetUp::noLink && start.result == SetUp::noLink && start.speed == 2);
        XCTAssertFalse(dead.model.get(0x4064) & 4);
        XCTAssertEqual(dead.model.asked, 0u);
    }
    // where nothing may be written, there is no second try either
    for (int i = 0; i < 3; i++) {
        Machine m;
        m.model.registers = kFirmwareWithDrive;
        m.model.hasDrive = true;
        m.model.powered = i != 0;
        const auto start = m.controller.start(i == 1 ? kOverMemory : kWindowInLowMemory, i == 2 ? PCIe::Memory { kMemoryStart, 65_GiB } : kMemory, 3);
        const SetUp whys[] = { SetUp::notThisController, SetUp::windowOverMemory, SetUp::memoryOutOfReach };
        XCTAssertTrue(start.result == whys[i] && start.tries[0].result == whys[i] && start.failed == 1 && start.speed == 3);
        XCTAssertTrue(m.model.writes.empty());
    }
    // the first try alone also ends with the drive in reset; and a link may take its time
    Machine silent, slow, aimless;
    for (Machine *m : { &silent, &slow, &aimless }) {
        m->model.registers = kFirmwareWithDrive;
        m->model.hasDrive = true;
    }
    silent.model.deafAbove = 2;
    XCTAssertEqual(silent.controller.setUp(kWindowInLowMemory, kMemory, 3), SetUp::driveSilent);
    XCTAssertFalse(silent.model.get(0x4064) & 4);
    aimless.model.stuck = 0xdc;
    XCTAssertEqual(aimless.controller.setUp(kWindowInLowMemory, kMemory, 3), SetUp::registerKeepsItsValue);
    XCTAssertFalse(aimless.model.get(0x4064) & 4);
    XCTAssertEqual(aimless.controller.start(kWindowInLowMemory, kMemory, 3).result, SetUp::yes);
    slow.model.trains = 280;
    XCTAssertEqual(slow.controller.setUp(kWindowInLowMemory, kMemory), SetUp::yes);
    // 3 that works stays, and a try with 2 leaves the speed's register alone and asks nothing of the drive
    Machine good, two, none;
    for (Machine *m : { &good, &two, &none }) {
        m->model.registers = kFirmwareWithDrive;
        m->model.hasDrive = m != &none;
    }
    const auto start = good.controller.start(kWindowInLowMemory, kMemory, 3);
    XCTAssertTrue(start.failed == 0 && start.result == SetUp::yes && start.speed == 3);
    XCTAssertTrue(good.controller.isLinkUp());
    XCTAssertEqual(two.controller.start(kWindowInLowMemory, kMemory, 2).result, SetUp::yes);
    XCTAssertEqual(two.model.asked, 0u);
    XCTAssertFalse(two.model.written.contains(0x4dc) || two.model.written.contains(0x18));
    XCTAssertEqual(none.controller.start(kWindowInLowMemory, kMemory, 2).result, SetUp::noLink);
    XCTAssertEqual(none.model.outs, 3u);
}

/// A link that does not come up at first, as seen on a Pi: with 2 there are three tries, with 3 one more before them. The result is that of a start
/// that was good at once, each failure says what the link looked like, and an empty slot ends soon
- (void)testALinkThatIsMissedIsTriedAgain
{
    using SetUp = PCIe::Controller<Surroundings>::SetUp;
    for (const auto *state : { &kNothing, &kFirmwareWithDrive }) {
        Machine plain;
        plain.model.registers = *state;
        plain.model.hasDrive = true;
        XCTAssertEqual(plain.controller.setUp(kWindowInLowMemory, kMemory), SetUp::yes);
        for (uint32_t speed = 2; speed < 4; speed++) {
            const uint32_t most = speed == 3 ? 4 : 3;
            for (uint32_t misses = 0; misses < 6; misses++) {
                for (const bool phy : { false, true }) {                                // it comes only once the PHY has been off
                    Machine m;
                    m.model.registers = *state;
                    m.model.hasDrive = true;
                    m.model.phyByFirmware = state != &kNothing;
                    m.model.misses = misses;
                    m.model.needsPhyOff = phy;
                    m.model.wakes = 900;
                    m.model.registers[0xbc] = 0x50110000;
                    const auto start = m.controller.start(kWindowInLowMemory, kMemory, speed);
                    const uint32_t failed = phy ? std::max(misses, most - 1) : misses;
                    const bool good = failed < most;
                    XCTAssertEqual(start.result, good ? SetUp::yes : SetUp::noLink, @"%u, %u, %d", speed, misses, phy);
                    XCTAssertEqual(start.failed, std::min(failed, most));
                    XCTAssertEqual(start.speed, failed == 0 ? speed : 2u);
                    XCTAssertEqual(m.model.outs, good ? failed + 1 : most);
                    XCTAssertEqual((m.model.get(0x4064) & 4) != 0, good);
                    XCTAssertEqual(m.model.phyWasOff, start.failed + 1 >= most);         // only before the last
                    for (uint32_t i = 0; i < start.failed; i++) {
                        const auto &t = start.tries[i];
                        XCTAssertTrue(t.result == SetUp::noLink && t.speed == (i == 0 ? speed : 2) && t.link == 0x50110000);
                        XCTAssertEqual(t.status & 0x34u, 4u);                            // the drive was out of reset, and no link
                    }
                    if (start.failed != 0) {
                        XCTAssertGreaterThanOrEqual(m.model.shortestRest, 100u);
                    }
                    if (!good) {
                        XCTAssertLessThan(m.model.now, 2500u);
                        XCTAssertEqual(m.model.asked, 0u);
                    } else if (failed != 0) {
                        XCTAssertTrue(m.controller.numberBuses());                      // awake: who comes next asks only twice
                        XCTAssertEqual(m.controller.readDevice(0), 0xa80c144du);
                        for (auto [offset, value] : plain.model.registers) {
                            if (offset != 0x18 && offset != 0xb8 && offset != 0xbc && offset != 0x4dc) {
                                const uint32_t mask = offset == 0xdc ? 0xffff : ~0u;
                                XCTAssertEqual(m.model.get(offset) & mask, value & mask, @"%#x", offset);
                            }
                        }
                    }
                    XCTAssertEqual(m.model.faults, 0u);
                }
            }
        }
    }
}

/// A device reaches every byte of the Pi's memory at its own address: none of it may share its address with the window towards devices.
- (void)testDevicesReachAllOfMemory
{
    Machine m;
    m.model.registers = kNothing;
    m.model.hasDrive = true;
    m.model.phyByFirmware = false;
    XCTAssertEqual(m.controller.setUp(kWindowInLowMemory, kMemory), PCIe::Controller<Surroundings>::SetUp::yes);
    uint64_t lost = 0, first = 0;
    for (uint64_t at = kMemoryStart; at < kMemoryEnd; at += 1_MiB) {
        if (m.model.in(at + 4096) != std::optional<uint64_t>(at + 4096)) {
            first = lost++ == 0 ? at : first;
        }
    }
    XCTAssertEqual(lost, 0u, @"%llu MiB of memory out of reach, from %#llx on", lost, first);
}

/// A window towards devices over memory is refused before anything is written, also one that only touches it.
- (void)testRefusesAWindowOverMemory
{
    using SetUp = PCIe::Controller<Surroundings>::SetUp;
    for (const Window &w : { kOverMemory, Window { 0x18'0000'0000, kMemoryStart - 1_MiB, 2_MiB }, Window { 0x18'0000'0000, kMemoryEnd - 1_MiB, 1_MiB },
             Window { 0x18'0000'0000, 0, 2_GiB }, Window { 0x18'0000'0000, ~0ull - 1_MiB, 2_MiB }, Window { 0x18'0000'0000, 0x0400'0000, 0 } }) {
        Machine m;
        m.model.registers = kFirmwareWithDrive;
        m.model.hasDrive = true;
        XCTAssertEqual(m.controller.setUp(w, kMemory), SetUp::windowOverMemory);
        XCTAssertTrue(m.model.writes.empty());
    }
    Machine m;
    m.model.registers = kFirmwareWithDrive;
    m.model.hasDrive = true;
    XCTAssertEqual(m.controller.setUp({ 0x18'0000'0000, kMemoryStart - 64_MiB, 64_MiB }, kMemory), SetUp::yes);    // right below it is enough
    Machine above;
    above.model.registers = kFirmwareWithDrive;
    above.model.hasDrive = true;
    XCTAssertEqual(above.controller.setUp({ 0x18'0000'0000, kMemoryEnd, 1_GiB }, kMemory), SetUp::yes);      // and so is right above
    Machine far;
    far.model.registers = kFirmwareWithDrive;
    XCTAssertEqual(far.controller.setUp(kWindowInLowMemory, { kMemoryStart, 65_GiB }), SetUp::memoryOutOfReach);
    XCTAssertTrue(far.model.writes.empty());
}

/// The piece below the kernel's memory, /chosen/low-memory: only 16 bytes with a length are one, and one that cannot be is no reason to go on.
- (void)testReadsThePieceBelow
{
    const auto bytes = [](uint64_t start, uint64_t length) {
        std::vector<uint8_t> b(16);
        for (int i = 0; i < 8; i++) {
            b[i] = static_cast<uint8_t>(start >> 8 * i);
            b[8 + i] = static_cast<uint8_t>(length >> 8 * i);
        }
        return b;
    };
    PCIe::Memory m = kMemory;
    XCTAssertTrue(m.setLow(nullptr, 0) && !m.hasLow());
    const auto piece = bytes(0x0020'0000, 0x39e0'0000);
    for (size_t size : { 0, 8, 15, 17, 24 }) {
        XCTAssertTrue(m.setLow(std::vector<uint8_t>(32, 1).data(), size) && !m.hasLow(), @"%zu bytes", size);
    }
    XCTAssertTrue(m.setLow(bytes(0, 0).data(), 16) && !m.hasLow());                  // the loader found none
    XCTAssertTrue(m.setLow(piece.data(), 16) && m.hasLow());
    XCTAssertEqual(m.low, 0x0020'0000u);
    XCTAssertEqual(m.lowEnd, 0x3a00'0000u);
    XCTAssertEqual(m.start, kMemoryStart);
    XCTAssertEqual(m.end, kMemoryEnd);
    for (auto [address, isIn] : std::initializer_list<std::pair<uint64_t, bool>> { { 0, false }, { 0x001f'ffff, false }, { 0x0020'0000, true }, { 0x39ff'ffff, true }, { 0x3a00'0000, false },
             { kMemoryStart - 1, false }, { kMemoryStart, true }, { kMemoryEnd - 1, true }, { kMemoryEnd, false } }) {
        XCTAssertEqual(m.has(address), isIn, @"%#llx", address);
    }
    XCTAssertFalse(kMemory.has(0));                                                 // no piece: not one from 0 to 0 either
    XCTAssertTrue(m.setLow(bytes(kMemoryStart - 2_MiB, 2_MiB).data(), 16) && m.lowEnd == kMemoryStart);          // up to the kernel's own is enough
    for (const auto &wrong : { bytes(kMemoryStart - 2_MiB, 2_MiB + 1), bytes(kMemoryStart, 2_MiB), bytes(5_GiB, 2_MiB), bytes(0x0020'0000, ~0ull), bytes(~0ull, 2) }) {
        XCTAssertFalse(m.setLow(wrong.data(), 16));
        XCTAssertFalse(m.hasLow());
    }
}

/// Both pieces count, each by itself, and before anything is written. A window in the middle of the low piece is refused, too.
- (void)testRefusesAWindowOverEitherPiece
{
    using SetUp = PCIe::Controller<Surroundings>::SetUp;
    const uint64_t cpu = 0x18'0000'0000;
    const struct { Window window; bool low, both; } cases[] = {                      // whether it is right without the low piece, and with it
        { kNodeWindow, true, true }, { kWindowInLowMemory, true, false }, { kOverMemory, false, false }, { { cpu, 0x3a00'0000, 0x0900'0000 }, true, true },
        { { cpu, 0x39f0'0000, 1_MiB }, true, false }, { { cpu, 0x3a00'0000, 1_MiB }, true, true }, { { cpu, 0x0020'0000, 1_MiB }, true, false }, { { cpu, 0x0010'0000, 1_MiB }, true, true },
        { { cpu, 0, 0x4000'0000 }, true, false }, { { cpu, 0x3c00'0000, 0x0710'0000 }, false, false } };
    for (const auto &c : cases) {
        for (bool hasLow : { false, true }) {
            for (const auto *state : { &kNothing, &kFirmwareWithDrive }) {
                Machine m;
                m.model.registers = *state;
                m.model.hasDrive = true;
                m.model.phyByFirmware = state != &kNothing;
                const bool isRight = hasLow ? c.both : c.low;
                XCTAssertEqual(m.controller.setUp(c.window, hasLow ? kWithLow : kMemory), isRight ? SetUp::yes : SetUp::windowOverMemory, @"%#llx, %d", c.window.bus, hasLow);
                XCTAssertEqual(m.model.writes.empty(), !isRight);
                if (isRight) {
                    XCTAssertTrue(m.controller.reachesMemory(hasLow ? kWithLow : kMemory), @"%#llx, %d", c.window.bus, hasLow);
                }
            }
        }
    }
}

/// With the node's window a device reaches every MiB of both pieces; one that lies in the low piece costs 64 of it.
- (void)testDevicesReachBothPieces
{
    for (const Window &w : { kNodeWindow, kWindowInLowMemory }) {
        Machine m;
        m.model.registers = kNothing;
        m.model.hasDrive = true;
        m.model.phyByFirmware = false;
        XCTAssertEqual(m.controller.setUp(w, kMemory), PCIe::Controller<Surroundings>::SetUp::yes);
        uint64_t lost = 0;
        for (uint64_t at = kWithLow.low; at < kMemoryEnd; at += at + 1_MiB == kWithLow.lowEnd ? kMemoryStart - at : 1_MiB) {
            lost += m.model.in(at + 4096) != std::optional<uint64_t>(at + 4096);
        }
        XCTAssertEqual(lost, w == kNodeWindow ? 0u : 64u);
        XCTAssertEqual(m.controller.reachesMemory(kWithLow), w == kNodeWindow);
        XCTAssertTrue(m.controller.reachesMemory(kMemory));
    }
    // a second window that a firmware has left open: setUp() does not touch it, so the look at the registers afterwards has to find it
    for (uint32_t i = 1; i < PCIe::kOutboundWindows; i++) {
        for (uint64_t bus : { 0x1000'0000ull, 0x8000'0000ull, 0x3a00'0000ull }) {
            Machine m;
            m.model.registers = kFirmwareWithDrive;
            m.model.hasDrive = true;
            XCTAssertTrue(m.controller.setOutbound(i, { 0x1c'0000'0000, bus, 32_MiB }));
            XCTAssertEqual(m.controller.setUp(kNodeWindow, kWithLow), PCIe::Controller<Surroundings>::SetUp::yes);
            XCTAssertEqual(m.controller.reachesMemory(kWithLow), bus == 0x3a00'0000);
            XCTAssertEqual(m.controller.reachesMemory(kMemory), bus != 0x8000'0000);
        }
    }
}

/// Every way of failing ends with the drive in reset and nothing asked of it.
- (void)testFailsCleanly
{
    using SetUp = PCIe::Controller<Surroundings>::SetUp;
    {
        Machine m;
        m.model.registers = kNothing;
        m.model.powered = false;
        m.model.hasDrive = true;
        XCTAssertEqual(m.controller.setUp(kWindowInLowMemory, kMemory), SetUp::notThisController);
        XCTAssertTrue(m.model.writes.empty());
    }
    {
        Machine m;
        m.model.registers = kNothing;
        m.model.hasDrive = true;
        m.model.phyByFirmware = false;
        m.model.stuck = 0x4304;                                 // the PHY stays off, so MDIO stays busy
        const SetUp result = m.controller.setUp(kWindowInLowMemory, kMemory);
        XCTAssertTrue(result == SetUp::registerKeepsItsValue || result == SetUp::phyDoesNotAnswer);
        XCTAssertFalse(m.model.get(0x4064) & 4);
    }
    {
        Machine m;
        m.model.registers = kFirmwareWithDrive;
        m.model.hasDrive = true;
        m.model.trains = 0;
        XCTAssertEqual(m.controller.setUp(kWindowInLowMemory, kMemory), SetUp::noLink);
        XCTAssertFalse(m.model.get(0x4064) & 4);
        XCTAssertEqual(m.model.asked, 0u);
    }
    // a register that does not take its value, at every place
    Machine probe;
    probe.model.registers = kFirmwareWithDrive;
    probe.model.hasDrive = true;
    probe.controller.setUp(kWindowInLowMemory, kMemory);
    std::set<uint32_t> places;
    for (auto [offset, value] : probe.model.writes) {
        if (offset != 0x4064 && offset != 0x1100 && offset != 0x1104 && offset != 0x4410 && offset != 0x4414) {
            places.insert(offset);
        }
    }
    XCTAssertGreaterThan(places.size(), 20u);
    for (uint32_t offset : places) {
        Machine m;
        m.model.registers = kFirmwareWithDrive;
        m.model.hasDrive = true;
        m.model.stuck = offset;
        if (m.model.get(offset) == 0 && offset >= 0x4000) {                    // a register that keeps 0 cannot show it when 0 is what is wanted
            m.model.registers[offset] = 0x5a5a5a5a & 0xfffffffe;
        }
        const SetUp result = m.controller.setUp(kWindowInLowMemory, kMemory);
        if (result == SetUp::yes) {                                             // only if it already had the value
            continue;
        }
        XCTAssertEqual(result, SetUp::registerKeepsItsValue, @"%#x", offset);
        XCTAssertFalse(m.model.get(0x4064) & 4, @"%#x", offset);
        XCTAssertEqual(m.model.asked, 0u);
    }
}

/// Looking must stay away from what a read could disturb, and in order, so that a log is easy to compare.
- (void)testWhatIsLookedAt
{
    uint32_t last = 0;
    for (uint32_t offset : PCIe::kTelling) {
        XCTAssertEqual(offset % 4, 0u);
        XCTAssertTrue(offset == 0 || offset > last, @"%#x", offset);
        XCTAssertLessThan(offset, 0x4500u);
        XCTAssertFalse(offset >= 0x1100 && offset <= 0x1108, @"%#x is the PHY's", offset);
        last = offset;
    }
}

/// What goes to the serial console after the first look: an error when it appears, not while it stays, and again after it was gone.
- (void)testSpeaksOfAnErrorOnce
{
    constexpr PCIe::Watched well = { 0x0010, 0, 0, 0x9012, 0x0010, 0x0003e0bf };
    const auto with = [well](uint32_t PCIe::Watched::*word, uint32_t bits) {
        PCIe::Watched w = well;
        w.*word |= bits;
        return w;
    };
    const auto spoken = [](std::initializer_list<PCIe::Watched> looks) {
        std::string s;
        const PCIe::Watched *before = nullptr;
        for (const PCIe::Watched &now : looks) {
            if (before != nullptr) {
                s += now.hasNewError(*before) ? "!" : ".";
                XCTAssertFalse(now.hasNewError(*before) && now.tellsTheSameAs(*before));       // watch() asks the second first
            }
            before = &now;
        }
        return s;
    };
    const auto lost = with(&PCIe::Watched::drive, 0xffff), asked = with(&PCIe::Watched::device, 0x8), aborted = with(&PCIe::Watched::port, 0x2000), below = with(&PCIe::Watched::below, 0x8000);
    for (const auto &error : { lost, asked, aborted, below }) {
        XCTAssertEqual(spoken({ well, well, error, error, error, well, well, error, error }), ".!....!.");
        XCTAssertEqual(spoken({ error, error, well, error }), "..!");                 // there at the first look, which has its own line
    }
    PCIe::Watched both = lost;
    both.device |= 0x8;
    XCTAssertEqual(spoken({ well, lost, both, both, lost, both }), "!!..!");          // a second kind while the first one stays
    // whatever comes and goes without a fault, and a link at another speed, are none
    auto unsteady = with(&PCIe::Watched::device, 0x1);
    unsteady.drive ^= 0x8;
    unsteady.controller ^= 0x6000f;
    XCTAssertEqual(spoken({ well, unsteady, well, with(&PCIe::Watched::link, 0x9), unsteady }), "....");
}

/// The values are from starts without a fault, on two Pis and in QEMU.
- (void)testWhatTheWatchSpeaksOf
{
    constexpr PCIe::Watched one = { 0x0010, 0, 0, 0x9012, 0x0010, 0x0003e0bf }, other = { 0x0010, 0, 0, 0x9012, 0x0011, 0x0003e0b0 }, qemu = { 0x0010, 0, 0, 0x2011, 0x0010, 0 };
    for (const PCIe::Watched &well : { one, other, qemu }) {
        XCTAssertFalse(well.hasError());
        XCTAssertTrue(well.tellsTheSameAs(well));
        PCIe::Watched other = well;
        other.drive ^= 0x0008;                                                  // an interrupt is pending
        other.controller ^= 0x6000f;
        XCTAssertTrue(other.tellsTheSameAs(well));
        XCTAssertFalse(other.hasError());
        XCTAssertFalse(other == well);                                          // the registry gets it all the same
        // every other bit of every word is a change, and these are errors
        uint32_t PCIe::Watched::*const words[] = { &PCIe::Watched::port, &PCIe::Watched::below, &PCIe::Watched::device, &PCIe::Watched::link, &PCIe::Watched::drive, &PCIe::Watched::controller };
        const uint32_t silent[] = { 0, 0, 0x0001, 0, 0x0008, 0x6000f }, errors[] = { 0xf900, 0xf900, 0x000e, 0, 0xf900, 0 };
        for (int w = 0; w < 6; w++) {
            for (int bit = 0; bit < 32; bit++) {
                PCIe::Watched changed = well;
                changed.*words[w] ^= 1u << bit;
                XCTAssertEqual(changed.tellsTheSameAs(well), (silent[w] >> bit & 1) != 0, @"word %d, bit %d", w, bit);
                XCTAssertEqual(changed.hasError(), (errors[w] >> bit & 1) != 0, @"word %d, bit %d", w, bit);
            }
        }
        PCIe::Watched gone = well;
        gone.drive = 0xffff;
        XCTAssertTrue(gone.hasError());
    }
}

- (void)testNotRP1sController
{
    XCTAssertEqual(PCIe::kExternalLane, 0x10'0011'0000ull);
    XCTAssertLessThanOrEqual(PCIe::kExternalLane + PCIe::kControllerSize, 0x10'0012'0000ull);
}

@end
