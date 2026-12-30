// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// What surrounds SDHost.hpp in the tests: the model of host and card, the caller's memory, and what the model does not have.

#ifndef Pi_hpp
#define Pi_hpp

#include <array>
#include "SDModel.hpp"      // it leaves some headers to whoever includes it
#include "SDHost.hpp"
#include <cstring>
#include <random>

struct Hardware {
    SDModel *model = nullptr;
    uint64_t at = 0;                                        ///< Where the caller's memory begins in SDModel::caller
    enum Map { good, cannot, tooMany, tooShort } mapping = good;
    uint32_t mostSegments = SD::kSegments;
    uint64_t lowest = 0;                                    ///< Not 0: a host with 32-bit addresses, and the buffer here
    std::function<uint32_t(int command, uint32_t answer)> answer;     ///< Changes what the card says at 10h
    std::function<uint32_t(uint32_t answer)> stopAnswer;    ///< and at 1Ch
    std::function<uint32_t(uint32_t offset, uint32_t value)> seen;    ///< Changes what is read elsewhere
    std::function<void(uint32_t offset, uint32_t length)> flushed;
    std::function<void()> mapped, copied;                   ///< Something happens in the middle of begin()
    int switched = -1;                                      ///< Not -1: what the card says it has chosen, in the answer to the second CMD6
    int last = -1;
    uint32_t compare(SD::Request &, uint64_t offset, uint32_t length)
    {
        for (uint32_t i = 0; i < length; i++) { if (buffer()[i] != model->caller.cpu[at + offset + i]) { return i; } }
        return length;
    }
    unsigned maps = 0, unmaps = 0, copiesIn = 0, copiesOut = 0;
    bool copyFails = false, unmapFails = false;             ///< The kernel says that it could not

    uint32_t read(uint32_t offset)
    {
        uint32_t value = model->read(offset);
        if (offset == 0x10 && answer) { value = answer(last, value); }
        if (offset == 0x1c && stopAnswer && (last == 18 || last == 25)) { value = stopAnswer(value); }
        return seen ? seen(offset, value) : value;
    }
    void write(uint32_t offset, uint32_t value)
    {
        if (offset == 0x0c) { last = int(value >> 24); }
        if (lowest) {                                       // the model only knows the long table: translate
            if (offset == 0x28) {
                if ((value >> 3 & 3) != 2) { model->violations.push_back("not the short table"); }
                value |= 8;
            }
            if (offset == 0x58) {
                if (value != lowest + SD::kBufferSize) { model->violations.push_back("the table is elsewhere"); }
                value = uint32_t(SDModel::kAddress + kLong);
            }
            if (offset == 0x5c) {
                if (value) { model->violations.push_back("an upper half for a host without one"); }
                value = SDModel::kAddress >> 32;
            }
        }
        model->write(offset, value);
    }
    void changePins(uint32_t clear, uint32_t set) { model->writePins((model->readPins() & ~clear) | set); }
    void readPins(uint32_t &levels, uint32_t &inputs) { levels = model->readPins(); inputs = model->pinInputs; }
    void delay(uint32_t us) { model->advance(us); }
    uint64_t oversleeps = 0;                                ///< Microseconds that each sleep lasts longer than asked for, as a kernel's do
    void sleep(uint32_t ms) { model->sleep(ms); if (oversleeps) { model->advance(oversleeps); } }
    uint8_t *buffer() { return model->buffer(); }
    uint64_t now() { return model->now + 60000000; }
    uint64_t address() { return lowest ? lowest : SDModel::kAddress; }

    static constexpr uint32_t kLong = SD::kBufferSize + 2048;
    void flush(uint32_t offset, uint32_t length)
    {
        model->flush(offset, length);
        if (flushed) { flushed(offset, length); }
        if (switched >= 0 && offset == 0 && length == 64 && std::count_if(model->commands.begin(), model->commands.end(), [](auto &c) { return c.first == 6; }) == 2) { buffer()[16] = uint8_t(switched); }
        if (lowest && offset == SD::kBufferSize) {
            uint32_t entries = 0;
            for (uint32_t i = 0; i < length; i += 8) {
                uint32_t two[2], three[3];
                memcpy(two, buffer() + offset + i, 8);
                const uint64_t to = two[1] - lowest + SDModel::kAddress;
                three[0] = two[0]; three[1] = uint32_t(to); three[2] = uint32_t(to >> 32);
                memcpy(buffer() + kLong + entries++ * 12, three, 12);
            }
            model->flush(kLong, entries * 12);
        }
    }
    uint32_t map(SD::Request &, uint64_t offset, uint32_t length, SD::Segment *segments, uint32_t capacity)
    {
        if (mapping == cannot) { return 0; }
        const uint32_t room = std::min(capacity, mostSegments);
        uint32_t n = 0;
        for (uint64_t from = at + offset, end = from + length; from < end;) {
            const uint32_t part = uint32_t(std::min<uint64_t>(end - from, SDModel::kPage - from % SDModel::kPage));
            if (n == room) { return 0; }
            segments[n++] = { SDModel::callerAddress(from), part };
            from += part;
        }
        maps++;
        if (mapped) { mapped(); }
        model->map(at + offset, length);
        if (mapping == tooShort) { segments[n - 1].length -= 64; }
        if (mapping == tooMany) {                           // each of them good, and together more than there is room for
            for (uint32_t i = 0; i < capacity; i++) { segments[i] = { SDModel::callerAddress(at + offset), 64 }; }
            return capacity + 1;
        }
        return n;
    }
    bool unmap(SD::Request &) { unmaps++; model->unmap(); return !unmapFails; }
    bool copyIn(SD::Request &, uint64_t offset, uint32_t length) { copiesIn++; if (copied) { copied(); } if (copyFails) { return false; } memcpy(buffer(), &model->caller.cpu[at + offset], length); return true; }
    bool copyOut(SD::Request &, uint64_t offset, uint32_t length) { copiesOut++; if (copyFails) { return false; } memcpy(&model->caller.cpu[at + offset], buffer(), length); return true; }
};

/// The driver around SD::Host, as small as it can be
struct Pi {
    SDModel model;
    SD::Host<Hardware> host;
    std::vector<bool> ways;                                 ///< direct() of each piece that was started
    std::vector<SD::Status> results;                        ///< of each try, as the driver sees them
    uint64_t longest = 0;                                   ///< call of begin() or end()

    Pi() { host.hardware.model = &model; }
    Pi(const Pi &) = delete;

    template <class Model> static void newSystem(Model &model) { if constexpr (requires { model.newSystem(); }) { model.newSystem(); } }  // a simpler model may not know it
    SD::Found identify()
    {
        newSystem(model);
        const SD::Found found = host.identify();
        if (found == SD::Found::card) { model.commands.clear(); }
        return found;
    }
    bool start(uint64_t writableFrom = 0, uint64_t writable = ~0ull)
    {
        const bool ok = identify() == SD::Found::card;
        host.allowWrites({ writableFrom, writable == ~0ull ? model.sectors : writable });
        return ok;
    }
    template <class F> auto timed(F call)
    {
        const uint64_t before = model.now;
        auto result = call();
        longest = std::max(longest, model.now - before);
        return result;
    }
    /// One piece. true: the request is over.
    bool piece(SD::Request &request)
    {
        SD::Status result = timed([&] { return host.begin(request); });
        if (result == SD::Status::ok) {
            ways.push_back(host.direct());
            host.arm();
            uint32_t status = 0;
            bool ended = false;
            for (const uint64_t until = model.now + SD::kTransferTimeout * 1000ull; !ended && model.now < until && host.patience();) {
                if (model.line()) { ended = host.interrupted(result, status); }
                if (!ended) { model.advance(50); }
            }
            if (!ended) { result = SD::Status::timeout; }
        }
        results.push_back(result);
        const bool over = timed([&] { return host.end(request, result); });
        if (host.loss() == SD::Loss::hostHangs) { return over; }
        if (host.blocks() || model.line() || model.read(0x38)) { model.violations.push_back("a piece or an interrupt is left after end()"); }
        if (model.mappedTo) { model.violations.push_back("memory is still mapped after end()"); }
        return over;
    }
    /// The whole request; true if it went well
    bool run(SD::Request &request)
    {
        for (unsigned i = 0; i < 100; i++) {
            if (piece(request)) { return request.done == request.count; }
        }
        model.violations.push_back("a request without an end");
        return false;
    }
    bool read(uint64_t block, uint64_t count, uint64_t at = 0)
    {
        host.hardware.at = at;
        SD::Request request { .block = block, .count = count };
        return run(request);
    }
    bool write(uint64_t block, uint64_t count, uint64_t at = 0)
    {
        host.hardware.at = at;
        SD::Request request { .block = block, .count = count, .write = true };
        return run(request);
    }
    unsigned sent(int command) const { return unsigned(std::count_if(model.commands.begin(), model.commands.end(), [=](auto &c) { return c.first == command; })); }

    // The caller's memory
    void fill(uint32_t seed)
    {
        std::minstd_rand random(seed + 1);
        for (auto &byte : model.caller.cpu) { byte = uint8_t(random() >> 8); }
    }
    bool holds(uint64_t at, uint64_t block, uint64_t count) const
    {
        for (uint64_t i = 0; i < count; i++) {
            const auto wanted = model.content(block + i);
            if (memcmp(wanted.data(), &model.caller.cpu[at + i * 512], 512)) { return false; }
        }
        return true;
    }
};

#endif /* Pi_hpp */
