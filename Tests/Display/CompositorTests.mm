//
//  CompositorTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Compositor.hpp on the Mac. PixelAccess.hpp tells of each access to a page, and to a picture that is read by it, right before it happens: a write that is not aligned, or outside of what may be written, fails
//  the test, and so does a read that is not aligned in a picture that lies in device memory.
//

#import <XCTest/XCTest.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <memory>
#include <random>
#include <thread>
#include <vector>

static void accessed(bool isWrite, uintptr_t address, uint32_t bytes);
#define SCREEN_WATCH_ACCESS(isWrite, address, bytes) accessed(isWrite, address, bytes)
#include "../../BroadcomBCM2712Display/ColorMatrix.hpp"
#include "../../BroadcomBCM2712Display/Compositor.hpp"

namespace {

using namespace Compositor;
using screen::kBlack;
using screen::kFormatBGRA;
using screen::kFormatRGhA;

/// The pointer over the picture by the plain formula, colour by colour, to compare PointerBlend.h with: the nearest whole number, at most 255. 255 is odd, so nothing lies in the middle
uint32_t laidOver(uint32_t pointer, uint32_t picture)
{
    uint32_t sum = 0;
    for (int place = 0; place < 24; place += 8) {
        const double colour = (pointer >> place & 255) + (picture >> place & 255) * (255. - (pointer >> 24)) / 255;
        sum |= static_cast<uint32_t>(std::lround(std::fmin(colour, 255))) << place;
    }
    return sum;
}

/// What is allowed, and what was seen
struct Guard {
    uintptr_t from = 0, to = 0;             ///< Writes go there and nowhere else
    uintptr_t strictFrom = 0, strictTo = 0; ///< A picture in device memory
    unsigned faults = 0;
    uint64_t written = 0, read = 0;         ///< Pixels, and bytes of that picture
    void (^before)(bool isWrite, uintptr_t address) = nil;

    void lies(const Image &picture)
    {
        strictFrom = reinterpret_cast<uintptr_t>(picture.bytes);
        strictTo = strictFrom + static_cast<size_t>(picture.rowBytes) * picture.height;
    }
} guard;

constexpr uint32_t kUntouched = 0x5a5a5a5a;

/// A screen of one page or more, each with a margin after its rows and memory around it that must stay as it is, and what is held beside them
struct Display {
    static constexpr size_t kAround = 64;
    std::vector<std::vector<uint32_t>> memory;
    std::vector<uint32_t> content;
    std::vector<uint64_t> lacks;
    std::vector<Screen> pages;
    Held held;

    /// `shift` moves the rows away from a multiple of 16 bytes, by that many pixels
    Display(uint32_t width, uint32_t height, uint32_t margin = 0, uint32_t shift = 0, unsigned count = 1)
    {
        for (unsigned i = 0; i < count; i++) {
            memory.emplace_back(static_cast<size_t>(width + margin) * height + 2 * kAround + 8, kUntouched);
            size_t start = kAround;
            while (reinterpret_cast<uintptr_t>(&memory[i][start]) % 16 != 0) {
                start++;
            }
            Screen page;
            page.pixels = &memory[i][start + shift];
            page.width = width;
            page.height = height;
            page.rowBytes = 4 * (width + margin);
            pages.push_back(page);
        }
        use();
    }
    const Screen &screen(unsigned page = 0) const { return pages[page]; }
    /// From now on with the content in ordinary memory, too. Nothing is known of the pages
    void hold()
    {
        content.assign(static_cast<size_t>(pages[0].width) * pages[0].height, 0xdeadbeef);
        held = { content.data(), pages[0].width, pages[0].height };
        lacks.assign(pages.size() * pages[0].height, 0);
        for (size_t i = 0; i < pages.size(); i++) {
            pages[i].lacks = &lacks[i * pages[0].height];
            pages[i].lacksAll({ 0, pages[0].height });
        }
        use();
    }
    /// The guard watches this page
    void use(unsigned page = 0) const
    {
        guard = { };
        guard.from = reinterpret_cast<uintptr_t>(pages[page].pixels);
        guard.to = guard.from + static_cast<size_t>(pages[page].rowBytes) * pages[page].height;
    }
    /// As the driver does it, in one page: the picture, if there is something new to read. Each other page is told
    Drawn draw(const Image *picture, bool isNew = true, bool isWhole = true, Strip strip = { }, unsigned page = 0) const
    {
        const Screen *const all[3] = { &pages[page], &pages[(page + 1) % pages.size()], &pages[(page + 2) % pages.size()] };
        return Compositor::draw(held, picture, { isNew, isWhole, strip }, all);
    }
    uint32_t at(int x, int y, unsigned page = 0) const { return pages[page].pixels[static_cast<size_t>(y) * (pages[page].rowBytes / 4) + static_cast<size_t>(x)]; }
    bool marginsUntouched() const
    {
        for (size_t i = 0; i < pages.size(); i++) {
            const uint32_t words = pages[i].rowBytes / 4, *first = pages[i].pixels, *last = first + static_cast<size_t>(words) * pages[i].height;
            for (const uint32_t *p = memory[i].data(); p < memory[i].data() + memory[i].size(); p++) {
                if ((p < first || p >= last || static_cast<size_t>(p - first) % words >= pages[i].width) && *p != kUntouched) {
                    return false;
                }
            }
        }
        return true;
    }
};

/// A surface whose every pixel is another.
struct Surface {
    std::vector<uint8_t> memory;
    Image picture;

    Surface(uint32_t width, uint32_t height, uint32_t format = kFormatBGRA, uint32_t margin = 0)
    {
        const uint32_t size = format == kFormatRGhA ? 8 : 4;
        memory.resize(static_cast<size_t>(width * size + margin) * height + 1);
        picture = { memory.data(), width, height, width * size + margin, format };
        for (uint32_t y = 0; y < height; y++) {
            for (uint32_t x = 0; x < width; x++) {
                if (format == kFormatBGRA) {
                    set(x, y, 0xff000000 | y << 12 | x);
                }
            }
        }
    }
    void set(uint32_t x, uint32_t y, uint32_t pixel) { memcpy(&memory[y * picture.rowBytes + 4 * x], &pixel, 4); }
    void setHalf(uint32_t x, uint32_t y, uint16_t r, uint16_t g, uint16_t b)
    {
        const uint16_t pixel[4] = { r, g, b, 0x3c00 };
        memcpy(&memory[y * picture.rowBytes + 8 * x], pixel, 8);
    }
    uint32_t at(int x, int y) const
    {
        uint32_t pixel;
        memcpy(&pixel, &memory[static_cast<size_t>(y) * picture.rowBytes + 4 * static_cast<size_t>(x)], 4);
        return pixel;
    }
};

/// The cached view of a surface: a copy of its memory in pages that lie anywhere, each with nothing readable around it when the address sanitizer watches
struct Pages {
    std::vector<std::unique_ptr<uint8_t[]>> memory;
    std::vector<uint64_t> table;

    Pages(Surface &surface, uint32_t pageSize, uint32_t start)
    {
        const size_t size = static_cast<size_t>(surface.picture.rowBytes) * surface.picture.height, count = (start + size + pageSize - 1) / pageSize;
        for (size_t i = 0; i < count; i++) {
            const size_t bytes = i == count - 1 ? start + size - i * pageSize : pageSize;       // behind the picture there is nothing
            memory.emplace_back(new uint8_t[bytes]);
            table.push_back(reinterpret_cast<uintptr_t>(memory.back().get()));
        }
        surface.picture.pages = table.data();
        surface.picture.pageSize = pageSize;
        surface.picture.start = start;
        renew(surface);
    }
    void renew(const Surface &surface)
    {
        const Image &p = surface.picture;
        for (size_t i = 0; i < static_cast<size_t>(p.rowBytes) * p.height; i++) {
            memory[(p.start + i) / p.pageSize][(p.start + i) % p.pageSize] = surface.memory[i];
        }
    }
};

float value(uint16_t half)
{
    const int exponent = half >> 10 & 31, mantissa = half & 1023;
    const float magnitude = exponent == 0 ? std::ldexp(static_cast<float>(mantissa), -24) : std::ldexp(static_cast<float>(1024 + mantissa), exponent - 25);
    return half >> 15 ? -magnitude : magnitude;
}

/// A half float on the screen: the nearest whole number to 255 times it
uint32_t shown(uint16_t half) { return static_cast<uint32_t>(std::floor(std::fmin(std::fmax((half >> 10 & 31) == 31 ? (half >> 15 ? -1.f : 1.f) : value(half), 0.f), 1.f) * 255 + 0.5f)); }

}  // namespace

static void accessed(bool isWrite, uintptr_t address, uint32_t bytes)
{
    if (isWrite) {
        guard.faults += address % bytes != 0 || address < guard.from || address + bytes > guard.to;
        guard.written += bytes / 4;
    } else if (address + bytes > guard.strictFrom && address < guard.strictTo) {
        guard.faults += address % bytes != 0 || address < guard.strictFrom || address + bytes > guard.strictTo;
        guard.read += bytes;
    }
    if (guard.before != nil) {
        guard.before(isWrite, address);
    }
}

@interface CompositorTests : XCTestCase
@end

@implementation CompositorTests

- (void)setUp
{
    self.continueAfterFailure = NO;
    guard = { };
}

#pragma mark - Cells and strips

- (void)testCells
{
    for (uint32_t width : { 1u, 16u, 61u, 1024u, 1025u, 1280u, 1920u, 2560u, 3840u, 4096u }) {
        const Cells cells = Cells::of(width);
        XCTAssertEqual(cells.wide % 16, 0u);
        XCTAssertLessThanOrEqual((width + cells.wide - 1) / cells.wide, 64u);
        for (uint32_t x = 0; x < width; x += width < 100 ? 1 : 37) {
            XCTAssertEqual(cells.having(x, x), 0u);
            for (uint32_t end = x + 1; end <= width; end += width < 100 ? 1 : 41) {
                uint64_t want = 0;
                for (uint32_t cell = x / cells.wide; cell * cells.wide < end; cell++) {
                    want |= 1ull << cell;
                }
                XCTAssertEqual(cells.having(x, end), want, @"%u to %u of %u", x, end, width);
            }
        }
    }
    XCTAssertEqual(Cells::of(1920).wide, 32u);
    XCTAssertEqual(Cells::of(3840).wide, 64u);
}

/// All of them, one after the other, have each row once, wherever one begins
- (void)testStrips
{
    for (uint32_t height : { 1u, 20u, 63u, 64u, 65u, 100u, 1080u, 2160u }) {
        for (uint32_t first : { 0u, 5u, screen::kMendingTurns, 7 * screen::kMendingTurns + 11 }) {
            std::vector<int> seen(height);
            for (uint32_t i = 0; i < screen::kMendingTurns; i++) {
                const Strip strip = Strip::of(first + i, height);
                XCTAssertLessThanOrEqual(strip.last, height);
                for (uint32_t y = 0; y < height; y++) {
                    seen[y] += strip.has(y);
                }
            }
            XCTAssertTrue(std::all_of(seen.begin(), seen.end(), [](int n) { return n == 1; }));
        }
    }
}

- (void)testPositionsFarAwayDoNotWrapAround
{
    Display d(64, 48);
    d.hold();
    d.draw(nullptr);
    d.use();
    Surface cursor(32, 32);
    for (int far : { INT32_MAX, INT32_MAX - 31, INT32_MIN, INT32_MIN + 1, 64, -32 }) {
        addPointer(d.screen(), d.held, &cursor.picture, far, 0, nullptr);
        addPointer(d.screen(), d.held, &cursor.picture, 0, far, nullptr);
    }
    XCTAssertEqual(guard.written, 0u);
    XCTAssertTrue(std::all_of(d.lacks.begin(), d.lacks.end(), [](uint64_t cells) { return cells == 0; }));
}

#pragma mark - Copies

- (void)testAWholePictureArrives
{
    for (bool holds : { false, true }) {
        Display d(1920, 1080);
        Surface s(1920, 1080, kFormatBGRA, 256);
        if (holds) {
            d.hold();
            const Drawn drawn = d.draw(&s.picture);
            XCTAssertEqual(drawn.news, 1920u * 1080u);
            XCTAssertEqual(drawn.firstRow, 1u);
        } else {
            d.screen().paint(&s.picture);
        }
        XCTAssertEqual(guard.faults, 0u);
        XCTAssertEqual(guard.written, 1920u * 1080u);
        for (int y = 0; y < 1080; y += 7) {
            for (int x = 0; x < 1920; x++) {
                XCTAssertEqual(d.at(x, y), s.at(x, y));
            }
        }
    }
}

/// Any cells of a row, also bits behind the row's end, on rows at each offset from 16 bytes: these are written, nothing else, and nothing is lacking then
- (void)testExactlyTheCellsThatAreLackingAreWritten
{
    std::mt19937_64 random(3);
    for (uint32_t width : { 80u, 71u, 1024u, 1100u, 1920u }) {
        const uint32_t wide = Cells::of(width).wide;
        for (uint32_t shift = 0; shift < 4; shift++) {
            Display d(width, 3, 16, shift);
            d.hold();
            for (size_t i = 0; i < d.content.size(); i++) {
                d.content[i] = static_cast<uint32_t>(i);
            }
            for (int round = 0; round < 200; round++) {
                std::fill(d.memory[0].begin(), d.memory[0].end(), kUntouched);
                const uint64_t cells = round == 0 ? ~0ull : round == 1 ? 1ull << 63 : round < 66 ? 1ull << (round - 2) : random() & random();
                d.lacks = { 0, cells, 0 };
                d.pages[0].lacks = d.lacks.data();
                d.use();
                const uint32_t written = d.screen().bringUp(1, d.held);
                XCTAssertEqual(guard.faults, 0u);
                XCTAssertEqual(written, guard.written);
                XCTAssertEqual(d.lacks[1], 0u);
                for (int y = 0; y < 3; y++) {
                    for (uint32_t x = 0; x < width; x++) {
                        XCTAssertEqual(d.at(static_cast<int>(x), y), y == 1 && (cells >> x / wide & 1) != 0 ? width + x : kUntouched, @"%u of %u", x, width);
                    }
                }
                XCTAssertTrue(d.marginsUntouched());
            }
        }
    }
}

- (void)testAPictureOfAnotherSizeIsCutOffOrFilledUpWithBlack
{
    for (uint32_t width : { 1u, 5u, 47u, 64u, 65u, 100u }) {
        for (uint32_t height : { 1u, 30u, 48u, 70u }) {
            for (bool holds : { false, true }) {
                Display d(64, 48, 12);
                Surface s(width, height);
                if (holds) {
                    d.hold();
                    d.draw(&s.picture);
                } else {
                    d.screen().paint(&s.picture);
                }
                XCTAssertEqual(guard.faults, 0u);
                XCTAssert(d.marginsUntouched());
                for (int y = 0; y < 48; y++) {
                    for (int x = 0; x < 64; x++) {
                        XCTAssertEqual(d.at(x, y), x < static_cast<int>(width) && y < static_cast<int>(height) ? s.at(x, y) : kBlack);
                    }
                }
            }
        }
    }
}

- (void)testWithoutAPictureItIsBlack
{
    Surface compressed(64, 48, '&BGA');
    Image unmapped = { nullptr, 64, 48, 256, kFormatBGRA };
    for (const Image *picture : { static_cast<const Image *>(nullptr), static_cast<const Image *>(&unmapped), static_cast<const Image *>(&compressed.picture) }) {
        for (bool holds : { false, true }) {
            Display d(64, 48);
            if (holds) {
                d.hold();
                d.draw(picture);
            } else {
                d.screen().paint(picture);
            }
            XCTAssertEqual(guard.faults, 0u);
            for (int y = 0; y < 48; y++) {
                for (int x = 0; x < 64; x++) {
                    XCTAssertEqual(d.at(x, y), kBlack);
                }
            }
        }
    }
}

/// Unlike the others, also beside the picture, for the dark, but not behind its last pixel: the memory may end there. Whatever the page is thought to have, as the pointer that somebody forgot. The page lacks nothing then,
/// as the driver holds black, too
- (void)testBlackLeavesNothingAnywhere
{
    for (uint32_t margin : { 0u, 1u, 12u }) {
        for (bool holds : { false, true }) {
            Display d(65, 48, margin, margin % 4);
            Surface s(65, 48);
            if (holds) {
                d.hold();
                d.draw(&s.picture);
                d.lacks[3] = 1;
            } else {
                d.screen().paint(&s.picture);
            }
            d.screen().black();
            XCTAssertEqual(guard.faults, 0u);
            const uint32_t *const first = d.screen().pixels, *const last = first + static_cast<size_t>(65 + margin) * 48 - margin;
            for (const uint32_t *p = d.memory[0].data(); p < d.memory[0].data() + d.memory[0].size(); p++) {
                XCTAssertEqual(*p, p >= first && p < last ? kBlack : kUntouched);
            }
            if (holds) {
                XCTAssertTrue(std::all_of(d.lacks.begin(), d.lacks.end(), [](uint64_t cells) { return cells == 0; }));
                d.held.blacken();
                XCTAssertTrue(std::all_of(d.content.begin(), d.content.end(), [](uint32_t pixel) { return pixel == kBlack; }));
                XCTAssertEqual(d.draw(nullptr).news, 0u);           // black over black is nothing new
                d.use();
                d.draw(&s.picture);
                for (int y = 0; y < 48; y++) {
                    for (int x = 0; x < 65; x++) {
                        XCTAssertEqual(d.at(x, y), s.at(x, y));
                    }
                }
            }
        }
    }
}

#pragma mark - Half floats

- (void)testHalfFloatPicture
{
    Surface s(21, 5, kFormatRGhA, 24);
    for (uint32_t y = 0; y < 5; y++) {
        for (uint32_t x = 0; x < 21; x++) {
            s.setHalf(x, y, 0x3c00, static_cast<uint16_t>(0x3400 + 16 * x), static_cast<uint16_t>(0x3000 + 16 * y));
        }
    }
    for (int way = 0; way < 4; way++) {
        const bool holds = way % 2 != 0;
        s.picture.isStrict = way / 2 != 0;
        Display d(32, 8, 4);
        if (s.picture.isStrict) {
            guard.lies(s.picture);
        }
        if (holds) {
            d.hold();
            guard.lies(s.picture);
            d.hold();
            d.draw(&s.picture);
        } else {
            d.screen().paint(&s.picture);
        }
        XCTAssertEqual(guard.faults, 0u);
        for (int y = 0; y < 8; y++) {
            for (int x = 0; x < 32; x++) {
                const uint32_t want = x < 21 && y < 5 ? 0xffff0000 | shown(static_cast<uint16_t>(0x3400 + 16 * x)) << 8 | shown(static_cast<uint16_t>(0x3000 + 16 * y)) : kBlack;
                XCTAssertEqual(d.at(x, y), want, @"%d, %d", x, y);
            }
        }
    }
}

#pragma mark - Pictures in device memory, and pages of another

/// Wherever such a picture begins, and whatever its rows are long: each access is aligned, none is beside the picture, each byte that is shown is read once, and somebody who draws there right after a pixel was read makes no difference
/// between what is shown and what is held
- (void)testAPictureInDeviceMemory
{
    std::mt19937 random(4);
    for (uint32_t format : { kFormatBGRA, kFormatRGhA }) {
        const uint32_t size = format == kFormatBGRA ? 4 : 8, step = format == kFormatBGRA ? 4 : 2;
        for (uint32_t width : { 1u, 15u, 16u, 47u, 61u, 70u }) {
            for (uint32_t shift = 0; shift < 16; shift += step) {
                std::vector<uint8_t> memory(16 + shift + (70 * size + 24) * 20);
                for (uint8_t &byte : memory) {
                    byte = static_cast<uint8_t>(random());
                }
                uint8_t *const begin = reinterpret_cast<uint8_t *>((reinterpret_cast<uintptr_t>(memory.data()) + 15) / 16 * 16) + shift;
                Image picture = { begin, width, 19, width * size + (shift + 6) / step * step, format };
                picture.isStrict = true;
                const std::vector<uint8_t> was = memory;
                const auto want = [&](uint32_t x, uint32_t y) {
                    const uint8_t *const at = was.data() + (begin - memory.data()) + y * picture.rowBytes + x * size;
                    uint32_t pixel;
                    uint16_t half[3];
                    memcpy(&pixel, at, 4);
                    memcpy(half, at, 6);
                    return x >= width || y >= 19 ? kBlack : format == kFormatBGRA ? pixel : 0xff000000 | shown(half[0]) << 16 | shown(half[1]) << 8 | shown(half[2]);
                };
                for (bool holds : { false, true }) {
                    Display d(61, 20, 7, shift / 4);
                    if (holds) {
                        d.hold();
                    }
                    guard.lies(picture);
                    __block uintptr_t last = 0;
                    guard.before = ^(bool isWrite, uintptr_t address) {     // so the last one has happened
                        if (last != 0) {
                            *reinterpret_cast<volatile uint8_t *>(last) ^= 0xff;
                        }
                        last = !isWrite && address >= guard.strictFrom && address < guard.strictTo ? address : 0;
                    };
                    holds ? (void)d.draw(&picture) : d.screen().paint(&picture);
                    guard.before = nil;
                    XCTAssertEqual(guard.faults, 0u);
                    XCTAssertEqual(guard.read, std::min(width, 61u) * 19 * size);
                    XCTAssertEqual(guard.written, 61u * 20);
                    XCTAssertTrue(d.marginsUntouched());
                    for (uint32_t y = 0; y < 20; y++) {
                        for (uint32_t x = 0; x < 61; x++) {
                            XCTAssertEqual(d.at(static_cast<int>(x), static_cast<int>(y)), want(x, y), @"%u wide, %u bytes on: %u, %u", width, shift, x, y);
                            XCTAssertTrue(!holds || d.content[y * 61 + x] == want(x, y));
                        }
                    }
                    memory = was;
                }
            }
        }
    }
}

/// When a port goes back to its first page, that gets what another one shows: all pixels, and nothing beside them
- (void)testAPageGetsWhatAnotherOneShows
{
    for (uint32_t width : { 1u, 16u, 61u, 80u }) {
        for (uint32_t shift = 0; shift < 4; shift++) {
            Display d(width, 20, 7, shift, 2);
            Surface s(width, 20);
            d.use(1);
            d.screen(1).paint(&s.picture);
            d.use(0);
            const Image other = { reinterpret_cast<const uint8_t *>(d.screen(1).pixels), width, 20, d.screen(1).rowBytes, kFormatBGRA };
            guard.lies(other);
            guard.strictTo -= 7 * 4;                            // nothing behind its last pixel either
            d.screen(0).copyFrom(d.screen(1).pixels);
            XCTAssertEqual(guard.faults, 0u);
            XCTAssertEqual(guard.written, width * 20);
            XCTAssertTrue(d.marginsUntouched());
            for (int y = 0; y < 20; y++) {
                for (int x = 0; x < static_cast<int>(width); x++) {
                    XCTAssertEqual(d.at(x, y), s.at(x, y));
                }
            }
        }
    }
}

#pragma mark - The cursor

- (void)testBlending
{
    XCTAssertEqual(pointerOverPicture(0xff123456, 0xffffffff), 0x123456u);           // opaque
    XCTAssertEqual(pointerOverPicture(0x00000000, 0xff123456), 0x123456u);           // nothing
    XCTAssertEqual(pointerOverPicture(0x80000000, 0xffffffff), 0x7f7f7fu);           // a shadow
    XCTAssertEqual(pointerOverPicture(0x80808080, 0xffffffff), 0xffffffu);           // half white on white stays white
    XCTAssertEqual(pointerOverPicture(0x10ffffff, 0xffffffff), 0xffffffu);           // colours above their alpha do not run over
    for (uint32_t alpha = 0; alpha < 256; alpha++) {
        for (uint32_t under = 0; under < 256; under++) {
            const uint32_t over = alpha / 2, pointer = alpha << 24 | over << 16 | (255 - over) << 8 | over, picture = 0xff000000 | under << 16 | (255 - under) << 8 | under;
            XCTAssertEqual(pointerOverPicture(pointer, picture), alpha == 0 ? picture & 0xffffff : laidOver(pointer, picture), @"%08x over %08x", pointer, picture);
        }
    }
}

/// And where something of it was drawn the page lacks its cells then, so that it is taken away the next time; nothing else is
- (void)testTheCursorIsClippedAtEveryEdge
{
    Surface layer(64, 48);
    for (int cy = -20; cy <= 50; cy += 5) {
        for (int cx = -20; cx <= 66; cx++) {
            Surface cursor(17, 16, kFormatBGRA, 20);
            for (uint32_t y = 0; y < 16; y++) {
                for (uint32_t x = 0; x < 17; x++) {
                    cursor.set(x, y, x % 3 == 0 ? 0 : x % 3 == 1 ? 0xff00aa00 + x : 0x80204060);
                }
            }
            for (bool holds : { false, true }) {
                Display d(64, 48, 8);
                if (holds) {
                    d.hold();
                    d.draw(&layer.picture);
                } else {
                    d.screen().paint(&layer.picture);
                }
                addPointer(d.screen(), d.held, &cursor.picture, cx, cy, holds ? nullptr : &layer.picture);
                XCTAssertEqual(guard.faults, 0u);
                XCTAssert(d.marginsUntouched());
                uint64_t covered = 0;                           // in each of its rows, as all are empty at the same places
                for (int x = std::max(cx, 0); x < std::min(cx + 17, 64); x++) {
                    covered |= (x - cx) % 3 != 0 ? 1ull << x / 16 : 0;
                }
                for (int y = 0; y < 48; y++) {
                    const bool isRow = y >= cy && y < cy + 16;
                    for (int x = 0; x < 64; x++) {
                        const uint32_t over = isRow && x >= cx && x < cx + 17 ? cursor.at(x - cx, y - cy) : 0;
                        XCTAssertEqual(d.at(x, y), over >> 24 ? laidOver(over, layer.at(x, y)) : layer.at(x, y), @"cursor at %d, %d: %d, %d", cx, cy, x, y);
                    }
                    if (holds) {
                        XCTAssertEqual(d.lacks[static_cast<size_t>(y)], isRow ? covered : 0, @"cursor at %d, %d: row %d", cx, cy, y);
                    }
                }
            }
        }
    }
}

/// An image with much that is empty around the pointer: only the cells and rows where something was drawn are lacking, and nothing at all with an image that is empty. What lacked before still does
- (void)testAnEmptyRimIsNotLacking
{
    Surface layer(200, 48), cursor(90, 20), empty(90, 20);
    for (uint32_t y = 0; y < 20; y++) {
        for (uint32_t x = 0; x < 90; x++) {
            empty.set(x, y, 0x00ffffff);
            cursor.set(x, y, y >= 5 && y < 9 && x >= 40 && x < 50 ? 0x80402010 : 0x00ffffff);
        }
    }
    for (int cx = -45; cx < 165; cx++) {
        Display d(200, 48, 3, 1);
        d.hold();
        d.draw(&layer.picture);
        d.use();
        addPointer(d.screen(), d.held, &empty.picture, cx, 7, nullptr);
        XCTAssertEqual(guard.written, 0u);
        XCTAssertTrue(std::all_of(d.lacks.begin(), d.lacks.end(), [](uint64_t cells) { return cells == 0; }));
        d.lacks[13] = 1u << 12;                                 // the row's last cell
        addPointer(d.screen(), d.held, &cursor.picture, cx, 7, nullptr);
        XCTAssertEqual(guard.faults, 0u);
        const int from = std::max(cx + 40, 0), to = std::min(cx + 50, 200);
        XCTAssertEqual(guard.written, static_cast<uint64_t>(4 * std::max(to - from, 0)));
        uint64_t cells = 0;
        for (int x = from; x < to; x++) {
            cells |= 1ull << x / 16;
        }
        for (int y = 0; y < 48; y++) {
            XCTAssertEqual(d.lacks[static_cast<size_t>(y)], (y >= 12 && y < 16 ? cells : 0) | (y == 13 ? 1u << 12 : 0), @"at %d: row %d", cx, y);
        }
    }
}

/// Over every kind of picture, and where there is none: the same as blending with what paint() left on the screen.
- (void)testTheCursorIsBlendedWithThePicture
{
    Surface plain(40, 48, kFormatBGRA, 8), half(40, 48, kFormatRGhA, 16), compressed(64, 48, '&BGA'), cursor(60, 40);
    plain.picture.height = half.picture.height = 30;                // what lies below them is not theirs
    for (uint32_t y = 0; y < 48; y++) {
        for (uint32_t x = 0; x < 40; x++) {
            half.setHalf(x, y, static_cast<uint16_t>(0x3000 + 60 * x), static_cast<uint16_t>(0x3000 + 70 * y), static_cast<uint16_t>(0x3800 + 10 * x));
        }
    }
    for (uint32_t y = 0; y < 40; y++) {
        for (uint32_t x = 0; x < 60; x++) {
            cursor.set(x, y, (x * 4 + y) % 256 << 24 | (x * 4 + y) % 256 / 2);
        }
    }
    const Image unmapped = { nullptr, 64, 48, 256, kFormatBGRA };
    for (const Image *picture : { static_cast<const Image *>(&plain.picture), static_cast<const Image *>(&half.picture),
             static_cast<const Image *>(&compressed.picture), &unmapped, static_cast<const Image *>(nullptr) }) {
        for (bool holds : { false, true }) {
            Display before(64, 48), d(64, 48);
            before.use();
            before.screen().paint(picture);
            d.use();
            if (holds) {
                d.hold();
                d.draw(picture);
            } else {
                d.screen().paint(picture);
            }
            addPointer(d.screen(), d.held, &cursor.picture, 2, 3, holds ? nullptr : picture);
            XCTAssertEqual(guard.faults, 0u);
            for (int y = 0; y < 48; y++) {
                for (int x = 0; x < 64; x++) {
                    const bool in = x >= 2 && x < 62 && y >= 3 && y < 43;
                    const uint32_t over = in ? cursor.at(x - 2, y - 3) : 0, under = before.at(x, y);
                    XCTAssertEqual(d.at(x, y), over >> 24 ? laidOver(over, under) : under, @"%d, %d", x, y);
                }
            }
        }
    }
}

- (void)testACursorThatCannotBeDrawnLeavesNothing
{
    Display d(64, 48);
    Surface half(16, 16, kFormatRGhA);
    const Image unmapped = { nullptr, 16, 16, 64, kFormatBGRA };
    addPointer(d.screen(), d.held, nullptr, 5, 5, nullptr);
    addPointer(d.screen(), d.held, &half.picture, 5, 5, nullptr);
    addPointer(d.screen(), d.held, &unmapped, 5, 5, nullptr);
    XCTAssertEqual(guard.written, 0u);
}

/// The pointer moves about, in and out of the screen, and the picture is not read again: only what the pointer covered is written. Nothing of it may stay behind, and the shadow must not get darker.
- (void)testAMovingCursorLeavesNoTrace
{
    Display moved(64, 48, 4), fresh(64, 48, 4);
    Surface layer(64, 48), cursor(16, 16);
    for (uint32_t y = 0; y < 16; y++) {
        for (uint32_t x = 0; x < 16; x++) {
            cursor.set(x, y, x + y < 12 ? 0xffffffff : 0x40000000);
        }
    }
    std::mt19937 random(2712);
    std::uniform_int_distribution<int> place(-24, 70);
    moved.hold();
    moved.draw(&layer.picture);
    for (int i = 0; i < 500; i++) {
        const int x = place(random), y = place(random);
        moved.use();
        XCTAssertEqual(moved.draw(nullptr, false).news, 0u);
        addPointer(moved.screen(), moved.held, &cursor.picture, x, y, nullptr);
        XCTAssertEqual(guard.faults, 0u);
        XCTAssertLessThanOrEqual(guard.written, 2u * 16 * 32);
        fresh.use();
        fresh.screen().paint(&layer.picture);
        addPointer(fresh.screen(), fresh.held, &cursor.picture, x, y, &layer.picture);
        for (int py = 0; py < 48; py++) {
            for (int px = 0; px < 64; px++) {
                XCTAssertEqual(moved.at(px, py), fresh.at(px, py), @"move %d to %d, %d: %d, %d", i, x, y, px, py);
            }
        }
    }
}

#pragma mark - Only what has changed

/// To the cell: 16 pixels here, and 13 at the end of the row
- (void)testOnlyWhatHasChangedIsWritten
{
    const auto cells = [](uint32_t x, uint32_t end) { return std::min((end - 1) / 16 * 16 + 16, 61u) - x / 16 * 16; };
    for (uint32_t shift = 0; shift < 4; shift++) {
        Display display(61, 20, 7, shift);
        Surface layer(61, 20);
        display.hold();
        XCTAssertEqual(display.draw(&layer.picture).news, 61u * 20);
        XCTAssertEqual(guard.written, 61u * 20);
        display.use();
        const Drawn again = display.draw(&layer.picture);
        XCTAssertEqual(again.news, 0u);
        XCTAssertEqual(again.firstRow, 0u);
        XCTAssertEqual(guard.written, 0u);                      // nothing new
        for (uint32_t x = 0; x < 61; x++) {                     // one pixel, at every place
            layer.set(x, 7, 0xff123456 + x);
            display.use();
            const Drawn drawn = display.draw(&layer.picture);
            XCTAssertEqual(drawn.news, 1u);
            XCTAssertEqual(drawn.firstRow, 8u);
            XCTAssertEqual(guard.written, cells(x, x + 1));
            XCTAssertEqual(display.at(static_cast<int>(x), 7), 0xff123456 + x);
        }
        for (uint32_t x = 0; x < 61; x += 5) {                  // two pixels in a row, and one in another
            for (uint32_t end = x + 1; end < 61; end++) {
                static uint32_t next = 0xff800000;
                layer.set(x, 3, ++next);
                layer.set(end, 3, ++next);
                layer.set(60 - x, 19, ++next);
                display.use();
                const Drawn drawn = display.draw(&layer.picture);
                XCTAssertEqual(drawn.news, end - x + 2);
                XCTAssertEqual(drawn.firstRow, 4u);
                XCTAssertEqual(guard.written, cells(x, end + 1) + cells(60 - x, 61 - x));
                XCTAssertEqual(display.at(static_cast<int>(x), 3), next - 2);
                XCTAssertEqual(display.at(static_cast<int>(end), 3), next - 1);
                XCTAssertEqual(display.at(static_cast<int>(60 - x), 19), next);
            }
        }
        for (int y = 0; y < 20; y++) {
            for (int x = 0; x < 61; x++) {
                XCTAssertEqual(display.at(x, y), layer.at(x, y));
            }
        }
        XCTAssertEqual(guard.faults, 0u);
        XCTAssertTrue(display.marginsUntouched());
    }
}

/// Somebody else writes into the pages, and into what is held: with a strip of a page lacking at each of its drawings, and a strip of the picture read as it is mapped at each reading, all is right once each strip has had its turn
- (void)testWhatSomebodyElseWroteIsGoneAfterAllStrips
{
    std::mt19937 random(11);
    Display display(70, 100, 3, 0, 3);
    Surface layer(70, 100);
    Pages pages(layer, 256, 0);
    display.hold();
    for (unsigned page = 0; page < 3; page++) {
        display.use(page);
        display.draw(&layer.picture, true, true, { }, page);
    }
    for (unsigned page = 0; page < 3; page++) {
        for (int i = 0; i < 50; i++) {
            display.pages[page].pixels[random() % 100 * 73 + random() % 70] ^= 0xffffff;
        }
    }
    for (int i = 0; i < 50; i++) {                              // held as the cached view has it, and the picture otherwise: as if the view had not told
        const uint32_t x = static_cast<uint32_t>(random() % 70), y = static_cast<uint32_t>(random() % 100);
        layer.set(x, y, layer.at(static_cast<int>(x), static_cast<int>(y)) ^ 0xffffff);
    }
    for (uint32_t i = 0; i < 3 * screen::kMendingTurns; i++) {
        const unsigned page = i % 3;
        display.use(page);
        display.screen(page).lacksAll(Strip::of(i / 3, 100));
        display.draw(&layer.picture, true, false, Strip::of(i, 100), page);
        if (i < screen::kMendingTurns) {
            pages.renew(layer);                                 // each strip was read as it is mapped before the view showed it
        }
        XCTAssertEqual(guard.faults, 0u);
    }
    for (unsigned page = 0; page < 3; page++) {
        for (int y = 0; y < 100; y++) {
            for (int x = 0; x < 70; x++) {
                XCTAssertEqual(display.at(x, y, page), layer.at(x, y), @"page %u at %d, %d", page, x, y);
            }
        }
    }
}

#pragma mark - The cached view

/// Through pages of any size, wherever the rows are cut, the screen must become what it becomes without them
- (void)testThroughPagesItIsTheSame
{
    std::mt19937 random(7);
    for (const uint32_t pageSize : { 4u, 8u, 64u, 100u, 256u, 4096u, 16384u }) {
        for (const uint32_t start : { 0u, 4u, 36u, 4092u }) {
            if (start >= pageSize) {
                continue;
            }
            for (const uint32_t width : { 61u, 70u, 50u }) {    // as wide as the screen, wider and narrower
                Display display(61, 20, 7, 1);
                Surface layer(width, 19, kFormatBGRA, 12);
                Pages pages(layer, pageSize, start);
                display.hold();
                display.draw(&layer.picture);
                for (int round = 0; round < 20; round++) {
                    for (uint32_t i = random() % 4; i > 0; i--) {
                        layer.set(random() % width, random() % 19, static_cast<uint32_t>(random()));
                    }
                    pages.renew(layer);
                    uint64_t least = 0, upper = 0;
                    for (int y = 0; y < 19; y++) {
                        for (int x = 0; x < std::min<int>(61, static_cast<int>(width)); x++) {
                            const bool differs = display.at(x, y) != layer.at(x, y);
                            least += differs;
                            upper += differs && y < 7;
                        }
                    }
                    XCTAssertEqual(display.held.differing(layer.picture, { 0, 20 }), least);
                    XCTAssertEqual(display.held.differing(layer.picture, { 0, 7 }), upper);
                    XCTAssertEqual(display.held.differing(layer.picture, { 7, 100 }), least - upper);
                    display.use();
                    const Drawn drawn = display.draw(&layer.picture, true, false);
                    XCTAssertGreaterThanOrEqual(drawn.news, least);
                    XCTAssertGreaterThanOrEqual(guard.written, least);
                    XCTAssertEqual(drawn.news == 0, least == 0);
                    XCTAssertEqual(guard.written == 0, least == 0);
                    XCTAssertEqual(display.held.differing(layer.picture, { 0, 20 }), 0u);
                    for (int y = 0; y < 20; y++) {
                        for (int x = 0; x < 61; x++) {
                            XCTAssertEqual(display.at(x, y), y < 19 && x < static_cast<int>(width) ? layer.at(x, y) : kBlack);
                        }
                    }
                    XCTAssertEqual(guard.faults, 0u);
                }
                XCTAssertTrue(display.marginsUntouched());
            }
        }
    }
}

/// Read from the pages but for one strip; all of it as it is mapped if it is to be whole, and what does not fit the pages
- (void)testWhichViewIsRead
{
    Display display(61, 20);
    Surface layer(61, 20);
    Pages pages(layer, 256, 8);
    display.hold();
    layer.set(5, 5, 0xff111111);                                // not in the pages
    display.draw(&layer.picture);
    XCTAssertEqual(display.at(5, 5), 0xff111111u);
    XCTAssertEqual(display.held.differing(layer.picture, { 0, 20 }), 1u);
    XCTAssertEqual(display.held.differing(layer.picture, { 5, 6 }), 1u);
    XCTAssertEqual(display.held.differing(layer.picture, { 6, 20 }), 0u);
    XCTAssertEqual(display.at(5, 5), 0xff111111u);              // looking writes nothing
    XCTAssertEqual(display.draw(&layer.picture, true, false, { 5, 6 }).news, 0u);
    XCTAssertEqual(display.draw(&layer.picture, false).news, 0u);
    XCTAssertEqual(display.draw(&layer.picture, true, false, { 4, 5 }).news, 1u);
    XCTAssertEqual(display.at(5, 5), 0xff000000u | 5 << 12 | 5);

    const Image good = layer.picture;
    XCTAssertTrue(good.hasPages());
    Image bad[7] = { good, good, good, good, good, good, good };
    bad[0].pages = nullptr;
    bad[1].start = 2;
    bad[2].rowBytes += 2;
    bad[3].pageSize = 254;
    bad[4].start = 256;
    bad[5].format = kFormatRGhA;
    bad[6].pageSize = 0;
    for (const Image &picture : bad) {
        XCTAssertFalse(picture.hasPages());
        XCTAssertEqual(display.held.differing(picture, { 0, 20 }), 0u);
    }
    XCTAssertEqual(Held().differing(good, { 0, 20 }), 0u);
}

/// Each byte of the picture is visited once, and no other: what is not thrown out of the caches would be shown old
- (void)testEveryByteIsVisitedOnce
{
    for (const uint32_t pageSize : { 4u, 64u, 256u, 4096u }) {
        for (const uint32_t start : { 0u, 4u, 60u, 252u }) {
            if (start >= pageSize) {
                continue;
            }
            Surface layer(61, 20, kFormatBGRA, 12);
            Pages pages(layer, pageSize, start);
            const size_t size = static_cast<size_t>(layer.picture.rowBytes) * 20;
            for (const Strip rows : { Strip { 0, 20 }, Strip { 3, 9 }, Strip { 19, 100 }, Strip { 7, 7 } }) {
            const size_t begin = static_cast<size_t>(layer.picture.rowBytes) * rows.first;
            size_t seen = begin;
            layer.picture.eachRun(rows.first, rows.last, [&](const uint8_t *address, uint64_t bytes) {
                XCTAssertGreaterThan(bytes, 0u);
                const size_t page = (start + seen) / pageSize, in = (start + seen) % pageSize;
                XCTAssertEqual(address, pages.memory[page].get() + in);
                XCTAssertLessThanOrEqual(in + bytes, pageSize);
                seen += bytes;
            });
            XCTAssertEqual(seen, std::max(begin, std::min(size, static_cast<size_t>(layer.picture.rowBytes) * rows.last)));
            }
        }
    }
}

/// Nothing may ever be written through the cached view: such a line would later go out of the caches over what the GPU has drawn. Here the view is memory that cannot be written; whoever tries
/// ends the process, which is another one, so that the test says so
- (void)testNothingIsWrittenThroughTheCachedView
{
    const uint32_t pageSize = static_cast<uint32_t>(getpagesize()), pages = 3;
    uint8_t *const view = static_cast<uint8_t *>(mmap(nullptr, pages * pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
    XCTAssertTrue(view != MAP_FAILED);
    Surface layer(61, 20), cursor(5, 5);
    Display display(61, 20, 7, 1);
    display.hold();
    for (uint32_t i = 0; i < pages * pageSize; i++) {
        view[i] = static_cast<uint8_t>(i * 7);
    }
    XCTAssertEqual(mprotect(view, pages * pageSize, PROT_READ), 0);
    const uint64_t first = reinterpret_cast<uintptr_t>(view), table[pages] = { first + 2 * pageSize, first, first + pageSize };
    layer.picture.pages = table;
    layer.picture.pageSize = pageSize;
    layer.picture.start = pageSize - 256;                       // so that the picture lies in two pages
    const pid_t child = fork();
    if (child == 0) {
        signal(SIGBUS, SIG_DFL);
        signal(SIGSEGV, SIG_DFL);
        display.draw(&layer.picture);
        uint64_t seen = display.held.differing(layer.picture, { 0, 20 });
        seen += display.draw(&layer.picture, true, false).news;
        addPointer(display.screen(), display.held, &cursor.picture, 3, 3, nullptr);
        layer.picture.eachRun(0, 20, [&](const uint8_t *from, uint64_t bytes) { seen += from[0] + from[bytes - 1]; });
        _exit(seen > 0 ? 0 : 2);
    }
    XCTAssertGreaterThan(child, 0);
    int status = -1;
    XCTAssertEqual(waitpid(child, &status, 0), child);
    XCTAssertTrue(WIFEXITED(status) && WEXITSTATUS(status) == 0, @"it ended with status %x", status);
    munmap(view, pages * pageSize);
}

/// Without the memory for it there is nothing to compare with: each picture is copied whole.
- (void)testWithNothingHeldAllIsWritten
{
    Display display(61, 20, 7, 1);
    Surface layer(61, 20), half(40, 30, kFormatRGhA);
    for (const Image *picture : std::initializer_list<const Image *> { &layer.picture, &layer.picture, &half.picture, nullptr }) {
        guard.written = 0;
        display.screen().paint(picture);
        XCTAssertEqual(guard.written, 61u * 20);
    }
    XCTAssertEqual(guard.faults, 0u);
}

/// As the driver does it: pictures of all kinds one after the other, now and then only the pointer, in one page or in two or three that take turns, or one at random. What is shown must always be what a new
/// screen would be, and where any page lacks nothing it must be as what is held.
- (void)testAfterAnyPicturesTheScreenIsWhatANewOneWouldBe
{
    std::mt19937 random(2712);
    const auto below = [&](uint32_t n) { return static_cast<uint32_t>(random() % n); };
    for (uint32_t kind = 0; kind < 12; kind++) {
        const uint32_t shift = kind % 4, count = 1 + kind / 4;
        Display display(67, 40, 5, shift, count), fresh(67, 40, 5, shift);
        display.hold();
        std::vector<Surface> layers { Surface(67, 40), Surface(67, 40), Surface(67, 40, kFormatRGhA), Surface(50, 60), Surface(80, 30, kFormatBGRA, 12), Surface(67, 40, 'l10r') };
        for (Surface &layer : layers) {                         // they were copied into the vector
            layer.picture.bytes = layer.memory.data();
        }
        Surface cursor(16, 16);
        for (uint32_t y = 0; y < 16; y++) {
            for (uint32_t x = 0; x < 16; x++) {
                cursor.set(x, y, x + y < 12 ? 0xffffffff : x + y < 20 ? 0x40000000 : 0);
            }
        }
        uint64_t written = 0, all = 0;
        uint32_t shown = 0;
        for (uint32_t i = 0; i < 800; i++) {
            const bool isNew = i == 0 || below(4) != 0;
            const unsigned page = below(16) == 0 ? below(count) : i % count;
            shown = isNew && below(8) == 0 ? below(7) : shown;
            const Image *picture = shown < 6 ? &layers[shown].picture : nullptr;
            if (isNew && picture != nullptr && below(4) != 0) {     // something new in it: a small part, as a rule
                const uint32_t w = 1 + below(below(6) == 0 ? picture->width : 6), h = 1 + below(below(6) == 0 ? picture->height : 6);
                const uint32_t x0 = below(picture->width - w + 1), y0 = below(picture->height - h + 1);
                for (uint32_t y = y0; y < y0 + h; y++) {
                    for (uint32_t x = x0; x < x0 + w; x++) {
                        if (picture->format == kFormatRGhA) {
                            layers[shown].setHalf(x, y, static_cast<uint16_t>(below(0x4000)), static_cast<uint16_t>(below(0x4000)), static_cast<uint16_t>(below(0x4000)));
                        } else {
                            layers[shown].set(x, y, random());
                        }
                    }
                }
            }
            const int x = static_cast<int>(below(90)) - 20, y = static_cast<int>(below(60)) - 18;
            const std::vector<uint32_t> before = display.content;
            display.use(page);
            const Drawn drawn = display.draw(isNew ? picture : nullptr, isNew, true, { }, page);
            written += guard.written;
            all += 67 * 40;
            const auto first = std::mismatch(before.begin(), before.end(), display.content.begin()).first;
            XCTAssertEqual(drawn.firstRow, first == before.end() ? 0u : static_cast<uint32_t>(first - before.begin()) / 67 + 1);
            XCTAssertEqual(drawn.news == 0, first == before.end());
            addPointer(display.screen(page), display.held, &cursor.picture, x, y, nullptr);
            XCTAssertEqual(guard.faults, 0u);
            fresh.use();
            fresh.screen().paint(picture);
            for (int py = 0; py < 40; py++) {                   // what is held has no cursor
                for (int px = 0; px < 67; px++) {
                    XCTAssertEqual(display.content[static_cast<size_t>(py * 67 + px)], fresh.at(px, py), @"picture %d, layer %u: held at %d, %d", i, shown, px, py);
                    for (unsigned p = 0; p < count; p++) {
                        XCTAssertTrue((display.pages[p].lacks[py] >> px / 16 & 1) != 0 || display.at(px, py, p) == fresh.at(px, py), @"picture %d: page %u at %d, %d", i, p, px, py);
                    }
                }
            }
            addPointer(fresh.screen(), fresh.held, &cursor.picture, x, y, picture);
            for (int py = 0; py < 40; py++) {
                for (int px = 0; px < 67; px++) {
                    XCTAssertEqual(display.at(px, py, page), fresh.at(px, py), @"picture %d, layer %u: %d, %d", i, shown, px, py);
                }
            }
        }
        XCTAssertLessThan(written * 2, all);
        XCTAssertTrue(display.marginsUntouched());
    }
}

/// Somebody draws in the picture while it is copied: whatever comes on the screen is also what is held, so that the next swap finds the rest.
- (void)testAPictureThatChangesUnderTheCopy
{
    Display display(640, 200);
    Surface layer(640, 200);
    display.hold();
    display.draw(&layer.picture);
    std::atomic<bool> ends { false };
    std::thread painter([&] {
        std::mt19937 random(5);
        while (!ends) {
            const size_t at = 4 * (random() % (640 * 200));
            __atomic_store_n(reinterpret_cast<uint32_t *>(&layer.memory[at]), static_cast<uint32_t>(random()), __ATOMIC_RELAXED);
        }
    });
    unsigned wrong = 0;
    for (int i = 0; i < 300; i++) {
        display.draw(&layer.picture);
        for (size_t p = 0; p < 640 * 200; p++) {
            wrong += display.screen().pixels[p] != display.content[p];
        }
    }
    ends = true;
    painter.join();
    XCTAssertEqual(wrong, 0u);
    display.draw(&layer.picture);
    for (int y = 0; y < 200; y++) {
        for (int x = 0; x < 640; x++) {
            XCTAssertEqual(display.at(x, y), layer.at(x, y));
        }
    }
}

/// Pictures that take turns, one of them with a wrong view: that ends the whole way soon, and after a difference nothing is compared through it before all of it was right. With one count for all neither would hold.
/// `everywhere`: it is wrong in every strip; else in one alone, and the strips go over all of them together
- (void)testAWrongViewIsFoundOutWhoeverTakesTurns
{
    for (size_t pictures = 1; pictures <= 8; pictures++) {
        for (size_t wrong = 0; wrong < pictures; wrong++) {
            std::vector<Compositor::Trust> trusts(pictures);
            size_t came = 0;
            bool ended = false;
            for (size_t swap = 0; !ended && swap < 1000; swap++) {
                Compositor::Trust &trust = trusts[swap % pictures];
                const bool isWrong = swap % pictures == wrong;
                came += isWrong;
                if (trust.isDue()) {
                    ended = !trust.wasChecked(isWrong ? 5 : 0, true);
                    continue;
                }
                trust.wasUsed();
                XCTAssertEqual(trust.mayCompare(), !isWrong);
                if (trust.mayCompare()) {
                    XCTAssertTrue(trust.wasChecked(0, false));
                }
            }
            XCTAssertTrue(ended);
            XCTAssertEqual(came, 1u + 8 + 8, @"%zu of %zu", wrong, pictures);
        }
    }
}

/// A view that is right: all of it is checked at the first use, then a strip each time. A single difference, as from somebody who draws meanwhile, costs seven uses and one check of all of it, and is forgotten.
/// A strip that is right does not make up for one that was not
- (void)testHowOftenAViewIsChecked
{
    Compositor::Trust trust;
    XCTAssertTrue(trust.isDue());
    XCTAssertFalse(trust.mayCompare());
    std::vector<int> whole, notCompared;
    for (int use = 0; use < 300; use++) {
        const uint64_t differing = use == 64 || use == 136 || use == 200 ? 1 : 0;
        if (trust.isDue()) {
            whole.push_back(use);
            XCTAssertTrue(trust.wasChecked(differing, true));
            continue;
        }
        trust.wasUsed();
        if (trust.mayCompare()) {
            XCTAssertTrue(trust.wasChecked(differing, false));
        } else {
            notCompared.push_back(use);
        }
    }
    XCTAssertTrue((whole == std::vector<int> { 0, 72, 144, 208 }));
    XCTAssertTrue((notCompared == std::vector<int> { 65, 66, 67, 68, 69, 70, 71, 137, 138, 139, 140, 141, 142, 143, 201, 202, 203, 204, 205, 206, 207 }));
    XCTAssertTrue(trust.wasChecked(1, false));
    XCTAssertTrue(trust.wasChecked(0, false));
    XCTAssertFalse(trust.mayCompare());
    XCTAssertTrue(trust.wasChecked(1, true));
    XCTAssertFalse(trust.wasChecked(1, true));
}

/// The words as macOS 26.5 sends them: 15 of 64 bits, 1.0 is 2 to the 32nd. Whatever is not exactly "change nothing" has to be refused.
- (void)testOnlyAMatrixThatChangesNothingIsAccepted
{
    const auto accepted = [](const int64_t (&words)[15]) { return changesNothing(reinterpret_cast<const ColorMatrix *>(words)); };
    XCTAssertTrue(changesNothing(nullptr));
    int64_t words[15] = { 0, 0, 0,  0x1'0000'0000, 0, 0,  0, 0x1'0000'0000, 0,  0, 0, 0x1'0000'0000,  0, 0, 0 };
    XCTAssertTrue(accepted(words));
    for (int i = 0; i < 15; i++) {
        const int64_t right = words[i];
        for (int64_t wrong : { right + 1, right - 1, -right - 1, right + 0x1'0000'0000, right ^ 0x8000'0000, right == 0 ? int64_t(0x1'0000'0000) : int64_t(0) }) {
            words[i] = wrong;
            XCTAssertFalse(accepted(words), @"word %d, %llx", i, wrong);
        }
        words[i] = right;
    }
    XCTAssertTrue(accepted(words));
    const int64_t none[15] = { }, grey[15] = { 0, 0, 0,  0x3645a1cb, 0xb71758e2, 0x127bb2fe,  0x3645a1cb, 0xb71758e2, 0x127bb2fe,  0x3645a1cb, 0xb71758e2, 0x127bb2fe,  0, 0, 0 };
    const int64_t inverted[15] = { 0, 0, 0,  -0x1'0000'0000, 0, 0,  0, -0x1'0000'0000, 0,  0, 0, -0x1'0000'0000,  0x1'0000'0000, 0x1'0000'0000, 0x1'0000'0000 };
    XCTAssertFalse(accepted(none));
    XCTAssertFalse(accepted(grey));
    XCTAssertFalse(accepted(inverted));
    XCTAssertTrue(scaleChangesNothing(0x10000));
    for (int32_t scale : { 0, 1, 0xffff, 0x10001, 0x8000, -0x10000 }) {
        XCTAssertFalse(scaleChangesNothing(scale));
    }
}

@end
