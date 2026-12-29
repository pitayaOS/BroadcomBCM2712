//
//  PortProgramTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs PortProgram.hpp's steps on the Mac against registers that exist only here. That the order is the recorded one is not tested here (PortProgram.hpp says where it is from); here is what the recording's
//  writes do not tell: when the firmware and the monitor are asked, what is waited for, and that one port leaves the other alone.
//

#import <XCTest/XCTest.h>
#include <map>
#include <set>
#include <utility>
#include <vector>
#include "../../BroadcomBCM2712Display/PortProgram.hpp"

using namespace Display;

namespace {

constexpr Timing k4K60 = Tables::kHz(Tables::plus(3840, 176, 88, 296), Tables::plus(2160, 8, 10, 72), 594000);
constexpr Timing k1080p60 = Tables::kHz(Tables::plus(1920, 88, 44, 148), Tables::plus(1080, 4, 5, 36), 148500);

PortMode mode(const Timing &timing, Form form) { return { timing, form, true, 16, 0, PortPacket::k16to9 }; }

/// Where the first such step is; -1: nowhere
int find(const PortProgram &p, PortStep::Kind kind, PortStep::Block block = PortStep::kNone, uint32_t offset = 0, int from = 0)
{
    for (int i = from; i < static_cast<int>(p.count); i++) {
        if (p.steps[i].kind == kind && p.steps[i].block == block && p.steps[i].offset == offset) {
            return i;
        }
    }
    return -1;
}

} // namespace

@interface PortProgramTests : XCTestCase
@end

@implementation PortProgramTests

- (void)testTheFirmwareAndTheMonitorAreAskedInTime
{
    for (uint32_t number = 0; number < 2; number++) {
        const PortProgram fast = PortProgram::on({ number }, mode(k4K60, k422), 0x36), slow = PortProgram::on({ number }, mode(k1080p60, kRGB8), 0x36);
        for (const PortProgram *p : { &fast, &slow }) {
            const int clock = find(*p, PortStep::kClock);
            XCTAssertGreaterThanOrEqual(clock, 0);
            XCTAssertLessThan(clock, find(*p, PortStep::kWrite, PortStep::kPort, Port::kOscillator));
            for (int i = 0; i < clock; i++) {
                XCTAssertNotEqual(p->steps[i].block, PortStep::kPort, @"the port may have no clock before");
            }
            XCTAssertEqual(find(*p, PortStep::kClock, PortStep::kNone, 0, clock + 1), -1);
        }
        XCTAssertEqual(fast.steps[find(fast, PortStep::kClock)].value, 599'940'000u);
        const int tell = find(fast, PortStep::kTellMonitor);
        XCTAssertGreaterThanOrEqual(tell, 0);
        XCTAssertEqual(fast.steps[tell].value, 1u);
        XCTAssertEqual(find(fast, PortStep::kChange, PortStep::kPort, Port::kScramble), tell + 1);
        uint32_t waited = 0;                                    // at least a millisecond before anything of the signal, and by far not 100
        for (int i = tell + 1; i < find(fast, PortStep::kWrite, PortStep::kPort, Port::kOscillator); i++) { waited += fast.steps[i].kind == PortStep::kWait ? fast.steps[i].value : 0; }
        XCTAssertTrue(waited >= 1'000 && waited <= 10'000);
        XCTAssertEqual(slow.count + 3, fast.count);             // told, scrambled, waited for: nothing else is another
        XCTAssertEqual(find(slow, PortStep::kTellMonitor), -1);
        const PortProgram scrambled = PortProgram::off({ number }, true), plain = PortProgram::off({ number }, false);
        const int untell = find(scrambled, PortStep::kTellMonitor);
        XCTAssertEqual(scrambled.steps[untell].value, 0u);
        XCTAssertGreaterThan(untell, find(scrambled, PortStep::kWrite, PortStep::kPort, 0xd00), @"the signal ends first");
        XCTAssertEqual(find(plain, PortStep::kTellMonitor), -1);
    }
}

- (void)testAPacketIsOnlyWrittenWhenThePortHasLetGoOfIt
{
    const PortProgram p = PortProgram::on({ 0 }, mode(k1080p60, kRGB8), 0x36);
    const struct { uint32_t offset, bit; } kPackets[] = { { Port::kPicturePacket, 1u << 2 }, { Port::kSourcePacket, 1u << 3 }, { Port::kVendorPacket, 1u << 1 } };
    for (const auto &packet : kPackets) {
        const int first = find(p, PortStep::kWrite, PortStep::kPort, packet.offset);
        XCTAssertGreaterThan(first, 1);
        const PortStep &off = p.steps[first - 2], &gone = p.steps[first - 1], &on = p.steps[first + 9], &taken = p.steps[first + 10];
        XCTAssertTrue(off.kind == PortStep::kChange && off.offset == 0x4c4 && off.mask == packet.bit && off.value == 0);
        XCTAssertTrue(gone.kind == PortStep::kUntil && gone.offset == 0x4cc && gone.mask == packet.bit && gone.value == 0 && gone.most > 0);
        for (uint32_t i = 0; i < 9; i++) {
            XCTAssertTrue(p.steps[first + i].kind == PortStep::kWrite && p.steps[first + i].offset == packet.offset + 4 * i);
        }
        XCTAssertTrue(on.kind == PortStep::kChange && on.offset == 0x4c4 && on.mask == packet.bit && on.value == packet.bit);
        XCTAssertTrue(taken.kind == PortStep::kUntil && taken.offset == 0x4cc && taken.mask == packet.bit && taken.value == packet.bit && taken.most > 0);
    }
}

- (void)testOnePortLeavesTheOtherAlone
{
    std::set<uint32_t> places[2];
    for (uint32_t number = 0; number < 2; number++) {
        for (const PortProgram &p : { PortProgram::off({ number }, true), PortProgram::on({ number }, mode(k4K60, kRGB8), 0x36) }) {
            XCTAssertLessThanOrEqual(p.count, PortProgram::kMost);
            for (uint32_t i = 0; i < p.count; i++) {
                const PortStep &s = p.steps[i];
                XCTAssertEqual(s.value & ~s.mask & (s.kind == PortStep::kChange ? ~0u : 0), 0u, @"no bit outside of its mask");
                if (s.block == PortStep::kColours && s.offset == 0x8) {
                    XCTAssertEqual(s.kind, PortStep::kChange);
                    XCTAssertEqual(s.mask, 8u << number);
                } else if (s.block == PortStep::kShared && s.offset == 0) {
                    XCTAssertEqual(s.value, 0u);
                } else if (s.block == PortStep::kUnit || s.block == PortStep::kColours || s.block == PortStep::kShared) {
                    places[number].insert(static_cast<uint32_t>(s.block) << 16 | s.offset);
                }
            }
        }
    }
    XCTAssertEqual(places[0].size(), places[1].size());
    for (uint32_t place : places[0]) {
        XCTAssertEqual(places[1].count(place), 0u, @"%x", place);
    }
}

- (void)testWhatThePortCannotSendIsRefused
{
    XCTAssertTrue(mode(k4K60, kRGB8).isPossible());
    XCTAssertTrue(mode(k4K60, k422).isPossible());
    XCTAssertFalse(mode(k4K60, kRGB10).isPossible(), @"742.5 MHz");
    XCTAssertFalse(mode(k4K60, k420x8).isPossible());
    XCTAssertTrue(mode(k1080p60, kRGB10).isPossible());
    Timing slow = k1080p60;
    slow.clock = 24'999'999;
    XCTAssertFalse(mode(slow, kRGB8).isPossible());
    Timing wide = k1080p60;
    wide.h.active = 4098;
    XCTAssertFalse(mode(wide, kRGB8).isPossible());
}

- (void)testTheSourceNamesItself
{
    const PortPacket p = PortPacket::source();
    XCTAssertEqual(p.words[0], 0x190183u);
    uint32_t sum = 0;
    for (uint32_t word : p.words) {
        for (int i = 0; i < 4; i++) {
            sum += word >> 8 * i & 0xff;
        }
    }
    XCTAssertEqual(sum & 0xff, 0u);
    XCTAssertEqual(p.words[1] >> 8, 0x4d4342u);             // "BCM"
}

@end
