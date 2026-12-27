//
//  WirelessPinsTests.mm
//  BroadcomBCM2712GPIO
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The registers are a model that looks after every write: at the bits of all other pins, at the offset, and at what the pin shows.
//

#import <XCTest/XCTest.h>

#include <initializer_list>
#include <string.h>

#include "../../BroadcomBCM2712GPIO/WirelessPins.hpp"

using namespace WirelessPins;

namespace {

// Written out by hand from `pinctrl` (gpiochip_bcm2712.c), not calculated: the places and the number of the pin's own function.
struct Row {
    uint32_t line;
    uint32_t functionOffset, functionShift;
    uint32_t pullOffset, pullShift;
    uint32_t bank, bit;
    int uart, sdio;
};

constexpr Row kC0[] = {
    { 24, 0x0c,  0, 0x24,  2, 0x00, 24,  3, -1 },   // UART_RTS_0
    { 25, 0x0c,  4, 0x24,  4, 0x00, 25,  4, -1 },   // UART_CTS_0
    { 26, 0x0c,  8, 0x24,  6, 0x00, 26,  4, -1 },   // UART_TXD_0
    { 27, 0x0c, 12, 0x24,  8, 0x00, 27,  4, -1 },   // UART_RXD_0
    { 28, 0x0c, 16, 0x24, 10, 0x00, 28, -1, -1 },
    { 29, 0x0c, 20, 0x24, 12, 0x00, 29, -1, -1 },
    { 30, 0x0c, 24, 0x24, 14, 0x00, 30, -1,  4 },   // SD2_CLK
    { 31, 0x0c, 28, 0x24, 16, 0x00, 31, -1,  4 },   // SD2_CMD
    { 32, 0x10,  0, 0x24, 18, 0x20,  0, -1,  4 },   // SD2_DAT0
    { 33, 0x10,  4, 0x24, 20, 0x20,  1, -1,  3 },   // SD2_DAT1
    { 34, 0x10,  8, 0x24, 22, 0x20,  2, -1,  4 },   // SD2_DAT2
    { 35, 0x10, 12, 0x24, 24, 0x20,  3, -1,  3 },   // SD2_DAT3
};

constexpr Row kD0[] = {
    { 24, 0x08,  0, 0x14, 12, 0x00, 24,  4, -1 },   // UART_RTS_0
    { 25, 0x08,  4, 0x14, 14, 0x00, 25,  4, -1 },   // UART_CTS_0
    { 26, 0x08,  8, 0x14, 16, 0x00, 26,  4, -1 },   // UART_TXD_0
    { 27, 0x08, 12, 0x14, 18, 0x00, 27,  4, -1 },   // UART_RXD_0
    { 28, 0x08, 16, 0x14, 20, 0x00, 28, -1, -1 },
    { 29, 0x08, 20, 0x14, 22, 0x00, 29, -1, -1 },
    { 30, 0x08, 24, 0x14, 24, 0x00, 30, -1,  1 },   // SD2_CLK
    { 31, 0x08, 28, 0x14, 26, 0x00, 31, -1,  1 },   // SD2_CMD
    { 32, 0x0c,  0, 0x14, 28, 0x20,  0, -1,  1 },   // SD2_DAT0
    { 33, 0x0c,  4, 0x18,  0, 0x20,  1, -1,  1 },   // SD2_DAT1
    { 34, 0x0c,  8, 0x18,  2, 0x20,  2, -1,  1 },   // SD2_DAT2
    { 35, 0x0c, 12, 0x18,  4, 0x20,  3, -1,  1 },   // SD2_DAT3
};

constexpr Layout kLayouts[] = { Layout::c0, Layout::d0 };
constexpr Function kFunctions[] = { Function::gpio, Function::sdio, Function::uart };
constexpr Pull kPulls[] = { Pull::none, Pull::down, Pull::up };

const Row (&rows(Layout layout))[12] { return layout == Layout::d0 ? kD0 : kC0; }

// What the other bits are before a change.
constexpr uint32_t kPatterns[] = { 0x00000000, 0xffffffff, 0x55555555, 0xaaaaaaaa, 0x1e4b7d29 };

// The sources do not say if the data register gives an input's level from outside or the last one written, nor if a function
// drives its pin or only listens. The rules have to hold for each.
struct Nature {
    bool readsOutside, functionDrives;
};
constexpr Nature kNatures[] = { { false, false }, { false, true }, { true, false }, { true, true } };

// What is seen at the pin: something drives it (a level or a function), or only the pull holds it.
struct Shown {
    enum Kind : uint8_t { pulled, driven, function } kind;
    uint32_t value;
    bool operator==(const Shown &) const = default;
};

class Board {
public:
    Board(Layout layout, const Row &row, uint32_t pattern, Nature nature) : fLayout(layout), fRow(row), fNature(nature) {
        for (uint32_t &word : fPins) word = pattern;
        for (uint32_t &word : fGPIO) word = pattern;
        fOutside = ~pattern;
    }

    uint32_t read(Block block, uint32_t offset) const {
        reads++;
        fRead = nullptr;
        if (!isAllowed(block, offset)) return 0;
        uint32_t &word = place(block, offset);
        fRead = &word;
        fValue = word;
        if (block == Block::gpio && offset % 0x20 == 0x04 && fNature.readsOutside) {
            const uint32_t inputs = fGPIO[offset / 4 + 1];
            fValue = (word & ~inputs) | (fOutside & inputs);
        }
        return fValue;
    }

    void write(Block block, uint32_t offset, uint32_t value) const {
        writes++;
        if (!isAllowed(block, offset)) return;
        uint32_t &word = place(block, offset);
        if (fRead != &word) fail("a write without a read of the same register right before it");
        else if ((fValue ^ value) & ~own(block, offset)) fail("bits of another pin changed");
        fRead = nullptr;
        word = value;
        if (block == Block::pins && offset == fRow.functionOffset) functionWrite = writes;
        if (block == Block::pins && offset == fRow.pullOffset) pullWrite = writes;
        const Shown now = shown();
        if (fWatches && !(now == fBefore) && !(now == fAfter)) fail("a wrong level on the way");
    }

    // The pin's bits, put and read past the header.
    void put(const State &state) {
        field(fPins[fRow.functionOffset / 4], fRow.functionShift, 0xf, state.function);
        field(fPins[fRow.pullOffset / 4], fRow.pullShift, 0x3, state.pull);
        field(fGPIO[(fRow.bank + 0x08) / 4], fRow.bit, 1, state.input);
        field(fGPIO[(fRow.bank + 0x04) / 4], fRow.bit, 1, state.level);
    }

    State now() const {
        return {
            uint8_t(fPins[fRow.functionOffset / 4] >> fRow.functionShift & 0xf), uint8_t(fPins[fRow.pullOffset / 4] >> fRow.pullShift & 0x3),
            bool(fGPIO[(fRow.bank + 0x08) / 4] >> fRow.bit & 1), bool(fGPIO[(fRow.bank + 0x04) / 4] >> fRow.bit & 1),
        };
    }

    bool outside() const { return fOutside >> fRow.bit & 1; }

    Shown shownFor(const State &state) const {
        if (state.function == 0 && !state.input) return { Shown::driven, state.level };
        if (state.function != 0 && fNature.functionDrives) return { Shown::function, state.function };
        return { Shown::pulled, state.pull };
    }
    Shown shown() const { return shownFor(now()); }

    // From here on the pin may show only what it shows now or what it shows in this state.
    void watch(const State &end) {
        fWatches = true;
        fBefore = shown();
        fAfter = shownFor(end);
    }

    bool operator==(const Board &other) const {
        return memcmp(fPins, other.fPins, sizeof fPins) == 0 && memcmp(fGPIO, other.fGPIO, sizeof fGPIO) == 0;
    }

    void fail(const char *text) const { if (!mistake) mistake = text; }

    mutable const char *mistake = nullptr;
    mutable uint32_t reads = 0, writes = 0, functionWrite = 0, pullWrite = 0;

private:
    static void field(uint32_t &word, uint32_t shift, uint32_t mask, uint32_t value) {
        word = (word & ~(mask << shift)) | value << shift;
    }

    bool isAllowed(Block block, uint32_t offset) const {
        const uint32_t end = block == Block::gpio ? 0x40 : fLayout == Layout::d0 ? 0x20 : 0x30;
        if (offset % 4 != 0 || offset >= end) return fail("outside the block"), false;
        if (block == Block::gpio && offset % 0x20 == 0) return fail("offset 0 of a bank touched"), false;
        if (block == Block::gpio && offset % 0x20 > 0x08) return fail("a register that is none of ours"), false;
        return true;
    }

    uint32_t &place(Block block, uint32_t offset) const { return block == Block::gpio ? fGPIO[offset / 4] : fPins[offset / 4]; }

    uint32_t own(Block block, uint32_t offset) const {
        uint32_t bits = 0;
        if (block == Block::gpio) return offset / 0x20 * 0x20 == fRow.bank ? 1u << fRow.bit : 0;
        if (offset == fRow.functionOffset) bits |= 0xfu << fRow.functionShift;
        if (offset == fRow.pullOffset) bits |= 0x3u << fRow.pullShift;
        return bits;
    }

    const Layout fLayout;
    const Row &fRow;
    const Nature fNature;
    uint32_t fOutside;
    mutable uint32_t fPins[12], fGPIO[16];
    mutable const uint32_t *fRead = nullptr;
    mutable uint32_t fValue = 0;
    bool fWatches = false;
    Shown fBefore = {}, fAfter = {};
};

// Every value that a pin's bits can have, also the ones without a name.
constexpr uint32_t kStates = 16 * 4 * 2 * 2;
constexpr State stateAt(uint32_t index) {
    return { uint8_t(index >> 4), uint8_t(index >> 2 & 3), (index & 2) != 0, (index & 1) != 0 };
}

bool same(const State &a, const State &b) {
    return a.function == b.function && a.pull == b.pull && a.input == b.input && a.level == b.level;
}

NSString *text(const State &s) {
    return [NSString stringWithFormat:@"function %u pull %u %s level %u", s.function, s.pull, s.input ? "input" : "output", s.level];
}

} // namespace

@interface WirelessPinsTests : XCTestCase
@end

@implementation WirelessPinsTests

- (void)setUp {
    self.continueAfterFailure = NO;
}

// Calls the body for each layout, pin, pattern and nature.
- (void)onEveryPin:(void (^)(Layout layout, const Row &row, uint32_t pattern, Nature nature))body {
    for (Layout layout : kLayouts)
        for (const Row &row : rows(layout))
            for (uint32_t pattern : kPatterns)
                for (Nature nature : kNatures) body(layout, row, pattern, nature);
}

- (void)testTheBlocks {
    XCTAssertEqual(kPinsAddress, 0x107d504100ull);
    XCTAssertEqual(kPinsLength, 0x30ull);
    XCTAssertEqual(kGPIOAddress, 0x107d508500ull);
    XCTAssertEqual(kGPIOLength, 0x40ull);
    XCTAssertEqual(kData, 0x04u);
    XCTAssertEqual(kInput, 0x08u);
    XCTAssertEqual(int(Pull::none), 0);
    XCTAssertEqual(int(Pull::down), 1);
    XCTAssertEqual(int(Pull::up), 2);
}

- (void)testWhichPinsAreOurs {
    XCTAssertEqual(kFirst, 24u);
    XCTAssertEqual(kLast, 35u);
    XCTAssertEqual(kCount, 12u);
    for (uint64_t line = 0; line < 200; line++) XCTAssertEqual(isOurs(line), line >= 24 && line <= 35, @"%llu", line);
    XCTAssertFalse(isOurs(0x100000018ull));                   // 24 in its lower half
    XCTAssertFalse(isOurs(~0ull));
}

- (void)testTheTable {
    for (Layout layout : kLayouts) {
        uint32_t line = 24;
        for (const Row &row : rows(layout)) {
            XCTAssertEqual(row.line, line++);
            const Field function = functionField(layout, row.line), pull = pullField(layout, row.line);
            XCTAssertEqual(function.offset, row.functionOffset, @"layout %d, %u", int(layout), row.line);
            XCTAssertEqual(function.shift, row.functionShift, @"layout %d, %u", int(layout), row.line);
            XCTAssertEqual(function.mask, 0xfu);
            XCTAssertEqual(pull.offset, row.pullOffset, @"layout %d, %u", int(layout), row.line);
            XCTAssertEqual(pull.shift, row.pullShift, @"layout %d, %u", int(layout), row.line);
            XCTAssertEqual(pull.mask, 0x3u);
            XCTAssertEqual(number(layout, row.line, Function::gpio), 0);
            XCTAssertEqual(number(layout, row.line, Function::uart), row.uart, @"layout %d, %u", int(layout), row.line);
            XCTAssertEqual(number(layout, row.line, Function::sdio), row.sdio, @"layout %d, %u", int(layout), row.line);
        }
    }
}

- (void)testAPinThatIsNotOursIsLeftAlone {
    for (Layout layout : kLayouts) {
        Board board(layout, rows(layout)[0], 0x1e4b7d29, kNatures[0]);
        const Pins<Board> pins(board, layout);
        for (uint32_t line : { 0u, 1u, 23u, 36u, 53u, 56u, 64u, ~0u }) {
            XCTAssertEqual(functionField(layout, line).mask, 0u);
            XCTAssertEqual(pullField(layout, line).mask, 0u);
            for (Function function : kFunctions) {
                XCTAssertEqual(number(layout, line, function), kNoFunction);
                XCTAssertFalse(pins.set(line, function, Pull::up));
            }
            pins.drive(line, true);
            pins.restore(line, { 1, 2, true, true });
            pins.restore(line, { 0, 1, false, true });
            XCTAssertTrue(same(pins.state(line), State {}));
        }
        XCTAssertEqual(board.reads + board.writes, 0u);
    }
}

- (void)testState {
    [self onEveryPin:^(Layout layout, const Row &row, uint32_t pattern, Nature nature) {
        for (uint32_t index = 0; index < kStates; index++) {
            Board board(layout, row, pattern, nature);
            State expected = stateAt(index);
            board.put(expected);
            if (expected.input && nature.readsOutside) expected.level = board.outside();
            const State state = Pins<Board>(board, layout).state(row.line);
            XCTAssertTrue(same(state, expected), @"%u: %@ and not %@", row.line, text(state), text(expected));
            XCTAssertTrue(board.mistake == nullptr, @"%u: %s", row.line, board.mistake);
            XCTAssertEqual(board.writes, 0u);
        }
    }];
}

- (void)testSet {
    [self onEveryPin:^(Layout layout, const Row &row, uint32_t pattern, Nature nature) {
        for (uint32_t index = 0; index < kStates; index++)
            for (Function function : kFunctions)
                for (Pull pull : kPulls) {
                    Board board(layout, row, pattern, nature);
                    const State before = stateAt(index);
                    board.put(before);
                    Board expected = board;
                    const int wanted = function == Function::gpio ? 0 : function == Function::uart ? row.uart : row.sdio;
                    if (wanted >= 0) expected.put({ uint8_t(wanted), uint8_t(pull), before.input, before.level });

                    XCTAssertEqual(Pins<Board>(board, layout).set(row.line, function, pull), wanted >= 0);
                    XCTAssertTrue(board.mistake == nullptr, @"%u: %s", row.line, board.mistake);
                    XCTAssertTrue(board == expected, @"%u: %@", row.line, text(board.now()));
                    if (wanted < 0) {
                        XCTAssertEqual(board.writes, 0u);
                    } else {
                        XCTAssertEqual(board.writes, 2u);
                        XCTAssertTrue(board.pullWrite != 0 && board.pullWrite < board.functionWrite, @"the pull comes first");
                    }
                }
    }];
}

- (void)testDrive {
    [self onEveryPin:^(Layout layout, const Row &row, uint32_t pattern, Nature nature) {
        for (uint32_t index = 0; index < kStates; index++)
            for (bool high : { false, true }) {
                Board board(layout, row, pattern, nature);
                const State before = stateAt(index), end = { before.function, before.pull, false, high };
                board.put(before);
                Board expected = board;
                expected.put(end);
                board.watch(end);

                Pins<Board>(board, layout).drive(row.line, high);
                XCTAssertTrue(board.mistake == nullptr, @"%u, %@, to %d: %s", row.line, text(before), high, board.mistake);
                XCTAssertTrue(same(board.now(), end), @"%u: %@", row.line, text(board.now()));
                if (!nature.readsOutside) XCTAssertTrue(board == expected);
            }
    }];
}

// Every state to every other. What a function that gives way to another one does with its pin in between nobody can know: some
// functions drive and some listen. The model has them all do the same.
- (void)testRestore {
    [self onEveryPin:^(Layout layout, const Row &row, uint32_t pattern, Nature nature) {
        for (uint32_t from = 0; from < kStates; from++)
            for (uint32_t to = 0; to < kStates; to++) {
                Board board(layout, row, pattern, nature);
                const State end = stateAt(to);
                board.put(stateAt(from));
                Board expected = board;
                expected.put(end);
                board.watch(end);

                Pins<Board>(board, layout).restore(row.line, end);
                if (board.mistake) XCTFail(@"%u, %@ to %@: %s", row.line, text(stateAt(from)), text(end), board.mistake);
                if (!same(board.now(), end)) XCTFail(@"%u, %@ to %@: %@", row.line, text(stateAt(from)), text(end), text(board.now()));
                if (!nature.readsOutside && !(board == expected)) XCTFail(@"%u: another bit changed", row.line);
            }
    }];
}

// A driver's way: look, drive high, make it a GPIO, give it back.
- (void)testThereAndBack {
    [self onEveryPin:^(Layout layout, const Row &row, uint32_t pattern, Nature nature) {
        for (uint32_t index = 0; index < kStates; index++) {
            Board board(layout, row, pattern, nature);
            const Pins<Board> pins(board, layout);
            board.put(stateAt(index));
            const State before = pins.state(row.line);
            pins.drive(row.line, true);
            XCTAssertTrue(pins.set(row.line, Function::gpio, Pull::none));
            XCTAssertTrue(board.shown() == (Shown { Shown::driven, 1 }));
            pins.restore(row.line, before);
            XCTAssertTrue(same(board.now(), before), @"%u: %@", row.line, text(board.now()));
            XCTAssertTrue(board.mistake == nullptr, @"%u: %s", row.line, board.mistake);
        }
    }];
}

@end
