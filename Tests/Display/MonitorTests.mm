//
//  MonitorTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Monitor.hpp on the Mac, with EDIDs that are made here. Each one that is read lies between two pages that nobody may touch, once at the end of the first and once at the start of the second, so a byte
//  read outside of it ends the test.
//

#import <XCTest/XCTest.h>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>
#include "../../BroadcomBCM2712Display/Monitor.hpp"

namespace {

using namespace Display;
using Bytes = std::vector<uint8_t>;

const Limits kHDMI20 = { 600 * MHz, 600 * MHz };
const auto kEverything = [](const Timing &) { return true; };

/// What the tests call often. 2560 x 1440 as monitors have it, with reduced blanking: 59.95 Hz
const Timing k1440p = makeTiming({ 2560, 48, 32, 80, true }, { 1440, 3, 5, 33, false }, 241500000);
const Timing k4K60 = *timingOfCode(97), k4K30 = *timingOfCode(95), k1080p60 = *timingOfCode(16);

Bytes detailedTiming(const Timing &t, uint8_t flags = 0x18)
{
    const auto low = [](int value) { return static_cast<uint8_t>(value & 255); };
    const int clock = static_cast<int>(t.clock / 10000), hBlank = t.h.front + t.h.sync + t.h.back, vBlank = t.v.front + t.v.sync + t.v.back;
    flags |= (t.h.isPositive ? 2 : 0) | (t.v.isPositive ? 4 : 0);
    return { low(clock), low(clock >> 8), low(t.h.active), low(hBlank), low(t.h.active >> 8 << 4 | hBlank >> 8), low(t.v.active), low(vBlank), low(t.v.active >> 8 << 4 | vBlank >> 8),
             low(t.h.front), low(t.h.sync), low((t.v.front & 15) << 4 | (t.v.sync & 15)),
             low((t.h.front >> 8 & 3) << 6 | (t.h.sync >> 8 & 3) << 4 | (t.v.front >> 4 & 3) << 2 | (t.v.sync >> 4 & 3)), 0, 0, 0, 0, 0, flags };
}

Bytes descriptor(uint8_t kind, Bytes data)
{
    Bytes all = { 0, 0, 0, kind, 0 };
    all.insert(all.end(), data.begin(), data.end());
    all.resize(18, 0);
    return all;
}
Bytes descriptor(uint8_t kind, const std::string &text)
{
    Bytes data(text.begin(), text.end());
    if (data.size() < 13) {
        data.push_back('\n');
    }
    data.resize(13, ' ');
    return descriptor(kind, data);
}

void setChecksum(uint8_t *block)
{
    uint8_t sum = 0;
    for (int i = 0; i < 127; i++) {
        sum += block[i];
    }
    block[127] = static_cast<uint8_t>(-sum);
}

/// The first block. At most four descriptors; neither standard nor established timings
Bytes firstBlock(std::vector<Bytes> descriptors)
{
    Bytes b = { 0, 255, 255, 255, 255, 255, 255, 0, 0x06, 0x10, 0x34, 0x12, 0x78, 0x56, 0x34, 0x92, 12, 34, 1, 4, 0xa5, 60, 34, 0x78 };
    b.resize(128, 0);
    std::fill(b.begin() + 38, b.begin() + 54, 1);
    descriptors.resize(4, descriptor(0x10, Bytes()));
    for (size_t i = 0; i < 4; i++) {
        std::copy(descriptors[i].begin(), descriptors[i].end(), b.begin() + 54 + 18 * i);
    }
    setChecksum(b.data());
    return b;
}

Bytes dataBlock(uint8_t tag, Bytes data)
{
    data.insert(data.begin(), static_cast<uint8_t>(tag << 5 | data.size()));
    return data;
}
Bytes extended(uint8_t tag, Bytes data)
{
    data.insert(data.begin(), tag);
    return dataBlock(7, data);
}
Bytes codes(Bytes data) { return dataBlock(2, data); }
/// HDMI 1.4's vendor block. `flags`: 0x10 is 10 bit, 0x20 is 12
Bytes hdmi(uint8_t flags, uint8_t rate, Bytes more = {})
{
    Bytes data = { 0x03, 0x0c, 0x00, 0x10, 0x00, flags, rate };
    data.insert(data.end(), more.begin(), more.end());
    return dataBlock(3, data);
}
/// HDMI 2.0's. `line`: 0x80 is the data line, 8 is scrambling always. `deep`: 1 is 10 bit in 4:2:0, 2 is 12
Bytes forum(uint8_t rate, uint8_t line, uint8_t deep) { return dataBlock(3, { 0xd8, 0x5d, 0xc4, 1, rate, line, deep }); }

/// A CTA block. `flags`: 0x40 sound, 0x10 4:2:2
Bytes ctaBlock(std::vector<Bytes> blocks, std::vector<Bytes> timings = {}, uint8_t flags = 0x70, uint8_t revision = 3)
{
    Bytes b = { 2, revision, 0, flags };
    for (const Bytes &each : blocks) {
        b.insert(b.end(), each.begin(), each.end());
    }
    b[2] = static_cast<uint8_t>(b.size());
    for (const Bytes &each : timings) {
        b.insert(b.end(), each.begin(), each.end());
    }
    NSCAssert(b.size() <= 127, @"too much for a block");
    b.resize(128, 0);
    setChecksum(b.data());
    return b;
}

/// DisplayID's 20 bytes. `clock` as it stands there: one less than the number of steps of 10 kHz (type I) or 1 kHz (type VII). `flags`: 0x10 interlaced, 0x60 stereo, 0x80 preferred
Bytes longTiming(const Timing &t, uint32_t clock, uint8_t flags = 4)
{
    Bytes all = { static_cast<uint8_t>(clock), static_cast<uint8_t>(clock >> 8), static_cast<uint8_t>(clock >> 16), flags };
    for (const Axis &axis : { t.h, t.v }) {
        const uint32_t front = (axis.front - 1u) | (axis.isPositive ? 0x8000 : 0);
        for (const uint32_t number : { axis.active - 1u, axis.front + axis.sync + axis.back - 1u, front, axis.sync - 1u }) {
            all.push_back(static_cast<uint8_t>(number));
            all.push_back(static_cast<uint8_t>(number >> 8));
        }
    }
    return all;
}
Bytes longTiming(const Timing &t) { return longTiming(t, t.clock / 10000 - 1); }
/// One of its data blocks
Bytes longBlock(uint8_t tag, std::vector<Bytes> parts, uint8_t revision = 1)
{
    Bytes all = { tag, revision, 0 };
    for (const Bytes &each : parts) {
        all.insert(all.end(), each.begin(), each.end());
    }
    all[2] = static_cast<uint8_t>(all.size() - 3);
    return all;
}
/// The checksum of a section, wherever its length says that it is, and that of the block
void setSectionChecksum(uint8_t *block)
{
    const int end = std::min(5 + block[2], 126);
    block[end] = 0;
    for (int i = 1; i < end; i++) {
        block[end] -= block[i];
    }
    setChecksum(block);
}
/// An extension block with one section of DisplayID. `size`: the length that it gives, if not that of the data
Bytes displayID(std::vector<Bytes> blocks, uint8_t version = 0x12, int size = -1)
{
    Bytes b = { 0x70, version, 0, 3, 0 };
    for (const Bytes &each : blocks) {
        b.insert(b.end(), each.begin(), each.end());
    }
    NSCAssert(b.size() <= 126, @"too much for a section");
    b[2] = static_cast<uint8_t>(size >= 0 ? size : static_cast<int>(b.size()) - 5);
    b.resize(128, 0);
    setSectionChecksum(b.data());
    return b;
}

/// All blocks behind each other, their number in the first
Bytes edid(Bytes first, std::vector<Bytes> extensions = {})
{
    first[126] = static_cast<uint8_t>(extensions.size());
    setChecksum(first.data());
    for (const Bytes &each : extensions) {
        first.insert(first.end(), each.begin(), each.end());
    }
    return first;
}

/// Memory between two pages that cannot be read
class Fence {
public:
    static constexpr size_t kRoom = 1 << 16;

    Fence()
    {
        memory = static_cast<uint8_t *>(mmap(nullptr, kRoom + 2 * kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
        mprotect(memory, kPage, PROT_NONE);
        mprotect(memory + kPage + kRoom, kPage, PROT_NONE);
    }
    ~Fence() { munmap(memory, kRoom + 2 * kPage); }

    const uint8_t *atEnd(const Bytes &bytes) { return put(memory + kPage + kRoom - bytes.size(), bytes); }
    const uint8_t *atStart(const Bytes &bytes) { return put(memory + kPage, bytes); }

private:
    static constexpr size_t kPage = 1 << 14;
    uint8_t *memory;

    static const uint8_t *put(uint8_t *at, const Bytes &bytes)
    {
        std::copy(bytes.begin(), bytes.end(), at);
        return at;
    }
} fence;

/// All but the byte that the compiler leaves free at the end of each Axis, which may be anything
bool areSame(const Monitor &a, const Monitor &b)
{
    if (memcmp(&a, &b, offsetof(Monitor, modes)) != 0) {
        return false;
    }
    return std::equal(a.modes, a.modes + a.modeCount, b.modes, [](const Mode &x, const Mode &y) {
        return x.timing.h == y.timing.h && x.timing.v == y.timing.v && x.timing.clock == y.timing.clock && x.timing.rate == y.timing.rate && x.code == y.code && x.taken == y.taken && x.forms == y.forms
            && x.isPreferred == y.isPreferred;
    });
}

template <typename CanShow>
Monitor read(const Bytes &bytes, const Limits &limits, CanShow canShow)
{
    Monitor a, b;
    memset(&a, 0xaa, sizeof(a));                    // Nothing old may stay
    memset(&b, 0x55, sizeof(b));
    a.read(fence.atEnd(bytes), static_cast<uint32_t>(bytes.size()), limits, canShow);
    b.read(fence.atStart(bytes), static_cast<uint32_t>(bytes.size()), limits, canShow);
    NSCAssert(areSame(a, b), @"depends on what was there before");
    return a;
}
Monitor read(const Bytes &bytes, const Limits &limits = kHDMI20) { return read(bytes, limits, kEverything); }

std::string name(const Timing &t) { return std::to_string(t.h.active) + "x" + std::to_string(t.v.active) + "@" + std::to_string(t.wholeRate()); }
/// The list, for people: the preferred one with a star, short codes behind a slash
std::string list(const Monitor &monitor)
{
    std::string all;
    for (uint32_t i = 0; i < monitor.modeCount; i++) {
        const Mode &mode = monitor.modes[i];
        all += (i != 0 ? " " : "") + name(mode.timing) + (mode.code != 0 ? "/" + std::to_string(mode.code) : "") + (mode.isPreferred ? "*" : "");
    }
    return all;
}
/// The forms of the mode with that name, or "none"
std::string forms(const Monitor &monitor, const std::string &which)
{
    static const char *const names[] = { "RGB8", "RGB10", "RGB12", "422", "420x8", "420x10", "420x12" };
    for (uint32_t i = 0; i < monitor.modeCount; i++) {
        if (name(monitor.modes[i].timing) == which) {
            std::string all;
            for (int bit = 0; bit < 7; bit++) {
                all += (monitor.modes[i].forms >> bit & 1) != 0 ? (all.empty() ? "" : " ") + std::string(names[bit]) : "";
            }
            return all;
        }
    }
    return "none";
}

/// Whatever the EDID says, this holds. Returns what does not, or null
template <typename CanShow>
const char *whatIsWrong(const Monitor &m, const Limits &limits, CanShow canShow)
{
    if (m.modeCount > Monitor::kMostModes) {
        return "too many modes";
    }
    if (m.cableRate < 165 * MHz || (m.cableRate > 340 * MHz && !m.hasDataLine)) {
        return "a rate that cannot be";
    }
    for (const char *text : { m.name, m.serialText }) {
        const size_t length = strnlen(text, 14);
        if (length > 13 || (length != 0 && text[length - 1] == ' ')) {
            return "a text without an end";
        }
        for (size_t i = 0; i < length; i++) {
            if (text[i] < ' ' || text[i] > '~') {
                return "a character that cannot be printed";
            }
        }
    }
    for (uint32_t i = 0; i < m.modeCount; i++) {
        const Mode &mode = m.modes[i];
        const Timing &t = mode.timing;
        if (t.h.active < 640 || t.h.active > 4096 || t.v.active < 480 || t.v.active > 4096 || t.rate < 20 << 16) {
            return "a size or rate that is left out";
        }
        if (t.clock > limits.pixelClock || !canShow(t)) {
            return "a mode that the port cannot do";
        }
        if (t.rate != makeTiming(t.h, t.v, t.clock).rate || t.h.sync == 0 || t.v.sync == 0 || t.h.total() > 4096 + 65536 || t.v.total() > 4096 + 65536) {
            return "numbers that do not fit each other";
        }
        const Timing *const named = timingOfCode(mode.code);
        if (mode.code != 0 && (named == nullptr || t.h != named->h || t.v != named->v)) {
            return "a short code with other numbers than the standard's";
        }
        if (mode.forms == 0 || (mode.forms & ~(mode.taken & m.forms & limits.forms)) != 0) {
            return "a form that somebody cannot do";
        }
        for (uint32_t form = 1; form < kAllForms; form <<= 1) {
            if ((mode.forms & form) != 0 && (cableRate(t.clock, static_cast<Form>(form)) > m.cableRate || cableRate(t.clock, static_cast<Form>(form)) > limits.cableRate)) {
                return "a form that does not fit through the cable";
            }
        }
        if (mode.isPreferred && i != 0) {
            return "the preferred mode is not the first";
        }
        for (uint32_t j = 0; j < i; j++) {
            if (m.modes[j].timing.looksLike(t)) {
                return "a mode twice";
            }
        }
        if (i >= 2) {
            const Timing &before = m.modes[i - 1].timing;
            const uint32_t areaBefore = before.h.active * before.v.active, area = t.h.active * t.v.active;
            if (areaBefore < area || (areaBefore == area && before.rate < t.rate)) {
                return "the wrong order";
            }
        }
    }
    return nullptr;
}

/// A usual 4K monitor: HDMI 2.0, everything up to 12 bit
Bytes usual4K()
{
    return edid(firstBlock({ detailedTiming(k4K60), descriptor(0xfc, "Large One"), descriptor(0xff, "A0123456") }),
                { ctaBlock({ codes({ 97, 96, 95, 94, 93, 0x90, 31, 4, 19, 1 }), extended(0x0f, { 0x03 }), hdmi(0x38, 60), forum(120, 0x80, 3) }) });
}

} // namespace

#define ExpectText(is, text, ...) XCTAssertEqualObjects(@((is).c_str()), @(text), ##__VA_ARGS__)
#define ExpectList(monitor, text, ...) ExpectText(list(monitor), text, ##__VA_ARGS__)
#define ExpectForms(monitor, mode, text, ...) ExpectText(forms(monitor, mode), text, ##__VA_ARGS__)

@interface MonitorTests : XCTestCase
@end

@implementation MonitorTests

// MARK: The tables

/// Table 1 of CTA-861-G: codes, active width and height, rate, total width and height, clock in kHz
- (void)testShortCodesAreThoseOfTheStandard
{
    static const struct { uint8_t codes[2]; uint32_t width, height, rate, total, lines, clock; } rows[] = {
        { { 1 }, 640, 480, 60, 800, 525, 25175 }, { { 2, 3 }, 720, 480, 60, 858, 525, 27000 }, { { 4, 69 }, 1280, 720, 60, 1650, 750, 74250 },
        { { 16, 76 }, 1920, 1080, 60, 2200, 1125, 148500 }, { { 17, 18 }, 720, 576, 50, 864, 625, 27000 }, { { 19, 68 }, 1280, 720, 50, 1980, 750, 74250 },
        { { 31, 75 }, 1920, 1080, 50, 2640, 1125, 148500 }, { { 32, 72 }, 1920, 1080, 24, 2750, 1125, 74250 }, { { 33, 73 }, 1920, 1080, 25, 2640, 1125, 74250 },
        { { 34, 74 }, 1920, 1080, 30, 2200, 1125, 74250 }, { { 41, 70 }, 1280, 720, 100, 1980, 750, 148500 }, { { 42, 43 }, 720, 576, 100, 864, 625, 54000 },
        { { 47, 71 }, 1280, 720, 120, 1650, 750, 148500 }, { { 48, 49 }, 720, 480, 120, 858, 525, 54000 }, { { 52, 53 }, 720, 576, 200, 864, 625, 108000 },
        { { 56, 57 }, 720, 480, 240, 858, 525, 108000 }, { { 60, 65 }, 1280, 720, 24, 3300, 750, 59400 }, { { 61, 66 }, 1280, 720, 25, 3960, 750, 74250 },
        { { 62, 67 }, 1280, 720, 30, 3300, 750, 74250 }, { { 63, 78 }, 1920, 1080, 120, 2200, 1125, 297000 }, { { 64, 77 }, 1920, 1080, 100, 2640, 1125, 297000 },
        { { 79 }, 1680, 720, 24, 3300, 750, 59400 }, { { 80 }, 1680, 720, 25, 3168, 750, 59400 }, { { 81 }, 1680, 720, 30, 2640, 750, 59400 },
        { { 82 }, 1680, 720, 50, 2200, 750, 82500 }, { { 83 }, 1680, 720, 60, 2200, 750, 99000 }, { { 84 }, 1680, 720, 100, 2000, 825, 165000 },
        { { 85 }, 1680, 720, 120, 2000, 825, 198000 }, { { 86 }, 2560, 1080, 24, 3750, 1100, 99000 }, { { 87 }, 2560, 1080, 25, 3200, 1125, 90000 },
        { { 88 }, 2560, 1080, 30, 3520, 1125, 118800 }, { { 89 }, 2560, 1080, 50, 3300, 1125, 185625 }, { { 90 }, 2560, 1080, 60, 3000, 1100, 198000 },
        { { 91 }, 2560, 1080, 100, 2970, 1250, 371250 }, { { 92 }, 2560, 1080, 120, 3300, 1250, 495000 }, { { 93, 103 }, 3840, 2160, 24, 5500, 2250, 297000 },
        { { 94, 104 }, 3840, 2160, 25, 5280, 2250, 297000 }, { { 95, 105 }, 3840, 2160, 30, 4400, 2250, 297000 }, { { 96, 106 }, 3840, 2160, 50, 5280, 2250, 594000 },
        { { 97, 107 }, 3840, 2160, 60, 4400, 2250, 594000 }, { { 98 }, 4096, 2160, 24, 5500, 2250, 297000 }, { { 99 }, 4096, 2160, 25, 5280, 2250, 297000 },
        { { 100 }, 4096, 2160, 30, 4400, 2250, 297000 }, { { 101 }, 4096, 2160, 50, 5280, 2250, 594000 }, { { 102 }, 4096, 2160, 60, 4400, 2250, 594000 },
        { { 108, 109 }, 1280, 720, 48, 2500, 750, 90000 }, { { 110 }, 1680, 720, 48, 2750, 750, 99000 }, { { 111, 112 }, 1920, 1080, 48, 2750, 1125, 148500 },
        { { 113 }, 2560, 1080, 48, 3750, 1100, 198000 }, { { 114, 116 }, 3840, 2160, 48, 5500, 2250, 594000 }, { { 115 }, 4096, 2160, 48, 5500, 2250, 594000 },
        { { 117, 119 }, 3840, 2160, 100, 5280, 2250, 1188000 }, { { 118, 120 }, 3840, 2160, 120, 4400, 2250, 1188000 },
        { { 218 }, 4096, 2160, 100, 5280, 2250, 1188000 }, { { 219 }, 4096, 2160, 120, 4400, 2250, 1188000 },
    };
    unsigned known = 0;
    for (const auto &row : rows) {
        for (const uint8_t code : row.codes) {
            if (code != 0) {
                const Timing *const t = timingOfCode(code);
                XCTAssert(t != nullptr, @"code %u", code);
                XCTAssert(t->h.active == row.width && t->v.active == row.height && t->wholeRate() == row.rate, @"code %u", code);
                XCTAssert(t->h.total() == row.total && t->v.total() == row.lines && t->clock == row.clock * 1000, @"code %u", code);
                known++;
            }
        }
    }
    for (uint32_t code = 0; code < 256; code++) {
        known -= timingOfCode(code) != nullptr;
    }
    XCTAssertEqual(known, 0u, @"codes that the standard's table does not have");
    XCTAssert(timingOfCode(256 + 16) == nullptr);
}

/// Table 2 has the parts of the blanking. Here is one of each family
- (void)testBlankingOfShortCodes
{
    const auto parts = [](uint32_t code, Axis h, Axis v) { return timingOfCode(code)->h == h && timingOfCode(code)->v == v; };
    XCTAssert(parts(1, { 640, 16, 96, 48, false }, { 480, 10, 2, 33, false }));
    XCTAssert(parts(3, { 720, 16, 62, 60, false }, { 480, 9, 6, 30, false }));
    XCTAssert(parts(18, { 720, 12, 64, 68, false }, { 576, 5, 5, 39, false }));
    XCTAssert(parts(4, { 1280, 110, 40, 220, true }, { 720, 5, 5, 20, true }));
    XCTAssert(parts(84, { 1680, 60, 40, 220, true }, { 720, 5, 5, 95, true }));
    XCTAssert(parts(16, { 1920, 88, 44, 148, true }, { 1080, 4, 5, 36, true }));
    XCTAssert(parts(90, { 2560, 248, 44, 148, true }, { 1080, 4, 5, 11, true }));
    XCTAssert(parts(97, { 3840, 176, 88, 296, true }, { 2160, 8, 10, 72, true }));
    XCTAssert(parts(101, { 4096, 968, 88, 128, true }, { 2160, 8, 10, 72, true }));
    XCTAssert(parts(102, { 4096, 88, 88, 128, true }, { 2160, 8, 10, 72, true }));
}

/// All numbers of both tables in one sum, so that none changes unseen. Whoever changes a table compares each number with the standard's and with Apple's first
- (void)testTablesAreThoseThatWereCompared
{
    uint64_t sum = 0;
    const auto add = [&sum](uint64_t number) { sum = (sum ^ number) * 0x100000001b3; };
    const auto addTiming = [&add](const Timing &t) {
        for (const Axis &axis : { t.h, t.v }) {
            for (const uint32_t number : { uint32_t(axis.active), uint32_t(axis.front), uint32_t(axis.sync), uint32_t(axis.back), uint32_t(axis.isPositive) }) {
                add(number);
            }
        }
        add(t.clock);
    };
    for (uint32_t code = 0; code < 256; code++) {
        if (const Timing *const t = timingOfCode(code)) {
            add(code);
            addTiming(*t);
        }
    }
    for (const TimingOfStandard &row : Tables::kStandards) {
        add(row.number);
        add(row.rate);
        addTiming(row.timing);
    }
    XCTAssertEqual(sum, 0x96f73a1c538d5d6fu);
}

- (void)testStandardsFitTheirNames
{
    std::vector<bool> seen(256);
    for (const TimingOfStandard &row : Tables::kStandards) {
        const Timing &t = row.timing;
        XCTAssertFalse(seen[row.number], @"%#x twice", row.number);
        seen[row.number] = true;
        XCTAssertEqualWithAccuracy(t.rate / 65536.0, row.rate, row.rate / 80.0, @"%#x", row.number);
        XCTAssert(timingOfStandard(row.number) == &t);
        if (row.rate == 120) {
            XCTAssert(t.h.front == 48 && t.h.sync == 32 && t.h.back == 80 && t.h.isPositive && !t.v.isPositive && t.v.front == 3, @"%#x: reduced blanking", row.number);
        }
        for (const TimingOfStandard &other : Tables::kStandards) {
            if (&other < &row && other.timing.h.active == t.h.active && other.timing.v.active == t.v.active && other.rate == row.rate) {
                XCTAssert(other.timing.clock > t.clock, @"%#x: reduced blanking comes last", row.number);
            }
        }
    }
    XCTAssert(timingOfStandard(0) == nullptr);
    for (const uint8_t number : Tables::kEstablished) {
        XCTAssert(number == 0 || timingOfStandard(number) != nullptr);
    }
    for (const uint8_t number : Tables::kEstablishedIII) {
        XCTAssert(number == 0 || timingOfStandard(number) != nullptr);
    }
}

- (void)testRates
{
    XCTAssertEqual(k1440p.rate, 3928919u);
    XCTAssertEqual(makeTiming({ 1000, 0, 0, 0, true }, { 1000, 0, 0, 0, true }, 60000012).rate, (60u << 16) + 1, @"0.79 of the smallest step is one step");
    XCTAssertEqual(timingOfCode(1)->rate, 3928259u);          // 25175000 * 65536 / (800 * 525) = 3928259.05
    XCTAssertEqual(timingOfCode(1)->wholeRate(), 60u);
}

// MARK: Who it is

- (void)testNameNumbersAndSize
{
    Bytes first = firstBlock({ detailedTiming(k1080p60), descriptor(0xff, "SN 42"), descriptor(0xfc, "Thirteen chrs"), descriptor(0xfc, "Second") });
    const Monitor m = read(edid(first));
    XCTAssert(m.hasEDID);
    XCTAssertEqual(m.maker, 1552);
    XCTAssertEqual(strcmp(m.makerLetters, "APP"), 0);
    XCTAssertEqual(m.product, 0x1234);
    XCTAssertEqual(m.serial, 0x92345678u);
    XCTAssertEqual(strcmp(m.name, "Thirteen chrs"), 0);
    XCTAssertEqual(strcmp(m.serialText, "SN 42"), 0);
    XCTAssert(m.week == 12 && m.year == 2024 && !m.isModelYear);
    XCTAssert(m.widthCm == 60 && m.heightCm == 34);

    first[16] = 255;                                        // The model's year
    first[21] = 0;                                          // Only a shape
    first[8] = 0xff;                                        // Letters that there are not
    std::copy_n(descriptor(0xfc, "  a\x01\xff  b  ").begin(), 18, first.begin() + 54 + 36);
    const Monitor other = read(edid(first));
    XCTAssert(other.isModelYear && other.week == 0 && other.year == 2024);
    XCTAssert(other.widthCm == 0 && other.heightCm == 0);
    XCTAssertEqual(strcmp(other.makerLetters, "?XP"), 0);
    XCTAssertEqual(strcmp(other.name, "  a??  b"), 0);

    // A 0 ends a text, too, and of two serial numbers the first counts
    const Monitor two = read(edid(firstBlock({ descriptor(0xff, Bytes { 'A', 0, 'B' }), descriptor(0xff, "Second") })));
    XCTAssertEqual(strcmp(two.serialText, "A"), 0);
    // Its bytes 0, 2 and 3 are those of a name, but it has a clock: 240.64 MHz, 2560 wide, with 252 of blanking
    const Monitor timing = read(edid(firstBlock({ detailedTiming(makeTiming({ 2560, 48, 32, 172, true }, { 1440, 3, 5, 33, true }, 240640000)) })));
    XCTAssertEqual(timing.name[0], 0);
}

- (void)testWithoutAnEDID
{
    const Bytes good = usual4K();
    std::vector<Bytes> bad = { {}, { 0 }, Bytes(128, 0), Bytes(128, 255), Bytes(good.begin(), good.begin() + 127) };
    for (const size_t broken : { 0, 1, 6, 7, 8, 60, 127 }) {
        bad.push_back(good);
        bad.back()[broken] ^= 4;
    }
    bad.push_back(good);
    bad.back()[3] = 254;                                    // The checksum is right, the beginning is not
    bad.back()[127]++;
    for (const Bytes &each : bad) {
        const Monitor m = read(each);
        XCTAssertFalse(m.hasEDID);
        XCTAssert(m.maker == 0 && m.name[0] == 0 && m.widthCm == 0 && !m.isHDMI && m.extensions == 0 && m.cableRate == 165 * MHz && m.forms == kRGB8);
        ExpectList(m, "1280x720@60 1920x1080@60 1024x768@60");
        ExpectForms(m, "1920x1080@60", "RGB8");
        XCTAssertEqual(Monitor::blocksOf(each.data(), static_cast<uint32_t>(each.size())), 0u);
    }
    Monitor m;
    m.read(nullptr, 0, kHDMI20, kEverything);
    XCTAssertEqual(m.modeCount, 3u);
    m.read(nullptr, 256, kHDMI20, kEverything);
    XCTAssertEqual(m.modeCount, 3u);
    ExpectList(read({}, kHDMI20, [](const Timing &t) { return t.v.active < 1080; }), "1280x720@60 1024x768@60");
    ExpectList(read({}, { 70 * MHz, 600 * MHz }), "1024x768@60");
    ExpectList(read({}, kHDMI20, [](const Timing &) { return false; }), "");
}

- (void)testOneFixedMode
{
    Monitor m;
    memset(&m, 0xaa, sizeof(m));
    m.readFixed({ { 1920, 0, 0, 0, false }, { 1080, 0, 0, 0, false }, 0, 60 << 16 });
    XCTAssert(!m.hasEDID && m.name[0] == 0 && m.widthCm == 0 && !m.isHDMI && m.cableRate == 165 * MHz);
    ExpectList(m, "1920x1080@60");
    ExpectForms(m, "1920x1080@60", "RGB8");

    // With an EDID: who it is and how large, and still the one mode
    const Timing one = { { 1920, 0, 0, 0, false }, { 1080, 0, 0, 0, false }, 0, 60 << 16 };
    Bytes bytes = firstBlock({});
    m.readFixed(one, bytes.data(), static_cast<uint32_t>(bytes.size()));
    XCTAssert(m.hasEDID && m.widthCm == bytes[21] && m.heightCm == bytes[22] && m.widthCm != 0);
    ExpectList(m, "1920x1080@60");
    // Without a size: 0, not the usual one
    bytes[21] = bytes[22] = 0;
    setChecksum(bytes.data());
    m.readFixed(one, bytes.data(), static_cast<uint32_t>(bytes.size()));
    XCTAssert(m.hasEDID && m.widthCm == 0 && m.heightCm == 0);
    // Damaged: none
    bytes[21] ^= 1;
    m.readFixed(one, bytes.data(), static_cast<uint32_t>(bytes.size()));
    XCTAssert(!m.hasEDID && m.name[0] == 0 && m.widthCm == 0);
    ExpectList(m, "1920x1080@60");
}

/// Kept from macOS only in a start without a desktop, Recovery or the first one behind an installation, with a firmware's picture of at most 1920 x 1080 that the loader has drawn at scale 1. All else that is known of the monitor stays
- (void)testAStartWithoutADesktopIsNotToldTheSize
{
    struct Told { const char *name; bool hasEDID; uint8_t widthCm, heightCm; };
    const Bytes large = firstBlock({});
    Bytes none = large, shape = large, damaged = large;
    none[21] = none[22] = shape[22] = 0;
    setChecksum(none.data());
    setChecksum(shape.data());
    damaged[21] ^= 1;
    const std::pair<Bytes, Told> monitors[] = { { large, { "a size", true, 60, 34 } }, { none, { "no size", true, 0, 0 } }, { shape, { "a shape", true, 0, 0 } }, { damaged, { "damaged", false, 0, 0 } }, { {}, { "no EDID", false, 0, 0 } } };
    const struct { uint16_t width, height; bool isLarge; } pictures[] = { { 1024, 768, false }, { 1280, 720, false }, { 1920, 1080, false }, { 1920, 1200, true }, { 2560, 1080, true }, { 3840, 2160, true } };
    unsigned hidden = 0;
    for (const auto &[bytes, told] : monitors) {
        for (const auto &picture : pictures) {
            for (const bool isWithoutDesktop : { false, true }) {
                for (const bool isFirmwares : { false, true }) {
                    for (const uint32_t scale : { 0u, 1u, 2u, 255u }) {
                        Monitor m;
                        m.readFixed({ { picture.width, 0, 0, 0, false }, { picture.height, 0, 0, 0, false }, 0, 60 << 16 }, bytes.data(), static_cast<uint32_t>(bytes.size()));
                        const Monitor::Size size = m.sizeToTell(isWithoutDesktop, isFirmwares, scale);
                        const bool isHidden = isWithoutDesktop && isFirmwares && !picture.isLarge && scale == 1;
                        XCTAssert(size.widthCm == (isHidden ? 0 : told.widthCm) && size.heightCm == (isHidden ? 0 : told.heightCm), @"%s, %u x %u, without a desktop %d, the firmware's %d, scale %u: %u x %u cm", told.name, picture.width,
                            picture.height, isWithoutDesktop, isFirmwares, scale, size.widthCm, size.heightCm);
                        XCTAssert(m.hasEDID == told.hasEDID && m.widthCm == told.widthCm && m.heightCm == told.heightCm && (m.maker != 0) == told.hasEDID, @"%s: what is known of it has changed", told.name);
                        hidden += isHidden && told.widthCm != 0;
                    }
                }
            }
        }
    }
    XCTAssertEqual(hidden, 3u);
}

/// The two complete examples in CTA-861-G: table 118, whose second block has a serial number behind its timings, and table 137, with HDMI
- (void)testExamplesOfTheStandard
{
    Bytes first = {
        0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0c, 0xa1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0c, 0x01, 0x03, 0x80, 0x50, 0x2d, 0x78, 0x0a, 0x0d, 0xc9, 0xa0, 0x57, 0x47, 0x98, 0x27,
        0x12, 0x48, 0x4c, 0x20, 0x00, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x1d, 0x80, 0x18, 0x71, 0x1c, 0x16, 0x20, 0x58, 0x2c,
        0x25, 0x00, 0x20, 0xc2, 0x31, 0x00, 0x00, 0x9e, 0x8c, 0x0a, 0xd0, 0x8a, 0x20, 0xe0, 0x2d, 0x10, 0x10, 0x3e, 0x96, 0x00, 0x58, 0xc2, 0x21, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00, 0xfc, 0x00, 0x4d,
        0x59, 0x20, 0x48, 0x44, 0x54, 0x56, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x00, 0x00, 0x00, 0xfd, 0x00, 0x3b, 0x3d, 0x0f, 0x2e, 0x08, 0x00, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x01, 0xc3,
    };
    Bytes plain = {
        0x02, 0x01, 0x04, 0x00, 0x01, 0x1d, 0x00, 0x72, 0x51, 0xd0, 0x1e, 0x20, 0x6e, 0x28, 0x55, 0x00, 0x20, 0xc2, 0x31, 0x00, 0x00, 0x1e, 0x8c, 0x0a, 0xa0, 0x14, 0x51, 0xf0, 0x16, 0x00, 0x26, 0x7c,
        0x43, 0x00, 0x58, 0xc2, 0x21, 0x00, 0x00, 0x98, 0x00, 0x00, 0x00, 0x01, 0x00, 0x52, 0x45, 0x56, 0x31, 0x2e, 0x30, 0x30, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00, 0x39,
        0x39, 0x46, 0x43, 0x35, 0x30, 0x30, 0x30, 0x31, 0x0a, 0x20, 0x20, 0x20,
    };
    Bytes withHDMI = {
        0x02, 0x03, 0x1a, 0x71, 0x47, 0x85, 0x02, 0x03, 0x04, 0x06, 0x07, 0x01, 0x23, 0x09, 0x07, 0x07, 0x83, 0x01, 0x00, 0x00, 0x65, 0x03, 0x0c, 0x00, 0x10, 0x00, 0x01, 0x1d, 0x00, 0x72, 0x51, 0xd0,
        0x1e, 0x20, 0x6e, 0x28, 0x55, 0x00, 0x20, 0xc2, 0x31, 0x00, 0x00, 0x1e, 0x8c, 0x0a, 0xa0, 0x14, 0x51, 0xf0, 0x16, 0x00, 0x26, 0x7c, 0x43, 0x00, 0x58, 0xc2, 0x21, 0x00, 0x00, 0x98, 0x8c, 0x0a,
        0xd0, 0x8a, 0x20, 0xe0, 0x2d, 0x10, 0x10, 0x3e, 0x96, 0x00, 0x20, 0xc2, 0x31, 0x00, 0x00, 0x18, 0x8c, 0x0a, 0xa0, 0x14, 0x51, 0xf0, 0x16, 0x00, 0x26, 0x7c, 0x43, 0x00, 0x20, 0xc2, 0x31, 0x00,
        0x00, 0x98,
    };
    plain.resize(128, 0);
    plain[127] = 0x84;
    withHDMI.resize(128, 0);
    withHDMI[127] = 0x7a;
    const Monitor a = read(edid(first, { plain }));
    XCTAssert(a.brokenExtensions == 0 && a.extensions == 1 && strcmp(a.makerLetters, "CEA") == 0 && a.year == 2002 && a.widthCm == 80 && a.heightCm == 45);
    XCTAssert(strcmp(a.name, "MY HDTV") == 0 && strcmp(a.serialText, "99FC50001") == 0 && !a.isHDMI);
    // The preferred timing is interlaced
    ExpectList(a, "1280x720@60 720x480@60 640x480@60");
    const Monitor b = read(edid(first, { withHDMI }));
    XCTAssert(b.brokenExtensions == 0 && b.isHDMI && b.hasSound && b.cableRate == 165 * MHz && b.forms == (kRGB8 | k422 | k420x8));
    ExpectList(b, "1280x720@60/4 720x480@60/2 640x480@60/1");
    ExpectForms(b, "1280x720@60", "RGB8 422");
}

// MARK: Which modes

- (void)test1080pMonitor
{
    Bytes first = firstBlock({ detailedTiming(k1080p60), descriptor(0xfc, "Usual") });
    first[35] = 0x21;                                       // 640 x 480 and 800 x 600 at 60
    first[36] = 0x08;                                       // 1024 x 768 at 60
    const Bytes standard = { 0x81, 0x80, 0xa9, 0xc0, 0xd1, 0xc0, 0xb3, 0x00, 0x95, 0x0f };
    std::copy(standard.begin(), standard.end(), first.begin() + 38);
    const Monitor m = read(edid(first, { ctaBlock({ codes({ 0x90, 0x04, 0x1f, 0x13, 5, 20, 2, 17 }), hdmi(0, 45) }) }));
    ExpectList(m, "1920x1080@60/16* 1920x1080@50/31 1680x1050@60 1600x900@60 1280x1024@60 1440x900@75 1280x720@60/4 1280x720@50/19 1024x768@60 800x600@60 720x576@50/17 720x480@60/2 640x480@60");
    ExpectForms(m, "1920x1080@60", "RGB8 422");
    XCTAssertEqual(m.cableRate, 225 * MHz);
    XCTAssertEqual(m.modes[0].timing.clock, 148500000u);
    XCTAssertEqual(m.modes[0].timing.rate, 60u << 16);
}

- (void)test1440pMonitor
{
    const Monitor m = read(edid(firstBlock({ detailedTiming(k1440p), detailedTiming(k1080p60) }), { ctaBlock({ codes({ 0x90, 4 }), hdmi(0x30, 68) }) }));
    ExpectList(m, "2560x1440@60* 1920x1080@60/16 1280x720@60/4");
    XCTAssert(m.modes[0].timing.h == k1440p.h && m.modes[0].timing.v == k1440p.v && m.modes[0].timing.clock == k1440p.clock);
    XCTAssertEqualWithAccuracy(m.modes[0].timing.rate / 65536.0, 59.951, 0.001);
    ExpectForms(m, "2560x1440@60", "RGB8 RGB10 422");       // 12 bit would need 362 MHz
    ExpectForms(m, "1920x1080@60", "RGB8 RGB10 RGB12 422");
    XCTAssertEqual(m.cableRate, 340 * MHz);
}

/// The goal: 4K at 60 with 10 bit goes only as 4:2:2 or 4:2:0
- (void)test4KMonitor
{
    const Monitor m = read(usual4K());
    ExpectList(m, "3840x2160@60/97* 3840x2160@50/96 3840x2160@30/95 3840x2160@25/94 3840x2160@24/93 1920x1080@60/16 1920x1080@50/31 1280x720@60/4 1280x720@50/19 640x480@60/1");
    ExpectForms(m, "3840x2160@60", "RGB8 422 420x8 420x10 420x12");
    ExpectForms(m, "3840x2160@30", "RGB8 RGB10 RGB12 422");
    ExpectForms(m, "1920x1080@60", "RGB8 RGB10 RGB12 422");
    ExpectForms(m, "640x480@60", "RGB8 RGB10 RGB12 422");
    XCTAssert(m.isHDMI && m.hasDataLine && !m.scramblesAlways && m.cableRate == 600 * MHz && m.forms == kAllForms);
    XCTAssertEqual(strcmp(m.name, "Large One"), 0);
}

- (void)testBoth4KWidths
{
    const Bytes both = edid(firstBlock({ detailedTiming(k4K60) }), { ctaBlock({ codes({ 97, 102, 101, 100, 99, 98 }), hdmi(0, 60), forum(120, 0x80, 0) }) });
    ExpectList(read(both), "3840x2160@60/97* 4096x2160@60/102 4096x2160@50/101 4096x2160@30/100 4096x2160@25/99 4096x2160@24/98");
    ExpectList(read(both, kHDMI20, [](const Timing &t) { return t.h.active <= 3840; }), "3840x2160@60/97*");
    ExpectList(read(both, kHDMI20, [](const Timing &t) { return t.h.active == 4096; }), "4096x2160@60/102 4096x2160@50/101 4096x2160@30/100 4096x2160@25/99 4096x2160@24/98");
}

/// An older 4K monitor: 300 MHz, and 60 Hz only in 4:2:0
- (void)test4KOnlyIn420
{
    const Bytes bytes = edid(firstBlock({ detailedTiming(k4K30) }), { ctaBlock({ codes({ 95, 16 }), extended(0x0e, { 97, 96 }), hdmi(0x10, 60) }) });
    const Monitor m = read(bytes);
    ExpectList(m, "3840x2160@30/95* 3840x2160@60/97 3840x2160@50/96 1920x1080@60/16");
    ExpectForms(m, "3840x2160@60", "420x8");
    ExpectForms(m, "3840x2160@30", "RGB8 422");
    // For a port that can only send RGB there is no such mode
    ExpectList(read(bytes, { 600 * MHz, 600 * MHz, kRGB8 | kRGB10 }), "3840x2160@30/95* 1920x1080@60/16");
    // The code in both blocks: then it goes both ways
    const Monitor quick = read(edid(firstBlock({}), { ctaBlock({ extended(0x0e, { 97 }), hdmi(0, 60), forum(120, 0x80, 1) }) }));
    ExpectForms(quick, "3840x2160@60", "420x8 420x10");     // Full colour would fit, but it does not take that
    const Monitor both = read(edid(firstBlock({}), { ctaBlock({ codes({ 97 }), extended(0x0e, { 97 }), hdmi(0, 60), forum(120, 0x80, 1) }) }));
    ExpectForms(both, "3840x2160@60", "RGB8 422 420x8 420x10");
    // The detailed timing at 60 is too fast for full colour, and the short code with the same timing takes its place, as the preferred one
    const Monitor fast = read(edid(firstBlock({ detailedTiming(k4K60) }), { ctaBlock({ codes({ 95 }), extended(0x0e, { 97 }), hdmi(0, 60) }) }));
    ExpectList(fast, "3840x2160@60/97* 3840x2160@30/95");
}

- (void)testBaseBlockOnly
{
    Bytes first = firstBlock({ detailedTiming(*timingOfStandard(0x23)), descriptor(0xfc, "Four by three") });
    first[35] = 0xff;
    first[36] = 0xff;
    first[37] = 0xff;
    const Bytes standard = { 0xa9, 0x40, 0xa9, 0x4f, 0x81, 0x99, 0x61, 0x59, 0x45, 0x59, 0x31, 0x4c };
    std::copy(standard.begin(), standard.end(), first.begin() + 38);
    const Monitor m = read(edid(first));
    // No HDMI: 165 MHz, so 1600 x 1200 at 60 (162 MHz) fits and at 75 (202.5 MHz) does not. 720 x 400, 640 x 480 at 67, 832 x 624, 1024 x 768 interlaced and 1152 x 870 are left out
    ExpectList(m, "1280x1024@60* 1600x1200@60 1280x1024@85 1280x1024@75 1024x768@85 1024x768@75 1024x768@70 1024x768@60 800x600@85 800x600@75 800x600@72 800x600@60 800x600@56 "
                  "640x480@75 640x480@73 640x480@60");
    XCTAssert(!m.isHDMI && !m.hasSound);
    ExpectForms(m, "1024x768@60", "RGB8");
    // A larger one that says nothing of HDMI: its own size does not fit, and nothing else is there
    ExpectList(read(edid(firstBlock({ detailedTiming(k1440p) }))), "1280x720@60 1920x1080@60 1024x768@60");
}

- (void)testShapesOfStandardTimings
{
    Bytes first = firstBlock({});
    const Bytes standard = { 0xd1, 0x00, 0xd1, 0xc0, 0xe1, 0xc0, 0x90, 0x40, 0x81, 0x80, 0x81, 0x40, 0x00, 0x00, 0xff, 0xff };
    std::copy(standard.begin(), standard.end(), first.begin() + 38);
    ExpectList(read(edid(first)), "2048x1152@60 1920x1080@60 1400x1050@60 1280x1024@60 1280x960@60");       // 1920 x 1200 needs 193 MHz, as it has no reduced blanking this way
    first[19] = 2;                                          // Before version 1.3 the first shape was a square
    ExpectList(read(edid(first)), "2048x1152@60 1920x1080@60 1400x1050@60 1280x1024@60 1280x960@60");
    first = firstBlock({});
    first[38] = 0x95;                                       // 1440 x 900
    first[39] = 0x00;
    ExpectList(read(edid(first)), "1440x900@60");
    XCTAssertEqual(read(edid(first)).modes[0].timing.clock, 106500000u);        // Not the one with reduced blanking
    first[19] = 2;
    ExpectList(read(edid(first)), "1280x720@60 1920x1080@60 1024x768@60");
}

- (void)testMoreTimingsInDescriptors
{
    const Bytes more = { 0xa9, 0xc0, 0x95, 0x00, 1, 1, 1, 1, 1, 1, 0x61, 0x59 };
    ExpectList(read(edid(firstBlock({ descriptor(0xfa, more) }))), "1600x900@60 1440x900@60 1024x768@85");
    // Each bit of 0xF7 by itself, in VESA's order
    static const char *const names[48] = {
        "", "", "", "640x480@85", "848x480@60", "800x600@85", "1024x768@85", "1152x864@75",
        "1280x768@60", "1280x768@60", "1280x768@75", "1280x768@85", "1280x960@60", "1280x960@85", "1280x1024@60", "1280x1024@85",
        "1360x768@60", "1440x900@60", "1440x900@60", "1440x900@75", "1440x900@85", "1400x1050@60", "1400x1050@60", "1400x1050@75",
        "1400x1050@85", "1680x1050@60", "1680x1050@60", "1680x1050@75", "1680x1050@85", "1600x1200@60", "1600x1200@65", "1600x1200@70",
        "1600x1200@75", "1600x1200@85", "1792x1344@60", "1792x1344@75", "1856x1392@60", "1856x1392@75", "1920x1200@60", "1920x1200@60",
        "1920x1200@75", "1920x1200@85", "1920x1440@60", "1920x1440@75", "", "", "", "",
    };
    // And each of the older ones, in bytes 35 to 37 of the first block
    static const char *const older[24] = {
        "", "", "640x480@60", "", "640x480@73", "640x480@75", "800x600@56", "800x600@60",
        "800x600@72", "800x600@75", "", "", "1024x768@60", "1024x768@70", "1024x768@75", "1280x1024@75",
    };
    for (int bit = 0; bit < 24; bit++) {
        Bytes first = firstBlock({});
        first[35 + bit / 8] = 0x80 >> bit % 8;
        const Monitor m = read(edid(first));
        if (older[bit] == nullptr || older[bit][0] == 0) {
            XCTAssertEqual(m.modeCount, 3u, @"bit %d", bit);
        } else {
            ExpectText(list(m), older[bit], @"bit %d", bit);
        }
    }
    for (int bit = 0; bit < 48; bit++) {
        Bytes data(13, 0);
        data[0] = 10;
        data[1 + bit / 8] = 0x80 >> bit % 8;
        const Monitor m = read(edid(firstBlock({ descriptor(0xf7, data) }), { ctaBlock({ hdmi(0, 68) }) }));
        const bool isReduced = bit == 8 || bit == 17 || bit == 21 || bit == 25 || bit == 38;
        if (names[bit][0] == 0) {
            XCTAssertEqual(m.modeCount, 3u, @"bit %d", bit);
        } else {
            ExpectText(list(m), names[bit], @"bit %d", bit);
            XCTAssertEqual(m.modes[0].timing.h.total() == m.modes[0].timing.h.active + 160u, isReduced, @"bit %d", bit);
            XCTAssertEqual(m.modes[0].taken, kFull, @"bit %d", bit);
        }
    }
}

- (void)testSameSizeAndRateOnlyOnce
{
    Timing slower = k1080p60;
    slower.clock = 148350000;                               // 59.94 Hz
    Bytes first = firstBlock({ detailedTiming(slower), detailedTiming(*timingOfCode(31)) });
    first[38] = 0xd1;
    first[39] = 0xc0;
    const Monitor m = read(edid(first, { ctaBlock({ codes({ 16, 31, 32, 33, 34, 0x90, 76 }), hdmi(0, 60) }) }));
    ExpectList(m, "1920x1080@60/16* 1920x1080@50/31 1920x1080@30/34 1920x1080@25/33 1920x1080@24/32");
    XCTAssertEqual(m.modes[0].timing.clock, 148350000u, @"the first one stays");

    // The same size and rate, but other blanking: the detailed timing stays, and the short code does not count for it
    const Timing reduced = makeTiming({ 1920, 48, 32, 80, true }, { 1080, 3, 5, 23, false }, 138500000);
    const Monitor other = read(edid(firstBlock({ detailedTiming(reduced) }), { ctaBlock({ codes({ 16 }), extended(0x0f, {}), hdmi(0, 60) }) }));
    ExpectList(other, "1920x1080@60*");
    // The same clock and total, and only the pulse is elsewhere
    const Timing moved = makeTiming({ 1920, 148, 44, 88, true }, { 1080, 4, 5, 36, true }, 148500000), lines = makeTiming({ 1920, 88, 44, 148, true }, { 1080, 36, 5, 4, true }, 148500000);
    for (const Timing &timing : { moved, lines }) {
        const Monitor m = read(edid(firstBlock({ detailedTiming(timing) }), { ctaBlock({ codes({ 16 }), extended(0x0f, {}), hdmi(0, 60) }) }));
        ExpectList(m, "1920x1080@60*");
        ExpectForms(m, "1920x1080@60", "RGB8 422");
    }
    // The same blanking, but the clock of 60.4 Hz: more than 59.94 and 60 are apart
    const Timing faster = makeTiming(k1080p60.h, k1080p60.v, 149500000);
    ExpectList(read(edid(firstBlock({ detailedTiming(faster) }), { ctaBlock({ codes({ 16 }), hdmi(0, 60) }) })), "1920x1080@60*");
    // A standard timing goes before an established one, which here means the same with reduced blanking
    Bytes both = firstBlock({ descriptor(0xf7, Bytes { 10, 0, 0, 0x40 }) });
    both[38] = 0x95;
    both[39] = 0x00;
    XCTAssertEqual(read(edid(both)).modes[0].timing.clock, 106500000u);
    XCTAssertEqual(other.modes[0].timing.h.total(), 2080u);
    ExpectForms(other, "1920x1080@60", "RGB8 422");
}

/// Monitors list the timing of a short code as a detailed one with other signs, such as 4K at 60 with a negative vertical pulse. That is the same timing, and the mode then has the standard's signs
- (void)testSignsOfThePulsesAreNoOtherTiming
{
    const auto with = [](Timing t, bool h, bool v) {
        t.h.isPositive = h;
        t.v.isPositive = v;
        return t;
    };
    const auto isAt = [](const Monitor &m, const Timing &t, uint32_t clock) { return m.modes[0].timing.h == t.h && m.modes[0].timing.v == t.v && m.modes[0].timing.clock == clock; };
    const Bytes vendors = hdmi(0x30, 60), newer = forum(120, 0x80, 3);
    for (const int signs : { 0, 1, 2, 3 }) {
        const Timing odd = with(k4K60, (signs & 1) != 0, (signs & 2) != 0);
        const Bytes first = firstBlock({ detailedTiming(odd) });
        const Monitor m = read(edid(first, { ctaBlock({ codes({ 97, 96 }), extended(0x0f, { 3 }), vendors, newer }) }));
        ExpectList(m, "3840x2160@60/97* 3840x2160@50/96");
        ExpectForms(m, "3840x2160@60", "RGB8 422 420x8 420x10 420x12");
        XCTAssert(isAt(m, k4K60, k4K60.clock), @"the standard's signs");
        // The code comes first, and the detailed timing in a later block
        const Monitor later = read(edid(firstBlock({}), { ctaBlock({ codes({ 97 }), extended(0x0f, {}), vendors, newer }), ctaBlock({}, { detailedTiming(odd) }) }));
        ExpectList(later, "3840x2160@60/97");
        ExpectForms(later, "3840x2160@60", "RGB8 422 420x8 420x10 420x12");
        XCTAssert(isAt(later, k4K60, k4K60.clock));
        // The code is only for 4:2:0; and the other way round
        const Monitor small = read(edid(first, { ctaBlock({ extended(0x0e, { 97 }), vendors, newer }) }));
        ExpectList(small, "3840x2160@60/97*");
        ExpectForms(small, "3840x2160@60", "RGB8 422 420x8 420x10 420x12");
        // Without a code nothing says what is right: the monitor's own signs stay, those of the first one
        const Monitor none = read(edid(first, { ctaBlock({ vendors, newer }, { detailedTiming(with(k4K60, (signs & 1) == 0, (signs & 2) == 0)) }) }));
        ExpectList(none, "3840x2160@60*");
        XCTAssert(isAt(none, odd, k4K60.clock));
    }
    // Where the standard has negative ones; the clock of 59.94 Hz stays; one of HDMI 1.4's codes
    const Timing small = *timingOfCode(2);
    XCTAssert(isAt(read(edid(firstBlock({ detailedTiming(with(small, true, true)) }), { ctaBlock({ codes({ 2 }), vendors }) })), small, small.clock));
    Timing slower = with(k1080p60, true, false);
    slower.clock = 148350000;
    const Monitor both = read(edid(firstBlock({ detailedTiming(slower) }), { ctaBlock({ codes({ 16 }), vendors }) }));
    ExpectList(both, "1920x1080@60/16*");
    XCTAssert(isAt(both, k1080p60, 148350000));
    const Monitor old = read(edid(firstBlock({ detailedTiming(with(k4K30, false, false)) }), { ctaBlock({ hdmi(0, 60, { 0x20, 0, 0x20, 1 }) }) }));
    ExpectList(old, "3840x2160@30/95*");
    XCTAssert(isAt(old, k4K30, k4K30.clock));
    // A port that cannot send the standard's signs: the mode stays as it was, without the code and what the code brings
    const Monitor refused = read(edid(firstBlock({ detailedTiming(with(k4K60, true, false)) }), { ctaBlock({ codes({ 97 }), extended(0x0f, {}), vendors, newer }) }), kHDMI20,
                                 [](const Timing &t) { return !t.v.isPositive; });
    ExpectList(refused, "3840x2160@60*");
    ExpectForms(refused, "3840x2160@60", "RGB8 422");
    XCTAssert(isAt(refused, with(k4K60, true, false), k4K60.clock));

    // Each part of the blanking one more or less: another timing, whatever the signs
    for (const bool sign : { true, false }) {
        for (int part = 0; part < 6; part++) {
            for (const int by : { 1, -1 }) {
                Timing moved = with(k4K60, true, sign);
                Axis &axis = part < 3 ? moved.h : moved.v;
                uint16_t &number = part % 3 == 0 ? axis.front : part % 3 == 1 ? axis.sync : axis.back;
                number = static_cast<uint16_t>(number + by);
                XCTAssertFalse(moved.isSameAs(k4K60) || k4K60.isSameAs(moved));
                const Monitor m = read(edid(firstBlock({ detailedTiming(moved) }), { ctaBlock({ codes({ 97 }), extended(0x0f, {}), vendors, newer }) }));
                ExpectList(m, "3840x2160@60*", @"part %d by %d", part, by);
                ExpectForms(m, "3840x2160@60", "RGB8 422", @"part %d by %d", part, by);
            }
        }
    }
    Timing wider = k4K60;
    wider.h.active++;
    XCTAssertFalse(wider.isSameAs(k4K60));
}

- (void)testWhatIsLeftOut
{
    const auto with = [](const Bytes &timing) { return edid(firstBlock({ detailedTiming(k1080p60), timing }), { ctaBlock({ hdmi(0, 60) }) }); };
    const char *const alone = "1920x1080@60*";
    const auto size = [](uint16_t width, uint16_t height, uint32_t clock) { return makeTiming({ width, 48, 32, 80, true }, { height, 3, 5, 23, true }, clock); };
    ExpectText(list(read(with(detailedTiming(size(800, 600, 40000000))))), "1920x1080@60* 800x600@66");
    ExpectText(list(read(with(detailedTiming(size(800, 600, 40000000), 0x98)))), alone, @"interlaced");
    ExpectText(list(read(with(detailedTiming(size(640, 480, 30000000))))), "1920x1080@60* 640x480@73");
    XCTAssertEqual(list(read(with(detailedTiming(size(639, 480, 30000000))))), alone);
    XCTAssertEqual(list(read(with(detailedTiming(size(640, 479, 30000000))))), alone);
    ExpectText(list(read(with(detailedTiming(size(4095, 1000, 200000000))))), "1920x1080@60* 4095x1000@46");
    ExpectText(list(read(with(detailedTiming(size(1000, 4095, 200000000))))), "1920x1080@60* 1000x4095@42");
    ExpectText(list(read(with(detailedTiming(size(2560, 1600, 85000000))))), alone, @"19 Hz");
    ExpectText(list(read(with(detailedTiming(size(640, 480, 24990000))))), alone, @"too slow for HDMI");
    ExpectText(list(read(with(detailedTiming(size(640, 480, 25000000))))), "1920x1080@60* 640x480@61");
    // 5120 x 2160, 7680 x 4320 and interlaced codes; reserved ones; repeated pixels
    ExpectList(read(edid(firstBlock({}), { ctaBlock({ codes({ 122, 194, 5, 0x85, 0, 128, 254, 255, 14, 35, 220, 4 }), hdmi(0, 60) }) })), "1280x720@60/4");
    // The highest bit marks a native mode with the codes 1 to 64 only
    ExpectList(read(edid(firstBlock({}), { ctaBlock({ codes({ 129, 192, 65, 193 }), hdmi(0, 60) }) })), "1920x1080@100/64 1280x720@24/65 640x480@60/1");
}

- (void)testDetailedTimingBitByBit
{
    // All fields with their upper bits in use, and different from each other
    const Timing odd = makeTiming({ 2730, 0x2a5, 0x15a, 0x333, true }, { 1365, 0x2a, 0x15, 0x99, false }, 400000000);
    const auto first = [](const Bytes &timing) { return read(edid(firstBlock({ timing }), { ctaBlock({ hdmi(0, 0), forum(120, 0x80, 0) }) })); };
    const Monitor m = first(detailedTiming(odd));
    XCTAssert(m.modeCount == 1 && m.modes[0].isPreferred);
    XCTAssert(m.modes[0].timing.h == odd.h && m.modes[0].timing.v == odd.v && m.modes[0].timing.clock == odd.clock && m.modes[0].timing.rate == odd.rate);
    // Sync that is not on two wires of its own has at most one sign that we can know
    XCTAssert(first(detailedTiming(k1080p60, 0x10)).modes[0].timing.h.isPositive && !first(detailedTiming(k1080p60, 0x10)).modes[0].timing.v.isPositive);
    XCTAssert(!first(detailedTiming(k1080p60, 0x00)).modes[0].timing.h.isPositive && !first(detailedTiming(k1080p60, 0x08)).modes[0].timing.v.isPositive);
    // Parts that are more than the whole
    for (const size_t part : { 8, 9 }) {
        Bytes wrong = detailedTiming(k1080p60);
        wrong[part] = 0xff;
        XCTAssertFalse(first(wrong).modes[0].isPreferred);
    }
    Bytes noBack = detailedTiming(makeTiming({ 1920, 200, 80, 0, true }, { 1080, 40, 5, 0, true }, 148500000));
    XCTAssert(first(noBack).modes[0].isPreferred, @"no back porch is allowed");
    noBack[3]--;
    XCTAssertFalse(first(noBack).modes[0].isPreferred);
    XCTAssertFalse(first(detailedTiming(makeTiming({ 1920, 200, 0, 80, true }, { 1080, 4, 5, 36, true }, 148500000))).modes[0].isPreferred, @"no sync");
}

- (void)testAtMost32Modes
{
    // 45 different ones from small to large, and the preferred one is the smallest
    std::vector<Bytes> timings;
    Bytes every;
    for (uint32_t code = 1; code < 127; code++) {
        if (timingOfCode(code) != nullptr && timingOfCode(code)->clock < 300 * MHz && every.size() < 62) {
            every.push_back(static_cast<uint8_t>(code));
        }
    }
    const Bytes low(every.begin(), every.begin() + 31), high(every.begin() + 31, every.end());
    const Bytes bytes = edid(firstBlock({ detailedTiming(*timingOfCode(1)) }), { ctaBlock({ codes(low), codes(high), hdmi(0, 60) }) });
    const Monitor m = read(bytes);
    XCTAssertEqual(m.modeCount, 32u);
    ExpectText(name(m.modes[0].timing), "640x480@60");
    XCTAssert(m.modes[0].isPreferred);
    ExpectText(name(m.modes[1].timing), "4096x2160@30");
    XCTAssert(whatIsWrong(m, kHDMI20, kEverything) == nullptr, @"%s", whatIsWrong(m, kHDMI20, kEverything));
    // Those that do not fit are the smallest: nothing larger than the last one is missing
    const Timing &last = m.modes[31].timing;
    for (const uint8_t code : every) {
        const Timing &t = *timingOfCode(code);
        if (t.h.active * t.v.active > last.h.active * last.v.active) {
            XCTAssert(forms(m, name(t)) != "none", @"code %u", code);
        }
    }
}

- (void)testThePreferredOneCannotBeShown
{
    // Its size at the best rate that is left comes first, not the largest mode, and it is not called preferred
    const Bytes bytes = edid(firstBlock({ detailedTiming(k4K60) }), { ctaBlock({ codes({ 97, 95, 94, 16, 100 }), hdmi(0, 60), forum(120, 0x80, 0) }) });
    ExpectList(read(bytes, { 340 * MHz, 340 * MHz }), "3840x2160@30/95 4096x2160@30/100 3840x2160@25/94 1920x1080@60/16");
    ExpectList(read(bytes, kHDMI20, [](const Timing &t) { return t.v.active == 1080; }), "1920x1080@60/16");
    // Only the width is the same: that is no reason
    const Bytes narrow = edid(firstBlock({ detailedTiming(*timingOfStandard(0x44)) }), { ctaBlock({ codes({ 16, 95 }), hdmi(0, 60) }) });
    ExpectList(read(narrow, kHDMI20, [](const Timing &t) { return t.v.active != 1200; }), "3840x2160@30/95 1920x1080@60/16");
    // A first timing that is none, or interlaced, is no wish
    const auto after = [](Bytes timing) { return read(edid(firstBlock({ timing }), { ctaBlock({ codes({ 16, 19 }), hdmi(0, 60) }) })); };
    Bytes odd = detailedTiming(*timingOfCode(4));
    ExpectList(after(odd), "1280x720@60* 1920x1080@60/16 1280x720@50/19");
    odd[17] |= 0x80;
    ExpectList(after(odd), "1920x1080@60/16 1280x720@50/19");
    odd = detailedTiming(*timingOfCode(4));
    odd[0] = odd[1] = 0;
    ExpectList(after(odd), "1920x1080@60/16 1280x720@50/19");
    for (const size_t blanking : { 3, 6 }) {
        odd = detailedTiming(*timingOfCode(4));
        odd[blanking] = 2;
        odd[4] &= 0xf0;
        ExpectList(after(odd), "1920x1080@60/16 1280x720@50/19");
    }
    // Nothing is left
    ExpectList(read(bytes, kHDMI20, [](const Timing &t) { return t.h.active == 1280; }), "1280x720@60");
}

/// light() has failed: the monitor's own size stays in front as long as there is one of it, and the others keep their order
- (void)testAModeIsTakenOffTheList
{
    const Bytes bytes = edid(firstBlock({ detailedTiming(k4K60) }), { ctaBlock({ codes({ 97, 95, 94, 16, 100, 4 }), hdmi(0, 60), forum(120, 0x80, 0) }) });
    Monitor m = read(bytes);
    ExpectList(m, "3840x2160@60/97* 4096x2160@30/100 3840x2160@30/95 3840x2160@25/94 1920x1080@60/16 1280x720@60/4");
    m.remove(4);
    ExpectList(m, "3840x2160@60/97* 4096x2160@30/100 3840x2160@30/95 3840x2160@25/94 1280x720@60/4");
    m.remove(0);
    ExpectList(m, "3840x2160@30/95 4096x2160@30/100 3840x2160@25/94 1280x720@60/4");
    m.remove(0);
    ExpectList(m, "3840x2160@25/94 4096x2160@30/100 1280x720@60/4");
    m.remove(2);
    m.remove(0);
    ExpectList(m, "4096x2160@30/100");
    m.remove(0);
    XCTAssertEqual(m.modeCount, 0u);
    // The usual three are not the monitor's: its own size is no reason there
    const Bytes interlacedOnly = edid(firstBlock({ detailedTiming(*timingOfStandard(0x10)) }), { });
    Monitor usual = read(interlacedOnly, kHDMI20, [first = true](const Timing &) mutable { const bool was = first; first = false; return !was; });
    ExpectList(usual, "1280x720@60 1920x1080@60 1024x768@60");
    usual.remove(1);
    ExpectList(usual, "1280x720@60 1024x768@60");
}

- (void)testCanShowIsAskedForEachMode
{
    unsigned asked = 0;
    const Monitor m = read(usual4K(), { 200 * MHz, 600 * MHz }, [&](const Timing &t) {
        asked++;
        XCTAssertLessThanOrEqual(t.clock, 200 * MHz, @"asked after the limits");
        return t.wholeRate() != 50;
    });
    ExpectList(m, "1920x1080@60/16 1280x720@60/4 640x480@60/1");
    XCTAssertGreaterThanOrEqual(asked, 5u);
}

// MARK: What fits through the cable

- (void)testCableRates
{
    const struct { Form form; uint32_t rate; } expected[] = {
        { kRGB8, 594000000 }, { kRGB10, 742500000 }, { kRGB12, 891000000 }, { k422, 594000000 }, { k420x8, 297000000 }, { k420x10, 371250000 }, { k420x12, 445500000 },
    };
    for (const auto &each : expected) {
        XCTAssertEqual(cableRate(594000000, each.form), each.rate);
    }
    XCTAssertEqual(cableRate(3, k420x8), 2u, @"rounded up");
    XCTAssertEqual(cableRate(0xffffffff, kRGB12), 6442450943u);
}

- (void)testLimitsAreWhatIsAllowed
{
    const auto at = [](Limits limits, uint8_t rate) {
        return forms(read(edid(firstBlock({ detailedTiming(k1080p60) }), { ctaBlock({ hdmi(0x30, rate) }) }), limits), "1920x1080@60");
    };
    ExpectText(at({ 148500000, 148500000 }, 60), "RGB8 422");
    ExpectText(at({ 148499999, 600 * MHz }, 60), "none");
    ExpectText(at({ 600 * MHz, 148499999 }, 60), "none");
    ExpectText(at({ 148500000, 185625000 }, 60), "RGB8 RGB10 422");
    ExpectText(at({ 148500000, 185624999 }, 60), "RGB8 422");
    ExpectText(at(kHDMI20, 37), "RGB8 422");            // 185 MHz
    ExpectText(at(kHDMI20, 38), "RGB8 RGB10 422");      // 190
    ExpectText(at(kHDMI20, 45), "RGB8 RGB10 RGB12 422");
    ExpectText(at({ 600 * MHz, 600 * MHz, kRGB10 }, 45), "RGB10");
}

- (void)testRateOfTheMonitor
{
    const auto rate = [](std::vector<Bytes> blocks) { return read(edid(firstBlock({}), { ctaBlock(blocks) })).cableRate / MHz; };
    XCTAssertEqual(rate({}), 165u);
    XCTAssertEqual(rate({ hdmi(0, 0) }), 165u);
    XCTAssertEqual(rate({ hdmi(0, 20) }), 165u, @"less is not believed");
    XCTAssertEqual(rate({ dataBlock(3, { 0x03, 0x0c, 0, 0x10, 0 }) }), 165u, @"the shortest block");
    XCTAssertEqual(rate({ dataBlock(3, { 0x03, 0x0c, 0, 0x10, 0 }), codes({ 97, 97 }) }), 165u, @"what follows is not its own");
    XCTAssertEqual(rate({ dataBlock(3, { 0x03, 0x0c, 0, 0x10, 0, 0 }), codes({ 97, 97 }) }), 165u);
    XCTAssertEqual(rate({ dataBlock(3, { 0xd8, 0x5d, 0xc4, 1, 120, 0x80 }), codes({ 97 }) }), 165u, @"one byte short");
    XCTAssertEqual(rate({ hdmi(0, 60) }), 300u);
    XCTAssertEqual(rate({ hdmi(0, 120) }), 340u, @"more than 340 MHz takes HDMI 2.0");
    XCTAssertEqual(rate({ hdmi(0, 60), forum(0, 0x80, 0) }), 300u);
    XCTAssertEqual(rate({ hdmi(0, 60), forum(119, 0x80, 0) }), 595u);
    XCTAssertEqual(rate({ forum(119, 0x80, 0), hdmi(0, 60) }), 595u, @"in any order");
    XCTAssertEqual(rate({ hdmi(0, 60), forum(120, 0, 0) }), 340u, @"no data line, no scrambling");
    XCTAssertEqual(rate({ hdmi(0, 60), extended(0x79, { 0, 0, 1, 120, 0x80, 0 }) }), 600u, @"HDMI 2.1's other block");
    XCTAssertEqual(rate({ dataBlock(3, { 0x00, 0x0c, 0x03, 0x10, 0, 0, 60 }) }), 165u, @"another vendor");
    XCTAssertFalse(read(edid(firstBlock({}), { ctaBlock({ dataBlock(3, { 0x03, 0x0c }), dataBlock(0, {}) }) })).isHDMI, @"too short for a vendor, and the next block begins with the missing 0");
    XCTAssertEqual(kScrambleAbove, 340000000u);
}

- (void)testAbilities
{
    const auto with = [](std::vector<Bytes> blocks, uint8_t flags) { return read(edid(firstBlock({}), { ctaBlock(blocks, {}, flags) })); };
    XCTAssertEqual(with({ hdmi(0, 60) }, 0).forms, kRGB8 | k420x8);
    XCTAssertEqual(with({ hdmi(0x10, 60) }, 0).forms, kRGB8 | kRGB10 | k420x8);
    XCTAssertEqual(with({ hdmi(0x20, 60) }, 0).forms, kRGB8 | kRGB12 | k420x8);
    XCTAssertEqual(with({ hdmi(0xc8, 60) }, 0x20).forms, kRGB8 | k420x8, @"16 bit, 4:4:4 and the rest are not ours");
    XCTAssertEqual(with({ dataBlock(3, { 0x03, 0x0c, 0, 0x10, 0, 0x30 }) }, 0).forms, kRGB8 | kRGB10 | kRGB12 | k420x8, @"a block that ends behind the colours");
    XCTAssertEqual(with({ hdmi(0, 60) }, 0x10).forms, kRGB8 | k422 | k420x8);
    XCTAssertEqual(with({ hdmi(0, 60), forum(0, 0, 1) }, 0).forms, kRGB8 | k420x8 | k420x10);
    XCTAssertEqual(with({ hdmi(0, 60), forum(0, 0, 2) }, 0).forms, kRGB8 | k420x8 | k420x12);
    XCTAssertEqual(with({ hdmi(0, 60), forum(0, 0, 4) }, 0).forms, kRGB8 | k420x8);
    XCTAssertEqual(with({ dataBlock(3, { 0x03, 0x0c, 0, 0x10, 0 }), codes(Bytes(31, 97)) }, 0).forms, kRGB8 | k420x8, @"what follows is not its own");
    XCTAssertEqual(with({ dataBlock(3, { 0xd8, 0x5d, 0xc4, 1, 120, 0x80 }), codes({ 97 }) }, 0).forms, kRGB8 | k420x8);
    XCTAssertEqual(with({ hdmi(0, 60), extended(6, {}), codes({ 97 }) }, 0).brightnessCurves, 0);
    XCTAssertEqual(with({}, 0x70).forms, kRGB8, @"DVI takes only RGB, whatever else it says");
    XCTAssert(with({ hdmi(0, 60), forum(120, 0x88, 0) }, 0).scramblesAlways);
    XCTAssert(!with({ hdmi(0, 60), forum(120, 0x80, 0) }, 0).scramblesAlways && !with({ hdmi(0, 60), forum(120, 0x08, 0) }, 0).scramblesAlways);
    XCTAssert(!with({ hdmi(0, 60), forum(120, 0x08, 0) }, 0).hasDataLine);
    // Sound and HDR
    XCTAssert(with({ hdmi(0, 60) }, 0x40).hasSound && !with({}, 0x40).hasSound && !with({ hdmi(0, 60) }, 0).hasSound);
    XCTAssert(with({ hdmi(0, 60), dataBlock(1, { 0x09, 0x07, 0x07 }) }, 0).hasSound);
    XCTAssert(!with({ hdmi(0, 60), dataBlock(1, {}) }, 0).hasSound);
    XCTAssertEqual(with({ hdmi(0, 60), extended(6, { 0x0d, 1 }) }, 0).brightnessCurves, 0x0d);
    XCTAssertEqual(with({ hdmi(0, 60), extended(6, {}) }, 0).brightnessCurves, 0);
    XCTAssertEqual(with({ hdmi(0, 60), extended(5, { 0x0d, 1 }) }, 0).brightnessCurves, 0);
}

- (void)testMapOf420
{
    const auto in420 = [](std::vector<Bytes> ctaBlocks) {
        const Monitor m = read(edid(firstBlock({}), ctaBlocks));
        std::string all;
        for (uint32_t i = 0; i < m.modeCount; i++) {
            all += (m.modes[i].forms & k420) != 0 ? (all.empty() ? "" : " ") + std::to_string(m.modes[i].code) : "";
        }
        return all;
    };
    const Bytes ten = codes({ 97, 96, 95, 94, 93, 16, 31, 32, 33, 34 }), vendors = hdmi(0, 60), newer = forum(120, 0x80, 0);
    ExpectText(in420({ ctaBlock({ ten, vendors, newer }) }), "", @"no map");
    ExpectText(in420({ ctaBlock({ ten, extended(0x0f, {}), vendors, newer }) }), "97 96 95 94 93 16 31 34 33 32", @"an empty map means all");
    ExpectText(in420({ ctaBlock({ ten, extended(0x0f, { 0x01 }), vendors, newer }) }), "97");
    ExpectText(in420({ ctaBlock({ ten, extended(0x0f, { 0x82, 0x01 }), vendors, newer }) }), "96 33 32");
    ExpectText(in420({ ctaBlock({ extended(0x0f, { 0, 0x02 }), ten, vendors, newer }) }), "34", @"the map before the codes");
    ExpectText(in420({ ctaBlock({ codes({ 97, 5, 0 }), extended(0x0f, { 0x08 }), codes({ 96, 95 }), vendors, newer }) }), "96", @"codes that are left out count, and so does the block before");
    ExpectText(in420({ ctaBlock({ codes({ 97, 96 }), vendors, newer }), ctaBlock({ codes({ 95, 94 }), extended(0x0f, { 0x09 }) }) }), "97 94", @"the count goes on over the blocks");
    ExpectText(in420({ ctaBlock({ codes({ 97, 96 }), extended(0x0f, { 1 }), extended(0x0f, { 2 }), vendors, newer }) }), "97", @"of two maps the first counts");
}

- (void)testFourCodesOfHDMI14
{
    const auto with = [](Bytes more) { return list(read(edid(firstBlock({}), { ctaBlock({ codes({ 4 }), hdmi(0, 60, more) }) }))); };
    ExpectText(with({ 0x20, 0x00, 0x80, 1, 2, 3, 4 }), "4096x2160@24/98 3840x2160@30/95 3840x2160@25/94 3840x2160@24/93 1280x720@60/4");
    ExpectText(with({ 0x20, 0x00, 0x40, 3, 1 }), "3840x2160@30/95 3840x2160@24/93 1280x720@60/4");
    ExpectForms(read(edid(firstBlock({}), { ctaBlock({ hdmi(0, 60, { 0x20, 0, 0x20, 1 }) }) })), "3840x2160@30", "RGB8 422");
    ExpectText(with({ 0xa0, 9, 9, 0x00, 0x20, 2 }), "3840x2160@25/94 1280x720@60/4", @"behind one pair of delays");
    ExpectText(with({ 0xe0, 9, 9, 9, 9, 0x00, 0x20, 2 }), "3840x2160@25/94 1280x720@60/4", @"behind two");
    ExpectText(with({ 0x00, 0x00, 0x20, 1 }), "1280x720@60/4", @"it says that there are none");
    ExpectText(with({ 0x20, 0x00, 0xe0, 0, 5, 95, 1 }), "3840x2160@30/95 1280x720@60/4", @"unknown ones, and fewer than it says");
    ExpectText(with({ 0x20, 0x00 }), "1280x720@60/4");
    ExpectText(with({ 0x20 }), "1280x720@60/4");
    // It says seven and has none; the next block begins with a 1
    ExpectList(read(edid(firstBlock({}), { ctaBlock({ hdmi(0, 60, { 0x20, 0, 0xe0 }), dataBlock(0, { 9 }), codes({ 4 }) }) })), "1280x720@60/4");
    // At the very end of the last block, with nothing behind the flags
    const Bytes last = ctaBlock({ dataBlock(0, Bytes(31)), dataBlock(0, Bytes(31)), dataBlock(0, Bytes(31)), dataBlock(0, Bytes(15)), codes({ 4 }), hdmi(0, 60, { 0xe0 }) });
    XCTAssertEqual(last[2], 127);
    ExpectList(read(edid(firstBlock({}), { last })), "1280x720@60/4");
}

// MARK: DisplayID

/// Built like a monitor of today: 384 bytes, the first block says one extension and the second two, and the third is a section of DisplayID with timings that are nowhere else
- (void)testTimingsOnlyInDisplayID
{
    Timing wanted = k4K60;
    wanted.v.isPositive = false;
    const auto quick = [](uint16_t width, uint16_t height, uint16_t back, uint32_t clock) { return longTiming(makeTiming({ width, 48, 32, 80, true }, { height, 3, 5, back, false }, 1), clock); };
    const Bytes section = displayID({ longBlock(3, { longTiming(k1440p), quick(2560, 1440, 151, 100000), quick(3840, 2160, 90, 90000), quick(3840, 2160, 244, 230000), quick(1920, 1080, 73, 57999) }) });
    Bytes all = edid(firstBlock({ detailedTiming(wanted) }), { ctaBlock({ extended(0x78, { 2 }), codes({ 97, 16, 63 }), extended(0x0f, { 1 }), hdmi(0x30, 60), forum(120, 0x80, 3) }), section });
    all[126] = 1;
    setChecksum(all.data());
    XCTAssertEqual(all.size(), 384u);
    const Monitor m = read(all);
    ExpectList(m, "3840x2160@60/97* 2560x1440@60 1920x1080@240 1920x1080@120/63 1920x1080@60/16");
    ExpectForms(m, "3840x2160@60", "RGB8 422 420x8 420x10 420x12");
    ExpectForms(m, "2560x1440@60", "RGB8 RGB10 RGB12 422");
    ExpectForms(m, "1920x1080@240", "RGB8 422");
    XCTAssert(m.modes[1].timing.h == k1440p.h && m.modes[1].timing.v == k1440p.v && m.modes[1].timing.clock == k1440p.clock && m.modes[1].timing.rate == k1440p.rate);
    XCTAssertEqual(m.modes[2].timing.clock, 580000000u);
    XCTAssert(m.extensions == 2 && m.brokenExtensions == 0 && m.unreadExtensions == 0);
    // A faster port gets no more: the monitor's cable is the limit
    ExpectList(read(all, { 1000 * MHz, 1200 * MHz }), "3840x2160@60/97* 2560x1440@60 1920x1080@240 1920x1080@120/63 1920x1080@60/16");
}

- (void)testDisplayIDTimingBitByBit
{
    // All bytes in use, and different from each other
    const Timing odd = makeTiming({ 2730, 0x2a5, 0x15a, 0x333, true }, { 1365, 0x13a, 0x115, 0x199, false }, 540000000);
    const auto one = [](const Bytes &timing, uint8_t tag = 3, uint8_t version = 0x12) {
        return read(edid(firstBlock({}), { ctaBlock({ hdmi(0, 0), forum(120, 0x80, 0) }), displayID({ longBlock(tag, { timing }) }, version) }));
    };
    const auto isIt = [](const Monitor &m, const Timing &t) {
        return m.modeCount == 1 && m.modes[0].timing.h == t.h && m.modes[0].timing.v == t.v && m.modes[0].timing.clock == t.clock && m.modes[0].timing.rate == t.rate && !m.modes[0].isPreferred
            && m.modes[0].code == 0 && m.modes[0].taken == kFull;
    };
    XCTAssert(isIt(one(longTiming(odd)), odd));
    for (const int signs : { 0, 1, 2, 3 }) {
        Timing t = k1440p;
        t.h.isPositive = (signs & 1) != 0;
        t.v.isPositive = (signs & 2) != 0;
        XCTAssert(isIt(one(longTiming(t)), t), @"signs %d", signs);
    }
    // Byte by byte, from VESA's numbers for 1920 x 1200 with reduced blanking: 154 MHz, 1920 + 160 with 48 and 32, 1200 + 35 with 3 and 6
    XCTAssert(isIt(one({ 0x27, 0x3c, 0x00, 0x05, 0x7f, 0x07, 0x9f, 0x00, 0x2f, 0x80, 0x1f, 0x00, 0xaf, 0x04, 0x22, 0x00, 0x02, 0x00, 0x05, 0x00 }), *timingOfStandard(0x44)));
    // A front porch that needs its highest bit but one. The rate is 34 Hz
    const Timing wide = makeTiming({ 640, 0x4001, 32, 80, false }, { 480, 3, 5, 33, true }, 300000000);
    XCTAssert(isIt(one(longTiming(wide)), wide));
    // A pulse and a back porch that make the blanking need its highest bit, 20 Hz and a little
    for (const Axis h : { Axis { 640, 48, 33000, 80, true }, Axis { 640, 48, 32, 33000, true } }) {
        const Timing slow = makeTiming(h, { 480, 3, 5, 33, false }, 400000000);
        XCTAssert(isIt(one(longTiming(slow)), slow));
    }
    // Type VII counts in kHz
    const Timing fine = makeTiming(k1440p.h, k1440p.v, 241501000);
    XCTAssert(isIt(one(longTiming(fine, 241500), 0x22, 0x20), fine));
    XCTAssert(isIt(one(longTiming(fine, 241500), 0x22, 0x12), fine), @"nor does its place in version 2 matter");
    // The other types are not read, whatever is in them: a good clock in steps of 10 kHz, and one in kHz
    for (const uint8_t tag : { 0, 1, 2, 4, 5, 6, 7, 0x10, 0x20, 0x21, 0x23, 0x24, 0x2a, 0x7f, 0x81, 0x83, 0xa2 }) {
        XCTAssertEqual(one(longTiming(k1440p), tag).modeCount, 3u, @"tag %#x", tag);
        XCTAssertEqual(one(longTiming(k1440p, 241499), tag).modeCount, 3u, @"tag %#x", tag);
    }
    // The shapes and the mark for a preferred timing change nothing. Interlaced or in stereo is left out
    for (int flags = 0; flags < 256; flags++) {
        XCTAssertEqual(isIt(one(longTiming(k1440p, 24149, static_cast<uint8_t>(flags))), k1440p), (flags & 0x70) == 0, @"%#x", flags);
    }
    // 4536.47 MHz: 32 bits of Hz would make 241.5 of it, and that is a good mode. The largest, and the smallest
    for (const uint32_t clock : { 453646u, 0xffffffu, 0u }) {
        XCTAssertEqual(one(longTiming(k1440p, clock)).modeCount, 3u, @"%u", clock);
    }
    // Parts that are more than the whole, for both directions; and numbers of 65536
    for (const size_t at : { 9, 11, 17, 19 }) {
        Bytes wrong = longTiming(k1440p);
        wrong[at] |= 0x7f;
        XCTAssertEqual(one(wrong).modeCount, 3u, @"byte %zu", at);
    }
    for (const size_t at : { 4, 12 }) {
        Bytes wrong = longTiming(k1440p);
        wrong[at] = wrong[at + 1] = 0xff;
        XCTAssertEqual(one(wrong).modeCount, 3u, @"byte %zu", at);
    }
    Bytes exact = longTiming(k1440p);
    exact[6] = 79;                                          // 80 of blanking: 48 and 32, no back porch
    XCTAssertEqual(one(exact).modeCount, 1u);
    exact[6]--;
    XCTAssertEqual(one(exact).modeCount, 3u);
    XCTAssertEqual(one(Bytes(20, 0xff)).modeCount, 3u);
    XCTAssertEqual(one(Bytes(20, 0)).modeCount, 3u);
}

- (void)testSectionsOfDisplayID
{
    const Bytes vendors = ctaBlock({ hdmi(0, 0), forum(120, 0x80, 0) });
    const auto with = [&](const Bytes &block) { return read(edid(firstBlock({}), { vendors, block })); };
    const auto is = [](const Monitor &m, const char *modes, unsigned broken, unsigned unread) { return list(m) == modes && m.brokenExtensions == broken && m.unreadExtensions == unread; };
    const char *const nothing = "1280x720@60 1920x1080@60 1024x768@60", *const one = "2560x1440@60", *const two = "2560x1440@60 1920x1080@60";
    const Bytes a = longBlock(3, { longTiming(k1440p) }), b = longBlock(3, { longTiming(k1080p60) });
    const Bytes good = displayID({ a, b });
    XCTAssert(is(with(good), two, 0, 0));

    // Versions 1 and 2 with any revision; others may mean anything
    for (int version = 0; version < 256; version++) {
        const bool isKnown = version >> 4 == 1 || version >> 4 == 2;
        XCTAssert(is(with(displayID({ a, b }, static_cast<uint8_t>(version))), isKnown ? two : nothing, 0, !isKnown), @"%#x", version);
    }
    Bytes odd = displayID({ a, b }, 0x30);
    odd[10]++;
    setChecksum(odd.data());
    XCTAssert(is(with(odd), nothing, 0, 1), @"where its checksum is, we do not know");

    // Each of the two checksums wrong, and the other one right
    odd = good;
    odd[127]++;
    XCTAssert(is(with(odd), nothing, 1, 0));
    odd = good;
    odd[5 + odd[2]]++;
    setChecksum(odd.data());
    XCTAssert(is(with(odd), nothing, 1, 0));
    for (const size_t at : { 1, 3, 4 }) {
        odd = good;
        odd[at] ^= 1;
        setChecksum(odd.data());
        XCTAssert(is(with(odd), nothing, 1, 0), @"byte %zu belongs to the sum", at);
    }
    // What stands behind the section does not
    odd = good;
    odd[126] = 9;
    setChecksum(odd.data());
    XCTAssert(is(with(odd), two, 0, 0));

    // The longest, up to the byte before the block's checksum; and one more, though all sums that could be meant are right
    XCTAssert(is(with(displayID({ a, b }, 0x12, 121)), two, 0, 0));
    for (const int size : { 122, 123, 200, 255 }) {
        XCTAssert(is(with(displayID({ a, b }, 0x12, size)), nothing, 1, 0), @"%d", size);
    }
    // No data at all, and too little for a data block
    XCTAssert(is(with(displayID({})), nothing, 0, 0));
    XCTAssert(is(with(displayID({ { 3 } })), nothing, 0, 0));
    XCTAssert(is(with(displayID({ { 3, 1 } })), nothing, 0, 0));

    // Others before, between and behind: one that says who it is (its length is not 0), an unknown one, an empty one with a tag
    const Bytes product = longBlock(0, { Bytes(12, 1) }, 0), unknown = longBlock(0x55, { Bytes(5, 3) }), empty = longBlock(3, {}), emptyOther = longBlock(0, {}, 1);
    XCTAssert(is(with(displayID({ product, a, unknown, empty, emptyOther, b, unknown })), two, 0, 0));
    // Three zeros are the end, whatever follows; two are not
    XCTAssert(is(with(displayID({ a, { 0, 0, 0 }, b })), one, 0, 0));
    XCTAssert(is(with(displayID({ a, { 0, 0, 1, 0 }, b })), two, 0, 0));

    // Lengths: a timing that is cut off does not count, those before it do
    Bytes cut = longTiming(k1080p60);
    cut.pop_back();
    XCTAssert(is(with(displayID({ longBlock(3, { cut }), { 0 } })), nothing, 0, 0));
    XCTAssert(is(with(displayID({ longBlock(3, { longTiming(k1440p), cut }), longBlock(3, { longTiming(*timingOfCode(4)) }) })), "2560x1440@60 1280x720@60", 0, 0));
    // The last data block ends exactly with the section, or one byte behind it: then it does not count at all
    const int whole = good[2];
    XCTAssert(is(with(displayID({ a, b }, 0x12, whole)), two, 0, 0));
    Bytes beyond = good;
    beyond[2]--;
    setSectionChecksum(beyond.data());
    XCTAssert(is(with(beyond), one, 0, 0));
    beyond[3] = static_cast<uint8_t>(beyond[3] + beyond[5 + beyond[2]]);
    setSectionChecksum(beyond.data());
    XCTAssertEqual(beyond[5 + beyond[2]], 0, @"the same with a checksum that looks like the byte which is missing");
    XCTAssert(is(with(beyond), one, 0, 0));
    beyond = displayID({ longBlock(3, { longTiming(k1440p), longTiming(k1080p60) }) });
    beyond[2] = 3 + 20 + 7;
    setSectionChecksum(beyond.data());
    XCTAssert(is(with(beyond), nothing, 0, 0));
    beyond = good;
    beyond[5 + a.size() + 2] = 255;
    setSectionChecksum(beyond.data());
    XCTAssert(is(with(beyond), one, 0, 0));

    // Type VII says in its revision by how many bytes its timings are longer. In type I those bits mean nothing
    for (const int more : { 0, 1, 3, 7 }) {
        const uint8_t revision = static_cast<uint8_t>(0x8a | more << 4);
        const Bytes filler(more, 0xa5), first = longTiming(k1440p, 241499), second = longTiming(k1080p60, 148499);
        XCTAssert(is(with(displayID({ longBlock(0x22, { first, filler, second, filler }, revision), longBlock(3, { longTiming(*timingOfCode(4)) }) }, 0x20)), "2560x1440@60 1920x1080@60 1280x720@60", 0, 0), @"%d", more);
        XCTAssert(is(with(displayID({ longBlock(0x22, { first, filler, second }, revision) }, 0x20)), more == 0 ? two : one, 0, 0), @"%d: one that is cut off", more);
        XCTAssert(is(with(displayID({ longBlock(3, { longTiming(k1440p), longTiming(k1080p60) }, revision) })), two, 0, 0), @"%d", more);
    }

    // It goes on in further blocks, each with a section of its own that is called an extension (0) and says that none follow
    Bytes first = displayID({ a }), next = displayID({ b });
    first[4] = 1;
    next[3] = 0;
    setSectionChecksum(first.data());
    setSectionChecksum(next.data());
    const Bytes both = edid(firstBlock({}), { vendors, first, next });
    XCTAssert(is(read(both), two, 0, 0));
    XCTAssert(is(read(Bytes(both.begin(), both.end() - 1)), one, 0, 0), @"a piece of a block is none");
    Bytes broken = both;
    broken[2 * 128 + 30]++;
    XCTAssert(is(read(broken), "1920x1080@60", 1, 0), @"the second one counts without the first");

    // The list of the blocks' kinds is understood, another kind is not
    Bytes kinds(128, 0), other(128, 0);
    kinds[0] = 0xf0;
    kinds[1] = 0x02;
    kinds[2] = 0x70;
    other[0] = 0x40;
    setChecksum(kinds.data());
    setChecksum(other.data());
    XCTAssert(is(read(edid(firstBlock({}), { kinds, vendors, first })), one, 0, 0));
    XCTAssert(is(read(edid(firstBlock({}), { other, vendors, first })), one, 0, 1));
}

- (void)testPlaceOfDisplayIDsTimings
{
    // 4K at 60 with less blanking, in a block before the one with the short code: the code stays, as it brings 4:2:0
    const Timing less = makeTiming({ 3840, 48, 32, 80, true }, { 2160, 3, 5, 54, false }, 533250000);
    const Bytes section = displayID({ longBlock(3, { longTiming(less) }) }), cta = ctaBlock({ codes({ 97 }), extended(0x0f, {}), hdmi(0x30, 60), forum(120, 0x80, 1) });
    for (const auto &blocks : { std::vector<Bytes> { section, cta }, std::vector<Bytes> { cta, section } }) {
        const Monitor m = read(edid(firstBlock({}), blocks));
        ExpectList(m, "3840x2160@60/97");
        ExpectForms(m, "3840x2160@60", "RGB8 422 420x8 420x10");
        XCTAssertEqual(m.modes[0].timing.clock, 594000000u);
    }
    // The preferred one stays the first block's, whatever DisplayID marks
    const Bytes marked = displayID({ longBlock(3, { longTiming(k4K60, 59399, 0x84), longTiming(k1440p, 24149, 0x84) }) });
    ExpectList(read(edid(firstBlock({ detailedTiming(k1080p60) }), { cta, marked })), "1920x1080@60* 3840x2160@60/97 2560x1440@60");
    // The same timing as a short code that is only for 4:2:0: here it is one for full colour
    const Bytes small = ctaBlock({ extended(0x0e, { 97 }), hdmi(0, 60), forum(120, 0x80, 0) });
    ExpectForms(read(edid(firstBlock({}), { small })), "3840x2160@60", "420x8");
    ExpectForms(read(edid(firstBlock({}), { small, marked })), "3840x2160@60", "RGB8 422 420x8");
    ExpectList(read(edid(firstBlock({}), { small, marked })), "3840x2160@60/97 2560x1440@60");
    // It goes before a standard timing: 1440 x 900 with less blanking, which that cannot say
    Bytes first = firstBlock({});
    first[38] = 0x95;
    first[39] = 0x00;
    XCTAssertEqual(read(edid(first, { cta, displayID({ longBlock(3, { longTiming(*timingOfStandard(0x2e)) }) }) })).modes[1].timing.clock, 88750000u);
}

// MARK: Its blocks

- (void)testSeveralExtensionBlocks
{
    const Bytes a = ctaBlock({ codes({ 97, 16 }) }, {}, 0), b = ctaBlock({ codes({ 4 }), hdmi(0x10, 60), forum(120, 0x80, 0) }, { detailedTiming(k1440p) }, 0x50);
    Bytes renamed = ctaBlock({ codes({ 19 }) }, { detailedTiming(*timingOfCode(41)) }), other(128, 0);
    renamed[0] = 0x70;                                      // The same bytes under another name mean something else: DisplayID of version 0, which there is not
    other[0] = 0x40;
    setChecksum(renamed.data());
    setChecksum(other.data());
    const Bytes all = edid(firstBlock({}), { other, a, renamed, b });
    const Monitor m = read(all);
    ExpectList(m, "3840x2160@60/97 2560x1440@60 1920x1080@60/16 1280x720@60/4");
    ExpectForms(m, "3840x2160@60", "RGB8 422");             // What the second one says holds for the first one's modes
    ExpectForms(m, "1920x1080@60", "RGB8 RGB10 422");
    XCTAssert(m.extensions == 4 && m.unreadExtensions == 2 && m.brokenExtensions == 0 && m.hasSound);

    // One of them broken: the others count
    Bytes broken = all;
    broken[2 * 128 + 10] ^= 1;
    ExpectList(read(broken), "2560x1440@60 1280x720@60/4");
    XCTAssert(read(broken).brokenExtensions == 1 && read(broken).unreadExtensions == 2);
    broken = all;
    broken[1 * 128 + 10] ^= 1;
    XCTAssert(read(broken).brokenExtensions == 1 && read(broken).unreadExtensions == 1, @"broken, whatever its kind");
    // Fewer given than there are, and a piece of one
    const Monitor some = read(Bytes(all.begin(), all.begin() + 4 * 128 + 127));
    XCTAssert(some.extensions == 4 && some.unreadExtensions == 2 && some.brokenExtensions == 0 && !some.isHDMI);
    // More given than it says: they are not its own
    Bytes fewer = all;
    fewer[126] = 2;
    setChecksum(fewer.data());
    XCTAssert(read(fewer).extensions == 2 && read(fewer).unreadExtensions == 1 && !read(fewer).isHDMI);

    // A later block takes nothing away
    const Monitor sum = read(edid(firstBlock({}), { ctaBlock({ hdmi(0x10, 60), forum(120, 0x80, 1), extended(6, { 4, 1 }) }, {}, 0x50), ctaBlock({ forum(100, 0, 0), extended(6, { 8, 1 }) }, {}, 0) }));
    XCTAssert(sum.hasSound && sum.hasDataLine && sum.brightnessCurves == 12 && sum.cableRate == 600 * MHz && sum.forms == (kRGB8 | kRGB10 | k422 | k420x8 | k420x10));
}

- (void)testHowManyBlocksThereAre
{
    const auto count = [](const Bytes &bytes, size_t given) { return Monitor::blocksOf(fence.atEnd(Bytes(bytes.begin(), bytes.begin() + given)), static_cast<uint32_t>(given)); };
    const Bytes plain = usual4K();
    XCTAssertEqual(count(plain, 128), 2u);
    XCTAssertEqual(count(plain, 256), 2u);
    XCTAssertEqual(count(plain, 100), 0u);
    XCTAssertEqual(count(edid(firstBlock({})), 128), 1u);
    // HDMI 2.1: the first block says one, the second says three
    Bytes many = edid(firstBlock({}), { ctaBlock({ extended(0x78, { 3 }), codes({ 4 }), hdmi(0, 60) }) });
    XCTAssertEqual(count(many, 128), 2u);
    XCTAssertEqual(count(many, 255), 2u);
    XCTAssertEqual(count(many, 256), 4u);
    for (const uint8_t code : { 16, 31 }) {
        const Bytes more = ctaBlock({ codes({ code }) });
        many.insert(many.end(), more.begin(), more.end());
    }
    ExpectList(read(many), "1920x1080@60/16 1920x1080@50/31 1280x720@60/4");
    XCTAssertEqual(read(many).extensions, 3);
    Bytes most = edid(firstBlock({}), { ctaBlock({ extended(0x78, { 255 }) }) });
    XCTAssertEqual(count(most, 256), 256u);
    XCTAssertEqual(read(most).extensions, 255);
    many[128 + 6]++;                                        // Then the block is broken, and its number does not count
    XCTAssertEqual(count(many, 256), 2u);
    // It does not count if it is 0, if the first block says that there is no second one, or if the second one is not CTA's
    XCTAssertEqual(count(edid(firstBlock({}), { ctaBlock({ extended(0x78, { 0 }) }) }), 256), 2u);
    Bytes other = edid(firstBlock({}), { ctaBlock({ extended(0x78, { 3 }) }) });
    other[128] = 0x70;
    setChecksum(other.data() + 128);
    XCTAssertEqual(count(other, 256), 2u);
    other[128] = 2;
    setChecksum(other.data() + 128);
    XCTAssertEqual(count(other, 256), 4u);
    other[126] = 0;
    setChecksum(other.data());
    XCTAssertEqual(count(other, 256), 1u);
}

- (void)testOlderAndOddCTABlocks
{
    const auto with = [](Bytes block) {
        setChecksum(block.data());
        return read(edid(firstBlock({}), { block }));
    };
    const Bytes good = ctaBlock({ codes({ 16 }), hdmi(0, 60) }, { detailedTiming(k1440p), detailedTiming(*timingOfCode(19)) });
    ExpectList(with(good), "2560x1440@60 1920x1080@60/16 1280x720@50");
    // The first two versions had no data blocks, the first no flags either
    Bytes old = ctaBlock({}, { detailedTiming(*timingOfCode(19)) }, 0x50, 1);
    ExpectList(with(old), "1280x720@50");
    XCTAssertFalse(with(ctaBlock({ codes({ 16 }), hdmi(0, 60) }, {}, 0x50, 2)).isHDMI);
    ExpectList(with(ctaBlock({ codes({ 16 }), hdmi(0, 60) }, {}, 0x50, 4)), "1920x1080@60/16");
    const auto flagsOf = [](uint8_t revision) { return read(edid(firstBlock({}), { ctaBlock({}, {}, 0x50, revision), ctaBlock({ hdmi(0, 60) }, {}, 0) })); };
    XCTAssert(!flagsOf(1).hasSound && flagsOf(1).forms == (kRGB8 | k420x8));
    XCTAssert(flagsOf(2).hasSound && flagsOf(2).forms == (kRGB8 | k422 | k420x8));
    // Where the timings begin: 0 is nothing at all, 1 to 3 is nonsense, 127 leaves no room
    for (const uint8_t begin : { 0, 1, 2, 3 }) {
        Bytes odd = good;
        odd[2] = begin;
        ExpectList(with(odd), "1280x720@60 1920x1080@60 1024x768@60");
        XCTAssertFalse(with(odd).isHDMI);
    }
    // At byte 2 it would even be a right timing: 0x1d02 is 74.26 MHz
    Bytes inside(128, 0);
    const Bytes timingAt2 = detailedTiming(*timingOfCode(4));
    std::copy(timingAt2.begin(), timingAt2.end(), inside.begin() + 2);
    std::copy_n(Bytes({ 2, 3, 2, 0x1d }).begin(), 4, inside.begin());
    ExpectList(with(inside), "1280x720@60 1920x1080@60 1024x768@60");
    XCTAssertEqual(with(inside).modes[0].timing.clock, 74250000u);
    // A data block that goes beyond the start of the timings does not count, those before it do
    Bytes beyond = good;
    beyond[2] = static_cast<uint8_t>(4 + 2 + 7);
    ExpectList(with(beyond), "1920x1080@60/16");
    XCTAssertFalse(with(beyond).isHDMI);
    // Timings up to the last byte before the checksum: 109 + 18 = 127
    Bytes full = ctaBlock({ hdmi(0, 60), dataBlock(0, Bytes(31)), dataBlock(0, Bytes(31)), dataBlock(0, Bytes(31)), dataBlock(0, {}) }, { detailedTiming(k1440p) });
    XCTAssertEqual(full[2], 4 + 8 + 96 + 1);
    ExpectList(with(full), "2560x1440@60");
    // One byte later it would end in the checksum
    Bytes late = ctaBlock({ hdmi(0, 60), dataBlock(0, Bytes(31)), dataBlock(0, Bytes(31)), dataBlock(0, Bytes(31)), dataBlock(0, Bytes(1)) });
    const Bytes timing = detailedTiming(k1440p);
    std::copy(timing.begin(), timing.begin() + 17, late.begin() + 110);
    ExpectList(with(late), "1280x720@60 1920x1080@60 1024x768@60");
    // An extended block without a tag
    ExpectList(with(ctaBlock({ dataBlock(7, {}), codes({ 16 }), hdmi(0, 60) })), "1920x1080@60/16");
    // A descriptor between the timings, and one behind them
    const Bytes between = ctaBlock({ hdmi(0, 60) }, { descriptor(0xfc, "In between"), detailedTiming(k1440p), descriptor(0xff, "Behind") });
    ExpectList(with(between), "2560x1440@60");
    XCTAssert(strcmp(with(between).name, "In between") == 0 && strcmp(with(between).serialText, "Behind") == 0);
}

// MARK: Anything at all

/// Bytes at random, of each length; most of them with a right beginning and right checksums, so that they are read at all. ROUNDS=20000 in the environment makes a long series of it
- (void)testGarbageOfEveryLength
{
    const char *const wish = getenv("ROUNDS");
    const int rounds = wish != nullptr ? atoi(wish) : 200;
    std::mt19937 random(2712);
    unsigned withEDID = 0, largest = 0, long33 = 0;
    for (int round = 0; round < rounds; round++) {
        for (size_t length = 0; length <= 5 * 128 + 3; length++) {
            Bytes bytes(length);
            for (uint8_t &byte : bytes) {
                byte = static_cast<uint8_t>(random());
            }
            if (round % 8 != 0 && length >= 128) {
                const Bytes start = firstBlock({});
                std::copy(start.begin(), start.begin() + (round % 2 != 0 ? 8 : 24), bytes.begin());
                bytes[126] = static_cast<uint8_t>(round % 3 != 0 ? random() % 6 : random());
                for (size_t at = 128; at + 128 <= length; at += 128) {
                    if (random() % 4 == 0) {
                        // DisplayID, with timings of which many can be shown. Their pulse of 33 pixels tells them from all others
                        static const uint8_t versions[] = { 0x10, 0x12, 0x13, 0x20, 0x21, 0x30 }, tags[] = { 3, 3, 3, 0x22, 0x22, 0, 1, 0x81 };
                        bytes[at] = 0x70;
                        bytes[at + 1] = versions[random() % 6];
                        bytes[at + 2] = random() % 8 != 0 ? static_cast<uint8_t>(121 - random() % (random() % 2 != 0 ? 4 : 122)) : bytes[at + 2];
                        for (size_t i = at + 5; i + 3 <= at + 127 && random() % 16 != 0; i += 3 + bytes[i + 2]) {
                            bytes[i] = tags[random() % 8];
                            bytes[i + 2] = static_cast<uint8_t>(random() % 4 != 0 ? 20 * (1 + random() % 5) : random() % 8 != 0 ? random() % 60 : random());
                            for (size_t j = i + 3; j + 20 <= i + 3 + bytes[i + 2] && j + 20 <= at + 127; j += 20) {
                                if (random() % 4 != 0) {
                                    const auto upTo = [&](uint32_t most) { return static_cast<uint16_t>(1 + random() % most); };
                                    const Timing t = { { static_cast<uint16_t>(600 + random() % 3600), upTo(200), 33, upTo(200), random() % 2 != 0 },
                                                       { static_cast<uint16_t>(400 + random() % 2000), upTo(20), upTo(9), upTo(90), random() % 2 != 0 }, 0, 0 };
                                    const Bytes timing = longTiming(t, (random() % (random() % 2 != 0 ? 16500 : 60000)) * (bytes[i] == 3 ? 1 : 10), random() % 4 != 0 ? 0x84 : static_cast<uint8_t>(random()));
                                    std::copy(timing.begin(), timing.end(), bytes.begin() + j);
                                }
                                if (random() % 8 == 0) {
                                    bytes[j + random() % 20] = static_cast<uint8_t>(random() % 2 != 0 ? 0xff : random());
                                }
                            }
                        }
                        if (random() % 16 != 0) {
                            setSectionChecksum(&bytes[at]);
                        }
                    } else if (random() % 8 != 0) {
                        bytes[at] = 2;
                        bytes[at + 1] = random() % 8 != 0 ? 3 : bytes[at + 1];
                        bytes[at + 2] = random() % 4 != 0 ? static_cast<uint8_t>(4 + random() % 124) : bytes[at + 2];
                        // Data blocks of the kinds that are read, some with a vendor's number
                        for (size_t i = at + 4; i < at + 127 && random() % 4 != 0; i += 1 + (bytes[i] & 31)) {
                            static const uint8_t kinds[] = { 1, 2, 2, 3, 3, 3, 7, 7, 7, 7 }, tags[] = { 6, 14, 15, 15, 0x78, 0x79 };
                            bytes[i] = static_cast<uint8_t>(kinds[random() % 10] << 5 | (bytes[i] & (random() % 2 != 0 ? 7 : 31)));
                            const Bytes vendor = random() % 2 != 0 ? Bytes { 0x03, 0x0c, 0x00 } : Bytes { 0xd8, 0x5d, 0xc4 };
                            if (bytes[i] >> 5 == 3 && i + 4 < at + 128) {
                                std::copy(vendor.begin(), vendor.end(), bytes.begin() + i + 1);
                            } else if (bytes[i] >> 5 == 7) {
                                bytes[i + 1] = tags[random() % 6];
                            }
                        }
                    }
                    if (random() % 16 != 0) {
                        setChecksum(&bytes[at]);
                    }
                }
                setChecksum(bytes.data());
            }
            const Limits limits = { static_cast<uint32_t>(random() % (round % 2 != 0 ? 600 * MHz : 0xffffffff)), static_cast<uint32_t>(random() % (1200 * MHz)),
                                    static_cast<uint8_t>(random() % 4 != 0 ? kAllForms : random() & 127) };
            const auto canShow = [&](const Timing &t) { return round % 5 != 0 || ((t.h.active ^ t.v.active) % 3 != 0 && t.v.isPositive); };
            const Monitor m = read(bytes, limits, canShow);
            const char *const wrong = whatIsWrong(m, limits, canShow);
            XCTAssert(wrong == nullptr, @"round %d, %zu bytes: %s", round, length, wrong);
            withEDID += m.hasEDID;
            largest = m.modeCount > largest ? m.modeCount : largest;
            for (uint32_t i = 0; i < m.modeCount; i++) {
                long33 += m.modes[i].timing.h.sync == 33;
            }
            if (wrong != nullptr) {
                return;
            }
        }
    }
    XCTAssertGreaterThan(withEDID, rounds * 350u, @"most must get past the checksum, or this shows nothing");
    XCTAssertGreaterThan(largest, 20u);
    XCTAssertGreaterThan(long33, rounds * 8u, @"DisplayID's timings must get into the lists");
}

/// A good EDID with each byte replaced by each other value, the checksums made right again; and cut off at each length
- (void)testEachByteOfAGoodEDID
{
    const Bytes good = edid(firstBlock({ detailedTiming(k4K60), descriptor(0xf7, Bytes(13, 0xff)), descriptor(0xfa, Bytes { 0xa9, 0xc0 }), descriptor(0xfc, "Large One") }),
                            { ctaBlock({ codes({ 97, 0x90 }), extended(0x0e, { 101 }), extended(0x0f, { 1 }), hdmi(0x38, 60, { 0xe0, 1, 1, 1, 1, 0, 0x40, 1, 4 }), forum(120, 0x80, 3), extended(6, { 4, 1 }) },
                                       { detailedTiming(k1440p) }), ctaBlock({ codes({ 4 }) }),
                              displayID({ longBlock(0, { Bytes(12, 7) }, 0), longBlock(3, { longTiming(k1080p60), longTiming(*timingOfStandard(0x2e)) }), longBlock(0x22, { longTiming(k1440p, 497749) }) }) });
    for (size_t at = 0; at < good.size(); at++) {
        for (int value = 0; value < 256; value++) {
            Bytes bytes = good;
            bytes[at] = static_cast<uint8_t>(value);
            if (at >= 3 * 128 && at < 3 * 128 + 5 + good[3 * 128 + 2]) {
                setSectionChecksum(&bytes[3 * 128]);
            }
            setChecksum(&bytes[at / 128 * 128]);
            const Monitor m = read(bytes);
            const char *const wrong = whatIsWrong(m, kHDMI20, kEverything);
            XCTAssert(wrong == nullptr && m.modeCount != 0, @"byte %zu is %d: %s", at, value, wrong);
        }
    }
    for (size_t length = 0; length <= good.size(); length++) {
        const Monitor m = read(Bytes(good.begin(), good.begin() + length));
        XCTAssert(whatIsWrong(m, kHDMI20, kEverything) == nullptr && m.hasEDID == (length >= 128) && m.isHDMI == (length >= 256), @"%zu bytes", length);
    }
}

@end
