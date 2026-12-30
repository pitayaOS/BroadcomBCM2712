// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// The host's registers, the slot's pins, the memory for the DMA and the callers' memory, as SD::Host asks for them. SD::Host is a template and knows
// no more of this class than its public calls. unmap(), copyIn() and copyOut() also say whether they worked, and SD::Host looks at that.

#ifndef SDDriver_hpp
#define SDDriver_hpp

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>

#include "SDTypes.hpp"

namespace SD {

/// Whether this is the card with the CID `cid`: 16 bytes as the card has them, of which the last, the checksum, does not count
inline bool isCard(const Card &card, const uint8_t *cid, uint32_t length)
{
    if (cid == nullptr || length != 16) {
        return false;
    }
    for (uint32_t i = 0; i < 15; i++) {
        if (cid[i] != card.identity[i]) {
            return false;
        }
    }
    return true;
}

/// A property of the device tree's node, if it is there
struct Property {
    bool there = false;
    const uint8_t *bytes = nullptr;                 ///< Null if it is there but is not data
    uint32_t length = 0;
};

/// Whether the Pi was started from the card in the slot: the property `boot-mode` of the device tree's node /chosen/bootloader, 4 bytes, the highest first, is 1. Missing, or
/// of another length: it was not. The only place that knows this form.
bool startedFromCard();

/// What the node's property `cards` lets this driver do. Every card shows in any case.
enum class Cards {
    neverWritten,       ///< It is missing or says something else: no card is written to
    all,                ///< "all": on a D0 every card may be written to, on another chip none
};

/// A text in the device tree ends with a 0 and has nothing behind it.
inline Cards whichCards(Property cards)
{
    constexpr char all[] = "all";
    bool same = cards.bytes && cards.length == sizeof(all);
    for (uint32_t i = 0; same && i < sizeof(all); i++) { same = cards.bytes[i] == uint8_t(all[i]); }
    return same ? Cards::all : Cards::neverWritten;
}

/// The chip's step, by the property `pin-layout` of the device tree's node /arm-io/gpio: "d0", or "c0" for C0 and C1
inline bool isStep(Property pinLayout, const char *step)
{
    bool same = pinLayout.bytes && pinLayout.length == 3;           // two letters and the 0
    for (uint32_t i = 0; same && i < 3; i++) { same = pinLayout.bytes[i] == uint8_t(step[i]); }
    return same;
}

/// The modes that are allowed if nobody says which, by the chip's step: a bit for each, as only() gives it. `why` gets the reason, for the log.
inline uint32_t modesByChip(Property pinLayout, const char *&why)
{
    if (isStep(pinLayout, "d0")) {
        why = "as the chip is a D0";
        return kSlowModes | only(Mode::DDR50);                      // the others at 1.8 V were not right on a Pi yet
    }
    why = isStep(pinLayout, "c0") ? "as the chip is a C0 or C1, where nobody has tried 1.8 V" : pinLayout.there ? "as the device tree names a chip that is not known here" : "as the device tree does not say which chip this is";
    return kSlowModes;
}

/// The same for this machine
uint32_t modesByChip(const char *&why);
bool isD0();

/// The blocks of this card that may be written to. `d0`: the chip is one; on the others nobody has tried writing yet, so no card is written to there. Two properties of the node are
/// for tests, and only narrow that: `only-card` names the one card that may be written to, and `write-range` some of its blocks; it needs `only-card`, since block numbers mean nothing
/// without the card that they belong to. What does not fit means: none.
inline Range mayBeWritten(const Card &card, Cards cards, bool d0, Property onlyCard, Property writeRange)
{
    const Range nothing, all = { 0, card.sectors };
    const bool named = onlyCard.there && isCard(card, onlyCard.bytes, onlyCard.length);
    if (cards != Cards::all || !d0 || (onlyCard.there && !named)) { return nothing; }
    if (!writeRange.there) { return all; }
    if (!named || writeRange.bytes == nullptr || writeRange.length != 16) { return nothing; }
    uint64_t numbers[2] = {};                       // first block and count, each 64 bits, the lowest byte first
    for (uint32_t i = 0; i < 16; i++) { numbers[i / 8] |= uint64_t(writeRange.bytes[i]) << i % 8 * 8; }
    return all.has(numbers[0], numbers[1]) ? Range { numbers[0], numbers[1] } : nothing;
}

/// Whether a card is in the slot, by two witnesses: the host's card detect (24h: bit 17 stable, bit 16 inserted) and the pin of the slot's switch (5; low if a card is in). Either
/// of them may be stuck. So what one says only counts against the other once it was seen to say both; and a card has only come if one of them was seen to change to that.
class SlotWatch {
public:
    enum Says : uint8_t { nothing, empty, card };

    /// true: one of them says something else than the last time. Call it at intervals. `wasOut`: the host remembers that a card was taken out since then, though there may be one again.
    bool look(uint32_t state, uint32_t levels, uint32_t inputs, bool wasOut = false)
    {
        if (wasOut) { _host.set(empty); }
        const Says host = !(state >> 17 & 1) ? _host.now : state >> 16 & 1 ? card : empty;             // not stable: it has not made up its mind
        const Says pin = !(inputs >> 5 & 1) ? nothing : levels >> 5 & 1 ? empty : card;
        const bool came = (_host.now == empty && host == card) || (_pin.now == empty && pin == card), changes = wasOut || _host.now != host || _pin.now != pin;
        _host.set(host);
        _pin.set(pin);
        if (came) { _waits = 1; } else if (_waits && _waits < 4) { _waits++; }
        if (isEmpty() || !saysCard()) { _waits = 0; }
        return changes;
    }
    /// A card has come, and was still there at the next look: contacts take a moment to settle. If the two disagree they get two looks more. Only true until take().
    bool hasCome() const { return _waits >= 4 || (_waits >= 2 && !_host.denies() && !_pin.denies()); }
    void take() { _waits = 0; }
    /// A card may be in the slot, and nobody who can be relied on denies it
    bool mayHaveCard() const { return saysCard() && !_host.denies() && !_pin.denies(); }
    /// Each one that can be relied on says that the slot is empty, and there is one
    bool isEmpty() const { return (_host.denies() || _pin.denies()) && !_host.confirms() && !_pin.confirms(); }
    /// One of them was seen to follow the slot
    bool follows() const { return _host.both() || _pin.both(); }
    bool waits() const { return _waits; }
    Says host() const { return _host.now; }
    Says pin() const { return _pin.now; }

private:
    struct Witness {
        Says now = nothing;
        uint8_t said = 0;
        void set(Says says) { now = says; said |= 1 << says; }
        bool both() const { return (said & 6) == 6; }
        bool denies() const { return both() && now == empty; }
        bool confirms() const { return both() && now == card; }
    };
    bool saysCard() const { return _host.now == card || _pin.now == card; }
    Witness _host, _pin;
    uint8_t _waits = 0;                             ///< Looks since a card has come, that one included. 0: none has
};

/// `name` of the node, as mayBeWritten() reads it. The bytes are the node's
Property property(IOService *provider, const char *name);

/// A request with what Hardware needs to know of it: derive yours from it
struct MemoryRequest : Request {
    IOMemoryDescriptor *memory = nullptr;           ///< prepared, from before SD::Host::begin() until SD::Host::end() has said that the request is over
};

/// What SD::Host asks for. Each Request that it is given has to be a MemoryRequest.
class Hardware {
public:
    /// Maps the registers and the slot's pins, and gets the memory for the buffer and the DMA. false: one line in the log has said why; release() is needed all the same
    bool prepare(IOService *provider);
    /// Gives everything back. No DMA may run any more; if that is not certain, `keepsBuffer`: then the buffer and the table are never given back. Harmless if there is nothing
    void release(bool keepsBuffer = false);
    bool usesDMA() const;                                   ///< to the callers' memory; false with the node's `no-dma`

    uint32_t read(uint32_t offset);
    void write(uint32_t offset, uint32_t value);
    void changePins(uint32_t clear, uint32_t set);
    void readPins(uint32_t &levels, uint32_t &inputs);      ///< of the always-on block, a bit for each: 1 is high, and 1 is an input. For the log
    void delay(uint32_t microseconds);
    void sleep(uint32_t milliseconds);
    uint64_t now();                                         ///< microseconds that only go up; also while a thread sleeps
    uint8_t *buffer();
    uint64_t address();
    void flush(uint32_t offset, uint32_t length);
    uint32_t map(Request &request, uint64_t offset, uint32_t length, Segment *segments, uint32_t capacity);
    bool unmap(Request &request);
    bool copyIn(Request &request, uint64_t offset, uint32_t length);
    bool copyOut(Request &request, uint64_t offset, uint32_t length);
    /// How many bytes from its start on the buffer has the same as that part of the caller's memory
    uint32_t compare(Request &request, uint64_t offset, uint32_t length);

private:
    static bool find(IOService *provider, uint64_t &host, uint64_t &pins);
    const char *cachesFail();

    IOMemoryMap *_registers = nullptr, *_pins = nullptr;
    volatile uint8_t *_host = nullptr, *_pinBlock = nullptr; ///< Where the processor sees them
    IOBufferMemoryDescriptor *_memory = nullptr;            ///< kBufferSize and kTableSize bytes in one piece
    bool _prepared = false;                                 ///< that memory
    uint8_t *_data = nullptr;
    uint64_t _address = 0;
    bool _direct = false;
    uint64_t _from = 0;                                     ///< What map() has made ready
    uint32_t _length = 0;
};

} // namespace SD

#endif /* SDDriver_hpp */
