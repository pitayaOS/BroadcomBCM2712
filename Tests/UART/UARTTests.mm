//
//  UARTTests.mm
//  BroadcomBCM2712UART
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs UART.hpp on the Mac against UARTModel.hpp, which has the time that bytes take, an interrupt line, flow control and a chip at the other end.
//

#import <XCTest/XCTest.h>
#include <memory>
#include <random>
#include <vector>
#include "../../BroadcomBCM2712UART/UART.hpp"
#include "UARTModel.hpp"

namespace {

using Bytes = std::vector<uint8_t>;

struct Registers {
    UARTModel *model;
    uint32_t read(uint32_t r) const { return model->read(r); }
    void write(uint32_t r, uint32_t value) const { model->write(r, value); }
};
using Port = UART::Port<Registers>;

/// The model's time; now and then the processor is called away for `away` ns.
struct Time {
    UARTModel &model;
    uint64_t away = 0;
    unsigned every = 7, once = 0, calls = 0;        // once: only at this call
    unsigned until = ~0u;                           // from this call on it stays
    uint64_t nanoseconds()
    {
        calls++;
        if (away && calls < until && (once ? calls == once : calls % every == 0)) { model.run(away); }
        return model.now;
    }
    void delay(uint32_t microseconds) { model.run(1000ull * microseconds); }
};

struct Rig {
    UARTModel model;
    std::unique_ptr<Port> port;
    uint32_t events = 0;
    unsigned interrupts = 0;
    uint64_t longest = 0;                           // ns in one service()

    explicit Rig(uint32_t rate = 0)
    {
        port = std::make_unique<Port>(Registers{ &model }, 96'000'000);
        if (rate) {
            Time time{ model };
            port->examine(time);
            port->open(rate);
            model.peerRate = rate;
        }
    }

    /// `latency` ns pass between an interrupt and service().
    void run(uint64_t ns, uint64_t latency = 2000)
    {
        for (const uint64_t end = model.now + ns; model.now < end;) {
            if (model.interrupt()) {
                model.run(latency);
                const uint64_t start = model.now;
                const bool good = port->service();
                longest = std::max(longest, model.now - start);
                interrupts++;
                events |= port->takeEvents();
                if (!good) { return; }
            } else {
                model.run(500);
            }
        }
    }
    Bytes receive(uint32_t room = 1 << 20)
    {
        Bytes bytes(room);
        bytes.resize(port->receive(bytes.data(), room));
        return bytes;
    }
    uint32_t send(const Bytes &bytes) { return port->send(bytes.data(), static_cast<uint32_t>(bytes.size())); }
    void comes(const Bytes &bytes) { model.toUs.insert(model.toUs.end(), bytes.begin(), bytes.end()); }
};

Bytes random(size_t size, uint32_t seed)
{
    std::mt19937 generator(seed);
    Bytes bytes(size);
    for (auto &byte : bytes) { byte = static_cast<uint8_t>(generator()); }
    return bytes;
}

} // namespace

@interface UARTTests : XCTestCase
@end

@implementation UARTTests

#define NO_VIOLATIONS(rig) XCTAssertEqual((rig).model.violations.size(), 0u, "%s", (rig).model.violations.empty() ? "" : (rig).model.violations[0].c_str())

- (void)testDivisor
{
    XCTAssertEqual(UART::divisor(96'000'000, 115200), 52u);
    XCTAssertEqual(UART::divisor(96'000'000, 3'000'000), 2u);
    XCTAssertEqual(UART::divisor(96'000'000, 6'000'000), 1u);
    XCTAssertEqual(UART::divisor(96'000'000, 1'000'000), 6u);
    XCTAssertEqual(UART::divisor(96'000'000, 9600), 625u);
    XCTAssertEqual(UART::divisor(96'000'000, 19200), 313u);
    XCTAssertEqual(UART::divisor(96'000'000, 1'020'000), 6u);
    XCTAssertEqual(UART::divisor(48'000'000, 3'000'000), 1u);
    for (uint32_t impossible : { 0u, 50u, 921'600u, 2'400'000u, 4'000'000u, 5'000'000u, 7'000'000u, 12'000'000u, 96'000'000u, ~0u }) {
        XCTAssertEqual(UART::divisor(96'000'000, impossible), 0u, "%u", impossible);
    }
}

- (void)testFoundChangesNothing
{
    Rig rig;
    const UART::Found found = rig.port->found();
    XCTAssertEqual(found.divisor, 0x1234u);
    XCTAssertEqual(found.line, 0x1bu);
    XCTAssertEqual(found.enable, 5u);
    XCTAssertEqual(found.modem, 2u);
    XCTAssertEqual(rig.model.read(3), 0x1bu);
    XCTAssertEqual(rig.model.writes[0] + rig.model.writes[1] + rig.model.writes[2] + rig.model.writes[4], 0u);
    NO_VIOLATIONS(rig);
}

- (void)testExamination
{
    for (uint32_t depth : { 16u, 32u, 64u, 128u, 256u }) {
        for (uint32_t clock : { 96'000'000u, 48'000'000u, 100'000'000u }) {
            for (bool automatic : { true, false }) {
                for (uint64_t away : { 0ull, 30'000ull }) {
                    Rig rig;
                    rig.model.depth = rig.model.sendDepth = depth;
                    rig.model.clock = clock;
                    rig.model.automatic = automatic;
                    rig.model.reassertsAtEmpty = depth != 64;
                    rig.model.loopbackShowsIt = depth == 128;
                    Time time{ rig.model, away };
                    const auto start = rig.model.now;
                    const auto seen = rig.port->examine(time);
                    XCTAssertTrue(seen.there && seen.modemLines && seen.roomInTime, "depth %u, clock %u, away %llu", depth, clock, away);
                    XCTAssertEqual(UART::isNear(seen.clock, 96'000'000), clock == 96'000'000);
                    XCTAssertEqual(seen.receiveDepth, depth);
                    XCTAssertEqual(seen.sendDepth, depth);
                    XCTAssertTrue(seen.holds, "depth %u, clock %u, away %llu", depth, clock, away);
                    XCTAssertEqual(seen.automatic, automatic, "depth %u, clock %u, away %llu", depth, clock, away);
                    XCTAssertEqualWithAccuracy(seen.clock / 1e6, clock / 1e6, away ? 5 : 0.5);
                    XCTAssertTrue(rig.model.fromUs.empty() && rig.model.garbled == 0, "nothing goes to the wire");
                    XCTAssertEqual(rig.model.modemControl(), 0u);
                    XCTAssertFalse(rig.model.interrupt());
                    XCTAssertLessThan(rig.model.now - start, 500'000'000ull);
                    NO_VIOLATIONS(rig);
                }
            }
        }
    }
}

/// The processor is called away once, at any moment, for longer than a FIFO takes to empty.
- (void)testExaminationWithOneInterruption
{
    Rig calm;
    Time time{ calm.model };
    calm.port->examine(time);
    XCTAssertGreaterThan(time.calls, 1000u);
    for (unsigned at = 1; at < time.calls; at += 61) {
        Rig rig;
        Time disturbed{ rig.model, 5'000'000, 0, at };
        const auto seen = rig.port->examine(disturbed);
        XCTAssertTrue(seen.there && seen.modemLines && seen.roomInTime, "at %u", at);
        XCTAssertEqualWithAccuracy(seen.clock / 1e6, 96, 0.5, "at %u", at);
        XCTAssertEqual(seen.receiveDepth, 32u, "at %u", at);
        XCTAssertLessThanOrEqual(seen.sendDepth, 32u, "at %u: more would be lost", at);
        NO_VIOLATIONS(rig);
    }
}

/// As in QEMU on a busy Mac: bytes take next to no time and an access takes long. The clock then looks far too fast, and must not become the measure for the rest.
- (void)testExaminationWithoutByteTimes
{
    for (uint64_t access : { 500ull, 2'000ull, 5'000ull, 9'000ull }) {
        Rig rig;
        rig.model.clock = 4'000'000'000;
        rig.model.accessTime = access;
        Time time{ rig.model };
        const auto seen = rig.port->examine(time);
        XCTAssertTrue(seen.there && seen.modemLines && seen.holds && seen.roomInTime, "access %llu, clock %u", access, seen.clock);
        XCTAssertFalse(UART::isNear(seen.clock, 96'000'000));
    }
}

/// UARTs that this driver would lose bytes with, or stand still: the examination has to see it, since the kext does not start then.
- (void)testExaminationOfOtherUARTs
{
    const auto examine = [](void (^change)(UARTModel &)) {
        Rig rig;
        change(rig.model);
        Time time{ rig.model };
        const auto seen = rig.port->examine(time);
        rig.model.run(10'000'000);
        XCTAssertTrue(seen.there);
        XCTAssertTrue(rig.model.fromUs.empty() && rig.model.garbled == 0, "nothing goes to the wire, not even afterwards");
        return seen;
    };
    for (uint32_t left : { 1u, 2u, 16u }) {
        XCTAssertFalse(examine(^(UARTModel &m) { m.roomAt = left; }).roomInTime, "the interrupt comes %u too early", left);
        XCTAssertFalse(examine(^(UARTModel &m) { m.roomAt = m.emptyAt = left; }).roomInTime, "and the status says the same: %u", left);
    }
    XCTAssertFalse(examine(^(UARTModel &m) { m.roomAt = 1000; }).roomInTime, "it never comes");
    XCTAssertFalse(examine(^(UARTModel &m) { m.automatic = false; }).automatic);
    XCTAssertFalse(examine(^(UARTModel &m) { m.stuckModem = 0x20; }).automatic, "a one that is always there is no such bit");
    // A bit that stays and does nothing is NOT seen: only the pins show that. Then bytes are lost, and counted
    XCTAssertTrue(examine(^(UARTModel &m) { m.automaticIsAnEmptyBit = true; }).automatic);
    XCTAssertLessThanOrEqual(examine(^(UARTModel &m) { m.repeats = true; }).sendDepth, 32u);
    const auto alone = examine(^(UARTModel &m) { m.rtsOnlyByItself = m.loopbackShowsIt = true; });
    XCTAssertTrue(alone.automatic && alone.modemLines, "good enough to start");
    XCTAssertFalse(alone.holds);
}

/// Busy at first, calm later: the clock is measured again until it is right. A processor that is busy for good, two thirds of the time, measures nothing.
- (void)testExaminationWithABusyStart
{
    for (unsigned until = 1000; until < 30'000; until += 1900) {
        Rig rig;
        Time time{ rig.model, 200'000, 500 };
        time.until = until;
        const auto seen = rig.port->examine(time);
        XCTAssertEqualWithAccuracy(seen.clock / 1e6, 96, 3, "until %u", until);
        XCTAssertTrue(seen.roomInTime && seen.automatic, "until %u", until);
    }
}

/// It gives up with bytes in the FIFO: none may leave when the loopback ends.
- (void)testTheEndOfALoopbackSendsNothing
{
    for (uint64_t later : { 0ull, 40'000ull, 100'000ull }) {
        Rig rig;
        rig.model.write(3, 0x83);
        rig.model.write(0, 52);
        rig.model.write(1, 0);
        rig.model.write(3, 3);
        rig.model.write(2, 0x87);
        rig.model.write(4, 0x10);
        for (uint8_t i = 0; i < 20; i++) { rig.model.write(0, i); }
        rig.model.run(later);
        rig.port->close();
        rig.model.run(10'000'000);
        XCTAssertLessThanOrEqual(rig.model.fromUs.size() + rig.model.garbled, 1u, "only the one on its way");
    }
    Rig rig;                                        // and none that its own flow control has held back
    rig.model.loopbackShowsIt = true;
    Time time{ rig.model };
    rig.port->examine(time);
    rig.model.write(4, 0x32);
    for (uint8_t i = 0; i < 32; i++) { rig.model.write(0, i); }
    rig.model.run(10'000'000);
    XCTAssertEqual(rig.model.inFIFO(), 16u);
    XCTAssertFalse(rig.model.quiet());
    rig.port->close();
    rig.model.run(10'000'000);
    XCTAssertEqual(rig.model.fromUs.size() + rig.model.garbled, 0u);
}

/// A sender with a smaller FIFO than the receiver's: what is written at once must fit.
- (void)testFIFOsOfTwoSizes
{
    Rig rig;
    rig.model.depth = 64;
    rig.model.sendDepth = 16;
    Time time{ rig.model };
    const auto seen = rig.port->examine(time);
    XCTAssertEqual(seen.receiveDepth, 64u);
    XCTAssertEqual(seen.sendDepth, 16u);
    XCTAssertTrue(rig.port->open(115200));
    const Bytes bytes = random(500, 1);
    XCTAssertEqual(rig.send(bytes), 500u);
    rig.run(100'000'000);
    XCTAssertTrue(rig.model.fromUs == bytes);
    NO_VIOLATIONS(rig);
}

- (void)testNoUART
{
    Rig rig;
    rig.model.there = false;
    Time time{ rig.model };
    const auto seen = rig.port->examine(time);
    XCTAssertFalse(seen.there || seen.automatic || seen.modemLines);
    XCTAssertEqual(seen.clock, 0u);
    XCTAssertEqual(seen.receiveDepth, 16u);
}

- (void)testExaminationIgnoresTheOtherEnd
{
    Rig rig;
    rig.comes(random(3000, 5));
    rig.model.peerReady = false;
    Time time{ rig.model };
    const auto seen = rig.port->examine(time);
    XCTAssertTrue(seen.there && seen.automatic);
    XCTAssertEqual(seen.receiveDepth, 32u);
}

- (void)testOpen
{
    Rig rig;
    const auto written = [&] { unsigned n = 0; for (unsigned w : rig.model.writes) { n += w; } return n; };
    XCTAssertFalse(rig.port->open(921'600));
    XCTAssertEqual(written(), 0u, "a refused rate changes nothing");
    XCTAssertTrue(rig.port->open(115200));
    XCTAssertTrue(rig.model.rts());
    XCTAssertEqual(rig.model.rate(), 115384u);
    XCTAssertEqual(rig.model.enabled(), 1u);
    XCTAssertEqual(rig.port->state().rate, 115200u);
    rig.port->close();
    XCTAssertFalse(rig.model.rts());
    XCTAssertEqual(rig.model.enabled(), 0u);
    XCTAssertEqual(rig.port->state().rate, 0u);
    NO_VIOLATIONS(rig);
}

- (void)testBothWaysAtOnce
{
    for (uint32_t rate : { 115'200u, 3'000'000u }) {
        for (uint64_t latency : { 1'000ull, 60'000ull, 1'000'000ull }) {
            Rig rig(rate);
            const Bytes in = random(9000, 2), out = random(4096, 3);
            rig.comes(in);
            XCTAssertEqual(rig.send(out), 4096u);
            rig.run(2'000'000'000, latency);                   // a slow processor makes the other side wait at each half FIFO
            XCTAssertTrue(rig.model.fromUs == out, "%u baud, %llu ns: %zu", rate, latency, rig.model.fromUs.size());
            XCTAssertTrue(rig.receive() == in, "%u baud, %llu ns", rate, latency);
            XCTAssertEqual(rig.model.lost, 0u);
            XCTAssertEqual(rig.events, kUARTReceived | kUARTSent);
            const UARTState state = rig.port->state();
            XCTAssertEqual(state.received, 9000u);
            XCTAssertEqual(state.sent, 4096u);
            XCTAssertEqual(state.overruns + state.framingErrors + state.breaks, 0u);
            NO_VIOLATIONS(rig);
        }
    }
}

/// Interrupts cost time: about one for half a FIFO, not one for a byte.
- (void)testInterruptsAreFew
{
    Rig rig(3'000'000);
    rig.comes(random(8000, 2));
    rig.run(40'000'000);
    XCTAssertEqual(rig.receive().size(), 8000u);
    XCTAssertLessThan(rig.interrupts, 8000u / 16 + 50);
    rig.interrupts = 0;
    rig.send(random(4096, 3));
    rig.run(40'000'000);
    XCTAssertEqual(rig.model.fromUs.size(), 4096u);
    XCTAssertLessThan(rig.interrupts, 4096u / 32 + 10);
}

/// Said when the FIFO is empty, not when the queue is.
- (void)testSent
{
    Rig rig(115'200);
    rig.send(random(20, 1));
    XCTAssertEqual(rig.port->events(), 0u);
    rig.run(1'000'000);
    XCTAssertEqual(rig.events, 0u);
    XCTAssertEqual(rig.port->state().sendWaiting, 1u, "the FIFO");
    XCTAssertFalse(rig.port->idle());
    while (!rig.events) { rig.run(1'000); }
    XCTAssertEqual(rig.events, kUARTSent);
    XCTAssertEqual(rig.port->state().sendWaiting, 1u, "the last byte is on its way");
    rig.run(100'000);
    XCTAssertEqual(rig.port->state().sendWaiting, 0u);
    XCTAssertTrue(rig.port->idle());
    XCTAssertEqual(rig.model.enabled(), 1u);
    rig.events = 0;
    rig.run(1'000'000);
    XCTAssertEqual(rig.events, 0u, "once");
}

/// "Sent" is told on a thread, and until that runs the client may have sent more: it must not take the one for the other.
- (void)testSentIsNotThatOfAnEarlierSend
{
    Rig rig(115'200);
    rig.send({ 1, 2 });
    rig.model.run(1'000'000);
    XCTAssertTrue(rig.port->service());
    XCTAssertTrue(rig.port->events() & kUARTSent);
    rig.send({ 3, 4 });
    XCTAssertEqual(rig.port->takeEvents(), 0u);
    rig.run(1'000'000);
    XCTAssertEqual(rig.events, kUARTSent);
    XCTAssertTrue(rig.model.fromUs == Bytes({ 1, 2, 3, 4 }));
}

/// What nobody has taken or sent belongs to who closed it.
- (void)testOpenBeginsAnew
{
    Rig rig(115'200);
    rig.model.peerReady = false;
    rig.comes({ 1, 2, 3 });
    rig.send(random(100, 1));
    rig.run(3'000'000);
    rig.port->close();
    rig.model.run(1'000'000);
    rig.model.peerReady = true;
    XCTAssertTrue(rig.port->open(115'200));
    XCTAssertEqual(rig.port->events(), 0u);
    XCTAssertEqual(rig.port->state().receiveWaiting + rig.port->state().sendWaiting, 0u);
    rig.model.fromUs.clear();
    rig.comes({ 4 });
    rig.send({ 5 });
    rig.run(1'000'000);
    XCTAssertTrue(rig.receive() == Bytes({ 4 }));
    XCTAssertTrue(rig.model.fromUs == Bytes({ 5 }));
}

/// The last bytes do not fill the FIFO to its trigger.
- (void)testFewBytesComeSoon
{
    Rig rig(3'000'000);
    rig.comes({ 1, 2, 3 });
    rig.run(40'000);
    XCTAssertTrue(rig.receive() == Bytes({ 1, 2, 3 }));
}

- (void)testAClientThatDoesNotTake
{
    Rig rig(3'000'000);
    const Bytes in = random(40'000, 4);
    rig.comes(in);
    rig.run(200'000'000);
    XCTAssertFalse(rig.model.rts(), "the other side has to stop");
    XCTAssertEqual(rig.port->state().receiveWaiting, Port::kReceiveSize);
    const unsigned interrupts = rig.interrupts;
    rig.run(50'000'000);
    XCTAssertEqual(rig.interrupts, interrupts, "and it is quiet meanwhile");

    Bytes got = rig.receive(100);
    XCTAssertFalse(rig.model.rts(), "not for a few bytes");
    for (unsigned turn = 0; turn < 3000 && got.size() < in.size(); turn++) {
        const Bytes more = rig.receive(700);
        got.insert(got.end(), more.begin(), more.end());
        rig.run(200'000);
    }
    XCTAssertTrue(got == in, "%zu", got.size());
    XCTAssertEqual(rig.model.lost, 0u);
    NO_VIOLATIONS(rig);
}

/// RTS off for a chip that looks at it when it wakes. Everything else goes on.
- (void)testHold
{
    Rig rig(115'200);
    rig.model.peerLag = 0;
    XCTAssertTrue(rig.model.rts());
    XCTAssertTrue(rig.port->hold(true));
    XCTAssertFalse(rig.model.rts());
    const Bytes in = random(1000, 7), out = random(100, 8);
    rig.comes(in);
    XCTAssertEqual(rig.send(out), 100u);
    rig.run(50'000'000);
    XCTAssertTrue(rig.model.fromUs == out, "we may send");
    XCTAssertEqual(rig.receive().size(), 0u, "the other end waits");
    rig.model.fromUs.clear();
    rig.model.peerReady = false;
    XCTAssertEqual(rig.send(out), 100u);
    rig.run(50'000'000);
    XCTAssertTrue(rig.model.fromUs.empty(), "but not without CTS");
    rig.model.peerReady = true;
    rig.run(50'000'000);
    XCTAssertTrue(rig.port->setRate(3'000'000) == Port::Change::done);
    rig.model.peerRate = 3'000'000;
    rig.run(1'000'000);
    XCTAssertFalse(rig.model.rts(), "a new rate does not end it");
    XCTAssertTrue(rig.port->hold(true), "twice is as once");
    XCTAssertFalse(rig.model.rts());
    XCTAssertTrue(rig.port->hold(false));
    XCTAssertTrue(rig.model.rts());
    rig.run(50'000'000);
    XCTAssertTrue(rig.receive() == in, "and nothing was lost");
    XCTAssertEqual(rig.model.lost, 0u);
    NO_VIOLATIONS(rig);
}

/// An other end that does not look at RTS: what comes is taken as always.
- (void)testHoldStillReceives
{
    Rig rig(115'200);
    rig.model.peerLag = 1000;
    XCTAssertTrue(rig.port->hold(true));
    const Bytes in = random(500, 9);
    rig.comes(in);
    rig.run(100'000'000);
    XCTAssertTrue(rig.receive() == in);
    XCTAssertEqual(rig.events, kUARTReceived);
    NO_VIOLATIONS(rig);
}

/// After it the UART turns RTS off by itself as before, and a new open begins without it.
- (void)testHoldEnds
{
    Rig rig(3'000'000);
    XCTAssertTrue(rig.port->hold(true));
    XCTAssertTrue(rig.port->hold(false));
    const Bytes in = random(20'000, 10);
    rig.comes(in);
    rig.run(100'000'000);
    XCTAssertFalse(rig.model.rts(), "nobody takes the bytes");
    XCTAssertTrue(rig.port->hold(true) && rig.port->hold(false));
    XCTAssertFalse(rig.model.rts(), "the FIFO is still too full");
    Bytes got = rig.receive();
    rig.run(100'000'000);
    const Bytes rest = rig.receive();
    got.insert(got.end(), rest.begin(), rest.end());
    XCTAssertTrue(got == in);
    XCTAssertEqual(rig.model.lost, 0u);
    XCTAssertTrue(rig.port->hold(true));
    rig.port->close();
    XCTAssertFalse(rig.model.rts());
    XCTAssertTrue(rig.port->open(115'200));
    XCTAssertTrue(rig.model.rts());
    NO_VIOLATIONS(rig);
}

- (void)testHoldWhereItCannotBe
{
    Rig rig;
    rig.model.rtsOnlyByItself = rig.model.loopbackShowsIt = true;
    Time time{ rig.model };
    rig.port->examine(time);
    XCTAssertTrue(rig.port->open(115'200));
    const unsigned before = rig.model.writes[4];
    XCTAssertFalse(rig.port->hold(true));
    XCTAssertFalse(rig.port->hold(false));
    XCTAssertEqual(rig.model.writes[4], before, "it does not even try");
    XCTAssertTrue(rig.model.rts());
}

- (void)testTheChipHoldsUsBack
{
    Rig rig(115'200);
    rig.model.peerReady = false;
    XCTAssertEqual(rig.port->state().clearToSend, 0u);
    const Bytes out = random(100, 5);
    XCTAssertEqual(rig.send(out), 100u);
    rig.run(50'000'000);
    XCTAssertTrue(rig.model.fromUs.empty());
    XCTAssertEqual(rig.events, 0u);
    XCTAssertTrue(rig.port->setRate(3'000'000) == Port::Change::busy);
    XCTAssertEqual(rig.port->state().rate, 115200u);
    rig.model.peerReady = true;
    XCTAssertEqual(rig.port->state().clearToSend, 1u);
    rig.run(50'000'000);
    XCTAssertTrue(rig.model.fromUs == out);
    XCTAssertEqual(rig.events, kUARTSent);
    NO_VIOLATIONS(rig);
}

- (void)testRoom
{
    Rig rig(3'000'000);
    const Bytes out = random(10'000, 6);
    const uint32_t first = rig.send(out);
    XCTAssertGreaterThanOrEqual(first, Port::kSendSize);
    XCTAssertLessThan(first, out.size());
    uint32_t at = first;
    unsigned calls = 0;
    for (; at < out.size() && calls < 100; calls++) {
        rig.events = 0;
        while (!(rig.events & kUARTRoom)) {
            rig.run(100'000);
            XCTAssertLessThan(rig.model.now, 1'000'000'000ull);
            if (rig.model.now > 1'000'000'000ull) { return; }
        }
        XCTAssertLessThanOrEqual(rig.port->state().sendWaiting, Port::kSendSize / 2);
        const uint32_t taken = rig.port->send(out.data() + at, static_cast<uint32_t>(out.size()) - at);
        XCTAssertGreaterThanOrEqual(taken, Port::kSendSize / 2 < out.size() - at ? Port::kSendSize / 2 : out.size() - at);
        at += taken;
    }
    rig.events = 0;
    rig.run(30'000'000);
    XCTAssertEqual(rig.events, kUARTSent, "no room is announced to one who did not lack any");
    XCTAssertTrue(rig.model.fromUs == out);
    XCTAssertLessThan(calls, 5u);
    NO_VIOLATIONS(rig);
}

/// As the Bluetooth chip's start does it: a command and its answer at one rate, then the next.
- (void)testRateChange
{
    Rig rig(115'200);
    rig.send({ 1, 2, 3, 4 });
    XCTAssertTrue(rig.port->setRate(3'000'000) == Port::Change::busy);
    XCTAssertTrue(rig.port->setRate(921'600) == Port::Change::impossible);
    rig.run(3'000'000);
    rig.comes({ 5, 6, 7 });
    rig.model.run(280'000);                                     // they have come, and nobody has served the interrupt
    XCTAssertEqual(rig.model.inFIFO(), 3u);
    XCTAssertTrue(rig.port->setRate(3'000'000) == Port::Change::done);
    rig.model.peerRate = 3'000'000;
    XCTAssertEqual(rig.model.rate(), 3'000'000u);
    XCTAssertEqual(rig.port->state().rate, 3'000'000u);
    XCTAssertTrue(rig.model.rts());
    rig.comes({ 8, 9 });
    rig.send({ 10, 11 });
    rig.run(1'000'000);
    XCTAssertTrue(rig.receive() == Bytes({ 5, 6, 7, 8, 9 }));
    XCTAssertTrue(rig.model.fromUs == Bytes({ 1, 2, 3, 4, 10, 11 }));
    XCTAssertEqual(rig.model.garbled, 0u);
    NO_VIOLATIONS(rig);
}

/// The kext tries again until all has left: the change must not come one bit too early.
- (void)testRateChangeAsSoonAsItMay
{
    Rig rig(115'200);
    const Bytes out = random(100, 13);
    const uint64_t start = rig.model.now;
    rig.send(out);
    rig.model.run(10'000'000);                                  // the FIFO is empty, and the interrupt has not been served: the queue is not
    XCTAssertGreaterThan(rig.port->state().sendWaiting, 0u);
    XCTAssertTrue(rig.port->setRate(3'000'000) == Port::Change::busy);
    unsigned turns = 0;
    while (rig.port->setRate(3'000'000) == Port::Change::busy && turns++ < 100'000) { rig.run(1'000); }
    XCTAssertTrue(rig.model.fromUs == out);
    XCTAssertEqual(rig.model.rate(), 3'000'000u);
    XCTAssertLessThan(rig.model.now - start, 20'000'000ull);
    NO_VIOLATIONS(rig);
}

/// With the queue full, bytes wait in the FIFO: a new rate must not cost them.
- (void)testRateChangeWithAFullQueue
{
    Rig rig(3'000'000);
    const Bytes in = random(Port::kReceiveSize + 10, 7);
    rig.comes(in);
    rig.run(100'000'000);
    XCTAssertGreaterThan(rig.model.inFIFO(), 0u);
    XCTAssertTrue(rig.port->setRate(1'000'000) == Port::Change::done);
    Bytes got = rig.receive();
    rig.run(1'000'000);
    const Bytes more = rig.receive();
    got.insert(got.end(), more.begin(), more.end());
    XCTAssertTrue(got == in);
}

- (void)testErrors
{
    Rig rig(115'200);
    rig.model.toUs = { 1, 2 | UARTModel::kBadStop, 3, 0 | UARTModel::kBreak, 4, 5 };
    rig.run(2'000'000);
    XCTAssertTrue(rig.receive() == Bytes({ 1, 2, 3, 4, 5 }), "a break brings no byte");
    UARTState state = rig.port->state();
    XCTAssertEqual(state.framingErrors, 1u);
    XCTAssertEqual(state.breaks, 1u);
    XCTAssertEqual(state.overruns, 0u);
    XCTAssertEqual(rig.events, kUARTReceived);

    rig.model.peerRate = 3'000'000;                             // the wrong rate shows as framing errors
    rig.comes(random(20, 8));
    rig.run(3'000'000);
    XCTAssertGreaterThan(rig.port->state().framingErrors, 10u);
}

/// A UART tells of a break once, to whoever reads the line status first. That may be the side that sends.
- (void)testABreakIsNoByteWhoeverSeesIt
{
    Rig rig(115'200);
    rig.model.toUs = { 0 | UARTModel::kBreak, 7 };
    rig.model.run(90'000);
    XCTAssertEqual(rig.model.inFIFO(), 1u);
    rig.send({ 1 });                                            // reads the line status
    rig.run(1'000'000);
    XCTAssertTrue(rig.receive() == Bytes({ 7 }));
    XCTAssertEqual(rig.port->state().breaks, 1u);

    rig.model.toUs = { 0 | UARTModel::kBreak };                 // seen, then flushed: the next byte is none
    rig.model.run(90'000);
    rig.send({ 2 });
    rig.port->flushReceived();
    rig.comes({ 8 });
    rig.run(1'000'000);
    XCTAssertTrue(rig.receive() == Bytes({ 8 }));
}

/// The first byte that finds no room in the queue has an error: nothing may come of that until there is room.
- (void)testAnErrorWithAFullQueue
{
    Rig rig(3'000'000);
    const Bytes in = random(Port::kReceiveSize, 16);
    rig.comes(in);
    rig.model.toUs.push_back(1 | UARTModel::kBadStop);
    rig.model.toUs.push_back(0 | UARTModel::kBreak);
    rig.model.toUs.push_back(2);
    rig.run(100'000'000);
    XCTAssertEqual(rig.events, kUARTReceived);
    XCTAssertTrue(rig.receive() == in);
    rig.run(1'000'000);
    XCTAssertTrue(rig.receive() == Bytes({ 1, 2 }));
    XCTAssertEqual(rig.port->state().framingErrors, 1u);
    XCTAssertEqual(rig.port->state().breaks, 1u);
}

/// Without flow control and with a processor that is away for long, bytes are lost, and the client hears of it.
- (void)testOverrun
{
    Rig rig(3'000'000);
    rig.model.peerLag = 1000;
    rig.comes(random(200, 9));
    rig.run(3'000'000, 300'000);
    XCTAssertGreaterThan(rig.model.lost, 0u);
    XCTAssertEqual(rig.events, kUARTReceived | kUARTOverrun);
    XCTAssertGreaterThan(rig.port->state().overruns, 0u);
    XCTAssertEqual(rig.receive().size(), 200 - rig.model.lost);
    XCTAssertTrue(rig.port->open(115'200));
    XCTAssertEqual(rig.port->state().overruns, 0u, "counted since open");
}

- (void)testFlush
{
    Rig rig(115'200);
    rig.model.peerReady = false;
    rig.send(random(300, 10));
    rig.comes(random(300, 11));
    rig.run(40'000'000);
    rig.port->flushReceived();
    rig.port->flushSend();
    XCTAssertEqual(rig.port->state().receiveWaiting, 0u);
    XCTAssertEqual(rig.port->state().sendWaiting, 0u);
    XCTAssertTrue(rig.port->takeEvents() & kUARTSent, "who waits for the end must not wait for ever");
    rig.model.peerReady = true;
    rig.model.run(200'000);
    rig.model.fromUs.clear();
    rig.comes({ 1, 2 });
    rig.send({ 3, 4 });
    rig.run(2'000'000);
    XCTAssertTrue(rig.receive() == Bytes({ 1, 2 }));
    XCTAssertTrue(rig.model.fromUs == Bytes({ 3, 4 }));
    NO_VIOLATIONS(rig);

    const Bytes in = random(20'000, 12);                        // and a queue that was full takes again
    rig.comes(in);
    rig.run(2'000'000'000);
    XCTAssertFalse(rig.model.rts());
    rig.port->flushReceived();
    rig.run(1'000'000'000);
    const Bytes got = rig.receive();
    XCTAssertGreaterThan(got.size(), 3000u);
    XCTAssertTrue(std::equal(got.rbegin(), got.rend(), in.rbegin()));
    XCTAssertEqual(rig.model.lost, 0u);
}

- (void)testFlushOfOneDirection
{
    Rig rig(115'200);
    rig.model.peerReady = false;
    const Bytes out = random(100, 14), in = random(50, 15);
    rig.send(out);
    rig.comes(in);
    rig.run(4'400'000);
    XCTAssertGreaterThan(rig.model.inFIFO() + rig.port->state().receiveWaiting, 49u);
    rig.port->flushReceived();
    rig.model.peerReady = true;
    rig.run(10'000'000);
    XCTAssertTrue(rig.model.fromUs == out, "what is to be sent stays");
    XCTAssertEqual(rig.receive().size(), 0u);

    rig.model.peerReady = false;
    rig.send(out);
    rig.comes(in);
    rig.run(3'000'000);
    rig.model.run(200'000);
    XCTAssertGreaterThan(rig.model.inFIFO(), 0u);
    rig.port->flushSend();
    rig.run(3'000'000);
    XCTAssertTrue(rig.receive() == in, "what has come stays");
}

- (void)testAnInterruptThatDoesNotEnd
{
    Rig rig(115'200);
    rig.model.stuckCause = true;
    const unsigned before = rig.model.reads[2];
    rig.run(10'000);
    XCTAssertEqual(rig.events, kUARTFailed);
    XCTAssertEqual(rig.model.enabled(), 0u);
    XCTAssertLessThan(rig.model.reads[2] - before, 100u);
    XCTAssertTrue(rig.port->failed());
    XCTAssertEqual(rig.send({ 1 }), 0u);
    XCTAssertTrue(rig.port->setRate(3'000'000) == Port::Change::failed);
    const unsigned looked = rig.model.reads[5];
    XCTAssertFalse(rig.port->service());
    XCTAssertEqual(rig.model.reads[5], looked, "nobody touches it any more");
    XCTAssertEqual(rig.model.enabled(), 0u, "and it stays silent");
    rig.model.stuckCause = false;
    XCTAssertTrue(rig.port->open(115'200));
    rig.send({ 1, 2 });
    rig.run(1'000'000);
    XCTAssertTrue(rig.model.fromUs == Bytes({ 1, 2 }));
}

/// Registers that read as ones, or bits that are stuck: each time there seems to be one more byte.
- (void)testAStatusThatDoesNotEnd
{
    Rig ones(3'000'000);
    ones.model.stuckStatus = 0xff;
    ones.model.stuckCause = true;
    ones.run(100'000'000);
    XCTAssertEqual(ones.events & kUARTFailed, kUARTFailed);
    XCTAssertTrue(ones.port->failed());
    XCTAssertLessThan(ones.interrupts, 10u);
    XCTAssertEqual(ones.receive().size(), 0u);
    XCTAssertLessThan(ones.longest, 400'000u, "a processor that long with its interrupts off");

    Rig ready(3'000'000);
    ready.model.stuckStatus = 0x61;
    ready.comes({ 1 });
    ready.model.stuckCause = true;
    ready.run(5'000'000);
    XCTAssertLessThan(ready.longest, 400'000u);
    XCTAssertGreaterThan(ready.interrupts, 1u);

    Rig line(3'000'000);                                        // breaks that are real, but fewer in a row
    for (unsigned i = 0; i < 3000; i++) { line.model.toUs.push_back(i % 900 == 899 ? 7 : UARTModel::kBreak); }
    line.run(100'000'000);
    XCTAssertFalse(line.port->failed());
    XCTAssertEqual(line.receive().size(), 3u);
    for (unsigned i = 0; i < 1000; i++) { line.model.toUs.push_back(UARTModel::kBreak); }
    line.run(100'000'000);
    XCTAssertTrue(line.port->failed());
}

/// A wrong number in the device tree: interrupts without end, and the UART knows nothing of them.
- (void)testAnInterruptOfSomebodyElse
{
    Rig rig(3'000'000);
    rig.model.foreignLine = true;
    rig.comes(random(1000, 17));
    rig.run(1'000'000'000);
    XCTAssertEqual(rig.events, kUARTFailed | kUARTReceived);
    XCTAssertEqual(rig.model.enabled(), 0u);
    XCTAssertGreaterThanOrEqual(rig.interrupts, 1000u);
    XCTAssertLessThan(rig.interrupts, 5000u);
    XCTAssertTrue(rig.port->open(3'000'000));
    rig.interrupts = rig.events = 0;
    rig.run(1'000'000'000);
    XCTAssertEqual(rig.events, kUARTFailed);
    XCTAssertEqual(rig.interrupts, 1000u, "counted anew");
}

/// Now and then a line falls too late, and an interrupt finds nothing. That is no fault, however often it happens.
- (void)testLateInterrupts
{
    Rig rig(3'000'000);
    for (unsigned turn = 0; turn < 3000; turn++) {
        XCTAssertTrue(rig.port->service());
        rig.comes({ static_cast<uint8_t>(turn) });
        rig.run(30'000);
    }
    XCTAssertEqual(rig.receive().size(), 3000u);
    XCTAssertEqual(rig.events, kUARTReceived);
}

/// The cause goes away a little late: nothing may be read for it, as that could be the next byte.
- (void)testATimeoutThatPasses
{
    Rig rig(115'200);
    rig.model.passingTimeout = 8;
    rig.run(100'000);
    XCTAssertEqual(rig.model.passingTimeout, 0u);
    XCTAssertEqual(rig.events, 0u);
    NO_VIOLATIONS(rig);
}

- (void)testATimeoutWithoutAByte
{
    Rig rig(115'200);
    rig.model.emptyTimeout = true;
    rig.run(100'000);
    XCTAssertEqual(rig.events, 0u);
    XCTAssertEqual(rig.interrupts, 1u);
    XCTAssertEqual(rig.receive().size(), 0u);
    rig.comes({ 1 });
    rig.run(1'000'000);
    XCTAssertTrue(rig.receive() == Bytes({ 1 }));
}

/// A client, a chip and a processor that do things at any moment, for 60 different UARTs and days.
- (void)testAnyOrder
{
    for (uint32_t seed = 0; seed < 60; seed++) {
        std::mt19937 dice(seed);
        const auto roll = [&](uint32_t n) { return static_cast<uint32_t>(dice() % n); };
        Rig rig;
        rig.model.depth = 16u << roll(4);
        rig.model.sendDepth = rig.model.depth;
        rig.model.reassertsAtEmpty = roll(2);
        rig.model.peerLag = roll(rig.model.depth / 2);
        Time time{ rig.model };
        rig.port->examine(time);
        const uint32_t rate = roll(3) ? 3'000'000 : 115'200;
        rig.port->open(rate);
        rig.model.peerRate = rate;

        const Bytes in = random(rate / 60, seed + 100), out = random(rate / 60, seed + 200);
        Bytes got;
        size_t came = 0, sent = 0;
        uint32_t events = 0, breaks = 0, bad = 0;
        for (unsigned turn = 0; turn < 200'000 && (got.size() < in.size() || rig.model.fromUs.size() < out.size()); turn++) {
            switch (roll(6)) {
            case 0:
                for (uint32_t n = roll(2000); n > 0 && came < in.size(); n--) {
                    const bool isBad = roll(500) == 0;
                    if (roll(500) == 0) { rig.model.toUs.push_back(UARTModel::kBreak); breaks++; }
                    rig.model.toUs.push_back(in[came++] | (isBad ? UARTModel::kBadStop : 0));
                    bad += isBad;
                }
                break;
            case 1:
                sent += rig.port->send(out.data() + sent, std::min<uint32_t>(roll(3000), static_cast<uint32_t>(out.size() - sent)));
                break;
            case 2: {
                const Bytes more = rig.receive(roll(5000));
                got.insert(got.end(), more.begin(), more.end());
                break;
            }
            case 3: rig.model.peerReady = roll(4); break;
            default: rig.run(roll(20) ? roll(100'000) : roll(5'000'000), roll(10) ? roll(20'000) : roll(2'000'000)); break;
            }
            events |= rig.port->takeEvents();
        }
        events |= rig.events;
        XCTAssertTrue(got == in, "seed %u: %zu of %zu bytes", seed, got.size(), in.size());
        XCTAssertTrue(rig.model.fromUs == out, "seed %u: %zu of %zu bytes", seed, rig.model.fromUs.size(), out.size());
        XCTAssertEqual(rig.model.lost, 0u);
        XCTAssertFalse(events & (kUARTOverrun | kUARTFailed));
        const UARTState state = rig.port->state();
        XCTAssertEqual(state.received, in.size() + breaks);
        XCTAssertEqual(state.sent, out.size());
        XCTAssertEqual(state.breaks, breaks);
        XCTAssertEqual(state.framingErrors, bad);
        NO_VIOLATIONS(rig);
    }
}

// MARK: Quiet, for the machine's sleep

/// Whatever is called, the register for the interrupts is 0 and nobody writes another number to it, not even for a moment.
- (void)testQuietKeepsTheInterruptsOff
{
    Rig rig(3'000'000);
    const Bytes in = random(Port::kReceiveSize + 2000, 20), out = random(100, 21);
    rig.comes(in);
    rig.run(100'000'000);                                       // the queue is full, and the FIFO too
    XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done);
    XCTAssertEqual(rig.model.enabled(), 0u);
    rig.model.everEnabled = 0;
    const auto isOff = [&](const char *after) {
        XCTAssertEqual(rig.model.everEnabled | rig.model.enabled(), 0u, "after %s", after);
        XCTAssertFalse(rig.model.interrupt(), "after %s", after);
        XCTAssertEqual(rig.port->events(), 0u, "after %s", after);
        XCTAssertEqual(rig.port->takeEvents(), 0u, "after %s", after);
        rig.model.run(200'000);
    };
    Bytes got = rig.receive(Port::kReceiveSize / 2 + 1);        // takes from the FIFO too
    isOff("receive");
    Bytes some(kUARTLookMost);
    some.resize(rig.port->look(some.data(), kUARTLookMost));
    got.insert(got.end(), some.begin(), some.end());
    isOff("look");
    XCTAssertTrue(rig.port->service());
    isOff("an interrupt that was on its way");
    XCTAssertEqual(rig.send(out), out.size());
    isOff("send");
    const UARTState state = rig.port->state();
    XCTAssertEqual(state.sendWaiting, out.size());
    XCTAssertGreaterThan(state.receiveWaiting, 0u);
    XCTAssertEqual(state.rate, 3'000'000u);
    isOff("state");
    XCTAssertTrue(rig.port->setRate(3'000'000) == Port::Change::busy);
    isOff("a rate with bytes to be sent");
    XCTAssertTrue(rig.port->hold(true) && rig.port->hold(false));
    isOff("hold");
    XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done, "twice is as once");
    isOff("quiet");
    const Bytes more = rig.receive();
    got.insert(got.end(), more.begin(), more.end());
    isOff("a receive of all");
    XCTAssertTrue(std::equal(got.begin(), got.end(), in.begin()));
    rig.port->flushSend();
    isOff("a flush of what is to be sent");
    XCTAssertTrue(rig.port->setRate(3'000'000) == Port::Change::done);
    isOff("a rate");
    rig.port->flushReceived();
    isOff("a flush of what has come");
    XCTAssertEqual(rig.model.lost, 0u);
    XCTAssertTrue(rig.port->setQuiet(false) == Port::Change::done);
    XCTAssertEqual(rig.model.enabled() & 1u, 1u);
    NO_VIOLATIONS(rig);
}

/// As a wake check does it: fewer and more bytes than the FIFO holds, one look every 30 ms, and after the sleep receive goes on behind the last byte.
- (void)testLookInTheSleep
{
    for (uint32_t before : { 0u, 1u, 40u, 64u, 100u, 300u }) {
        for (uint32_t meanwhile : { 0u, 1u, 15u, 16u, 20u, 32u, 33u, 200u }) {
            for (uint32_t room : { 1u, 7u, 64u, 1000u }) {
                for (unsigned looks : { 0u, 1u, 3u }) {
                    Rig rig(3'000'000);
                    const Bytes in = random(before + meanwhile, before + meanwhile);
                    rig.comes(Bytes(in.begin(), in.begin() + before));
                    rig.run(5'000'000);
                    XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done);
                    XCTAssertEqual(rig.port->state().receiveWaiting, before);
                    rig.comes(Bytes(in.begin() + before, in.end()));
                    Bytes got;
                    const auto written = [&] { unsigned n = 0; for (unsigned w : rig.model.writes) { n += w; } return n; };
                    const unsigned writes = written();
                    for (unsigned i = 0; i < looks; i++) {
                        rig.model.run(30'000'000);
                        const uint32_t there = rig.port->state().receiveWaiting + rig.model.inFIFO();
                        Bytes some(1000, 0xee);
                        const uint32_t n = rig.port->look(some.data(), room);
                        XCTAssertGreaterThanOrEqual(n, std::min(there, std::min<uint32_t>(room, kUARTLookMost)));
                        XCTAssertLessThanOrEqual(n, std::min<uint32_t>(room, kUARTLookMost));
                        XCTAssertTrue(std::all_of(some.begin() + n, some.end(), [](uint8_t b) { return b == 0xee; }), "nothing behind them");
                        got.insert(got.end(), some.begin(), some.begin() + n);
                    }
                    XCTAssertEqual(written(), writes, "it only reads");
                    rig.model.run(30'000'000);
                    const bool waits = rig.port->state().receiveWaiting + rig.model.inFIFO() != 0;
                    (void)rig.port->takeEvents();
                    XCTAssertTrue(rig.port->setQuiet(false) == Port::Change::done);
                    XCTAssertEqual((rig.port->takeEvents() & kUARTReceived) != 0, waits, "told at once, and only if there is something");
                    rig.run(5'000'000);
                    const Bytes rest = rig.receive();
                    got.insert(got.end(), rest.begin(), rest.end());
                    XCTAssertTrue(got == in, "%u before, %u meanwhile, room for %u, %u looks: %zu", before, meanwhile, room, looks, got.size());
                    XCTAssertEqual(rig.model.lost, 0u);
                    NO_VIOLATIONS(rig);
                }
            }
        }
    }
}

/// A packet that is longer than half the FIFO: the first look finds what came before RTS went off, and lets the next bytes come by that.
- (void)testALongPacketComesInPieces
{
    for (bool atEmpty : { true, false }) {
        Rig rig(3'000'000);
        rig.model.reassertsAtEmpty = atEmpty;
        rig.model.peerLag = 1;
        const Bytes in = random(40, 22);
        XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done);
        rig.comes(in);
        rig.model.run(30'000'000);
        XCTAssertEqual(rig.model.inFIFO(), 17u);
        XCTAssertFalse(rig.model.rts());
        Bytes got(64);
        uint32_t n = rig.port->look(got.data(), 64);
        XCTAssertGreaterThanOrEqual(n, 17u);
        XCTAssertLessThan(n, in.size());
        for (unsigned turn = 0; turn < 3; turn++) {
            rig.model.run(100'000);                             // the chip's time for half a FIFO, not the next check's 30 ms
            n += rig.port->look(got.data() + n, 64 - n);
        }
        got.resize(n);
        XCTAssertTrue(got == in);
        XCTAssertEqual(rig.model.lost, 0u);
    }
}

/// What was told to nobody yet when it became quiet, and what happened then, is told afterwards.
- (void)testQuietKeepsTheEvents
{
    Rig rig(115'200);
    rig.send({ 1, 2, 3 });
    rig.comes({ 4 });
    rig.model.run(1'000'000);                                   // all has left, and the interrupt for that was not served
    XCTAssertTrue(rig.model.interrupt());
    XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done);
    XCTAssertEqual(rig.model.enabled(), 0u);
    XCTAssertFalse(rig.model.interrupt());
    XCTAssertEqual(rig.port->takeEvents(), 0u);
    rig.model.peerLag = 1000;
    rig.comes(random(60, 23));                                  // more than fits, from a chip that does not look at RTS
    rig.model.run(10'000'000);
    uint8_t some[64];
    XCTAssertEqual(rig.port->look(some, 64), 32u);
    XCTAssertEqual(rig.port->takeEvents(), 0u);
    XCTAssertEqual(rig.port->state().overruns, 1u);
    XCTAssertTrue(rig.port->setQuiet(false) == Port::Change::done);
    XCTAssertEqual(rig.port->takeEvents(), kUARTSent | kUARTOverrun, "and not that something came: nothing is there");
    XCTAssertEqual(rig.port->takeEvents(), 0u, "once");
}

- (void)testQuietWaitsUntilAllIsSent
{
    Rig rig(115'200);
    const Bytes out = random(100, 24);
    rig.send(out);
    rig.model.run(10'000'000);                                  // the FIFO is empty, and the interrupt has not been served: the queue is not
    XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::busy);
    unsigned turns = 0;
    while (rig.port->setQuiet(true) == Port::Change::busy && turns++ < 100'000) {
        XCTAssertFalse(rig.port->isQuiet());
        XCTAssertNotEqual(rig.model.enabled() & 1u, 0u, "all goes on until then");
        rig.run(1'000);
    }
    XCTAssertTrue(rig.model.fromUs == out && rig.port->isQuiet());
    XCTAssertEqual(rig.port->state().sendWaiting, 0u);
    XCTAssertTrue(rig.port->setQuiet(false) == Port::Change::done);

    rig.model.peerReady = false;                                // a chip that takes nothing: it never becomes quiet, and nothing is lost by the attempt
    rig.model.fromUs.clear();
    rig.send(out);
    rig.run(10'000'000);
    XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::busy);
    rig.comes({ 1, 2 });
    rig.model.peerReady = true;
    rig.run(20'000'000);
    XCTAssertTrue(rig.model.fromUs == out);
    XCTAssertTrue(rig.receive() == Bytes({ 1, 2 }));
    NO_VIOLATIONS(rig);
}

/// It stays in the queue, whole: half a packet would leave the chip waiting for as long as the machine sleeps.
- (void)testSendWhileQuiet
{
    Rig rig(3'000'000);
    const Bytes out = random(5000, 25);
    XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done);
    XCTAssertEqual(rig.send(Bytes(out.begin(), out.begin() + 10)), 10u);
    XCTAssertEqual(rig.port->send(out.data() + 10, 4990), Port::kSendSize - 10);
    rig.model.run(100'000'000);
    XCTAssertTrue(rig.model.fromUs.empty() && rig.model.quiet());
    XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done, "it is so already, and waits for nothing");
    XCTAssertTrue(rig.port->setQuiet(false) == Port::Change::done);
    XCTAssertEqual(rig.port->takeEvents(), 0u);
    rig.run(100'000'000);
    XCTAssertEqual(rig.events, kUARTSent | kUARTRoom);
    XCTAssertTrue(rig.model.fromUs == Bytes(out.begin(), out.begin() + Port::kSendSize));

    XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done);
    XCTAssertEqual(rig.port->send(out.data(), 5000), Port::kSendSize);
    rig.port->flushSend();
    rig.model.fromUs.clear();
    XCTAssertTrue(rig.port->setQuiet(false) == Port::Change::done);
    XCTAssertEqual(rig.port->takeEvents(), kUARTSent | kUARTRoom, "who waits for the end must not wait for ever");
    rig.run(1'000'000);
    XCTAssertTrue(rig.model.fromUs.empty());
    XCTAssertEqual(rig.model.enabled(), 1u);
    NO_VIOLATIONS(rig);
}

- (void)testQuietOffWithoutOn
{
    Rig rig(115'200);
    const auto touched = [&] { unsigned n = 0; for (unsigned i = 0; i < 8; i++) { n += rig.model.writes[i] + rig.model.reads[i]; } return n; };
    const unsigned before = touched();
    XCTAssertTrue(rig.port->setQuiet(false) == Port::Change::done);
    XCTAssertEqual(touched(), before);
    XCTAssertEqual(rig.port->events(), 0u);
}

- (void)testQuietEndsWithCloseAndOpen
{
    for (bool closes : { true, false }) {
        Rig rig(3'000'000);
        XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done);
        rig.comes(random(100, 26));
        rig.model.run(1'000'000);
        rig.model.toUs.clear();
        if (closes) { rig.port->close(); XCTAssertFalse(rig.port->isQuiet()); }
        rig.model.run(1'000'000);
        XCTAssertTrue(rig.port->open(3'000'000));
        XCTAssertFalse(rig.port->isQuiet());
        XCTAssertEqual(rig.model.enabled(), 1u);
        rig.comes({ 1, 2 });
        rig.send({ 3, 4 });
        rig.run(1'000'000);
        XCTAssertTrue(rig.receive() == Bytes({ 1, 2 }));
        XCTAssertTrue(rig.model.fromUs == Bytes({ 3, 4 }));
        XCTAssertEqual(rig.events, kUARTReceived | kUARTSent);
        NO_VIOLATIONS(rig);
    }
}

/// As in pull(): errors are counted, a break is no byte, also one that state() has seen first, and a look has an end.
- (void)testErrorsInALook
{
    Rig rig(115'200);
    XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done);
    rig.model.toUs = { 0 | UARTModel::kBreak, 1, 2 | UARTModel::kBadStop, 0 | UARTModel::kBreak, 3 };
    rig.model.run(10'000'000);
    XCTAssertEqual(rig.port->state().breaks, 1u);
    Bytes some(64);
    some.resize(rig.port->look(some.data(), 64));
    XCTAssertTrue(some == Bytes({ 1, 2, 3 }));
    UARTState state = rig.port->state();
    XCTAssertEqual(state.breaks, 2u);
    XCTAssertEqual(state.framingErrors, 1u);
    XCTAssertEqual(state.received, 5u);

    Rig line(3'000'000);                                        // a UART that always has one more, and it is nothing
    XCTAssertTrue(line.port->setQuiet(true) == Port::Change::done);
    line.model.stuckStatus = 0x71;
    line.model.emptyTimeout = true;
    const unsigned before = line.model.reads[0];
    uint8_t bytes[64];
    XCTAssertEqual(line.port->look(bytes, 64), 0u);
    XCTAssertEqual(line.model.reads[0] - before, 64u);
    for (unsigned turn = 0; turn < 100 && !line.port->failed(); turn++) { XCTAssertEqual(line.port->look(bytes, 64), 0u); }
    XCTAssertTrue(line.port->failed(), "a thousand in a row");
    const unsigned looked = line.model.reads[5];
    XCTAssertEqual(line.port->look(bytes, 64), 0u);
    XCTAssertEqual(line.model.reads[5], looked, "nobody touches it any more");
    XCTAssertEqual(line.port->events(), kUARTFailed, "this is told at once");
    XCTAssertTrue(line.port->setQuiet(true) == Port::Change::failed);
    XCTAssertEqual(line.port->takeEvents(), kUARTFailed);
    XCTAssertTrue(line.port->setQuiet(false) == Port::Change::failed);
    XCTAssertFalse(line.port->isQuiet());
    XCTAssertTrue(line.port->setQuiet(true) == Port::Change::failed);
    XCTAssertFalse(line.port->isQuiet());
    XCTAssertEqual(line.model.enabled(), 0u);
}

/// After a hibernation: somebody else has set the registers, also with the divisor in place of the first two. Close and open set all of them.
- (void)testRegistersOfSomebodyElse
{
    for (bool isQuiet : { false, true }) {
        for (uint32_t line : { 0x1bu, 0x80u, 0x9fu, 0x03u }) {
            for (uint32_t enabled : { 0u, 0xfu }) {
                Rig rig(3'000'000);
                if (isQuiet) { XCTAssertTrue(rig.port->setQuiet(true) == Port::Change::done); }
                rig.model.write(3, 0x80);
                rig.model.write(0, 0x34);
                rig.model.write(1, 0x12);
                rig.model.write(3, 0);
                rig.model.write(1, enabled);
                rig.model.write(4, 0x10);
                rig.model.write(3, line);
                rig.port->close();
                XCTAssertTrue(rig.port->open(3'000'000));
                XCTAssertEqual(rig.model.enabled(), 1u);
                XCTAssertEqual(rig.model.modemControl(), 0x2au);
                XCTAssertEqual(rig.model.rate(), 3'000'000u);
                const Bytes in = random(300, 27), out = random(300, 28);
                rig.comes(in);
                rig.send(out);
                rig.run(5'000'000);
                XCTAssertTrue(rig.receive() == in);
                XCTAssertTrue(rig.model.fromUs == out);
                NO_VIOLATIONS(rig);
            }
        }
    }
}

/// Sleeps at any moment, with a client that does all else too: each byte comes once and in its order, and after each sleep it is told of what waits.
- (void)testAnyOrderWithSleeps
{
    for (uint32_t seed = 0; seed < 40; seed++) {
        std::mt19937 dice(seed);
        const auto roll = [&](uint32_t n) { return static_cast<uint32_t>(dice() % n); };
        Rig rig;
        rig.model.reassertsAtEmpty = roll(2);
        rig.model.peerLag = roll(16);
        Time time{ rig.model };
        rig.port->examine(time);
        rig.port->open(3'000'000);
        rig.model.peerRate = 3'000'000;
        const Bytes in = random(40'000, seed + 300), out = random(40'000, seed + 400);
        Bytes got;
        size_t came = 0, sent = 0;
        unsigned sleeps = 0;
        const auto take = [&](const Bytes &more) { got.insert(got.end(), more.begin(), more.end()); };
        for (unsigned turn = 0; turn < 200'000 && (got.size() < in.size() || rig.model.fromUs.size() < out.size()); turn++) {
            switch (roll(6)) {
            case 0:
                for (uint32_t n = roll(2000); n > 0 && came < in.size(); n--) { rig.model.toUs.push_back(in[came++]); }
                break;
            case 1:
                sent += rig.port->send(out.data() + sent, std::min<uint32_t>(roll(3000), static_cast<uint32_t>(out.size() - sent)));
                break;
            case 2: take(rig.receive(roll(5000))); break;
            case 3:
                for (unsigned n = 0; n < 2000 && roll(50) && rig.port->state().sendWaiting != 0; n++) { rig.run(100'000); }
                if (rig.port->setQuiet(true) != Port::Change::done) { break; }
                sleeps++;
                rig.model.everEnabled = 0;
                for (uint32_t n = roll(20); n > 0; n--) {
                    rig.model.run(roll(200'000));
                    Bytes some(64);
                    some.resize(rig.port->look(some.data(), roll(100)));
                    take(some);
                    if (roll(10) == 0) { take(rig.receive(roll(5000))); }
                    if (roll(10) == 0) { sent += rig.port->send(out.data() + sent, std::min<uint32_t>(roll(300), static_cast<uint32_t>(out.size() - sent))); }
                }
                XCTAssertEqual(rig.model.everEnabled | rig.port->takeEvents(), 0u, "seed %u", seed);
                XCTAssertTrue(rig.port->setQuiet(false) == Port::Change::done);
                XCTAssertTrue(rig.port->state().receiveWaiting == 0 || (rig.port->events() & kUARTReceived), "seed %u", seed);
                break;
            default: rig.run(roll(20) ? roll(100'000) : roll(5'000'000), roll(20'000)); break;
            }
        }
        XCTAssertTrue(got == in, "seed %u: %zu of %zu bytes", seed, got.size(), in.size());
        XCTAssertTrue(rig.model.fromUs == out, "seed %u: %zu of %zu bytes", seed, rig.model.fromUs.size(), out.size());
        XCTAssertGreaterThan(sleeps, 5u);
        XCTAssertEqual(rig.model.lost, 0u);
        const UARTState state = rig.port->state();
        XCTAssertEqual(state.received, in.size());
        XCTAssertEqual(state.sent, out.size());
        NO_VIOLATIONS(rig);
    }
}

@end
