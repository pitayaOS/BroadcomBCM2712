//
//  OtherPicturesTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs OtherPictures.hpp on the Mac against a WindowServer that draws without a GPU: in several pictures in turn, in each only what is new, and what
//  has changed meanwhile in the others it does not bring over. After each picture the screen, and every picture of WindowServer's, must be what a
//  WindowServer that draws all of it each time would show.
//

#import <XCTest/XCTest.h>
#include <functional>
#include <random>
#include <vector>
#include "../../BroadcomBCM2712Display/OtherPictures.hpp"

namespace {

using Dots = std::vector<uint32_t>;
struct Box { uint32_t x, y, width, height; };

struct WindowServer {
    uint32_t width, height;
    std::vector<Dots> pictures;
    std::vector<bool> isNew;                        ///< Never drawn in: it is drawn whole
    Dots truth;
    std::mt19937 dice { 7 };

    WindowServer(uint32_t w, uint32_t h, unsigned count) : width(w), height(h), pictures(count, Dots(static_cast<size_t>(w) * h, 0xdeadbeef)), isNew(count, true), truth(static_cast<size_t>(w) * h, 0xff202020) {}

    void change(Box a, uint32_t colour)
    {
        for (uint32_t y = a.y; y < a.y + a.height && y < height; y++) {
            for (uint32_t x = a.x; x < a.x + a.width && x < width; x++) {
                truth[static_cast<size_t>(y) * width + x] = colour;
            }
        }
    }
    /// Draws what is new in picture `n`, and nothing else
    void draw(unsigned n, Box a)
    {
        if (isNew[n]) {
            pictures[n] = truth;
            isNew[n] = false;
            return;
        }
        for (uint32_t y = a.y; y < a.y + a.height && y < height; y++) {
            for (uint32_t x = a.x; x < a.x + a.width && x < width; x++) {
                pictures[n][static_cast<size_t>(y) * width + x] = truth[static_cast<size_t>(y) * width + x];
            }
        }
    }
    void addPicture()
    {
        pictures.push_back(Dots(static_cast<size_t>(width) * height, 0xdeadbeef));
        isNew.push_back(true);
    }
    Box anyArea()
    {
        const uint32_t w = 1 + dice() % (dice() % 8 == 0 ? width : 40), h = 1 + dice() % (dice() % 8 == 0 ? height : 30);
        return { static_cast<uint32_t>(dice() % width), static_cast<uint32_t>(dice() % height), w, h };
    }
};

/// What BroadcomBCM2712Display::compose(), followInTheDark() and blacken() do with these headers
struct Driver {
    uint32_t width, height;
    bool fills;
    Dots held, screen;
    std::vector<uint64_t> lacks, news;
    Display::OtherPictures<const uint32_t *> others;
    Compositor::Held view;

    Driver(uint32_t w, uint32_t h, bool f) : width(w), height(h), fills(f), held(static_cast<size_t>(w) * h), screen(static_cast<size_t>(w) * h), lacks(h, ~0ull), news(h) { view = { held.data(), w, h }; }

    void take(Dots &picture, bool isLit)
    {
        const Compositor::Image image = { reinterpret_cast<const uint8_t *>(picture.data()), width, height, 4 * width, screen::kFormatBGRA };
        const Compositor::Screen port = { screen.data(), width, height, 4 * width, lacks.data() };
        uint64_t count = 0;
        const Compositor::Rows rows(&image, width);
        for (uint32_t y = 0; y < height; y++) {
            news[y] = view.take(y, rows, false, count);
            lacks[y] |= news[y];
            if (isLit) {
                port.bringUp(y, view);
            }
        }
        if (!fills) {
            return;
        }
        auto *entry = others.find(picture.data());
        if (entry == nullptr) {
            entry = &others.makeRoom().entry;
            *entry = { picture.data(), picture.data(), width, height, 4 * width };
        }
        others.handedOver(*entry);
        others.bringOver(*entry, view, news.data());
    }
    void blacken()
    {
        view.blacken();
        std::fill(screen.begin(), screen.end(), screen::kBlack);
        std::fill(lacks.begin(), lacks.end(), 0);
        others.isKnown = false;
    }
};

} // namespace

@interface OtherPicturesTests : XCTestCase
@end

@implementation OtherPicturesTests

/// Returns after how many pictures the screen was wrong for the first time, or 0
- (unsigned)run:(unsigned)count fills:(BOOL)fills rounds:(unsigned)rounds each:(std::function<void(WindowServer &, Driver &, unsigned)>)each
{
    WindowServer server(1920, 200, count);
    Driver driver(1920, 200, fills);
    for (unsigned n = 0; n < rounds; n++) {
        if (each) {
            each(server, driver, n);
        }
        const Box area = server.anyArea();
        server.change(area, 0xff000000 | (server.dice() & 0xffffff));
        const unsigned which = server.dice() % server.pictures.size();
        server.draw(which, area);
        driver.take(server.pictures[which], true);
        if (driver.screen != server.truth) {
            return n + 1;
        }
        for (unsigned i = 0; fills && i < server.pictures.size(); i++) {
            if (!server.isNew[i] && server.pictures[i] != server.truth) {
                return n + 1;
            }
        }
    }
    return 0;
}

- (void)testWithoutItOldPicturesComeBack
{
    XCTAssertNotEqual(([self run:2 fills:NO rounds:200 each:nullptr]), 0u);     // else this WindowServer does not have the fault, and the other tests say nothing
    XCTAssertNotEqual(([self run:3 fills:NO rounds:200 each:nullptr]), 0u);
}

- (void)testEveryPictureIsAsTheScreen
{
    for (unsigned count : { 1u, 2u, 3u, 5u }) {
        XCTAssertEqual(([self run:count fills:YES rounds:1500 each:nullptr]), 0u, @"%u pictures", count);
    }
}

- (void)testAPictureThatComesLater
{
    const unsigned wrong = [self run:2 fills:YES rounds:600 each:[](WindowServer &server, Driver &, unsigned n) {
        if (n == 150 || n == 400) {
            server.addPicture();
        }
    }];
    XCTAssertEqual(wrong, 0u);
}

/// The dark: the screen is black and what is held, pictures come all the same, and then the light. Also twice, and with none
- (void)testTheDark
{
    for (unsigned inTheDark : { 0u, 1u, 2u, 7u }) {
        const unsigned wrong = [self run:3 fills:YES rounds:900 each:[=](WindowServer &server, Driver &driver, unsigned n) {
            if (n % 60 != 59) {
                return;
            }
            driver.blacken();
            for (unsigned i = 0; i < inTheDark; i++) {
                const Box area = server.anyArea();
                server.change(area, 0xff00ff00 + i);
                const unsigned which = server.dice() % 3;
                server.draw(which, area);
                driver.take(server.pictures[which], false);
            }
            if (inTheDark == 0) {                                               // then WindowServer draws the whole display anew
                server.change({ 0, 0, 1920, 200 }, 0xff123456);
                server.draw(0, { 0, 0, 1920, 200 });
                driver.take(server.pictures[0], true);
            }
        }];
        XCTAssertEqual(wrong, 0u, @"%u pictures in the dark", inTheDark);
    }
}

/// A pointer that WindowServer draws in the picture itself: where it was, the ground comes back in this picture, but not in the others
- (void)testThePointersTrail
{
    for (BOOL fills : { NO, YES }) {
        WindowServer server(1920, 200, 2);
        Driver driver(1920, 200, fills);
        unsigned wrong = 0;
        Box last = { 0, 0, 16, 24 };
        for (unsigned n = 0; n < 300; n++) {
            server.change(last, 0xff202020);
            const Box now = { 5 * n, 40 + n % 60, 16, 24 };
            server.change(now, 0xffffffff);
            server.draw(n % 2, last);
            server.draw(n % 2, now);
            driver.take(server.pictures[n % 2], true);
            wrong += driver.screen != server.truth;
            last = now;
        }
        XCTAssertEqual(wrong != 0, !fills);
    }
}

/// What blinks is again as it was two pictures ago, so nothing in it says that it has been drawn. Whoever only compared a picture with what it was before would miss it
- (void)testWhatBlinks
{
    WindowServer server(1920, 200, 2);
    Driver driver(1920, 200, true);
    const Box area = { 700, 100, 2, 18 };
    for (unsigned n = 0; n < 40; n++) {
        server.change(area, n % 2 != 0 ? 0xffffffff : 0xff202020);
        server.draw(n % 2, area);
        driver.take(server.pictures[n % 2], true);
        XCTAssertTrue(driver.screen == server.truth);
    }
}

/// Another size gets nothing; another row length gets its own, and nothing beyond a row is written
- (void)testOnlyPicturesOfTheSameShape
{
    Driver driver(64, 8, true);
    Dots one(64 * 8, 1), small(32 * 8, 7), wide(80 * 8, 9);
    driver.take(one, true);
    auto &a = driver.others.makeRoom().entry;
    a = { small.data(), small.data(), 32, 8, 128 };
    driver.others.handedOver(a);
    auto &b = driver.others.makeRoom().entry;
    b = { wide.data(), wide.data(), 64, 8, 320 };
    driver.others.handedOver(b);
    one.assign(64 * 8, 2);
    driver.take(one, true);
    XCTAssertTrue(small == Dots(32 * 8, 7));
    for (uint32_t i = 0; i < 80 * 8; i++) {
        XCTAssertEqual(wide[i], i % 80 < 64 ? 2u : 9u);
    }
}

/// More pictures than it keeps: one that was forgotten may come back out of date. That is the limit, and this says where it lies
- (void)testHowManyAreKept
{
    XCTAssertEqual(picture_places::kPlaces, 6u);
    XCTAssertEqual(([self run:6 fills:YES rounds:1500 each:nullptr]), 0u);
}

/// Which one goes is PicturePlaces.hpp's to say, and has its own tests. Here: that the entries go by it, and that one that is gone is found no more
- (void)testWhoMakesRoom
{
    const uint32_t keys[8] = { };
    Display::OtherPictures<const uint32_t *> others;
    const auto add = [&](const uint32_t *key) {
        const auto room = others.makeRoom();
        room.entry = { key, nullptr, 1, 1, 4 };
        others.handedOver(room.entry);
        return room.forgets;
    };
    for (unsigned i = 0; i < 6; i++) {
        XCTAssertFalse(add(&keys[i]));
    }
    others.handedOver(*others.find(&keys[0]));
    XCTAssertTrue(add(&keys[6]));
    XCTAssertTrue(others.find(&keys[1]) == nullptr);
    XCTAssertTrue(others.find(&keys[0]) != nullptr);
    others.gone(*others.find(&keys[4]));
    XCTAssertTrue(others.find(&keys[4]) == nullptr);
    unsigned count = 0;
    others.each([&](auto &entry) { count += entry.key != nullptr; });
    XCTAssertEqual(count, 5u);
    XCTAssertFalse(add(&keys[7]));
}

@end
