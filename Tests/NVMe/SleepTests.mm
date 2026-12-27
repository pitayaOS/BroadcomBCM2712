//
//  SleepTests.mm
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  When the link may sleep, and when that is taken back. The numbers here are the standard's, written out: 1 is L0s, 2 is L1.
//

#import <XCTest/XCTest.h>
#include <vector>
#include "../../BroadcomBCM2712NVMe/Sleep.hpp"

namespace {

using NVMe::Wake;

/// The two ends, as Apple's setASPMState() leaves them: only what both offer. It reads each register, changes it and writes it back, and does not see that a read had no answer
struct Ends {
    uint32_t offered = 2, port = 0x40, drive = 0x140;
    bool answers = true, takes = true, refuses = false, portTakes = true, portAnswers = true;
    int lost = 0;                                                       ///< So many of set()'s reads of the drive get no answer
    std::vector<uint32_t> told = {}, restored = {};

    bool set(uint32_t states)
    {
        told.push_back(states);
        if (refuses) {
            return false;
        }
        if (portTakes) {
            port = (port & ~3u) | (states & offered);
        }
        if (answers && takes) {
            const uint32_t read = lost > 0 ? 0xffff : drive;
            lost -= lost > 0;
            drive = ((read & ~3u) | (states & offered)) & (lost >= 0 && read == 0xffff ? 0xfffcu | states : 0xffffu);
            if (read != 0xffff) {
                drive &= ~0x100u;                                       // it takes the clock's power management off
            }
        }
        return true;
    }
    uint32_t control(NVMe::End end) { return end == NVMe::End::port ? (portAnswers ? port : 0xffffffff) : answers ? drive : 0xffffffff; }
    void restore(uint32_t control)
    {
        restored.push_back(control);
        if (answers && takes) {
            drive = control;
        }
    }
};

using Sleep = NVMe::Sleep<Ends>;
using Told = std::vector<uint32_t>;

} // namespace

@interface SleepTests : XCTestCase
@end

@implementation SleepTests

- (void)testWhatIsAskedFor
{
    const uint32_t zero = 0, one = 1, two = 2, three = 3, four = 4, much = 0xffffffff;
    XCTAssertEqual(NVMe::sleepAsked(nullptr, nullptr), 0u);             // off by itself
    XCTAssertEqual(NVMe::sleepAsked(nullptr, &two), 2u);
    XCTAssertEqual(NVMe::sleepAsked(&two, nullptr), 2u);
    XCTAssertEqual(NVMe::sleepAsked(&zero, &two), 0u);                  // the argument can also take it back
    XCTAssertEqual(NVMe::sleepAsked(&one, &two), 1u);
    XCTAssertEqual(NVMe::sleepAsked(&three, &zero), 3u);
    for (const uint32_t *wrong : { &four, &much }) {
        XCTAssertEqual(NVMe::sleepAsked(wrong, nullptr), 0u);
        XCTAssertEqual(NVMe::sleepAsked(nullptr, wrong), 0u);
        XCTAssertEqual(NVMe::sleepAsked(wrong, &two), 0u);
    }
}

- (void)testNothingIsDoneUnasked
{
    Sleep s;
    XCTAssertEqual(s.begin(0), 0u);
    for (int i = 0; i < 8; i++) {
        XCTAssertEqual(s.look(i & 1, i & 2), Wake::no);
    }
    XCTAssertTrue(s.link.told.empty());
}

- (void)testOnlyWhatBothEndsOffer
{
    for (uint32_t offered = 0; offered < 4; offered++) {
        for (uint32_t asked = 1; asked < 4; asked++) {
            Sleep s;
            s.link.offered = offered;
            XCTAssertEqual(s.begin(asked), asked & offered);
            XCTAssertEqual(s.states, asked & offered);
            XCTAssertTrue(s.link.told == Told { asked });
            XCTAssertEqual(s.look(true, false), (asked & offered) != 0 ? Wake::slowCommands : Wake::no);
        }
    }
    Sleep refused;
    refused.link.refuses = true;
    XCTAssertEqual(refused.begin(2), 0u);
    XCTAssertEqual(refused.look(true, true), Wake::no);
}

- (void)testItIsTakenBackOnceAndForGood
{
    for (const bool slow : { true, false }) {
        Sleep s;
        XCTAssertEqual(s.begin(2), 2u);
        for (int i = 0; i < 10; i++) {
            XCTAssertEqual(s.look(false, false), Wake::no);
        }
        XCTAssertTrue(s.link.told == Told { 2 });                       // as long as all is well nothing is written
        XCTAssertEqual(s.look(slow, true), slow ? Wake::slowCommands : Wake::linkErrors);
        XCTAssertEqual(s.states, 0u);
        XCTAssertEqual(s.link.drive, 0x40u);
        XCTAssertEqual(s.link.port, 0x40u);
        for (int i = 0; i < 10; i++) {
            XCTAssertEqual(s.look(i & 1, i & 2), Wake::no);
        }
        XCTAssertTrue(s.link.told == (Told { 2, 0 }));
        XCTAssertEqual(s.why, slow ? Wake::slowCommands : Wake::linkErrors);
    }
}

/// A drive that hangs does not answer, or does not take it: it is told again until it has.
- (void)testADriveThatDoesNotHear
{
    for (int how = 0; how < 3; how++) {
        Sleep s;
        XCTAssertEqual(s.begin(2), 2u);
        (how == 0 ? s.link.answers : s.link.takes) = false;
        s.link.refuses = how == 2;
        XCTAssertEqual(s.look(true, false), Wake::slowCommands);
        XCTAssertEqual(s.states, 2u);
        XCTAssertEqual(s.look(false, false), Wake::no);                 // said once, and told again although all looks well now
        XCTAssertEqual(s.look(false, true), Wake::no);
        XCTAssertTrue(s.link.told == (how == 0 ? Told { 2 } : Told { 2, 0, 0, 0 }));    // to one that is silent nothing is written
        s.link.answers = s.link.takes = true;
        s.link.refuses = false;
        XCTAssertEqual(s.look(false, false), Wake::no);
        XCTAssertEqual(s.states, 0u);
        XCTAssertEqual(s.look(true, false), Wake::no);
        XCTAssertEqual(s.link.told.size(), how == 0 ? 2u : 5u);
        XCTAssertTrue(s.link.restored.empty());
        XCTAssertEqual(s.why, Wake::slowCommands);
    }
    for (const bool port : { true, false }) {                           // one end is silent from the start: nothing is written
        Sleep silent;
        (port ? silent.link.portAnswers : silent.link.answers) = false;
        XCTAssertEqual(silent.begin(2), 0u);
        XCTAssertTrue(silent.link.told.empty());
        XCTAssertEqual(silent.look(true, false), Wake::no);
    }
}

/// It falls silent while it is told: it may have taken it
- (void)testADriveThatFallsSilent
{
    struct Falls : Ends {
        bool set(uint32_t states) { const bool done = Ends::set(states); answers = states == 0; return done; }
    };
    NVMe::Sleep<Falls> s;
    XCTAssertEqual(s.begin(2), 2u);
    XCTAssertEqual(s.look(true, false), Wake::slowCommands);
    XCTAssertEqual(s.states, 2u);
    XCTAssertTrue(s.link.told == Told { 2 });
    s.link.answers = true;
    XCTAssertEqual(s.look(false, false), Wake::no);
    XCTAssertEqual(s.states, 0u);
    XCTAssertEqual(s.link.drive & 3, 0u);
    // The same while it is taken back: nothing is put back into a register that nobody can read
    struct Back : Ends {
        bool set(uint32_t states) { const bool done = Ends::set(states); answers = states != 0; return done; }
    };
    NVMe::Sleep<Back> b;
    XCTAssertEqual(b.begin(2), 2u);
    XCTAssertEqual(b.look(false, true), Wake::linkErrors);
    XCTAssertEqual(b.states, 2u);
    XCTAssertTrue(b.link.restored.empty());
}

/// The read that Apple's call makes gets no answer, and the write arrives: the register is full of ones then, and is put back
- (void)testARegisterFullOfOnes
{
    for (int lost = 1; lost < 3; lost++) {
        Sleep s;
        XCTAssertEqual(s.begin(2), 2u);
        XCTAssertEqual(s.link.drive, 0x42u);
        s.link.lost = lost;
        XCTAssertEqual(s.look(true, false), Wake::slowCommands);
        XCTAssertEqual(s.link.drive, 0x40u);
        XCTAssertEqual(s.states, 0u);
        XCTAssertTrue(s.link.restored == Told { 0x40 });
    }
}

/// Only one end takes it: taken back at once, and as long as it takes
- (void)testOnlyOneEnd
{
    for (const bool port : { true, false }) {
        Sleep s;
        (port ? s.link.takes : s.link.portTakes) = false;
        XCTAssertEqual(s.begin(2), 0u);
        XCTAssertEqual(s.why, Wake::oneEnd);
        XCTAssertEqual(s.states, 0u);
        XCTAssertTrue(s.link.told == (Told { 2, 0 }));
        XCTAssertEqual(s.link.port & 3, 0u);
        XCTAssertEqual(s.link.drive & 3, 0u);
    }
    Sleep stuck;                                                        // the port's cannot be taken back
    XCTAssertEqual(stuck.begin(2), 2u);
    stuck.link.portTakes = false;
    XCTAssertEqual(stuck.look(false, true), Wake::linkErrors);
    XCTAssertEqual(stuck.states, 2u);
    stuck.link.portTakes = true;
    XCTAssertEqual(stuck.look(false, false), Wake::no);
    XCTAssertEqual(stuck.states, 0u);
}

/// When the driver ends
- (void)testTheEnd
{
    Sleep on, off;
    on.begin(2);
    on.takeBack();
    XCTAssertTrue(on.link.told == (Told { 2, 0 }));
    XCTAssertEqual(on.states, 0u);
    on.takeBack();
    off.begin(0);
    off.takeBack();
    XCTAssertEqual(on.link.told.size(), 2u);
    XCTAssertTrue(off.link.told.empty());
}

/// Classes from the registers, in the standard's places: the drive bears (L0s from bit 6, L1 from bit 9), an end needs (L0s from bit 12, L1 from bit 15)
- (void)testWhatTheDriveBears
{
    const auto bears = [](uint32_t zero, uint32_t one) { return 0x8000 | zero << 6 | one << 9; };
    const auto needs = [](uint32_t zero, uint32_t one) { return 0x3812 | zero << 12 | one << 15 | 0x01000000; };
    const auto link = [&](uint32_t zero, uint32_t one) { return (needs(0, 0) & ~0x3f000u) | zero << 12 | one << 15; };
    XCTAssertEqual(NVMe::bearable(3, bears(7, 7), link(7, 7), link(7, 7)), 3u);         // any
    for (uint32_t most = 0; most < 7; most++) {
        for (uint32_t way = 0; way < 8; way++) {
            const bool fits = way <= most;
            XCTAssertEqual(NVMe::bearable(3, bears(7, most), link(7, way), link(7, 0)), fits ? 3u : 1u);
            XCTAssertEqual(NVMe::bearable(3, bears(7, most), link(7, 0), link(7, way)), fits ? 3u : 1u);
            XCTAssertEqual(NVMe::bearable(3, bears(most, 7), link(way, 7), link(0, 7)), fits ? 3u : 2u);
            XCTAssertEqual(NVMe::bearable(3, bears(most, 7), link(0, 7), link(way, 7)), fits ? 3u : 2u);
        }
    }
    XCTAssertEqual(NVMe::bearable(2, bears(7, 7), 0, 0), 2u);
    XCTAssertEqual(NVMe::bearable(0, bears(7, 7), 0, 0), 0u);
}

- (void)testHowLongACommandIsUnderWay
{
    XCTAssertEqual(NVMe::openFor(1000, 400), 600u);
    XCTAssertEqual(NVMe::openFor(1000, 1000), 0u);
    XCTAssertEqual(NVMe::openFor(1000, 1001), 0u);              // begun on another core after the clock was read; seen in QEMU as 18446744073709 ms
    XCTAssertEqual(NVMe::openFor(0, ~0ull), 0u);
}

@end
