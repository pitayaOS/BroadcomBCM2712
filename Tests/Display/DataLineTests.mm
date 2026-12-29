//
//  DataLineTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs DataLine.hpp on the Mac against a monitor that exists only here. It sees the two wires alone, as a real one does: starts, stops and bits are what they are on the wires, and it measures each time on
//  them against the I2C specification's for 100 kHz. The registers are those of the Pi: a wire moves only if the pin's function is GPIO, and the wires of the other port and of the power chip must not change.
//

#import <XCTest/XCTest.h>
#include <string>
#include <utility>
#include <vector>
#include "../../BroadcomBCM2712Display/EDIDJudge.hpp"
#include "../../BroadcomBCM2712Display/EDIDReader.hpp"

using namespace Display;

namespace {

struct Pins {
    // the Pi
    const uint32_t port;
    uint32_t functions = 0x00221111 & 0xffff, data = 0x30, direction = 0x3f, others = 0x30;
    uint64_t now = 0;
    // the monitor
    uint8_t registers[256] = {}, answersAt = 0x54;
    bool pullsData = false, pullsClock = false, isMute = false, keepsNothing = false, isStuck = false, holdsForEver = false;
    uint32_t holds = 0, refusesByte = 0;                // microseconds that it holds the clock after each byte; which byte of a write it does not acknowledge, from 1
    uint32_t refusals = 0xffffffff;                     // how often it does so
    uint32_t leftInByte = 0;                            // it was left in the middle of a byte that it sends: so many clocks until it lets go
    // its EDID, behind 0x50 and 0x30
    std::vector<uint8_t> edid;                          // empty: nobody is there
    bool hasSegments = true;
    uint32_t leaves = 0xffffffff, comesBack = 0xffffffff;   // after so many bytes of it the cable is out, and in again when it was asked so often after that
    uint32_t zerosFrom = 0xffffffff;                    // from this byte on something holds the data wire while it sends
    std::vector<std::pair<uint32_t, uint8_t>> turned;   // the so-manieth byte that it sends comes with these bits turned
    bool isOutAtFirst = false;                          // the wires answer, but the plug says no: it is just coming
    uint32_t sent = 0, asked = 0, looks = 0, segment = 0, segments = 0, reads = 0;
    uint8_t at = 0;                                     // which address this transfer is for
    bool isOver = false;                                // the last byte was not acknowledged
    // what it has seen
    bool clock = true, wire = true, isOn = false, isSending = false, isAddressed = false;
    uint32_t bits = 0, shift = 0, bytes = 0, out = 0, starts = 0, stops = 0, changes = 0;
    uint8_t place = 0;
    uint64_t lastRise = 0, lastFall = 0, lastData = 0, lastStart = 0, lastStop = 0, heldUntil = 0;
    std::vector<std::pair<uint8_t, uint8_t>> writes;
    std::string wrong;

    explicit Pins(uint32_t p) : port(p) { registers[0x01] = 1; registers[0x40] = 0x0f; }

    bool isIn()
    {
        looks++;
        if (isOutAtFirst) { return false; }
        asked += sent >= leaves ? 1 : 0;
        return isThere();
    }
    bool isThere() const { return sent < leaves || asked > comesBack; }
    /// The next byte of the EDID that goes out
    void next()
    {
        const uint32_t from = 256 * segment + place++;
        out = isThere() ? (from < edid.size() ? edid[from] : 0xff) : 0xff;
        for (const auto &one : turned) { out ^= one.first == sent ? one.second : 0; }
        out = sent >= zerosFrom ? 0 : out;
        sent++;
    }

    void fault(const std::string &what) { wrong += what + " at " + std::to_string(now) + "; "; }
    uint32_t mask(uint32_t which) const { return which << 2 * port; }
    bool isOurs(uint32_t which) const { return (functions >> (8 * port + (which == 2 ? 4 : 0)) & 0xf) == 0; }
    bool drives(uint32_t which) const { return isOurs(which) && (direction & mask(which)) == 0; }
    bool level(uint32_t which) const { return !(drives(which) && (data & mask(which)) == 0) && !(which == 1 ? pullsClock : pullsData); }

    uint32_t function() const { return functions; }
    void setFunction(uint32_t value)
    {
        if (((value ^ functions) & ~(0xffu << 8 * port)) != 0) { fault("another pin's function"); }
        const bool c = level(1), d = level(2);
        changes++;
        functions = value;
        if (c != level(1) || d != level(2)) { fault("a wire moved with the pins' function"); }
    }
    uint32_t line(uint32_t offset) const
    {
        if (offset == 0x28) { return direction; }
        return (data & ~mask(3)) | (level(1) ? mask(1) : 0) | (level(2) ? mask(2) : 0);           // what is read is the wire, not what was written
    }
    void setLine(uint32_t offset, uint32_t value)
    {
        if (offset != 0x24 && offset != 0x28) { fault("another register"); return; }
        uint32_t &old = offset == 0x24 ? data : direction;
        if (((value ^ old) & ~mask(3)) != 0) { fault("another pin's line"); }
        old = value;
        for (uint32_t which : { 1u, 2u }) {
            if (drives(which) && (data & mask(which)) != 0) { fault("a wire driven high"); }
        }
        look();
    }
    void wait(uint32_t microseconds)
    {
        for (uint32_t i = 0; i < microseconds; i++) {
            now++;
            if (pullsClock && !holdsForEver && now >= heldUntil) { pullsClock = false; look(); }
        }
    }

    void atLeast(uint64_t since, uint32_t least, const char *what) { if (now - since < least) { fault(std::string(what) + " only " + std::to_string(now - since) + " us"); } }
    void look()
    {
        const bool c = level(1), d = level(2);
        if (c && clock && d != wire) {                  // a start or a stop
            wire = d;
            if (!d) {
                atLeast(lastRise, 5, "before a start");
                atLeast(lastStop, 5, "between a stop and a start");
                lastStart = now; starts++; isOn = true; isSending = isAddressed = isOver = false; bits = shift = bytes = 0; pullsData = false;
            } else {
                atLeast(lastRise, 4, "before a stop");
                lastStop = now; stops++; isOn = false; segment = 0;
                if (isSending && at == 0x50 && !isOver) { fault("a stop while it sends"); }
            }
        } else if (c != clock) {
            clock = c;
            if (c) { atLeast(lastFall, 5, "clock low"); if (d == wire) { atLeast(lastData, 1, "data before the clock"); } lastRise = now; rise(d); }
            else { atLeast(lastRise, 4, "clock high"); if (isOn && bits == 0 && bytes == 0) { atLeast(lastStart, 4, "a start"); } lastFall = now; fall(); }
            wire = level(2);
        } else if (d != wire) {
            wire = d; lastData = now;
        }
    }
    void rise(bool d)
    {
        if (!isOn) { return; }
        bits++;
        if (bits <= 8) { shift = shift << 1 | (d ? 1 : 0); }
        else if (isSending && bytes != 0 && at != 0x50 && !d) { fault("the last byte was acknowledged"); }
        else if (isSending && bytes != 0) { isOver = d; }
    }
    void fall()
    {
        if (isStuck) { pullsData = true; return; }
        if (leftInByte != 0) { leftInByte--; pullsData = leftInByte != 0; return; }
        if (!isOn) { return; }
        if (bits == 8) {
            if (isSending) { pullsData = false; }
            else { pullsData = take(static_cast<uint8_t>(shift)); }
            if (holds != 0) { pullsClock = true; heldUntil = now + holds; }
        } else if (bits == 9) {
            bits = shift = 0; bytes++; pullsData = false;
            if (isSending && at == 0x50 && !isOver) { next(); }
            if (isSending) { send(); }
        } else if (isSending) {
            send();
        }
    }
    void send() { pullsData = (at == 0x50 ? !isOver : bytes == 1) && (out >> (7 - bits) & 1) == 0; }
    bool take(uint8_t byte)                             // whether it acknowledges
    {
        if (bytes == 0) {
            at = byte >> 1;
            if (at != 0x54 && at != 0x50 && at != 0x30) { fault("another address"); }
            const bool hasEDID = !edid.empty() && isThere();
            isAddressed = !isMute && (at == answersAt || (at == 0x50 && hasEDID) || (at == 0x30 && hasEDID && hasSegments && (byte & 1) == 0));
            if (isAddressed && (byte & 1) != 0) { isSending = true; reads++; out = registers[place]; }
            return isAddressed;
        }
        if (!isAddressed) { return false; }
        if (at == 0x30) {
            if (bytes != 1) { fault("more than the segment"); }
            segment = byte; segments++;
            return true;
        }
        if (at == 0x50) {
            if (bytes != 1) { fault("THE EDID IS WRITTEN"); }
            place = byte;
            return true;
        }
        if (bytes == refusesByte && refusals != 0) { refusals--; return false; }
        if (bytes == 1) { place = byte; }
        else { writes.push_back({ place, byte }); if (!keepsNothing) { registers[place] = byte; } place++; }
        return true;
    }
    /// Everything as before, and no wire pulled
    std::string atTheEnd(uint32_t before) const
    {
        std::string all = wrong;
        if (functions != before) { all += "the functions are not as before; "; }
        if ((direction & 0x3f) != 0x3f) { all += "a wire is still pulled; "; }
        if ((data & others) != others) { all += "the power chip's lines; "; }
        return all;
    }
};
using Line = DataLine<Pins>;
using Written = std::vector<std::pair<uint8_t, uint8_t>>;
using Reader = EDIDReader<Pins>;

/// Invented: a first block that counts `blocks` in all, and others of a kind that nobody knows, each with a right sum and other bytes
std::vector<uint8_t> invented(uint32_t blocks)
{
    std::vector<uint8_t> all(128 * blocks);
    for (uint32_t i = 0; i < all.size(); i++) { all[i] = static_cast<uint8_t>(i * 7 + i / 128 * 31 + 1); }
    const uint8_t head[] = { 0, 255, 255, 255, 255, 255, 255, 0 };
    std::copy(head, head + 8, all.begin());
    all[18] = 1; all[19] = 3; all[126] = static_cast<uint8_t>(blocks - 1);
    for (uint32_t b = 0; b < blocks; b++) {
        if (b != 0) { all[128 * b] = 0x40; }
        uint8_t sum = 0;
        for (uint32_t i = 0; i < 127; i++) { sum += all[128 * b + i]; }
        all[128 * b + 127] = static_cast<uint8_t>(-sum);
    }
    return all;
}
/// Of `all` blocks, as a monitor with HDMI 2.1 has them: the first block counts only two, and the second says how many there are
std::vector<uint8_t> counted(uint32_t all)
{
    auto edid = invented(all);
    const uint8_t second[] = { 2, 3, 7, 0, 0xe2, 0x78, static_cast<uint8_t>(all - 1) };
    edid[126] = 1;
    std::fill(edid.begin() + 128, edid.begin() + 256, 0), std::copy(second, second + 7, edid.begin() + 128);
    for (uint32_t b = 0; b < 2; b++) {
        uint8_t sum = 0;
        for (uint32_t i = 0; i < 127; i++) { sum += edid[128 * b + i]; }
        edid[128 * b + 127] = static_cast<uint8_t>(-sum);
    }
    return edid;
}
struct Judge {
    uint8_t bytes[512];
    uint32_t size = 7;
    Judged judged;
    Judge(Pins &pins, const std::vector<uint8_t> &known, bool isFirmwares = false)
    {
        Reader reader(pins, pins.port);
        judged = judgeEDID(reader, bytes, size, known.data(), static_cast<uint32_t>(known.size()), isFirmwares);
    }
    bool has(const std::vector<uint8_t> &edid) const { return size == edid.size() && memcmp(bytes, edid.data(), size) == 0; }
};
struct Read {
    uint8_t bytes[512];
    uint32_t size = 7;
    Reader::Result result;
    Line::End end;
    Read(Pins &pins, uint32_t port)
    {
        memset(bytes, 0x55, sizeof(bytes));
        Reader reader(pins, port);
        result = reader.read(bytes, size);
        end = reader.end();
    }
    std::string text() const { return Reader::text(result, end); }
    /// The first `blocks` are the monitor's, and nothing is behind them
    bool has(const Pins &pins, uint32_t blocks) const
    {
        if (size != 128 * blocks || (blocks != 0 && memcmp(bytes, pins.edid.data(), size) != 0)) { return false; }
        for (uint32_t i = size; i < 512; i++) { if (bytes[i] != 0) { return false; } }
        return true;
    }
};

} // namespace

@interface DataLineTests : XCTestCase
@end

@implementation DataLineTests

- (void)testTheMonitorIsToldAndAskedAgain
{
    for (uint32_t port : { 0u, 1u }) {
        for (uint32_t before : { 0x1111u, 0x2222u, 0u, 0x4321u }) {
            Pins pins(port);
            pins.functions = before;
            Line line(pins, port);
            XCTAssert(line.tellScrambled(true) == Line::End::done);
            XCTAssert((pins.writes == Written { { 0x02, 1 }, { 0x20, 3 } }));
            XCTAssert(pins.registers[0x20] == 3);
            XCTAssert(pins.starts == 5 && pins.stops == 4);  // one to begin with, two writes, one read with a second start: no word follows another without a stop
            XCTAssert(line.tellScrambled(false) == Line::End::done && pins.registers[0x20] == 0);
            XCTAssertEqualObjects(@(pins.atTheEnd(before).c_str()), @"");
            XCTAssertFalse(pins.isOn);
            XCTAssertLessThan(pins.now, 10'000u);           // both: the signal has to follow within 100 ms
        }
    }
}

- (void)testAMonitorMayHoldTheClock
{
    for (uint32_t holds : { 1u, 7u, 100u, 1'000u, 2'900u }) {
        Pins pins(0);
        pins.holds = holds;
        XCTAssert(Line(pins, 0).tellScrambled(true) == Line::End::done);
        XCTAssertEqualObjects(@(pins.atTheEnd(0x1111).c_str()), @"");
        XCTAssertEqual(pins.registers[0x20], 3);
    }
}

- (void)testNobodyIsWaitedForLong
{
    Pins held(1);
    held.pullsClock = held.holdsForEver = true;
    held.clock = false;
    XCTAssert(Line(held, 1).tellScrambled(true) == Line::End::held);
    XCTAssertLessThan(held.now, 20'000u);
    XCTAssertEqualObjects(@(held.atTheEnd(0x1111).c_str()), @"");

    Pins later(0);                                          // it holds the clock for ever in the middle
    later.holds = 1;
    later.holdsForEver = true;
    XCTAssert(Line(later, 0).tellScrambled(true) == Line::End::held);
    XCTAssertLessThan(later.now, 60'000u);
    XCTAssertEqualObjects(@(later.atTheEnd(0x1111).c_str()), @"");

    Pins stuck(0);
    stuck.isStuck = stuck.pullsData = true;
    stuck.wire = false;
    XCTAssert(Line(stuck, 0).tellScrambled(true) == Line::End::held);
    XCTAssert(stuck.writes.empty());
    XCTAssertEqualObjects(@(stuck.atTheEnd(0x1111).c_str()), @"");
}

- (void)testNoAnswerAndRefusals
{
    Pins mute(0);
    mute.isMute = true;
    XCTAssert(Line(mute, 0).tellScrambled(true) == Line::End::noAnswer);
    XCTAssertEqualObjects(@(mute.atTheEnd(0x1111).c_str()), @"");
    Pins other(0);
    other.answersAt = 0x50;                                 // a monitor with an EDID and without SCDC
    XCTAssert(Line(other, 0).tellScrambled(true) == Line::End::noAnswer && other.writes.empty());
    for (uint32_t byte : { 1u, 2u }) {
        Pins refuses(0);
        refuses.refusesByte = byte;
        XCTAssert(Line(refuses, 0).tellScrambled(true) == Line::End::refused);
        XCTAssertEqualObjects(@(refuses.atTheEnd(0x1111).c_str()), @"");
        Pins once(0);                                       // twice, and then not any more
        once.refusesByte = byte;
        once.refusals = 2;
        XCTAssert(Line(once, 0).tellScrambled(true) == Line::End::done && once.registers[0x20] == 3);
        XCTAssertEqualObjects(@(once.atTheEnd(0x1111).c_str()), @"");
    }
    Pins forgets(0);
    forgets.keepsNothing = true;
    XCTAssert(Line(forgets, 0).tellScrambled(true) == Line::End::otherValue);
    XCTAssert(Line(forgets, 0).tellScrambled(false) == Line::End::done);
}

- (void)testAMonitorLeftInTheMiddleOfAByte
{
    for (uint32_t left = 1; left <= 9; left++) {
        Pins pins(0);
        pins.leftInByte = left;
        pins.pullsData = true;
        pins.wire = false;
        XCTAssert(Line(pins, 0).tellScrambled(true) == Line::End::done);
        XCTAssertEqual(pins.registers[0x20], 3);
        XCTAssert(pins.starts == 5 && pins.stops == 4);
        XCTAssertEqual(pins.changes, 2u);                   // taken and given back: at the first attempt
        XCTAssertEqualObjects(@(pins.atTheEnd(0x1111).c_str()), @"");
    }
}

- (void)testWhatTheMonitorSees
{
    for (uint32_t channels = 0; channels < 256; channels += 5) {
        for (uint32_t scrambled = 0; scrambled < 256; scrambled += 85) {
            Pins pins(1);
            pins.registers[0x40] = static_cast<uint8_t>(channels);
            pins.registers[0x21] = static_cast<uint8_t>(scrambled);
            const uint32_t told = channels / 5 + scrambled / 85;
            pins.registers[0x20] = static_cast<uint8_t>(told);
            uint32_t state = 0xffffffff;
            XCTAssert(Line(pins, 1).look(state) == Line::End::done);
            XCTAssertEqual(state, (channels & 0xf) | (scrambled & 1) << 8 | (told & 3) << 9);
            XCTAssert(pins.writes.empty());
            XCTAssertEqualObjects(@(pins.atTheEnd(0x1111).c_str()), @"");
        }
    }
    Pins mute(1);
    mute.isMute = true;
    uint32_t state = 5;
    XCTAssert(Line(mute, 1).look(state) == Line::End::noAnswer && state == 0);
}

- (void)testWhatCameWrong
{
    const uint32_t cases[][3] = { { 0, 0, 0 }, { 1, 0x7fff, 0x100 }, { 0xff, 0x1234, Line::kNotCounted }, { Line::kNotCounted, Line::kNotCounted, Line::kNotCounted } };
    for (const auto &one : cases) {
        for (const uint32_t off : { 0u, 1u, 0x80u }) {
            Pins pins(0);
            uint32_t sum = 0;
            for (uint32_t i = 0; i < 3; i++) {
                const uint32_t both = one[i] == Line::kNotCounted ? 0x0321 : one[i] | 0x8000;
                pins.registers[0x50 + 2 * i] = static_cast<uint8_t>(both);
                pins.registers[0x51 + 2 * i] = static_cast<uint8_t>(both >> 8);
                sum += (both & 0xff) + (both >> 8);
            }
            pins.registers[0x56] = static_cast<uint8_t>(off - sum);
            uint32_t errors[3] = { 7, 7, 7 };
            XCTAssert(Line(pins, 0).countErrors(errors) == (off == 0 ? Line::End::done : Line::End::otherValue));
            for (uint32_t i = 0; i < 3; i++) {
                XCTAssertEqual(errors[i], off == 0 ? one[i] : Line::kNotCounted);
            }
            XCTAssert(pins.writes.empty());
            XCTAssertEqualObjects(@(pins.atTheEnd(0x1111).c_str()), @"");
        }
    }
    Pins mute(0);
    mute.isMute = true;
    uint32_t errors[3] = {};
    XCTAssert(Line(mute, 0).countErrors(errors) == Line::End::noAnswer && errors[0] == Line::kNotCounted);
}

- (void)testTheWholeEDID
{
    for (uint32_t port : { 0u, 1u }) {
        for (uint32_t blocks = 1; blocks <= 4; blocks++) {
            Pins pins(port);
            pins.edid = invented(blocks);
            const Read read(pins, port);
            XCTAssert(read.result == Reader::Result::whole && read.has(pins, blocks));
            XCTAssertEqual(pins.reads, blocks);                         // none twice
            XCTAssertEqual(pins.segments, blocks > 2 ? blocks - 2 : 0); // only where it is needed
            XCTAssertEqual(pins.changes, 2 * blocks);                   // the pins go back after each block
            XCTAssert(pins.writes.empty() && !pins.isOn);
            XCTAssertLessThan(pins.now, 25'000u * blocks);
            XCTAssertEqualObjects(@(pins.atTheEnd(0x1111).c_str()), @"");
            XCTAssert(Reader(pins, port).isSameAgain(read.bytes, read.size));
            pins.edid[128 * (blocks - 1) + 60] ^= 1;                    // another, whose sum is right as well
            pins.edid[128 * (blocks - 1) + 61] += pins.edid[128 * (blocks - 1) + 60] & 1 ? -1 : 1;
            XCTAssertFalse(Reader(pins, port).isSameAgain(read.bytes, read.size));
            XCTAssertEqualObjects(@(pins.atTheEnd(0x1111).c_str()), @"");
        }
    }
    Pins many(0);                                                       // more than we keep
    many.edid = invented(6);
    XCTAssert(Read(many, 0).has(many, 4));
    Pins pins(0);
    const uint8_t nothing[512] = {};
    XCTAssertFalse(Reader(pins, 0).isSameAgain(nothing, 0));
}

- (void)testAMonitorWithoutAnEDIDOrWithAWrongOne
{
    Pins none(0);
    const Read nobody(none, 0);
    XCTAssert(nobody.result == Reader::Result::none && Read(none, 0).has(none, 0));
    XCTAssert(nobody.text() == "nobody answers on the monitor's data line");
    XCTAssertEqual(none.reads, 0u);
    XCTAssertLessThan(none.now, 20'000u);                               // twice three tries
    XCTAssertEqualObjects(@(none.atTheEnd(0x1111).c_str()), @"");

    Pins old(0);                                                        // it counts four, and does not know the segments
    old.edid = invented(4);
    old.hasSegments = false;
    const Read half(old, 0);
    XCTAssert(half.result == Reader::Result::part && half.has(old, 2));
    XCTAssertEqualObjects(@(old.atTheEnd(0x1111).c_str()), @"");

    for (uint32_t block = 0; block < 3; block++) {
        for (uint32_t bad = 1; bad <= 3; bad++) {                       // a bit is wrong so many times, always in the same block
            Pins pins(1);
            pins.edid = invented(3);
            for (uint32_t n = 0; n < bad; n++) { pins.turned.push_back({ 128 * (block + n) + 50, 0x10 }); }
            const Read read(pins, 1);
            XCTAssert(read.result == (bad < 3 ? Reader::Result::whole : block == 0 ? Reader::Result::none : Reader::Result::part));
            XCTAssert(read.has(pins, bad < 3 ? 3 : block));
            XCTAssert(read.text() == (bad < 3 ? "whole" : block == 0 ? "bytes came, the sum or the fixed bytes are wrong" : "a part of it"));
            XCTAssertEqual(pins.reads, bad < 3 ? 3 + bad : block + 3);
            XCTAssertEqualObjects(@(pins.atTheEnd(0x1111).c_str()), @"");
        }
    }
    for (uint32_t from : { 0u, 128u, 256u }) {                          // zeros alone have a right sum
        Pins pins(0);
        pins.edid = invented(3);
        pins.zerosFrom = from;
        const Read read(pins, 0);
        XCTAssert(read.result == (from == 0 ? Reader::Result::none : Reader::Result::part) && read.has(pins, from / 128));
    }
}

- (void)testTheCableGoesInTheMiddle
{
    for (uint32_t leaves : { 0u, 1u, 100u, 127u, 128u, 129u, 200u, 300u, 383u }) {
        Pins pins(0);
        pins.edid = invented(3);
        pins.leaves = leaves;
        const Read read(pins, 0);
        XCTAssert(read.result == Reader::Result::gone && read.has(pins, 0));    // what came before is of no use either
        XCTAssertLessThanOrEqual(pins.sent, leaves + 128);                      // and nobody goes on asking
        XCTAssertEqualObjects(@(pins.atTheEnd(0x1111).c_str()), @"");
        XCTAssertFalse(pins.isOn);
    }
}

- (void)testThePlugIsLookedAtBeforeAndAfterEachBlock
{
    Pins out(0);                                                        // nobody touches the wires of an empty port
    out.edid = invented(2);
    out.isOutAtFirst = true;
    XCTAssert(Read(out, 0).result == Reader::Result::gone);
    XCTAssert(out.starts == 0 && out.changes == 0 && out.looks == 1);
    for (uint32_t blocks : { 1u, 3u }) {
        Pins pins(0);
        pins.edid = invented(blocks);
        XCTAssert(Read(pins, 0).has(pins, blocks));
        XCTAssertEqual(pins.looks, 2 * blocks);
    }
    Pins last(0);                                                       // it goes with the last byte: the block is right, the monitor is not there
    last.edid = invented(1);
    last.leaves = 128;
    const Read read(last, 0);
    XCTAssert(read.result == Reader::Result::gone && read.has(last, 0));
    XCTAssert(last.reads == 1 && last.looks == 2);
}

- (void)testTheEDIDIsNotWaitedForLong
{
    for (uint32_t holds : { 1u, 7u, 100u }) {
        Pins pins(0);
        pins.edid = invented(3);
        pins.holds = holds;
        XCTAssert(Read(pins, 0).has(pins, 3));
        XCTAssertEqualObjects(@(pins.atTheEnd(0x1111).c_str()), @"");
    }
    Pins slow(0);                                                       // each time within the limit, and yet too long: a block would take 0.4 s
    slow.edid = invented(3);
    slow.holds = 2'900;
    const Read read(slow, 0);
    XCTAssert(read.result == Reader::Result::held && read.has(slow, 0));
    XCTAssertLessThan(slow.now, 100'000u);
    XCTAssertEqualObjects(@(slow.atTheEnd(0x1111).c_str()), @"");
    XCTAssert(Line(slow, 0).tellScrambled(true) == Line::End::done);
    Line line(slow, 0);                                                 // the same one has the patience that it had before
    uint8_t block[128];
    XCTAssert(line.readBlock(0, block) == Line::End::held);
    XCTAssert(line.tellScrambled(false) == Line::End::done && slow.registers[0x20] == 0);

    Pins held(1);
    held.edid = invented(1);
    held.pullsClock = held.holdsForEver = true;
    held.clock = false;
    const Read nothing(held, 1);
    XCTAssert(nothing.result == Reader::Result::held && nothing.text() == "somebody holds the wires");
    XCTAssertLessThan(held.now, 30'000u);
    XCTAssertEqualObjects(@(held.atTheEnd(0x1111).c_str()), @"");
}

- (void)testAMonitorLeftInTheMiddleOfItsEDID
{
    for (uint32_t left = 1; left <= 9; left++) {
        Pins pins(0);
        pins.edid = invented(2);
        pins.leftInByte = left;
        pins.pullsData = true;
        pins.wire = false;
        XCTAssert(Read(pins, 0).has(pins, 2));
        XCTAssertEqual(pins.reads, 2u);
        XCTAssertEqual(pins.changes, 4u);                               // each block at the first attempt
        XCTAssertEqualObjects(@(pins.atTheEnd(0x1111).c_str()), @"");
    }
}

- (void)testWhetherItIsTheSameMonitor
{
    for (uint32_t port = 0; port < 2; port++) {
        for (uint32_t blocks = 1; blocks <= 4; blocks++) {
            const auto edid = invented(blocks);
            auto other = edid;
            other[128 * blocks - 3]++, other[128 * blocks - 1]--;       // the last bytes, and the sum is right again
            Pins same(port), another(port), new_(port), longer(port);
            same.edid = edid, another.edid = other, new_.edid = edid, longer.edid = invented(4);
            const Judge a(same, edid), b(another, edid), c(new_, {});
            XCTAssert(a.judged == Judged::same && a.has(edid) && same.reads == blocks);
            XCTAssert(b.judged == Judged::other && b.has(other) && another.reads == 2 * blocks);        // read twice
            XCTAssert(c.judged == Judged::other && c.has(edid));
            if (blocks != 4) { XCTAssert(Judge(longer, edid).judged == Judged::other); }                // also if it only goes on where the known one ends
        }
        Pins shorter(port), nobody(port);
        shorter.edid = invented(1);
        XCTAssert(Judge(shorter, invented(2)).judged == Judged::other);
        const Judge none(nobody, invented(2));
        XCTAssert(none.judged == Judged::nobody && none.size == 0);
    }
}

/// The firmware's EDID lacks a block, or has other bytes behind the first one: our own reading is the same monitor, and what counts from then on. Another first block is another monitor
- (void)testTheMonitorOfWhichTheFirmwareHasTold
{
    for (uint32_t blocks = 2; blocks <= 4; blocks++) {
        const auto edid = invented(blocks);
        for (uint32_t given = 1; given <= blocks; given++) for (const bool isChanged : { false, true }) {
            std::vector<uint8_t> firmwares(edid.begin(), edid.begin() + 128 * given);
            if (isChanged && given > 1) { firmwares[200]++, firmwares[255]--; }
            const bool isWhole = given == blocks && !isChanged;
            Pins pins(1), ours(1), torn(1);
            pins.edid = ours.edid = torn.edid = edid;
            const Judge judge(pins, firmwares, true);
            XCTAssert(judge.judged == Judged::same && judge.has(edid));
            XCTAssertEqual(pins.reads, isWhole ? blocks : 2 * blocks);  // read twice, as it is what counts from now on
            XCTAssert(Judge(ours, firmwares).judged == (isWhole ? Judged::same : Judged::other));       // it was our own reading: then it is another one
            torn.turned = { { 130, 1 }, { 255, 0xff } };                // and one that does not come a second time counts for nothing
            const Judge other(torn, firmwares, true);
            XCTAssert(isWhole || other.judged == Judged::nobody || other.has(edid));
        }
        auto another = edid;
        another[12]++, another[127]--;                                  // the serial number
        Pins pins(0), part(0), none(0);
        pins.edid = edid;
        XCTAssert(Judge(pins, another, true).judged == Judged::other);
        part.edid = edid, part.hasSegments = false;
        XCTAssert(blocks == 2 || Judge(part, { edid.begin(), edid.begin() + 128 }, true).judged == Judged::nobody);
        none.edid = edid;
        XCTAssert(Judge(none, {}, true).judged == Judged::other);       // the firmware knew nothing
    }
}

- (void)testAPartOfAnEDID
{
    auto edid = invented(3);
    Pins torn(0), other(0);
    torn.edid = edid, torn.edid[300] ^= 1;                              // the third block is never right
    const Judge same(torn, edid);
    XCTAssert(same.judged == Judged::nobody);                           // no proof of another monitor
    other.edid = torn.edid;
    auto known = edid;
    known[20]++, known[127]--;
    const Judge another(other, known);
    XCTAssert(another.judged == Judged::other && another.size == 256 && memcmp(another.bytes, edid.data(), 256) == 0);
}

- (void)testAnotherOneMustBeReadTwice
{
    for (uint32_t bytes = 0; bytes < 512; bytes += 37) {                // the cable goes somewhere on the way
        Pins pins(0);
        pins.edid = invented(2);
        pins.leaves = bytes;
        const Judge judge(pins, invented(3));
        XCTAssert(judge.judged == Judged::nobody, @"%u", bytes);
    }
    Pins pins(0);
    pins.edid = invented(2);
    pins.turned = { { 40, 1 }, { 127, 0xff } };                         // whether or not the sum is right by chance: it does not come a second time
    const Judge judge(pins, invented(3));
    XCTAssert(judge.judged == Judged::nobody || judge.has(pins.edid));
}

- (void)testEachPortHasItsOwnLine
{
    for (uint32_t port = 0; port < 2; port++) {
        for (uint32_t bit = 0; bit < 32; bit++) {
            const uint32_t lines = 1u << bit;
            XCTAssertEqual((PlugLine { &lines, port }.isIn()), bit != (port == 0 ? 8 : 15));
        }
        XCTAssertTrue((PlugLine { nullptr, port }.isIn()));
    }
}

- (void)testHowManyBlocksTheFirmwareIsAskedFor
{
    for (uint32_t all = 2; all <= 6; all++) {
        const auto edid = counted(all);
        XCTAssertEqual(blocksToRead(edid.data(), 128, 4), 2u);
        XCTAssertEqual(blocksToRead(edid.data(), 256, 4), all < 4 ? all : 4u);
        if (all <= 4) {                                                 // so it has as many as our own reader finds, and is the same monitor
            Pins pins(0);
            pins.edid = edid;
            XCTAssert(Judge(pins, edid).judged == Judged::same);
        }
    }
    auto damaged = invented(3);
    damaged[127]++;
    XCTAssertEqual(blocksToRead(damaged.data(), 128, 4), 3u);
    damaged[126] = 255;
    XCTAssertEqual(blocksToRead(damaged.data(), 128, 4), 4u);
}

@end
