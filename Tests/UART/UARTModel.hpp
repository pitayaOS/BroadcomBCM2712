//
//  UARTModel.hpp
//  BroadcomBCM2712UART
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  An 8250 with FIFOs and automatic flow control (Texas Instruments' TL16C750 describes one in public), and a chip at the other end of the wire. It has
//  a clock of its own: each access takes some time, and bytes come and go meanwhile. What a UART would lose is lost here too.
//
//  It complains (`violations`) about what a driver must not do: write to a full FIFO, count on a register that is the divisor's at that moment, read
//  data that is not there, send at a rate while bytes are still leaving.
//

#ifndef UARTModel_hpp
#define UARTModel_hpp

#include <cstdint>
#include <deque>
#include <functional>
#include <random>
#include <string>
#include <vector>

struct UARTModel {
    // What this UART is
    uint32_t clock = 96'000'000;
    uint32_t depth = 32, sendDepth = 32;
    bool automatic = true;              // MCR bit 5 is there and works
    bool there = true;
    bool reassertsAtEmpty = true;       // RTS comes back with an empty FIFO, or already below the trigger
    bool stuckCause = false;            // the interrupt that never ends
    bool foreignLine = false;           // the interrupt line is on, and it is not the UART's
    bool emptyTimeout = false;          // says once that a byte waits, and there is none
    uint32_t passingTimeout = 0;        // says so without a byte for as many looks at the cause, then no more
    uint32_t roomAt = 0;                // so many bytes are left in the FIFO when the interrupt for more comes
    uint32_t emptyAt = 0;               // and when the line status calls it empty
    uint32_t stuckStatus = 0;           // what the line status always reads as
    bool repeats = false;               // a full FIFO takes more, over what it holds: as many bytes leave as were written, but not the same
    bool rtsOnlyByItself = false;       // with automatic flow control on, RTS is the FIFO's alone and MCR bit 1 does nothing
    bool automaticIsAnEmptyBit = false; // MCR bit 5 can be written, and does nothing
    bool loopbackShowsIt = false;       // in loopback CTS is RTS as the FIFO has it. The Pi's has it as it was written, so nothing stops there
    uint32_t stuckModem = 0;            // bits of the modem register that always read as ones
    uint64_t accessTime = 150;          // ns

    // The other end
    uint32_t peerRate = 115200;
    uint32_t peerLag = 2;               // bytes that it still sends after RTS has gone off
    bool peerReady = true;              // our CTS
    std::deque<int> toUs;               // bytes to come, kBreak and kBadStop with them
    std::vector<uint8_t> fromUs;        // what it has understood
    uint32_t garbled = 0;               // what it has not
    std::function<void(uint8_t)> heard;
    static constexpr int kBreak = 0x100, kBadStop = 0x200;

    std::vector<std::string> violations;
    uint64_t now = 0;
    uint32_t lost = 0;                  // bytes from the other end that found the FIFO full
    unsigned reads[8] = {}, writes[8] = {};
    uint32_t everEnabled = 0;           // interrupts that were on at any moment since the test set this to 0

    // MARK: Registers

    uint32_t read(uint32_t r)
    {
        step();
        if (r > 7) { complain("a register that does not exist"); return 0; }
        reads[r]++;
        if (!there) { return 0; }
        const bool latch = line & 0x80;
        switch (r) {
        case 0:
            if (latch) { return divisor & 0xff; }
            silent = now;
            timeoutSaid = false;
            if (received.empty()) {
                if (!emptyTimeout) { complain("read of data that is not there"); }
                emptyTimeout = false;
                return 0;
            } else {
                const int byte = received.front();
                received.pop_front();
                revealErrors();
                updateRTS();
                return byte & 0xff;
            }
        case 1: return latch ? divisor >> 8 : enable;
        case 2: {
            const uint32_t c = cause();
            if (c == 2) { sendEmptyPending = false; }
            if (c == 0xc && passingTimeout) { passingTimeout--; }
            return c | (fifo & 1 ? 0xc0 : 0);
        }
        case 3: return line;
        case 4: return modem | stuckModem;
        case 5: {
            const uint32_t value = status | (received.empty() ? 0 : 1) | (sendFIFO.size() <= emptyAt ? 0x20 : 0) | (sendFIFO.empty() && !shifting ? 0x40 : 0);
            status = 0;
            return stuckStatus ? stuckStatus : value;
        }
        case 6: return cts() ? 0x10 : 0;
        default: return 0;
        }
    }

    void write(uint32_t r, uint32_t value)
    {
        step();
        if (r > 7) { complain("a register that does not exist"); return; }
        writes[r]++;
        if (!there) { return; }
        if (value > 0xff) { complain("more than eight bits"); }
        const bool latch = line & 0x80;
        switch (r) {
        case 0:
            if (latch) { newDivisor((divisor & 0xff00) | value); break; }
            sendEmptyPending = false;
            if (sendFIFO.size() < sendDepth) {
                sendFIFO.push_back(static_cast<uint8_t>(value));
            } else {
                overfilled++;
                if (repeats) {
                    sendFIFO[sendFIFO.size() - sendDepth] = static_cast<uint8_t>(value);
                    sendFIFO.push_back(static_cast<uint8_t>(value));
                }
                if (!(modem & 0x10)) { complain("write to a full FIFO"); }
            }
            break;
        case 1:
            if (latch) { newDivisor((divisor & 0xff) | value << 8); break; }
            if ((value & 2) && !(enable & 2) && sendFIFO.empty()) { sendEmptyPending = true; }
            enable = value & 0xf;
            everEnabled |= enable;
            break;
        case 2:
            if ((value & 0xc0) != 0x80) { complain("another trigger level than half of the FIFO"); }
            fifo = value;
            if (value & 4) { sendFIFO.clear(); sendEmptyPending = true; }
            if (value & 2) { received.clear(); updateRTS(); }               // after that: both are empty at once, so RTS lets nothing go
            break;
        case 3: line = value; break;
        case 4:
            modem = automatic ? value : value & ~0x20u;
            updateRTS();
            break;
        default: complain("write to a register that is only read");
        }
    }

    /// The interrupt's line.
    bool interrupt() const { return stuckCause || foreignLine || cause() != 1; }
    bool rts() const { return rtsOn && !(modem & 0x10); }       // on the wire
    uint32_t rate() const { return divisor ? clock / 16 / divisor : 0; }
    uint32_t enabled() const { return enable; }
    uint32_t modemControl() const { return modem; }
    uint32_t inFIFO() const { return static_cast<uint32_t>(received.size()); }
    bool quiet() const { return sendFIFO.empty() && !shifting; }
    unsigned overfilled = 0;

    // MARK: Time

    void run(uint64_t ns)
    {
        const uint64_t end = now + ns;
        startPeer();
        while (true) {
            const uint64_t next = nextEvent();
            if (next > end) { break; }
            now = next > now ? next : now;
            happen();
        }
        now = end;
        startSending();
        startPeer();
    }

    void complain(const char *what) { if (violations.size() < 20) { violations.push_back(what); } }

private:
    uint32_t enable = 5, fifo = 0, line = 0x1b, modem = 0x02, status = 0, divisor = 0x1234;     // something, as a firmware may leave it
    std::deque<int> received;                                   // with error bits
    std::deque<uint8_t> sendFIFO;
    bool shifting = false, sendEmptyPending = false, rtsOn = true, timeoutSaid = false;
    uint8_t shift = 0;
    uint64_t shiftEnds = 0, silent = 0;
    uint32_t shiftRate = 0;
    bool peerSending = false;
    int peerByte = 0;
    uint64_t peerEnds = 0;
    uint32_t peerAfter = 0;                                     // bytes sent since RTS went off

    void step() { run(accessTime); }
    uint64_t byteTime(uint32_t atRate) const { return 10'000'000'000ull / atRate; }
    uint64_t ourByteTime() const { return 10ull * 16 * divisor * 1'000'000'000 / clock; }
    bool cts() const { return !(modem & 0x10) ? peerReady : loopbackShowsIt ? rtsOn : modem & 2; }

    void newDivisor(uint32_t value)
    {
        if (shifting || !sendFIFO.empty()) { complain("the rate changes while bytes are leaving"); }
        divisor = value;
    }

    uint32_t cause() const
    {
        if ((enable & 4) && (status & 0x1e)) { return 6; }
        if ((enable & 1) && received.size() >= depth / 2) { return 4; }
        if ((enable & 1) && ((!received.empty() && divisor && now >= silent + 4 * ourByteTime()) || emptyTimeout || passingTimeout)) { return 0xc; }
        if ((enable & 2) && sendEmptyPending) { return 2; }
        return stuckCause ? 6 : 1;
    }

    /// Automatic flow control turns RTS off at the trigger level.
    void updateRTS()
    {
        if (!(modem & 2) && !(rtsOnlyByItself && (modem & 0x20))) {
            rtsOn = false;
        } else if (!(modem & 0x20) || automaticIsAnEmptyBit) {
            rtsOn = true;
        } else if (received.size() >= depth / 2) {
            rtsOn = false;
        } else if (!reassertsAtEmpty || received.empty()) {
            rtsOn = true;
        }
        startSending();
    }

    /// An error belongs to its byte, and is seen when that is the next one.
    void revealErrors()
    {
        if (!received.empty() && !(received.front() & 0x1000)) {
            const int next = received.front();
            received.front() |= 0x1000;
            if (next & kBreak) { status |= 0x18; } else if (next & kBadStop) { status |= 0x08; }
        }
    }

    void arrives(int byte)
    {
        silent = now;
        if (received.size() >= depth) {
            status |= 2;
            lost += !(modem & 0x10);
        } else {
            received.push_back(byte);
            if (received.size() == 1) { revealErrors(); }
        }
        updateRTS();
    }

    void startSending()
    {
        if (!shifting && !sendFIFO.empty() && divisor && (!(modem & 0x20) || automaticIsAnEmptyBit || cts())) {
            if ((line & 0x7f) != 3) { complain("a byte leaves in another form than 8N1"); }
            shift = sendFIFO.front();
            sendFIFO.pop_front();
            if (sendFIFO.size() == roomAt) { sendEmptyPending = true; }
            shifting = true;
            shiftRate = rate();
            shiftEnds = now + ourByteTime();
        }
    }

    void startPeer()
    {
        if (peerSending || toUs.empty()) { return; }
        if (rts()) { peerAfter = 0; } else if (peerAfter++ >= peerLag) { peerAfter = peerLag; return; }
        peerByte = toUs.front();
        toUs.pop_front();
        peerSending = true;
        peerEnds = now + byteTime(peerRate);
    }

    static bool near(uint32_t a, uint32_t b) { return a > b ? (a - b) * 40ull < b : (b - a) * 40ull < b; }   // 2.5 percent

    uint64_t nextEvent() const
    {
        uint64_t next = ~0ull;
        if (shifting) { next = shiftEnds; }
        if (peerSending && peerEnds < next) { next = peerEnds; }
        return next;
    }

    void happen()
    {
        if (shifting && shiftEnds <= now) {
            shifting = false;
            if (modem & 0x10) {
                arrives(shift);
            } else if (near(shiftRate, peerRate)) {
                fromUs.push_back(shift);
                if (heard) { heard(shift); }
            } else {
                garbled++;
            }
        }
        if (peerSending && peerEnds <= now) {
            peerSending = false;
            if (!(modem & 0x10)) { arrives(near(rate(), peerRate) ? peerByte : (peerByte ^ 0x5a) | kBadStop); }
        }
        startSending();
        startPeer();
    }
};

#endif /* UARTModel_hpp */
