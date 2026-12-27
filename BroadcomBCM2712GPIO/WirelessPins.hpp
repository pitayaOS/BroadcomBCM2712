//
//  WirelessPins.hpp
//  BroadcomBCM2712GPIO
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What each pin of the Raspberry Pi 5's Wi-Fi and Bluetooth chip does: GPIO 24 to 35 of the BCM2712. A pin's function and
//  its pull are in the pin controller, its direction and its level in the GPIO block.
//
//  Where the facts are from:
//  - `pinctrl` in Raspberry Pi's `utils` (gpiochip_bcm2712.c, BSD-3-Clause, Copyright (c) 2023 Raspberry Pi Ltd.): the
//    functions and their numbers, the places of function and pull on C0 and D0, the numbers of the pulls.
//  - OpenBSD (bcmstbgpio.c and bcmstbpinctrl.c, ISC, Copyright (c) 2025 Mark Kettenis): the GPIO block with data at 0x04,
//    direction at 0x08 and 0x20 bytes for each 32 pins. For GPIO 28 and 30 to 35 it has the same places as `pinctrl`, for
//    30 to 35 also the same numbers.
//  - Measured on a Pi: the two addresses and lengths, and that the word at offset 0 of each bank reads 0. Neither source
//    names that word. Nothing here reads or writes it.
//

#ifndef WirelessPins_hpp
#define WirelessPins_hpp

#include <stdint.h>

namespace WirelessPins {

constexpr uint64_t kPinsAddress = 0x107d504100;
constexpr uint64_t kPinsLength = 0x30;                        // C0's; D0's ends at 0x20, and nothing here goes beyond that on D0
constexpr uint64_t kGPIOAddress = 0x107d508500;
constexpr uint64_t kGPIOLength = 0x40;

constexpr uint32_t kFirst = 24;
constexpr uint32_t kLast = 35;
constexpr uint32_t kCount = kLast - kFirst + 1;

enum class Block : uint8_t { pins, gpio };
enum class Layout : uint8_t { c0, d0 };                       // c0 is also C1's
enum class Function : uint8_t { gpio, sdio, uart };           // sdio: the chip's Wi-Fi, 30 to 35; uart: its Bluetooth, 24 to 27
enum class Pull : uint8_t { none, down, up };                 // the register's numbers

// The GPIO block: a bank for each 32 pins, a bit for each pin.
constexpr uint32_t kBankLength = 0x20;
constexpr uint32_t kData = 0x04;
constexpr uint32_t kInput = 0x08;                             // 1 is input

constexpr int kNoFunction = -1;
constexpr uint32_t kGPIOFunction = 0;                         // on every pin

constexpr bool isOurs(uint64_t line) {
    return line >= kFirst && line <= kLast;
}

// The function's number in the pin's field, or kNoFunction. The names taken from `pinctrl`, the same on C0 and D0:
//   uart: 24 UART_RTS_0, 25 UART_CTS_0, 26 UART_TXD_0, 27 UART_RXD_0
//   sdio: 30 SD2_CLK, 31 SD2_CMD, 32 SD2_DAT0, 33 SD2_DAT1, 34 SD2_DAT2, 35 SD2_DAT3
// GPIO 28 and 29 have neither; they are only GPIOs here.
constexpr int number(Layout layout, uint32_t line, Function function) {
    constexpr int8_t kUART[2][4] = { { 3, 4, 4, 4 }, { 4, 4, 4, 4 } };
    constexpr int8_t kSDIO[2][6] = { { 4, 4, 4, 3, 4, 3 }, { 1, 1, 1, 1, 1, 1 } };
    const uint32_t row = layout == Layout::d0 ? 1 : 0;

    if (!isOurs(line)) return kNoFunction;
    switch (function) {
        case Function::gpio: return int(kGPIOFunction);
        case Function::uart: return line <= 27 ? kUART[row][line - 24] : kNoFunction;
        case Function::sdio: return line >= 30 ? kSDIO[row][line - 30] : kNoFunction;
    }
    return kNoFunction;
}

struct Field {
    uint32_t offset, shift, mask;                             // the mask is not shifted
};

// Four bits for each pin, eight pins in a word. GPIO 24 begins a word on both. The mask is 0 for a pin that is not ours.
constexpr Field functionField(Layout layout, uint32_t line) {
    if (!isOurs(line)) return { 0, 0, 0 };
    const uint32_t place = line - kFirst;
    const uint32_t first = layout == Layout::d0 ? 0x08 : 0x0c;
    return { first + place / 8 * 4, place % 8 * 4, 0xf };
}

// Two bits for each pin, 15 pins in a word. GPIO 24 is the second in its word on C0 and the seventh on D0.
constexpr Field pullField(Layout layout, uint32_t line) {
    if (!isOurs(line)) return { 0, 0, 0 };
    const uint32_t place = line - kFirst + (layout == Layout::d0 ? 6 : 1);
    const uint32_t first = layout == Layout::d0 ? 0x14 : 0x24;
    return { first + place / 15 * 4, place % 15 * 2, 0x3 };
}

// All that the registers say of a pin. The level of an input may be the one from outside.
struct State {
    uint8_t function, pull;
    bool input, level;
};

// Registers: uint32_t read(Block, uint32_t offset) const; void write(Block, uint32_t offset, uint32_t value) const.
// Its writes have to arrive in the order they are made, also when one goes to the pin controller and the next to the GPIO block.
// Only one change at a time: the caller sees to that. A pin that is not ours is left alone, and its state is all zeros.
template <class Registers>
class Pins {
public:
    Pins(const Registers &registers, Layout layout) : fRegisters(registers), fLayout(layout) {}

    State state(uint32_t line) const {
        if (!isOurs(line)) return {};
        return {
            uint8_t(get(Block::pins, functionField(fLayout, line))),
            uint8_t(get(Block::pins, pullField(fLayout, line))),
            get(Block::gpio, bitField(kInput, line)) != 0,
            get(Block::gpio, bitField(kData, line)) != 0,
        };
    }

    // False, and nothing written, if the pin has no such function.
    bool set(uint32_t line, Function function, Pull pull) const {
        const int wanted = number(fLayout, line, function);
        if (wanted == kNoFunction) return false;
        putPull(line, uint32_t(pull));
        putFunction(line, uint32_t(wanted));
        return true;
    }

    // An output with this level. The pin's function stays, so this can come before it becomes a GPIO.
    void drive(uint32_t line, bool high) const {
        if (!isOurs(line)) return;
        // The level first: an input does not show it yet. It is written even if it reads right, since that may be the level from outside.
        putLevel(line, high);
        putInput(line, false);
    }

    // Back to such a state. The order is such that the pin shows only what it shows now or what it will show in the end:
    // the pull is seen while nothing drives the pin, direction and level only while the pin is a GPIO.
    void restore(uint32_t line, const State &state) const {
        if (!isOurs(line)) return;
        if (state.function != kGPIOFunction) {
            // An input's pull waits for the function, which may drive the pin. Behind an output the pull comes first, unseen.
            const bool isInput = get(Block::pins, functionField(fLayout, line)) == kGPIOFunction
                && get(Block::gpio, bitField(kInput, line)) != 0;
            if (!isInput) putPull(line, state.pull);
            putFunction(line, state.function);
            if (isInput) putPull(line, state.pull);
            putInput(line, state.input);
            putLevel(line, state.level);
        } else if (state.input) {
            // The level comes after the direction: an output would show it.
            putPull(line, state.pull);
            putInput(line, true);
            putLevel(line, state.level);
            putFunction(line, kGPIOFunction);
        } else {
            // The pull comes last, when the output hides it.
            putLevel(line, state.level);
            putInput(line, false);
            putFunction(line, kGPIOFunction);
            putPull(line, state.pull);
        }
    }

private:
    static constexpr Field bitField(uint32_t offset, uint32_t line) {
        return { line / 32 * kBankLength + offset, line % 32, 1 };
    }

    uint32_t get(Block block, const Field &field) const {
        return fRegisters.read(block, field.offset) >> field.shift & field.mask;
    }

    // Every write of this file is here: only the field's bits change.
    void put(Block block, const Field &field, uint32_t value) const {
        const uint32_t others = fRegisters.read(block, field.offset) & ~(field.mask << field.shift);
        fRegisters.write(block, field.offset, others | (value & field.mask) << field.shift);
    }

    void putFunction(uint32_t line, uint32_t function) const { put(Block::pins, functionField(fLayout, line), function); }
    void putPull(uint32_t line, uint32_t pull) const { put(Block::pins, pullField(fLayout, line), pull); }
    void putInput(uint32_t line, bool input) const { put(Block::gpio, bitField(kInput, line), input); }
    void putLevel(uint32_t line, bool high) const { put(Block::gpio, bitField(kData, line), high); }

    const Registers &fRegisters;
    const Layout fLayout;
};

} // namespace WirelessPins

#endif /* WirelessPins_hpp */
