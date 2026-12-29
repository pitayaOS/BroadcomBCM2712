//
//  AtomsTests.mm
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Atoms.hpp in a process: a format description and a sample buffer as VideoToolbox lays them out are read rightly, and 200,000 of them with bytes changed at random are either refused or give
//  a place that lies inside. A read outside ends the tests (Exact.hpp).
//

#import <CoreMedia/CoreMedia.h>
#import <XCTest/XCTest.h>
#include <dlfcn.h>
#include <vector>
#include "../../BroadcomBCM2712HEVC/Atoms.hpp"
#include "Exact.hpp"

__asm__(".linker_option \"-framework\", \"CoreMedia\"");       // links it without a setting of the project

using namespace BroadcomBCM2712HEVC;

namespace {

using Bytes = std::vector<uint8_t>;

/// An atom: its length and its type, the higher byte first, then its contents
Bytes atom(const char *type, const Bytes &contents)
{
    Bytes b;
    for (int k = 3; k >= 0; k--) b.push_back(uint8_t((contents.size() + 8) >> (8 * k)));
    b.insert(b.end(), type, type + 4);
    b.insert(b.end(), contents.begin(), contents.end());
    return b;
}
void add(Bytes &to, const Bytes &more) { to.insert(to.end(), more.begin(), more.end()); }
Bytes joined(const Bytes &one, const Bytes &other) { Bytes b = one; add(b, other); return b; }

/// CMTime as the processor has it: 24 bytes
Bytes time(int64_t value, int32_t scale, uint32_t flags)
{
    Bytes b;
    for (int k = 0; k < 8; k++) b.push_back(uint8_t(uint64_t(value) >> (8 * k)));
    for (int k = 0; k < 4; k++) b.push_back(uint8_t(uint32_t(scale) >> (8 * k)));
    for (int k = 0; k < 4; k++) b.push_back(uint8_t(flags >> (8 * k)));
    add(b, Bytes(8, 0));
    return b;
}

/// A property list with one thing in it, 42 bytes for true
Bytes list(uint8_t kind, const Bytes &more = {})
{
    Bytes b = { 'b', 'p', 'l', 'i', 's', 't', '0', '0', kind };
    add(b, more);
    const uint8_t offsets = uint8_t(b.size());
    b.push_back(8);
    add(b, Bytes(6, 0));
    add(b, { 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, offsets });
    return b;
}
/// An attachment: the key's number, and the value
Bytes attachment(uint8_t key, const char *type, const Bytes &contents) { return atom("keyv", joined(atom("idxk", { key, 0 }), atom(type, contents))); }

Bytes someRecord()
{
    Bytes b(300);
    for (size_t i = 0; i < b.size(); i++) b[i] = uint8_t(i * 7 + 1);
    return b;
}
Bytes someData()
{
    Bytes b(5000);
    for (size_t i = 0; i < b.size(); i++) b[i] = uint8_t(i * 13 + 5);
    return b;
}

/// 3840 x 2160, with a record
Bytes description()
{
    Bytes b(Atoms::kDescription, 0);
    memcpy(b.data() + 4, "hvc1", 4);
    b[0x20] = 0x0f;
    b[0x21] = 0x00;
    b[0x22] = 0x08;
    b[0x23] = 0x70;
    add(b, atom("colr", Bytes(18, 3)));
    add(b, atom("hvcC", someRecord()));
    add(b, atom("pasp", Bytes(8, 1)));
    for (size_t k = 0; k < 4; k++) b[k] = uint8_t(b.size() >> (8 * (3 - k)));
    return b;
}
Bytes sample()
{
    Bytes b = atom("opts", Bytes(24, 0));
    add(b, atom("stia", Bytes(72, 0)));
    add(b, atom("sdat", someData()));
    add(b, atom("nsmp", Bytes(4, 1)));
    add(b, atom("ssiz", Bytes(4, 2)));
    return atom("sbuf", b);
}
/// One with times and with attachments in the atom `where`
Bytes sample(const char *where, const Bytes &attachments, const Bytes &decode)
{
    Bytes times = time(1024, 10240, 1), b = atom("opts", Bytes(24, 0));
    add(times, time(43008, 10240, 1));
    add(times, decode);
    add(b, atom("stia", times));
    add(b, atom("sdat", someData()));
    if (where) add(b, atom(where, atom("dict", attachments)));
    return atom("sbuf", b);
}

// The attachments of the first sample after a jump, as macOS's player wrote them: key 10, ResetDecoderBeforeDecoding, is true, and key 13, ResumeOutput, is 1. Key 11 is another one
const Bytes yes = attachment(10, "bulv", list(9)), no = attachment(10, "bulv", list(8)), resume = attachment(13, "nmbv", list(0x10, { 1 })), drain = attachment(11, "bulv", list(9));
const Bytes when = time(36864, 10240, 1);

/// CoreMedia's own writer for a sample buffer. It is not public: null where this macOS has none by that name
using Writer = OSStatus (*)(CFAllocatorRef, CFAllocatorRef, CMSampleBufferRef, size_t, CMBlockBufferRef *, void *, void *);
Writer writer() { return reinterpret_cast<Writer>(dlsym(RTLD_DEFAULT, "FigRemote_CreateSerializedAtomDataBlockBufferForSampleBuffer")); }
Bytes contents(CMBlockBufferRef buffer)
{
    Bytes b(buffer ? CMBlockBufferGetDataLength(buffer) : 0);
    if (!b.empty()) CMBlockBufferCopyDataBytes(buffer, 0, b.size(), b.data());
    return b;
}

} // namespace

@interface AtomsTests : XCTestCase
@end

@implementation AtomsTests

- (void)testAGoodDescription
{
    const Bytes value = description(), record = someRecord();
    Atoms::Description d;
    XCTAssertTrue(Atoms::description(value.data(), value.size(), d));
    XCTAssertEqual(d.codec, 0x68766331u);
    XCTAssertEqual(d.width, 3840u);
    XCTAssertEqual(d.height, 2160u);
    XCTAssertEqual(d.recordBytes, record.size());
    XCTAssert(d.recordBytes == record.size() && !memcmp(value.data() + d.record, record.data(), record.size()));
}

- (void)testAGoodSample
{
    const Bytes value = sample(), data = someData();
    size_t at = 0, bytes = 0;
    XCTAssertTrue(Atoms::sample(value.data(), value.size(), at, bytes));
    XCTAssertEqual(bytes, data.size());
    XCTAssert(bytes == data.size() && !memcmp(value.data() + at, data.data(), bytes));
}

- (void)testJumps
{
    const Bytes both = joined(yes, resume);
    XCTAssertEqual(yes.size(), 68u, @"the test's own attachments are not as long as macOS's");
    XCTAssertEqual(atom("dict", both).size(), 0x91u, @"the test's own attachments are not as long as macOS's");
    const struct { const char *what; Bytes value; bool reset; int64_t decode; } jumps[] = {
        { "none", sample(nullptr, {}, when), false, 36864 },
        { "both", sample("satt", both, when), true, 36864 },
        { "the other way round", sample("satt", joined(resume, yes), when), true, 36864 },
        { "not to be handed on", sample("sat2", yes, when), true, 36864 },
        { "false", sample("satt", no, when), false, 36864 },
        { "another key", sample("satt", joined(drain, resume), when), false, 36864 },
        { "of the sample alone", sample("sary", both, when), false, 36864 },
        { "no time", sample("satt", both, time(0, 0, 0)), true, -1 },
        { "endless", sample("satt", both, time(1, 1, 5)), true, -1 },
        { "below nought", sample(nullptr, {}, time(-2048, 10240, 1)), false, -2048 },
    };
    for (const auto &jump : jumps) {
        const Atoms::Entry entry = Atoms::entry(jump.value.data(), jump.value.size());
        XCTAssertEqual(entry.reset, jump.reset, @"%s", jump.what);
        XCTAssertEqual(entry.decode.scale ? entry.decode.value : -1, jump.decode, @"%s", jump.what);
    }
}

- (void)testTheOrderOfTimes
{
    const struct { Atoms::Time now, last; bool before; } orders[] = {
        { { 1, 10 }, { 2, 10 }, true }, { { 2, 10 }, { 2, 10 }, false }, { { 3, 10 }, { 2, 10 }, false }, { { 1, 3 }, { 2, 5 }, true }, { { 2, 5 }, { 1, 3 }, false }, { { 1, 2 }, { 2, 4 }, false },
        { { -1, 10 }, { 0, 1 }, true }, { { 1, 0 }, { 2, 10 }, false }, { { 1, 10 }, { 2, 0 }, false }, { { INT64_MIN, 1 }, { INT64_MAX, INT32_MAX }, true },
        { { INT64_MAX, 1 }, { INT64_MIN, INT32_MAX }, false },
    };
    for (const auto &order : orders) {
        XCTAssertEqual(Atoms::before(order.now, order.last), order.before, @"%lld/%d and %lld/%d", order.now.value, order.now.scale, order.last.value, order.last.scale);
    }
}

/// CoreMedia writes a format description for anybody
- (void)testADescriptionThatCoreMediaWrote
{
    const Bytes record = someRecord();
    NSDictionary *const extensions = @{ (__bridge NSString *)kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms : @{ @"hvcC" : [NSData dataWithBytes:record.data() length:record.size()] } };
    CMVideoFormatDescriptionRef format = nullptr;
    CMBlockBufferRef written = nullptr;
    XCTAssertEqual(CMVideoFormatDescriptionCreate(nullptr, kCMVideoCodecType_HEVC, 3840, 2076, (__bridge CFDictionaryRef)extensions, &format), noErr);
    XCTAssertEqual(CMVideoFormatDescriptionCopyAsBigEndianImageDescriptionBlockBuffer(nullptr, format, 0, nullptr, &written), noErr);
    const Bytes value = contents(written);
    Atoms::Description d;
    XCTAssertTrue(Atoms::description(value.data(), value.size(), d));
    XCTAssertEqual(d.codec, 0x68766331u);
    XCTAssertEqual(d.width, 3840u);
    XCTAssertEqual(d.height, 2076u);
    XCTAssert(d.recordBytes == record.size() && !memcmp(value.data() + d.record, record.data(), record.size()));
    if (written) CFRelease(written);
    if (format) CFRelease(format);
}

/// The key's number, its byte order and the place of the times are not this test's own: CoreMedia on this Mac puts them down for the public key and for times that we give it. (Its lengths have
/// the lower byte first here, unlike in a message.)
- (void)testKeysAndTimesAsCoreMediaWritesThem
{
    const Writer write = writer();
    if (!write) XCTSkip(@"CoreMedia of this macOS has no such writer");
    CMSampleBufferRef marked = nullptr, timed = nullptr;
    CMBlockBufferRef written = nullptr;
    XCTAssertEqual(CMSampleBufferCreate(nullptr, nullptr, true, nullptr, nullptr, nullptr, 0, 0, nullptr, 0, nullptr, &marked), noErr);
    CMSetAttachment(marked, kCMSampleBufferAttachmentKey_ResetDecoderBeforeDecoding, kCFBooleanTrue, kCMAttachmentMode_ShouldPropagate);
    XCTAssertEqual(write(nullptr, nullptr, marked, 0, &written, nullptr, nullptr), noErr);
    const Bytes key = contents(written);
    XCTAssertEqual(key.size(), 43u);
    XCTAssert(key.size() == 43 && !memcmp(key.data() + 28, "kxdi", 4) && !memcmp(key.data() + 32, yes.data() + 16, 2), @"CoreMedia writes the key otherwise than this test");
    if (written) CFRelease(written);
    CFRelease(marked);

    const CMSampleTimingInfo timing = { CMTimeMake(1024, 10240), CMTimeMake(43008, 10240), CMTimeMake(36864, 10240) };
    written = nullptr;
    XCTAssertEqual(CMSampleBufferCreate(nullptr, nullptr, true, nullptr, nullptr, nullptr, 1, 1, &timing, 0, nullptr, &timed), noErr);
    XCTAssertEqual(write(nullptr, nullptr, timed, 0, &written, nullptr, nullptr), noErr);
    const Bytes all = contents(written), mine = joined(joined(time(1024, 10240, 1), time(43008, 10240, 1)), when);
    size_t place = 0;
    while (place + 76 <= all.size() && memcmp(all.data() + place, "aits", 4)) place++;
    XCTAssert(place + 76 <= all.size() && !memcmp(all.data() + place + 4, mine.data(), mine.size()), @"CoreMedia writes the times otherwise than this test");
    if (written) CFRelease(written);
    CFRelease(timed);
}

- (void)testBytesChangedAtRandom
{
    uint64_t state = 3;
    auto below = [&](size_t n) { state = state * 6364136223846793005ull + 1442695040888963407ull; return n ? size_t(state >> 33) % n : 0; };
    const Bytes good[] = { description(), sample(), sample("satt", joined(yes, resume), when) };
    Exact exact(8192);
    long taken[2] = {}, refused[2] = {}, resets = 0, outside = 0;
    for (int round = 0; round < 200000; round++) {
        const bool isSample = round & 1, jumped = isSample && round & 2;
        Bytes value = good[isSample ? jumped ? 2 : 1 : 0];
        for (size_t n = 1 + below(4); n; n--) {
            size_t i = below(3) ? below(std::min<size_t>(value.size(), 140)) : below(value.size());
            if (jumped && below(2)) i = value.size() - 1 - below(160);                          // its attachments
            value[i] = below(2) ? uint8_t(below(256)) : uint8_t(value[i] ^ (1u << below(8)));
        }
        if (!below(4)) value.resize(below(value.size() + 1));
        const uint8_t *const bytes = exact.copy(value);
        size_t at = 0, length = 0;
        bool took;
        if (isSample) {
            resets += Atoms::entry(bytes, value.size()).reset;
            took = Atoms::sample(bytes, value.size(), at, length);
        } else {
            Atoms::Description d;
            took = Atoms::description(bytes, value.size(), d);
            at = d.record;
            length = d.recordBytes;
        }
        (took ? taken : refused)[isSample]++;
        outside += took && (at > value.size() || length > value.size() - at);
    }
    XCTAssertEqual(outside, 0, @"a place lies outside");
    // Else all of this could be right because nothing happened
    for (long count : { taken[0], taken[1], refused[0], refused[1], resets }) XCTAssertGreaterThan(count, 10000);
}

@end
