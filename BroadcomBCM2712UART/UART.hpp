//
//  UART.hpp
//  BroadcomBCM2712UART
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The BCM2712's "uarta", to which the Pi 5's Bluetooth chip is wired: an 8250 with FIFOs and automatic flow control, 8N1 with RTS and CTS. Its registers,
//  a queue each way, and an examination in loopback, where nothing goes to the wire.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac against a model. `Registers` is any type with `uint32_t read(uint32_t number)
//  const` and `void write(uint32_t number, uint32_t value) const`; numbers are the 8250's, 0 to 7. `Time` has `uint64_t nanoseconds()` and
//  `void delay(uint32_t microseconds)`. The caller sees to it that only one of Port's functions runs at a time.
//
//  Where each value comes from is in Documents/BroadcomBCM2712UART.md, "Sources".
//

#ifndef UART_hpp
#define UART_hpp

#include <stdint.h>
#include "UARTCalls.hpp"

namespace UART {

enum Register : uint32_t {
    kData = 0, kEnable = 1, kCause = 2, kFIFO = 2, kLine = 3, kModem = 4, kLineStatus = 5, kModemStatus = 6,       // cause is read, FIFO written
    kDivisorLow = 0, kDivisorHigh = 1,                                                                          // while kLine has kDivisorAccess
};
enum : uint32_t {
    kReceived = 1 << 0, kSendRoom = 1 << 1,                                                                     // kEnable
    kNoCause = 1 << 0, kCauseMask = 0xf, kCauseModem = 0x0, kCauseRoom = 0x2, kCauseTimeout = 0xc,              // kCause
    kFIFOOn = 1 << 0, kClearReceived = 1 << 1, kClearSend = 1 << 2, kHalfFull = 2 << 6,                         // kFIFO
    k8N1 = 3, kDivisorAccess = 1 << 7,                                                                          // kLine
    kRTS = 1 << 1, kInterruptOut = 1 << 3, kLoopback = 1 << 4, kAutomatic = 1 << 5,                             // kModem
    kReady = 1 << 0, kOverrun = 1 << 1, kFraming = 1 << 3, kBreak = 1 << 4, kSendEmpty = 1 << 5, kAllSent = 1 << 6,     // kLineStatus
    kCTS = 1 << 4,                                                                                              // kModemStatus
};

/// Of the clock, with 16 samples for a bit. 0: no divisor gives this rate within 2 percent.
constexpr uint32_t divisor(uint32_t clock, uint32_t rate)
{
    if (rate == 0) {
        return 0;
    }
    const uint64_t samples = 16ull * rate, by = (clock + samples / 2) / samples, got = by * samples;            // got / by is what the clock had to be
    const uint64_t off = got > clock ? got - clock : clock - got;
    return by > 0xffff || off * 50 > clock ? 0 : static_cast<uint32_t>(by);
}

/// Within 3 percent: a receiver that begins anew with each byte can still read it.
constexpr bool isNear(uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) * 100ull <= b * 3ull; }

/// Bytes in their order. `Size` is a power of two.
template <uint32_t Size>
class Queue
{
    static_assert((Size & (Size - 1)) == 0);

public:
    uint32_t count() const { return _in - _out; }
    uint32_t room() const { return Size - count(); }
    void put(uint8_t byte) { _bytes[_in++ % Size] = byte; }
    uint8_t take() { return _bytes[_out++ % Size]; }
    void clear() { _out = _in; }

private:
    uint8_t _bytes[Size];
    uint32_t _in = 0, _out = 0;
};

/// The registers as somebody else left them.
struct Found {
    uint32_t enable, cause, line, modem, lineStatus, modemStatus, divisor;
};

/// What the UART can do, seen in loopback.
struct Examination {
    bool there;                 ///< Bytes come back as they were sent
    uint32_t receiveDepth;      ///< Bytes that its FIFOs hold. 16 if that could not be seen: an 8250 with FIFOs has no less
    uint32_t sendDepth;
    uint32_t clock;             ///< Hz, from the time that bytes take. 0: not seen
    bool automatic;             ///< It has the bit with which it stops sending when CTS goes off, and turns RTS off when its FIFO fills
    bool modemLines;            ///< CTS follows RTS
    bool holds;                 ///< With automatic flow control on, RTS can still be turned off, and on again: as far as loopback shows it
    bool roomInTime;            ///< The interrupt for more bytes comes when the FIFO to send is empty, not before
};

template <class Registers>
class Port
{
public:
    static constexpr uint32_t kReceiveSize = 16384, kSendSize = 4096;
    static constexpr uint32_t kLeastDepth = 16, kMostDepth = 256;

    Port(const Registers &registers, uint32_t clock) : _registers(registers), _clock(clock) { }

    // MARK: Before it is used

    /// Reads all of them once. The divisor is behind a bit that must be set and put back.
    Found found() const
    {
        Found f = {};
        f.line = _registers.read(kLine);
        f.enable = _registers.read(kEnable);
        f.modem = _registers.read(kModem);
        f.cause = _registers.read(kCause);
        f.lineStatus = _registers.read(kLineStatus);
        f.modemStatus = _registers.read(kModemStatus);
        _registers.write(kLine, f.line | kDivisorAccess);
        f.divisor = (_registers.read(kDivisorLow) & 0xff) | (_registers.read(kDivisorHigh) & 0xff) << 8;
        _registers.write(kLine, f.line);
        return f;
    }

    /// Looks what the UART is, for some 60 ms. Not while it is open. It is quiet afterwards, as after close().
    template <class Time>
    Examination examine(Time &time)
    {
        Examination e = { false, kLeastDepth, kLeastDepth, 0, false, false, false, false };
        quiet();
        setDivisor(divisor(_clock, kSlow));
        loop(0);
        e.there = echoes(time);
        if (e.there) {
            e.modemLines = follows(0);
            e.holds = follows(kAutomatic);
            for (unsigned turn = 0; turn < 20 && !isNear(e.clock, _clock); turn++) {    // a busy processor measures wrong now and then
                e.clock = measureClock(time);
            }
            e.receiveDepth = measureReceiver(time);
            e.sendDepth = measureSender(time);
            // The slower of the two clocks: one that was measured far too fast would leave no time to look
            e.roomInTime = tellsInTime(time, e.sendDepth, e.clock != 0 && e.clock < _clock ? e.clock : _clock);
            e.automatic = hasAutomatic();
        }
        loop(0);
        (void)await(time, kAllSent, 2);                         // what has not come back must not end on the wire
        quiet();
        _depth = e.sendDepth;
        _holds = e.holds;
        return e;
    }

    // MARK: In use

    /// 8N1 with RTS and CTS, both queues empty. False: the clock cannot make this rate, and nothing was changed.
    bool open(uint32_t rate)
    {
        const uint32_t by = divisor(_clock, rate);
        if (by == 0) {
            return false;
        }
        quiet();
        _in.clear();
        _out.clear();
        _events = 0;
        _counters = {};
        _causeless = _breaks = 0;
        _sending = _wantsRoom = _failed = false;
        setDivisor(by);
        _rate = rate;
        (void)_registers.read(kLineStatus);                     // what was there before is not ours to count
        (void)_registers.read(kModemStatus);
        _registers.write(kModem, kRTS | kAutomatic | kInterruptOut);
        enable(kReceived);                                      // not for errors: they come with their bytes, and an overrun with a full FIFO
        return true;
    }

    void close() { quiet(); _rate = 0; }

    /// RTS off until told otherwise, or as after open(). The other flow control stays: we send only while CTS is on. False: this UART cannot do it.
    bool hold(bool off)
    {
        if (_holds) {
            _registers.write(kModem, (off ? 0 : kRTS) | kAutomatic | kInterruptOut);
        }
        return _holds;
    }

    /// Nothing is on its way out. Before open(): a byte from an earlier use would change its rate in the middle.
    bool idle() { return lineStatus() & kAllSent; }

    /// Its interrupt did not end, or it had one break after the other. It takes and sends nothing until it is opened again.
    bool failed() const { return _failed; }

    /// At an interrupt: takes what has come, sends on what waits. Each cause goes away by that. False: it does not, or interrupts come again and again
    /// without one, as with a wrong number in the device tree. The UART is silenced then, and the caller must switch the interrupt off, which would
    /// keep a processor busy for ever.
    bool service()
    {
        const uint64_t start = moved();
        for (unsigned idle = 0; idle < kPatience && !_failed;) {
            const uint32_t cause = _registers.read(kCause) & kCauseMask;
            if (cause & kNoCause) {
                if (++_causeless < kMostCauseless) {
                    return true;
                }
                break;
            }
            _causeless = 0;
            const uint64_t before = moved();
            pull();
            push();
            if (moved() == before) {
                idle++;
                if (cause == kCauseModem) {
                    (void)_registers.read(kModemStatus);
                } else if (cause == kCauseTimeout && idle > kPatience / 2 && !(lineStatus() & kReady)) {
                    (void)_registers.read(kData);               // some UARTs say so without a byte, until one is read. Not at once: one may be coming
                }
            } else if (moved() - start >= kMostAtOnce) {
                return !_failed;                                // the interrupt comes again; others need this processor too
            } else {
                idle = 0;
            }
        }
        fail();
        return false;
    }

    /// Returns how many of the bytes it took: all, or as many as there was room for. kUARTRoom comes then.
    uint32_t send(const uint8_t *bytes, uint32_t length)
    {
        if (_failed) {
            return 0;
        }
        const uint32_t taken = length < _out.room() ? length : _out.room();
        for (uint32_t i = 0; i < taken; i++) {
            _out.put(bytes[i]);
        }
        _wantsRoom |= taken < length;
        push();
        return taken;
    }

    /// Returns how many bytes it gave.
    uint32_t receive(uint8_t *out, uint32_t room)
    {
        const uint32_t given = room < _in.count() ? room : _in.count();
        for (uint32_t i = 0; i < given; i++) {
            out[i] = _in.take();
        }
        if (_held && !_failed && _in.count() <= kReceiveSize / 2) {
            pull();                                             // the FIFO stood full, and the other side waits
        }
        return given;
    }

    enum class Change { done, busy, impossible, failed };

    /// On: no interrupt and no event but kUARTFailed until it is off again, whatever else is called; then all that waits is told. What is given to be sent
    /// meanwhile stays in the queue. Busy as long as something is to be sent from before: nobody would fill the FIFO again.
    Change setQuiet(bool on)
    {
        if (on == _isQuiet || _failed) {
            _isQuiet = on && _isQuiet;
            return _failed ? Change::failed : Change::done;
        }
        if (on) {
            if (_out.count() != 0 || !(lineStatus() & kAllSent)) {
                return Change::busy;
            }
            _isQuiet = true;
            enable(0);
        } else {
            _isQuiet = false;
            pull();                                             // a few bytes that have stood in the FIFO for long may bring no interrupt any more
            if (_in.count() != 0) {
                _events |= kUARTReceived;                       // also for what was there before: nobody has to remember
            }
            if (!_failed) {
                push();
            }
        }
        return _failed ? Change::failed : Change::done;
    }
    bool isQuiet() const { return _isQuiet; }

    /// Only while it is quiet: first from the queue, then from the FIFO, and no register is written. Returns how many bytes it gave. Fewer than there was
    /// room for: the FIFO is empty, or had breaks.
    uint32_t look(uint8_t *out, uint32_t room)
    {
        const uint32_t most = room < kUARTLookMost ? room : kUARTLookMost;
        uint32_t given = 0;
        while (given < most && _in.count() != 0) {
            out[given++] = _in.take();
        }
        for (uint32_t n = given; n < most && !_failed && next([&](uint8_t byte) { out[given++] = byte; }); n++) { }
        return given;
    }

    /// Busy as long as something is to be sent: a byte would leave with half of each rate.
    Change setRate(uint32_t rate)
    {
        const uint32_t by = divisor(_clock, rate);
        if (by == 0) {
            return Change::impossible;
        }
        if (_failed) {
            return Change::failed;
        }
        if (_out.count() != 0 || !(lineStatus() & kAllSent)) {
            return Change::busy;
        }
        if (!_held) {
            pull();                                             // what has come stays in any case; this is so that nothing piles up meanwhile
        }
        setDivisor(by);
        _rate = rate;
        return Change::done;
    }

    void flushReceived()
    {
        _in.clear();
        _registers.write(kFIFO, kFIFOOn | kHalfFull | kClearReceived);
        _broken = false;
        if (!_failed) {
            pull();
        }
    }

    void flushSend()
    {
        _out.clear();
        _registers.write(kFIFO, kFIFOOn | kHalfFull | kClearSend);
        if (!_failed) {
            push();
        }
    }

    /// kUART..., what has happened since the last call. That all was sent is not told if more has been given since: it will be told again.
    uint32_t takeEvents()
    {
        const uint32_t told = events();
        _events &= ~told;
        return _out.count() != 0 || _sending ? told & ~kUARTSent : told;
    }
    uint32_t events() const { return _isQuiet ? _events & kUARTFailed : _events; }

    UARTState state()
    {
        const bool gone = lineStatus() & kAllSent;
        UARTState s = _counters;
        s.rate = _rate;
        s.clearToSend = (_registers.read(kModemStatus) & kCTS) != 0;
        s.receiveWaiting = _in.count();
        s.sendWaiting = _out.count() != 0 ? _out.count() : gone ? 0 : 1;
        return s;
    }

private:
    static constexpr uint32_t kSlow = 115200;                   // for the examination: a processor is much faster than a byte
    static constexpr unsigned kPatience = 32, kMostCauseless = 1000, kMostBreaks = 1000;
    static constexpr uint32_t kMostAtOnce = 2 * kMostDepth;     // bytes in one call: a UART that always has one more must not keep the processor

    uint64_t moved() const { return _counters.received + _counters.sent; }

    void fail()
    {
        enable(0);
        _failed = true;
        _events |= kUARTFailed;
    }

    void enable(uint32_t interrupts)
    {
        interrupts = _isQuiet ? 0 : interrupts;                 // pull() and push() say anew what they want once that is over
        if (interrupts != _enabled) {
            _enabled = interrupts;
            _registers.write(kEnable, interrupts);
        }
    }

    /// No interrupts, RTS off, nothing in the FIFOs, no loopback. For a port that is closed; setQuiet() is for an open one.
    void quiet()
    {
        _registers.write(kLine, k8N1);                          // first: until here the first two registers may be the divisor's
        _registers.write(kEnable, 0);
        _enabled = 0;
        _registers.write(kFIFO, kFIFOOn | kHalfFull | kClearReceived | kClearSend);
        _registers.write(kModem, 0);                            // after that: with it a loopback ends, and what was still to be sent would go to the wire
        _held = _broken = _isQuiet = false;
    }

    void setDivisor(uint32_t by)
    {
        _registers.write(kLine, k8N1 | kDivisorAccess);
        _registers.write(kDivisorLow, by & 0xff);
        _registers.write(kDivisorHigh, by >> 8);
        _registers.write(kLine, k8N1);
    }

    /// Reading takes the errors away, so this is the only place that reads it while the UART is open.
    uint32_t lineStatus()
    {
        const uint32_t status = _registers.read(kLineStatus);
        if (status & kOverrun) {
            _counters.overruns++;
            _events |= kUARTOverrun;
        }
        if (status & kBreak) {
            _counters.breaks++;
            _broken = true;
        } else if (status & kFraming) {
            _counters.framingErrors++;
        }
        return status;
    }

    /// Takes one byte from the FIFO and gives it to `give`. False: there is none, or there is no end to the breaks.
    template <class Give>
    bool next(Give give)
    {
        if (!(lineStatus() & kReady)) {
            return false;
        }
        const auto byte = static_cast<uint8_t>(_registers.read(kData));
        _counters.received++;
        if (!_broken) {                                         // a break's byte is the UART's own
            give(byte);
            _breaks = 0;
        } else if (++_breaks >= kMostBreaks) {                  // no line does that: the registers read as ones, or the other side is dead
            fail();
            return false;
        }
        _broken = false;
        return true;
    }

    /// From the FIFO into the queue. With the queue full the rest stays in the FIFO: that turns RTS off, and the other side stops.
    void pull()
    {
        const auto keep = [&](uint8_t byte) {
            _in.put(byte);
            _events |= kUARTReceived;
        };
        for (uint32_t n = 0; n < kMostAtOnce && _in.room() != 0 && next(keep); n++) { }
        if (_failed) {
            return;
        }
        _held = _in.room() == 0;
        enable(_held ? _enabled & ~kReceived : _enabled | kReceived);
    }

    /// From the queue into the FIFO, if that is empty; how far it is filled cannot be seen.
    void push()
    {
        if (_isQuiet) {                                         // no half packets. _sending, so that the end is told later even if a flush comes first
            _sending |= _out.count() != 0;
            return;
        }
        if ((_out.count() != 0 || _sending) && (lineStatus() & kSendEmpty)) {
            uint32_t n = 0;
            for (; n < _depth && _out.count() != 0; n++) {
                _registers.write(kData, _out.take());
            }
            _counters.sent += n;
            if (n == 0) {
                _events |= kUARTSent;
            }
            _sending = n != 0;
        }
        if (_wantsRoom && _out.room() >= kSendSize / 2) {
            _wantsRoom = false;
            _events |= kUARTRoom;
        }
        enable(_out.count() != 0 || _sending ? _enabled | kSendRoom : _enabled & ~kSendRoom);
    }

    // MARK: The examination, in loopback

    void loop(uint32_t modem) const
    {
        _registers.write(kModem, kLoopback | modem);
        _registers.write(kFIFO, kFIFOOn | kHalfFull | kClearReceived | kClearSend);
        (void)_registers.read(kLineStatus);
    }

    /// Waits for `bits` of the line status, at most so many bytes' time at half the clock that it should have. Returns all that it saw.
    template <class Time>
    uint32_t await(Time &time, uint32_t bits, uint32_t bytes) const
    {
        uint32_t seen = 0;
        const uint64_t end = time.nanoseconds() + 2ull * bytes * 10 * 1'000'000'000 / kSlow;
        for (;;) {
            const bool over = time.nanoseconds() >= end;
            seen |= _registers.read(kLineStatus);
            if ((seen & bits) == bits || over) {
                return seen;
            }
        }
    }

    template <class Time>
    bool echoes(Time &time) const
    {
        constexpr uint8_t bytes[] = { 0x00, 0xff, 0x55, 0xaa, 0x1b };
        for (uint32_t byte : bytes) {
            _registers.write(kData, byte);
            if (!(await(time, kReady, 4) & kReady) || (_registers.read(kData) & 0xff) != byte) {
                return false;
            }
        }
        return true;
    }

    /// In loopback CTS is the UART's own RTS: on, off and on again, with `also` set all the time.
    bool follows(uint32_t also) const
    {
        const auto isOn = [&](uint32_t rts) -> bool {
            loop(rts | also);
            return _registers.read(kModemStatus) & kCTS;
        };
        return isOn(kRTS) && !isOn(0) && isOn(kRTS);
    }

    /// 14 bytes take longer than 4 by 100 bits, whatever happens at both ends.
    template <class Time>
    uint32_t measureClock(Time &time) const
    {
        uint64_t took[2] = {};
        for (unsigned turn = 0; turn < 2; turn++) {
            loop(0);
            const uint32_t bytes = turn == 0 ? 4 : 14;
            const uint64_t start = time.nanoseconds();
            for (uint32_t i = 0; i < bytes; i++) {
                _registers.write(kData, 0x55);
            }
            if (!(await(time, kAllSent, bytes + 2) & kAllSent)) {
                return 0;
            }
            took[turn] = time.nanoseconds() - start;
        }
        if (took[1] <= took[0]) {
            return 0;
        }
        const uint64_t clock = 100ull * 16 * divisor(_clock, kSlow) * 1'000'000'000 / (took[1] - took[0]);
        return clock > UINT32_MAX ? 0 : static_cast<uint32_t>(clock);
    }

    /// One byte after the other, none taken, until one is lost.
    template <class Time>
    uint32_t measureReceiver(Time &time) const
    {
        loop(0);
        for (uint32_t n = 1; n <= kMostDepth + 1; n++) {
            _registers.write(kData, 0);
            const uint32_t seen = await(time, kAllSent, 4);
            if (seen & kOverrun) {
                return powerOfTwo(n - 1);
            }
        }
        return kLeastDepth;
    }

    /// Many bytes at once, much faster than one leaves: those come back that found room, and the one that left at once.
    template <class Time>
    uint32_t measureSender(Time &time) const
    {
        for (unsigned turn = 0; turn < 5; turn++) {
            loop(0);
            const uint64_t start = time.nanoseconds();
            for (uint32_t i = 0; i < kMostDepth + 8; i++) {
                _registers.write(kData, i & 0xff);
            }
            const bool atOnce = time.nanoseconds() - start < 10ull * 1'000'000'000 / kSlow;
            uint32_t n = 0;
            while (n < kMostDepth + 8 && (await(time, kReady, 4) & kReady) && (_registers.read(kData) & 0xff) == (n & 0xff)) {
                n++;                                            // in their order: a FIFO that forgets the oldest is not as deep as it looks
            }
            if (atOnce && n > 1) {
                return powerOfTwo(n - 1);
            }
        }
        return kLeastDepth;
    }

    /// push() writes a whole FIFO's bytes at the interrupt for more, so that must not come while some are left. Two of three turns must be right: a
    /// processor may be called away.
    template <class Time>
    bool tellsInTime(Time &time, uint32_t depth, uint32_t clock) const
    {
        const uint64_t bit = 16ull * divisor(_clock, kSlow) * 1'000'000'000 / clock;
        unsigned right = 0;
        for (unsigned turn = 0; turn < 3; turn++) {
            loop(0);
            _registers.write(kEnable, kSendRoom);               // nobody listens to the interrupt yet
            (void)_registers.read(kCause);                      // it is empty now, too
            for (uint32_t i = 0; i < depth; i++) {
                _registers.write(kData, i);
            }
            const uint64_t end = time.nanoseconds() + 2ull * (depth + 2) * 10 * bit;
            bool told = false;
            while (!told && time.nanoseconds() < end) {
                told = (_registers.read(kCause) & kCauseMask) == kCauseRoom;
            }
            const uint64_t start = time.nanoseconds();
            const bool empty = _registers.read(kLineStatus) & kSendEmpty;
            _registers.write(kEnable, 0);
            if (told && !empty) {
                return false;
            }
            const bool gone = await(time, kAllSent, depth) & kAllSent;
            right += told && gone && time.nanoseconds() - start < 15 * bit;       // one byte is left, the one on its way
        }
        return right >= 2;
    }

    /// The bit for automatic flow control can be set, and cleared. A UART without it reads 0. What the bit does is not to be seen in loopback: there CTS is
    /// RTS as it was written, and nothing stops (the Pi's). At the pins it works.
    bool hasAutomatic() const
    {
        const auto stays = [&](uint32_t bit) -> bool {
            loop(kRTS | bit);
            return (_registers.read(kModem) & kAutomatic) == bit;
        };
        return stays(kAutomatic) && stays(0);
    }

    static uint32_t powerOfTwo(uint32_t n)
    {
        uint32_t depth = kLeastDepth;
        while (depth < kMostDepth && 2 * depth <= n) {
            depth *= 2;
        }
        return depth;
    }

    Registers _registers;
    uint32_t _clock;
    uint32_t _rate = 0;
    uint32_t _depth = kLeastDepth;                              // of the FIFO to send
    uint32_t _enabled = 0;                                      // interrupts
    uint32_t _events = 0;
    uint32_t _causeless = 0, _breaks = 0;                       // interrupts without a cause, and breaks, one after the other
    bool _broken = false;                                       // the next byte in the FIFO is a break's: the UART says so only once
    bool _held = false;                                         // the queue was full, what comes stays in the FIFO
    bool _sending = false;                                      // the FIFO was filled, and has not been seen empty since
    bool _wantsRoom = false;
    bool _isQuiet = false;
    bool _failed = false;
    bool _holds = false;                                        // RTS can be held off: seen in the examination
    UARTState _counters = {};
    Queue<kReceiveSize> _in;
    Queue<kSendSize> _out;
};

} // namespace UART

#endif /* UART_hpp */
