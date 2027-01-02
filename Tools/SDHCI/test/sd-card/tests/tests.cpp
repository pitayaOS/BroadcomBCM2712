// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

#include "Board.hpp"
#include <random>
#include <unistd.h>

using Fault = SDModel::Fault;
using Clock = std::chrono::steady_clock;
constexpr uint64_t kSecond = 1000000;                       ///< in microseconds
constexpr int kOften = 1 << 30;

static std::atomic<unsigned> failures;
static const char *current = "";
#define CHECK(x) do { if (!(x)) { failures++; printf("  %s:%d: %s\n", current, __LINE__, #x); } } while (0)

struct Test { const char *name; void (*run)(); };
static std::vector<Test> &tests() { static std::vector<Test> all; return all; }
#define TEST(name) static void name(); static const bool name##_ = (tests().push_back({ #name, name }), true); static void name()

static std::vector<std::string> takeLog()
{
    std::lock_guard hold(standin::logLock);
    return std::exchange(standin::lines, {});
}
static bool says(const std::vector<std::string> &log, const char *what)
{
    return std::any_of(log.begin(), log.end(), [=](auto &line) { return line.find(what) != std::string::npos; });
}

/// A request as macOS makes it. It lies on the maker's stack; the completion's struct is gone right after the call.
struct Io {
    IOMemoryDescriptor *memory = new IOMemoryDescriptor;
    uint64_t block = 0, count = 0;
    std::atomic<int> completions { 0 };
    bool accepted = false;                                  ///< By doAsyncReadWrite(): then there is one completion, else none. A request may be refused after its memory was prepared
    std::atomic<IOReturn> status { kIOReturnInvalid };
    std::atomic<uint64_t> bytes { 0 };
    std::atomic<uint64_t> ended { 0 };                      ///< when, in microseconds
    std::function<void(Io &)> then;

    Io(bool write, uint64_t block, uint64_t count, uint64_t at) : block(block), count(count)
    {
        memory->direction = write ? kIODirectionOut : kIODirectionIn;
        memory->at = at;
        memory->length = count * 512;
    }
    ~Io()
    {
        CHECK(memory->count() == 1 && memory->prepared == 0 && completions == int(accepted));
        memory->release();
    }
    static void complete(void *target, void *parameter, IOReturn status, UInt64 bytes)
    {
        Io &io = *static_cast<Io *>(target);
        CHECK(parameter == &io.count && !standin::atInterrupt);
        CHECK(io.memory->prepared == 0 && io.memory->count() == 1);         // given back before macOS hears of it
        io.status = status;
        io.bytes = bytes;
        io.ended = standin::micros.load();
        if (io.then) { io.then(io); }
        io.completions++;
        standin::wake(target);                              // from here on there may be no Io any more
    }
    IOReturn send(BroadcomBCM2712SDCard &disk)
    {
        IOStorageCompletion completion { this, complete, &count };
        IOStorageAttributes attributes;
        const IOReturn result = disk.doAsyncReadWrite(memory, block, count, &attributes, &completion);
        accepted = result == kIOReturnSuccess;
        memset(&completion, 0xee, sizeof(completion));
        return result;
    }
    bool wait()
    {
        const bool came = standin::waitFor(this, 300 * kSecond, [this] { return completions > 0; });
        if (!came) { failures++; printf("  %s: no completion\n", current); fflush(stdout); abort(); }
        return completions == 1;
    }
    bool good() { return wait() && status == kIOReturnSuccess && bytes == count * 512; }
    bool run(BroadcomBCM2712SDCard &disk) { return send(disk) == kIOReturnSuccess && good(); }
};

struct Mac {
    Board board;
    BroadcomBCM2712SDHCI *slot = new BroadcomBCM2712SDHCI;
    BroadcomBCM2712SDCard *disk = nullptr;                  ///< The card that the slot had when somebody last asked newest(); held, as macOS may hold it
    bool started = false;

    explicit Mac(bool writable = true)
    {
        takeLog();
        board.setTree("cards", { 'a', 'l', 'l', 0 });
        board.chip(writable ? "d0" : "c0");                  // with "all" that decides whether a card may be written to
        board.started(writable);
    }
    bool start() { started = slot->init() && slot->start(board.node); newest(); return started; }
    /// The object of the card that the slot has now
    BroadcomBCM2712SDCard *newest()
    {
        BroadcomBCM2712SDCard *card = nullptr;
        {
            std::lock_guard hold(slot->belowLock);
            if (!slot->below.empty()) { card = static_cast<BroadcomBCM2712SDCard *>(slot->below.back()); card->retain(); }
        }
        OSSafeReleaseNULL(disk);
        return disk = card;
    }
    /// As IOKit does it: first what is below
    void stop()
    {
        if (!started) { return; }
        for (;;) {
            IOService *card = nullptr;
            { std::lock_guard hold(slot->belowLock); if (!slot->below.empty()) { card = slot->below.back(); card->retain(); } }
            if (!card) { break; }
            card->terminate(0, true);
            card->release();
        }
        slot->stop(board.node);
        started = false;
    }
    ~Mac()
    {
        stop();
        CHECK(!board.node->canInterrupt() && !board.node->handled());
        OSSafeReleaseNULL(disk);
        slot->release();
        { standin::Idle rest; for (int i = 0; i < 2000 && standin::threads; i++) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); } }
        CHECK(standin::threads == 0 && standin::allocations == 0 && standin::objects == int(4 + board.node->properties.size() + board.arm->properties.size() + board.loader->properties.size() + board.gpio->properties.size()));     // the node, its registers and its properties
        CHECK(!board.hosts && !board.pins && !board.buffers && !board.prepared && !board.mapped);
        std::lock_guard hold(board.lock);
        for (auto &v : board.model.violations) { failures++; printf("  %s: violation: %s\n", current, v.c_str()); break; }
        std::lock_guard also(standin::logLock);
        for (auto &v : standin::violations) { failures++; printf("  %s: violation: %s\n", current, v.c_str()); }
        standin::violations.clear();
    }
    void faults(std::vector<Fault> list) { std::lock_guard hold(board.lock); board.model.faults = std::move(list); }
    void fill(uint64_t at, uint64_t blocks, uint32_t seed)
    {
        std::lock_guard hold(board.lock);
        std::minstd_rand random(seed + 1);
        for (uint64_t i = 0; i < blocks * 512; i++) { board.model.caller.cpu[at + i] = uint8_t(random() >> 8); }
    }
    bool holds(uint64_t at, uint64_t block, uint64_t blocks)
    {
        std::lock_guard hold(board.lock);
        for (uint64_t i = 0; i < blocks; i++) {
            const auto wanted = board.model.content(block + i);
            if (memcmp(wanted.data(), &board.model.caller.cpu[at + i * 512], 512)) { return false; }
        }
        return true;
    }
    size_t written() { std::lock_guard hold(board.lock); return board.model.written.size(); }
    unsigned sent(int command)
    {
        std::lock_guard hold(board.lock);
        return unsigned(std::count_if(board.model.commands.begin(), board.model.commands.end(), [=](auto &c) { return c.first == command; }));
    }
    bool read(uint64_t block, uint64_t count, uint64_t at = 0) { Io io(false, block, count, at); return io.run(*disk) && holds(at, block, count); }
    bool write(uint64_t block, uint64_t count, uint64_t at = 0) { fill(at, count, uint32_t(block)); Io io(true, block, count, at); return io.run(*disk) && holds(at, block, count); }
};

static std::vector<uint8_t> numbers(uint64_t a, uint64_t b)
{
    std::vector<uint8_t> bytes(16);
    memcpy(&bytes[0], &a, 8);
    memcpy(&bytes[8], &b, 8);
    return bytes;
}
static const std::vector<uint8_t> kThisCard = { 3, 0x53, 0x44, 0x53, 0x4e, 0x33, 0x32, 0x47, 0x85, 0x12, 0x12, 0x34, 0x56, 0x78, 0x01, 0xff };

static size_t lines(const std::vector<std::string> &log, const char *what) { return size_t(std::count_if(log.begin(), log.end(), [=](auto &line) { return line.find(what) != std::string::npos; })); }
/// Without the lines that say what was found, which modes are allowed, and what the slot says
static std::vector<std::string> without(std::vector<std::string> log) { std::erase_if(log, [](auto &line) { return line.find("found: ") != std::string::npos || line.find("SDHCI: modes 0x") != std::string::npos || line.find("SDHCI: the slot: ") != std::string::npos; }); return log; }
static void makeFast(Mac &mac)
{
    mac.board.setTree("modes", { 0x3f, 0, 0, 0 });          // by itself the driver does not try all of them
    mac.board.model.capabilities[0] = 0x55eec832;
    mac.board.model.capabilities[1] = 0x8000a527;
    mac.board.model.functions = 0x1f;
    mac.board.model.takes18 = true;
}

/// The driver is on by its own wish, and in no power state that it has does it keep the machine from sleeping.
static bool sleepsIfAsked(Mac &mac)
{
    bool may = mac.slot->powerStateCount == 2 && mac.slot->powerState == 1 && mac.slot->givenStates[1].capabilityFlags & kIOPMDeviceUsable;
    for (unsigned long i = 0; may && i < mac.slot->powerStateCount; i++) { may = !(mac.slot->givenStates[i].capabilityFlags & (kIOPMPreventSystemSleep | kIOPMPreventIdleSleep)); }
    return may;
}

// MARK: Start

TEST(starts_and_says_what_it_is)
{
    Mac mac(false);
    if (!mac.start() || !mac.disk) { CHECK(!"it starts"); return; }
    BroadcomBCM2712SDCard &disk = *mac.disk;
    CHECK(disk.registered == 1 && mac.slot->registered == 1);
    const auto log = takeLog();
    CHECK(log.size() == 6 && log[1] == "BroadcomBCM2712SDHCI: modes 0x03, as the chip is a C0 or C1, where nobody has tried 1.8 V\n" && log[2] == "BroadcomBCM2712SDHCI: SN32G 8.5, 30437 MiB, high speed at 50 MHz, not the card that the Pi was started from, read-only\n");
    CHECK(log[3] == "BroadcomBCM2712SDHCI: host 0x1168c832 0x00000000, DMA to the callers' memory\n");
    CHECK(log[4] == "BroadcomBCM2712SDHCI: 1Ch after the first read of several blocks: 0x00000b00, which is the card's answer to the host's CMD12\n");
    CHECK(log[5] == "BroadcomBCM2712SDHCI: nothing is written to any card: nobody has tried that yet on a chip that is not a D0\n");
    UInt64 number = 0;
    bool yes = false, changed = true;
    CHECK(disk.reportBlockSize(&number) == kIOReturnSuccess && number == 512);
    CHECK(disk.reportMaxValidBlock(&number) == kIOReturnSuccess && number == mac.board.model.sectors - 1);
    CHECK(disk.reportRemovability(&yes) == kIOReturnSuccess && yes);
    yes = false;
    CHECK(disk.reportEjectability(&yes) == kIOReturnSuccess && yes);
    CHECK(disk.reportMediaState(&yes, &changed) == kIOReturnSuccess && yes && !changed && disk.reportMediaState(&yes) == kIOReturnSuccess);
    yes = false;
    CHECK(disk.reportWriteProtection(&yes) == kIOReturnSuccess && yes);
    CHECK(!strcmp(disk.getVendorString(), "SD") && !strcmp(disk.getProductString(), "SN32G") && !strcmp(disk.getRevisionString(), "8.5") && disk.getAdditionalDeviceInfoString());
    CHECK(disk.doSynchronize(0, 0) == kIOReturnSuccess && disk.doSynchronizeCache() == kIOReturnSuccess);
    IOBlockStorageDeviceExtent extent { 0, 1 };
    CHECK(disk.doUnmap(&extent, 1) == kIOReturnUnsupported && disk.doUnmap(&extent, 0) == kIOReturnUnsupported);
    CHECK(disk.doFormatMedia(0) == kIOReturnUnsupported && disk.doGetFormatCapacities(nullptr, 0) == 0);
    CHECK(disk.text("Protocol Characteristics", "Physical Interconnect") == "Secure Digital" && disk.text("Protocol Characteristics", "Physical Interconnect Location") == "External" && disk.word("EmbeddedDeviceTypeRoot") == "(none)");
    CHECK(disk.text("Device Characteristics", "Product Name") == "SN32G" && disk.text("Device Characteristics", "Medium Type") == "Solid State");
    CHECK(disk.text("Device Characteristics", "Serial Number") == "035344534e33324785121234567801" && disk.word("AppleNANDStatus") == "(none)" && disk.IOService::number("IOMaximumByteCountRead") == 1024 * 1024);
    CHECK(mac.written() == 0);
}

/// What the node's `cards`, the card that the Pi was started from, and the two properties for tests make of a disk
TEST(says_who_may_be_written_to)
{
    using Bytes = std::vector<uint8_t>;
    const Bytes boot = { 'b', 'o', 'o', 't', 0 }, all = { 'a', 'l', 'l', 0 }, none, started = { 0, 0, 0, 1 }, other(16);
    enum { no, yes };                                       // written to, in whole or in part
    struct { const Bytes *cards; Bytes mode; Bytes only, range; int expect; } cases[] = {
        { &boot, started, {}, {}, no }, { &boot, { 0, 0, 0, 6 }, {}, {}, no }, { &boot, {}, {}, {}, no },
        { &all, { 0, 0, 1 }, {}, {}, yes }, { &all, { 0, 0, 0, 1, 0 }, {}, {}, yes }, { &all, { 0, 1, 0, 1 }, {}, {}, yes },        // not started from it, by a `boot-mode` that is not right
        { &all, started, {}, {}, yes }, { &all, { 0, 0, 0, 6 }, {}, {}, yes }, { &all, {}, {}, {}, yes }, { &all, { 0, 1 }, {}, {}, yes }, { &all, { 1, 0, 0, 0 }, {}, {}, yes },
        { &none, started, {}, {}, no }, { &none, { 0, 0, 0, 6 }, {}, {}, no }, { nullptr, started, {}, {}, no }, { nullptr, {}, {}, {}, no },
        // The two for tests: this card, another one, blocks that fit and that do not
        { &all, {}, kThisCard, {}, yes }, { &all, {}, other, {}, no }, { &all, started, kThisCard, {}, yes }, { &all, started, other, {}, no }, { &boot, started, kThisCard, {}, no },
        { &boot, started, other, {}, no }, { &boot, {}, kThisCard, {}, no }, { &none, started, kThisCard, {}, no }, { &none, {}, kThisCard, {}, no }, { nullptr, started, kThisCard, {}, no },
        { &all, {}, kThisCard, numbers(10, 20), yes }, { &all, started, kThisCard, numbers(10, 20), yes }, { &all, started, {}, numbers(10, 20), no }, { &all, {}, {}, numbers(10, 20), no },
        { &all, started, kThisCard, numbers(10, 1ull << 40), no }, { &all, started, other, numbers(10, 20), no }, { nullptr, started, kThisCard, numbers(10, 20), no } };
    auto check = [&](const Bytes *cards, const Bytes &mode, const Bytes &only, const Bytes &range, int expect) {
        Mac mac;
        mac.board.node->removeProperty("cards");
        mac.board.loader->removeProperty("boot-mode");
        mac.board.chip("d0");
        if (cards) { mac.board.setTree("cards", *cards); }
        if (!mode.empty()) { mac.board.setTree("boot-mode", mode, mac.board.loader); }
        if (!only.empty()) { mac.board.setTree("only-card", only); }
        if (!range.empty()) { mac.board.setTree("write-range", range); }
        CHECK(mac.start());
        const auto log = takeLog();
        for (auto &line : log) { CHECK(line.find("12345678") == std::string::npos && line.rfind("BroadcomBCM2712SDHCI: ", 0) == 0); }
        BroadcomBCM2712SDCard &disk = *mac.disk;
        const bool here = mode == started, written = expect == yes, own = here && written;
        CHECK(says(log, here ? ", the card that the Pi was started from, " : ", not the card that the Pi was started from, ") && says(log, written ? "writable" : "read-only"));
        CHECK(disk.text("Protocol Characteristics", "Physical Interconnect Location") == (own ? "Internal" : "External"));
        CHECK(disk.word("EmbeddedDeviceTypeRoot") == (own ? "true" : "(none)") && disk.word("AppleNANDStatus") == (own ? "Ready" : "(none)"));
        bool isProtected = false;
        disk.reportWriteProtection(&isProtected);
        CHECK(isProtected == !written);
        const uint64_t first = !range.empty() && written ? 10 : 0, count = !written ? 0 : !range.empty() ? 20 : 60874 * 1024;
        for (auto [block, blocks] : { std::pair { first, 1ull }, { first + count - 1, 1ull }, { first + count, 1ull }, { first - 1, 2ull }, { 5ull, 1ull } }) {
            const bool may = count && block >= first && block + blocks <= first + count && block + blocks > block;
            Io io(true, block, blocks, 0);
            const IOReturn result = io.send(disk);
            CHECK((result == kIOReturnSuccess) == may);
            if (result == kIOReturnSuccess) { CHECK(io.good()); } else { CHECK(io.completions == 0 && io.memory->prepares == 0); }
        }
        CHECK(written || (mac.written() == 0 && mac.sent(25) == 0));
        CHECK(mac.read(0, 3));
        bool removable = here, ejectable = here;
        CHECK(disk.reportRemovability(&removable) == kIOReturnSuccess && disk.reportEjectability(&ejectable) == kIOReturnSuccess && removable == !here && ejectable == !here);
    };
    for (auto &c : cases) { check(c.cards, c.mode, c.only, c.range, c.expect); }
    // A text without its end, with something behind it, or another one: no right to anything
    for (const Bytes &wrong : { Bytes { 'b', 'o', 'o', 't', 0 }, Bytes { 'b', 'o', 'o', 't' }, Bytes { 'a', 'l', 'l' }, Bytes { 'a', 'l', 'l', 0, 0 }, Bytes { 'b', 'o', 'o', 't', 0, 'x' }, Bytes { 'A', 'l', 'l', 0 }, Bytes { 0 } }) {
        check(&wrong, started, {}, {}, no);
        check(&wrong, {}, kThisCard, {}, no);
    }
}

/// The whole table: the word, whether the Pi was started from the card, the chip's step, and `only-card`. w: written to; r: only read. Only one word lets anything be written.
TEST(who_may_be_written_to_on_which_chip)
{
    using Bytes = std::vector<uint8_t>;
    const std::pair<const char *, Bytes> words[] = { { "boot", { 'b', 'o', 'o', 't', 0 } }, { "all", { 'a', 'l', 'l', 0 } }, { "none", { 'n', 'o', 'n', 'e', 0 } }, { nullptr, {} } };
    const char *const chips[] = { "d0", "c0", "d1", nullptr };
    struct { const char *word; bool started; const char *only[3]; } table[] = {      // for no only-card, for this card, for another one: a letter for each chip
        { "boot", true, { "rrrr", "rrrr", "rrrr" } }, { "boot", false, { "rrrr", "rrrr", "rrrr" } },
        { "all", true, { "wrrr", "wrrr", "rrrr" } }, { "all", false, { "wrrr", "wrrr", "rrrr" } },
        { "none", true, { "rrrr", "rrrr", "rrrr" } }, { "none", false, { "rrrr", "rrrr", "rrrr" } },
        { nullptr, true, { "rrrr", "rrrr", "rrrr" } }, { nullptr, false, { "rrrr", "rrrr", "rrrr" } } };
    unsigned cases = 0;
    for (auto &row : table) for (int only = 0; only < 3; only++) for (int chip = 0; chip < 4; chip++) {
        Mac mac(row.started);
        mac.board.node->removeProperty("cards");
        for (auto &word : words) { if (word.first && row.word && !strcmp(word.first, row.word)) { mac.board.setTree("cards", word.second); } }
        if (chips[chip]) { mac.board.chip(chips[chip]); } else { mac.board.gpio->removeProperty("pin-layout"); }
        if (only) { mac.board.setTree("only-card", only == 1 ? kThisCard : Bytes(16)); }
        const char wanted = row.only[only][chip];
        CHECK(mac.start());
        const auto log = takeLog();
        cases++;
        CHECK(says(log, wanted == 'w' ? ", writable" : ", read-only") && mac.read(5, 5));
        CHECK(lines(log, "nobody has tried that yet on a chip that is not a D0") == (row.word && !strcmp(row.word, "all") && chip != 0));
        Io io(true, 5, 5, 0);
        CHECK(io.send(*mac.disk) == (wanted == 'w' ? kIOReturnSuccess : kIOReturnNotWritable));
        if (wanted == 'w') { CHECK(io.good()); } else { CHECK(mac.sent(25) == 0 && mac.written() == 0); }
        CHECK(mac.disk->word("AppleNANDStatus") == (row.started && wanted == 'w' ? "Ready" : "(none)") && mac.disk->word("EmbeddedDeviceTypeRoot") == (row.started && wanted == 'w' ? "true" : "(none)"));
        CHECK(mac.disk->text("Protocol Characteristics", "Physical Interconnect Location") == (row.started && wanted == 'w' ? "Internal" : "External"));
    }
    CHECK(cases == 96);
}

/// Before anything is changed, one line says how the host and the slot were found.
TEST(says_what_it_found)
{
    Mac mac;
    size_t changes = 99;
    standin_logged = [&](const std::string &line) { if (line.find("found: ") != std::string::npos) { std::lock_guard hold(mac.board.lock); changes = mac.board.model.trace.size(); } };
    CHECK(mac.start());
    standin_logged = nullptr;
    const auto log = takeLog();
    CHECK(log[0] == "BroadcomBCM2712SDHCI: found: state 0x00f70000, power 0x00000000, clock 0x00000000, 3Ch 0x80080000, version 0x1002, 444h 0x00000055, 5ACh 0x00000001; pins 3, 4, 5: levels 010, inputs 001\n");
    CHECK(changes == 6);                                     // the proof of the caches, on our own buffer
    { std::lock_guard hold(mac.board.lock); for (size_t i = 0; i < changes && i < mac.board.model.trace.size(); i++) { CHECK(mac.board.model.trace[i].kind == 'f'); } }
}

/// A pin of the slot that is an input when the driver starts: one line, no 1.8 V, and the disk works.
TEST(says_that_a_pin_is_an_input)
{
    for (uint32_t inputs : { 0x20u, 0x28u, 0x30u }) {
        Mac mac;
        SDModel &model = mac.board.model;
        model.capabilities[0] = 0x55eec832;
        model.capabilities[1] = 0x8000a527;
        model.functions = 0x1f;
        model.takes18 = true;
        mac.board.setTree("modes", { 0x3f, 0, 0, 0 });
        model.pinInputs = inputs;
        CHECK(mac.start());
        const auto log = takeLog();
        const bool input = inputs != 0x20;
        CHECK(lines(log, "is an input, so its power cannot be relied on: the card stays at 3.3 V") == size_t(input) && lines(log, input ? "high speed at 50 MHz" : "SDR104") == 1);
        CHECK(mac.write(5, 100) && mac.read(5, 100));
    }
}

/// Each mode that was tried and given up: one line and one entry in the registry with the same words, and nothing in it that tells one card from another. None for a mode that is
/// held back, and none if all is well.
TEST(says_why_a_mode_is_given_up)
{
    struct { uint32_t allowed; int way; const char *mode, *lines[3]; } cases[] = {
        { 0x3f, 0, "SDR104", {} },
        { 0x3f, 1, "DDR50", { "given up: SDR104: tuning: 1 blocks asked for, 0 came, 0 of them with an error; the last one never came; the card has 0x1f, chose 3; 208 MHz asked for, divider 0; 2Ch 0x000e0007, 3Ch 0x004b0000, 30h 0x",
            "given up: SDR50: tuning: 1 blocks asked for, 0 came, 0 of them with an error; the last one never came; the card has 0x1f, chose 2; 100 MHz asked for, divider 1; 2Ch 0x000e0107, 3Ch 0x004a0000, 30h 0x" } },
        { 0x11, 1, "default speed", { "given up: SDR50: tuning: 1 blocks asked for" } },
        { 0x21, 2, "default speed", { "given up: SDR104: tuning: 12 blocks asked for, 12 came, 0 of them with an error; the host ended it without a moment to read" } },
        { 0x21, 3, "default speed", { "given up: SDR104: the card does not have it; the card has 0x17; " } },
        { 0x09, 4, "default speed", { "given up: DDR50: the first read in it failed: error; the card has 0x1f, chose 4; 50 MHz asked for, divider 2; " } },
        { 0x09, 5, "default speed", { "given up: DDR50: the card does not agree to 1.8 V; 2Ch 0x" } },
        { 0x09, 6, "default speed", { "given up: DDR50: the card's start at 1.8 V did not get through, though no command failed; 2Ch 0x" } } };
    for (auto &c : cases) {
        Mac mac;
        SDModel &model = mac.board.model;
        model.capabilities[0] = 0x55eec832;
        model.capabilities[1] = 0x8000a527;
        model.functions = c.way == 3 ? 0x17 : 0x1f;
        model.takes18 = c.way != 5;
        if (c.way == 1) { model.deafens = [](int command, uint32_t, uint32_t) { return command == 19; }; }
        if (c.way == 2) { model.tunable = [](uint32_t) { return false; }; }
        if (c.way == 4) { model.damages = [](int command, uint32_t, uint32_t mhz) { return command == 18 && mhz > 250; }; }
        if (c.way == 6) { model.stabilises = [&model](uint32_t mhz) { return !model.low() || mhz < 200; }; }
        mac.board.setTree("modes", { uint8_t(c.allowed), 0, 0, 0 });
        CHECK(mac.start() && mac.write(5, 100) && mac.read(5, 100));
        const auto log = takeLog();
        size_t wanted = 0;
        for (const char *line : c.lines) { if (line) { wanted++; CHECK(lines(log, line) == 1); } }
        CHECK(lines(log, "given up: ") == wanted && lines(log, (std::string(c.mode) + " at ").c_str()) == 1);
        OSArray *all = dynamic_cast<OSArray *>(mac.slot->getProperty("ModesGivenUp"));
        CHECK((all ? all->getCount() : 0) == wanted);
        for (unsigned i = 0; all && i < all->getCount(); i++) { CHECK(lines(log, dynamic_cast<OSString *>(all->values[i])->value.c_str()) == 1); }
        for (auto &line : log) { CHECK(line.find("3456") == std::string::npos); }                                      // the model's serial number
    }
}

/// A host that does not keep the card's answer in 1Ch: known at the start, also of a card that is only read.
TEST(says_whether_writes_can_count)
{
    for (bool writable : { false, true }) {
        Mac mac(writable);
        mac.board.model.keepsAnswer = false;
        CHECK(mac.start() && lines(takeLog(), "NOT the card's answer to the host's CMD12: no write will count") == 1 && mac.read(5, 5) && mac.written() == 0);
    }
}

/// Where the host is stands in the device tree, and nowhere else. And in a simulator it is elsewhere, with nothing behind the standard's registers and no pins.
TEST(where_the_host_is)
{
    using Bytes = std::vector<uint8_t>;
    auto good = [](auto change) { Mac mac; change(mac.board); CHECK(mac.start() && mac.read(5, 5)); };
    auto bad = [](auto change) {
        Mac mac;
        change(mac.board);
        CHECK(!mac.start() && mac.board.reads == 0 && mac.board.model.trace.empty());
        const auto log = takeLog();
        CHECK(log.size() == 1 && says(log, "the device tree does not say where the host is"));
    };
    const Bytes reg = { 0, 0xf0, 0xff, 0, 0, 0, 0, 0, 0, 0x10, 0, 0, 0, 0, 0, 0 }, ranges = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10, 0, 0, 0 };
    good([](Board &) {});
    good([&](Board &board) { Bytes more = ranges; more.resize(40, 7); board.setTree("ranges", more, board.arm); });                 // only the first 16 count
    good([](Board &board) { board.setTree("ranges", { 0, 0, 0xf0, 0, 0, 0, 0, 0, 0, 0, 0xf0, 0, 0x10, 0, 0, 0 }, board.arm); });     // from f00000h on
    bad([](Board &board) { board.node->removeProperty("reg"); });
    bad([](Board &board) { board.arm->removeProperty("ranges"); });
    bad([](Board &board) { board.node->above = nullptr; });
    bad([&](Board &board) { board.setTree("reg", Bytes(reg.begin(), reg.end() - 1)); });
    bad([&](Board &board) { board.setTree("ranges", Bytes(ranges.begin(), ranges.end() - 1), board.arm); });
    bad([](Board &board) { board.setTree("ranges", { 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0x10, 0, 0, 0 }, board.arm); });            // the host lies before it
    bad([](Board &board) { board.setTree("reg", { 0, 0xf1, 0xff, 0, 0, 0, 0, 0, 0, 0x10, 0, 0, 0, 0, 0, 0 }); });                   // not at the start of a page
    bad([](Board &board) { board.setTree("reg", { 0, 0xf0, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }); });                      // of no length

    Bytes registers;
    constexpr uint64_t kHost = 0x4'1000'2000, kPins = 0x4'1000'8c00;     // on a PCI bus
    for (uint64_t number : { kHost, uint64_t(0x1000), kPins, uint64_t(0x40) }) { for (int i = 0; i < 8; i++) { registers.push_back(uint8_t(number >> i * 8)); } }
    good([&](Board &board) { board.hostAt = kHost; board.pinsAt = kPins; board.setTree("registers", registers); board.node->removeProperty("reg"); board.arm->removeProperty("ranges"); });
    bad([&](Board &board) { board.setTree("registers", Bytes(registers.begin(), registers.end() - 1)); });
    bad([&](Board &board) { Bytes nowhere = registers; std::fill_n(nowhere.begin(), 8, 0); board.setTree("registers", nowhere); });
    for (bool fast : { false, true }) {
        Mac mac;
        if (fast) { makeFast(mac); mac.board.model.takes18 = false; }
        mac.board.model.simulator = true;
        mac.board.hostAt = kHost;
        mac.board.pinsAt = kPins;
        mac.board.setTree("registers", registers);
        CHECK(mac.start() && says(takeLog(), "high speed at 50 MHz") && mac.disk->word("AppleNANDStatus") == "Ready" && mac.write(5, 1500) && mac.read(3000, 1500));
        mac.slot->systemWillShutdown(kIOMessageSystemWillPowerOff);
    }
}

/// Whatever fails: false, one line, nothing left. ~Mac() looks for what is left.
TEST(starts_that_fail)
{
    auto check = [](const char *what, auto change) {
        Mac mac;
        change(mac);
        CHECK(!mac.start());
        const auto log = without(takeLog());
        if (log.size() != 1 || !says(log, what)) { failures++; printf("  %s: %s: %zu lines, %s", current, what, log.size(), log.empty() ? "\n" : log[0].c_str()); }
        CHECK(mac.slot->registered == 0 && mac.slot->stopped == 1 && !mac.disk && mac.slot->inPowerPlane == 0);
        CHECK(!mac.board.hosts && !mac.board.pins && !mac.board.buffers && !mac.board.prepared);
        CHECK(mac.written() == 0 && mac.sent(25) == 0 && !mac.board.node->canInterrupt());
        standin::failThread = false;
    };
    check("where the host is", [](Mac &mac) { mac.board.node->removeProperty("reg"); });
    check("registers cannot be mapped", [](Mac &mac) { mac.board.failMap = 1; });
    check("pins cannot be mapped", [](Mac &mac) { mac.board.failMap = 2; });
    check("cannot be used", [](Mac &mac) { mac.board.bufferPrepares = false; });
    check("not in one piece", [](Mac &mac) { mac.board.bufferInOnePiece = false; });
    check("not in one piece", [](Mac &mac) { mac.board.bufferAt = SDModel::kAddress + 512; });
    check("not in one piece", [](Mac &mac) { mac.board.bufferAt = 0; });
    check("cannot be looked at past the caches", [](Mac &mac) { mac.board.failMap = 3; });
    check("does not write the caches back", [](Mac &mac) { mac.board.bufferFlushes = kIOReturnUnsupported; });
    check("does not write the caches back", [](Mac &mac) { mac.board.flushes = Board::nothing; });
    check("does not drop what the caches have", [](Mac &mac) { mac.board.flushes = Board::onlyWrites; });
    check("does not write the caches back", [](Mac &mac) { mac.board.flushes = Board::firstPage; });
    check("does not flush single lines", [](Mac &mac) { mac.board.flushes = Board::onlyMuch; });
    check("out of its reset", [](Mac &mac) { mac.board.model.resets = false; });
    check("the DMA that is needed", [](Mac &mac) { mac.board.model.capabilities[0] &= ~(1u << 19); });
    check("clock does not become stable", [](Mac &mac) { mac.board.model.clockStabilises = false; });
    check("not to be had", [](Mac &mac) { mac.board.node->refuseRegister = true; });
    check("cannot be enabled", [](Mac &mac) { mac.board.node->refuseEnable = true; });
    check("no thread", [](Mac &) { standin::failThread = true; });
}

TEST(each_allocation_fails)
{
    int n = 1, inInit = 0;
    for (;; n++) {
        Mac mac;
        standin::failAt = n;
        const bool ready = mac.slot->init();
        if (!ready) {
            inInit++;
            standin::failAt = 0;
            continue;
        }
        const bool started = mac.started = mac.slot->start(mac.board.node);
        const bool failed = standin::failAt == 0;
        standin::failAt = 0;
        CHECK(started == !failed);
        const auto log = without(takeLog());
        CHECK(failed ? log.size() == 1 && (says(log, "no memory") || says(log, "cannot be mapped") || says(log, "cannot be looked at")) : log.size() == 4);
        if (!failed) { break; }
    }
    CHECK(inInit == 5 && n > 20);
}

// MARK: Requests

TEST(reads_and_writes)
{
    for (bool direct : { true, false }) {
        Mac mac;
        if (!direct) { mac.board.setTree("no-dma", {}); }
        CHECK(mac.start() && says(takeLog(), direct ? "DMA to the callers' memory" : "DMA only to our own buffer"));
        for (uint64_t count : { 1, 7, 1024, 1025, 2500 }) {
            for (uint64_t at : { 0, 64, 100 }) { CHECK(mac.read(count * 3, count, at) && mac.write(count * 5, count, at)); }
        }
        const uint64_t last = mac.board.model.sectors;
        CHECK(mac.read(last - 1, 1) && mac.write(last - 1500, 1500));
        const auto log = takeLog();
        CHECK(log.size() == 1 && log[0] == "BroadcomBCM2712SDHCI: the card at the end of the first read: 0x00000b00\n");
        CHECK((mac.board.maps > 0) == direct);
        CHECK(mac.board.node->interrupts <= mac.sent(18) + mac.sent(25));       // one for each piece
    }
}

TEST(refuses_at_once)
{
    Mac mac;
    CHECK(mac.start());
    const uint64_t last = mac.board.model.sectors;
    const unsigned before = mac.sent(18);
    for (bool write : { false, true }) {
        for (auto [block, count] : { std::pair { 0ull, 0ull }, { 1ull * last, 1ull }, { last - 1ull, 2ull }, { ~0ull, 1ull }, { ~0ull, 2ull }, { 0ull, ~0ull }, { 1ull, ~0ull }, { 0ull, last + 1ull }, { 1ull << 55, 8ull } }) {
            Io io(write, block, count, 0);
            io.memory->length = ~0ull;
            CHECK(io.send(*mac.disk) == kIOReturnBadArgument && io.memory->prepares == 0 && io.completions == 0);
        }
    }
    Io tooShort(false, 0, 8, 0);
    tooShort.memory->length = 8 * 512 - 1;
    CHECK(tooShort.send(*mac.disk) == kIOReturnBadArgument);
    for (IODirection direction : { kIODirectionNone, kIODirectionInOut }) {
        Io io(false, 0, 8, 0);
        io.memory->direction = direction;
        CHECK(io.send(*mac.disk) == kIOReturnBadArgument && io.memory->prepares == 0);
    }
    CHECK(mac.disk->doAsyncReadWrite(nullptr, 0, 1, nullptr, nullptr) == kIOReturnBadArgument);
    Io unready(false, 0, 8, 0);
    unready.memory->whilePreparing = [] { return kIOReturnVMError; };
    CHECK(unready.send(*mac.disk) == kIOReturnVMError);
    CHECK(mac.read(0, 1) && mac.sent(18) == before + 1);
    CHECK(unready.completions == 0 && tooShort.completions == 0);
    // Without a completion nobody is told, and nothing breaks
    IOMemoryDescriptor *memory = new IOMemoryDescriptor;
    memory->length = 512;
    CHECK(mac.disk->doAsyncReadWrite(memory, 0, 1, nullptr, nullptr) == kIOReturnSuccess);
    CHECK(mac.read(0, 1) && memory->prepared == 0 && memory->count() == 1);
    memory->release();
}

/// In the order in which they came, also more of them than there are records, and one that fails does not hold up the others.
TEST(one_after_the_other)
{
    Mac mac;
    mac.board.model.hasHighSpeed = false;                   // at the slowest speed; from a faster one it would go down first
    CHECK(mac.start());
    mac.faults({ { Fault::noAnswer, 18, 4, 10 } });
    std::mutex lock;
    std::vector<uint64_t> order;
    std::vector<std::unique_ptr<Io>> all;
    for (uint64_t i = 0; i < 300; i++) {
        all.push_back(std::make_unique<Io>(false, i, 1, i * 512));
        all.back()->then = [&](Io &io) { std::lock_guard hold(lock); order.push_back(io.block); };
    }
    for (auto &io : all) { CHECK(io->send(*mac.disk) == kIOReturnSuccess); }
    unsigned bad = 0;
    for (auto &io : all) {
        CHECK(io->wait());
        if (io->status != kIOReturnSuccess) { bad++; CHECK(io->bytes == 0 && io->block == 10); } else { CHECK(mac.holds(io->memory->at, io->block, 1)); }
    }
    CHECK(bad == 1 && order.size() == 300 && std::is_sorted(order.begin(), order.end()));
}

/// So many at once need no memory, and are taken at once although the host says nothing. One more waits until one of them is over, if there is no memory; and is not refused.
TEST(no_memory_for_more_records)
{
    constexpr uint64_t kAtOnce = 256;
    Mac mac;
    CHECK(mac.start());
    mac.board.deaf = true;                                  // so that nothing ends meanwhile
    std::vector<std::unique_ptr<Io>> all;
    for (uint64_t i = 0; i < kAtOnce + 20; i++) { all.push_back(std::make_unique<Io>(i % 2, i, 1, i * 512)); }
    standin::noMemory = true;
    standin::waitsForMemory = 0;
    const uint64_t before = standin::micros;
    for (uint64_t i = 0; i < kAtOnce; i++) { CHECK(all[i]->send(*mac.disk) == kIOReturnSuccess); }
    CHECK(standin::micros - before < 1000);                 // what the disk's thread looked at registers
    std::vector<uint64_t> order;
    std::mutex lock;
    std::vector<standin::Thread> threads;
    std::atomic<int> taken { 0 };
    for (uint64_t i = kAtOnce; i < all.size(); i++) {
        all[i]->then = [&](Io &io) { std::lock_guard hold(lock); order.push_back(io.block); };
        threads.emplace_back([&, i] { CHECK(all[i]->send(*mac.disk) == kIOReturnSuccess); taken++; });
        IOSleep(1);                                         // so that they come in this order
    }
    IOSleep(100);
    CHECK(taken == 0);
    mac.board.deaf = false;
    for (auto &thread : threads) { thread.join(); }
    for (auto &io : all) { CHECK(io->good()); }
    CHECK(taken == 20 && order.size() == 20 && std::is_sorted(order.begin(), order.end()));
    CHECK(standin::waitsForMemory == 0);
    standin::noMemory = false;
    // With memory there may be more, and nobody waits.
    mac.board.deaf = true;
    std::vector<std::unique_ptr<Io>> more;
    for (uint64_t i = 0; i < 400; i++) { more.push_back(std::make_unique<Io>(false, i, 1, i * 512)); CHECK(more.back()->send(*mac.disk) == kIOReturnSuccess); }
    mac.board.deaf = false;
    for (auto &io : more) { CHECK(io->good()); }
    CHECK(standin::waitsForMemory == 0);
}

/// All records are taken, more callers wait for one, there is no memory, and each completion asks for the next request: from there nobody can wait.
TEST(no_memory_inside_a_completion)
{
    Mac mac;
    CHECK(mac.start());
    standin::noMemory = true;
    mac.board.deaf = true;
    std::vector<std::unique_ptr<Io>> all, next;
    for (uint64_t i = 0; i < 300; i++) {
        all.push_back(std::make_unique<Io>(false, i, 1, i * 512));
        next.push_back(std::make_unique<Io>(false, i + 1000, 1, i * 512));
        all.back()->then = [&, i](Io &) { CHECK(next[i]->send(*mac.disk) == kIOReturnSuccess); };
    }
    std::vector<standin::Thread> threads;
    for (uint64_t t = 0; t < 3; t++) { threads.emplace_back([&, t] { for (uint64_t i = t; i < 300; i += 3) { CHECK(all[i]->send(*mac.disk) == kIOReturnSuccess); } }); }
    IOSleep(10);
    mac.board.deaf = false;
    for (auto &thread : threads) { thread.join(); }
    for (auto &io : all) { CHECK(io->good()); }
    for (auto &io : next) { CHECK(io->good()); }
    standin::noMemory = false;
}

/// One completion asks for more than there can be without memory: what is too much is refused, for there nobody can wait.
TEST(too_much_inside_a_completion)
{
    Mac mac;
    CHECK(mac.start());
    standin::noMemory = true;
    std::vector<std::unique_ptr<Io>> next;
    for (uint64_t i = 0; i < 300; i++) { next.push_back(std::make_unique<Io>(false, i, 1, i * 512)); }
    std::vector<IOReturn> results(next.size());
    Io first(false, 0, 1, 0);
    first.then = [&](Io &) { for (size_t i = 0; i < next.size(); i++) { results[i] = next[i]->send(*mac.disk); } };
    CHECK(first.run(*mac.disk));
    for (size_t i = 0; i < next.size(); i++) {
        CHECK(results[i] == (i < 288 ? kIOReturnSuccess : kIOReturnNoResources));
        if (results[i] == kIOReturnSuccess) { CHECK(next[i]->good()); } else { CHECK(!next[i]->completions); }
    }
    standin::noMemory = false;
}

/// The end comes while callers wait for a record: they are let go.
TEST(stops_while_callers_wait_for_a_record)
{
    for (bool gone : { false, true }) {
        Mac mac;
        CHECK(mac.start());
        standin::noMemory = true;
        { std::lock_guard hold(mac.board.lock); mac.board.model.neverEnds = 1; }
        std::vector<std::unique_ptr<Io>> all;
        for (uint64_t i = 0; i < 270; i++) { all.push_back(std::make_unique<Io>(false, i, 1, i * 512)); }
        std::vector<standin::Thread> threads;
        std::vector<IOReturn> results(all.size());
        for (size_t t = 0; t < 27; t++) { threads.emplace_back([&, t] { for (size_t i = t; i < all.size(); i += 27) { results[i] = all[i]->send(*mac.disk); } }); }
        IOSleep(10);
        if (!gone) { mac.stop(); }
        for (auto &thread : threads) { thread.join(); }
        for (size_t i = 0; i < all.size(); i++) { if (results[i] == kIOReturnSuccess) { CHECK(all[i]->wait() && all[i]->status != kIOReturnSuccess); } }
        for (size_t i = 0; i < all.size(); i++) { CHECK(all[i]->completions == (results[i] == kIOReturnSuccess)); }
        standin::noMemory = false;
    }
}

/// macOS sends the next request from inside a completion.
TEST(from_inside_a_completion)
{
    Mac mac;
    CHECK(mac.start());
    std::vector<std::unique_ptr<Io>> all;
    for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(false, i * 3, 2, i * 1024)); }
    for (size_t i = 0; i + 1 < all.size(); i++) { all[i]->then = [&, i](Io &) { CHECK(all[i + 1]->send(*mac.disk) == kIOReturnSuccess); }; }
    CHECK(all[0]->send(*mac.disk) == kIOReturnSuccess);
    for (auto &io : all) { CHECK(io->good()); }
}

/// To get a request's memory ready, macOS has to read something from this very disk.
TEST(memory_that_comes_from_this_disk)
{
    Mac mac;
    CHECK(mac.start());
    Io page(false, 500, 8, 65536), io(false, 20, 8, 0);
    io.memory->whilePreparing = [&] { return page.run(*mac.disk) ? kIOReturnSuccess : kIOReturnVMError; };
    CHECK(io.run(*mac.disk) && mac.holds(0, 20, 8) && page.completions == 1);
}

// MARK: Failures

TEST(says_how_far_it_came)
{
    for (bool write : { false, true }) {
        Mac mac;
        mac.board.model.hasHighSpeed = false;                   // at the slowest speed; from a faster one it would go down first
        CHECK(mac.start());
        takeLog();
        mac.fill(0, 2500, 1);
        mac.faults({ { Fault::dataCRC, write ? 25 : 18, 4, 1 } });
        Io io(write, 100, 2500, 0);
        CHECK(io.send(*mac.disk) == kIOReturnSuccess && io.wait() && io.status == kIOReturnIOError && io.bytes == 1024 * 512);
        auto log = takeLog();
        CHECK(std::count_if(log.begin(), log.end(), [=](auto &line) { return line == std::string("BroadcomBCM2712SDHCI: ") + (write ? "write" : "read") + " of 1024 blocks at 1124: error, host 0x00208001\n"; }) == 4);
        CHECK(log.size() == (write ? 4 : 5));
        // One that only fails twice goes well in the end, and says so in the log all the same.
        mac.faults({ { Fault::cardSays, SDModel::kAutomatic12, 2, 0, 1u << 19 } });
        CHECK(write ? mac.write(100, 10) : mac.read(100, 10));
        log = takeLog();
        CHECK(log.size() == 2 && says(log, "10 blocks at 100: card error, host 0x00000003, card 0x00080"));
    }
    Mac mac;
    CHECK(mac.start());
    takeLog();
    mac.faults({ { Fault::cardSays, 13, 1, 0, 1u << 26 } });
    CHECK(mac.write(100, 10) && says(takeLog(), "write of 10 blocks at 100: the card has not confirmed it, host 0x00000003, card 0x04000"));
}

TEST(does_not_fill_the_log)
{
    Mac mac;
    CHECK(mac.start());
    takeLog();
    mac.faults({ { Fault::noAnswer, 18, kOften } });
    for (int i = 0; i < 40; i++) { Io io(false, 0, 1, 0); CHECK(io.send(*mac.disk) == kIOReturnSuccess && io.wait() && io.status == kIOReturnIOError); }
    const size_t lines = takeLog().size();
    CHECK(lines >= 12 && lines < 60);
    IOSleep(11000);
    { Io io(false, 0, 1, 0); CHECK(io.send(*mac.disk) == kIOReturnSuccess && io.wait()); }
    const auto log = takeLog();
    CHECK(says(log, "more failures") && says(log, "read of 1 blocks at 0: no response, host 0x00018000"));
}

/// No interrupt comes: the timer ends the piece, and after four of them the request.
TEST(interrupts_that_stay_away)
{
    Mac mac;
    mac.board.model.hasHighSpeed = false;                   // at the slowest speed; from a faster one it would go down first
    CHECK(mac.start() && mac.read(1, 1));
    takeLog();
    mac.board.deaf = true;
    const uint64_t before = standin::now();
    { Io io(false, 0, 8, 0); CHECK(io.send(*mac.disk) == kIOReturnSuccess && io.wait() && io.status == kIOReturnIOError && io.bytes == 0); }
    CHECK(standin::now() - before >= 16'000'000'000ull && standin::now() - before < 20'000'000'000ull);
    const auto log = takeLog();
    CHECK(log.size() == 4 && says(log, "read of 8 blocks at 0: timeout, host 0x00000003"));      // it had ended: only the interrupt is missing
    mac.board.deaf = false;
    mac.board.lose = 1;                                     // one is lost: the next try does it
    CHECK(mac.read(0, 8) && mac.read(5, 8) && mac.write(5, 8));
}

/// The interrupt comes at about the moment of the timer, before it or after it.
TEST(interrupts_around_the_timer)
{
    Mac mac;
    CHECK(mac.start());
    std::mt19937 random(1);
    for (int i = 0; i < 24; i++) {
        mac.board.late = 3'800'000'000ull + random() % 400'000'000;
        Io io(i % 2, 40, 8, 0);
        CHECK(io.send(*mac.disk) == kIOReturnSuccess);
        if (i % 4 == 3) { IOSleep(4100); mac.board.late = 0; }
        CHECK(io.wait());
        CHECK(io.status == kIOReturnSuccess ? io.bytes == 8 * 512 : io.bytes == 0);
        mac.board.late = 0;
        CHECK(mac.read(0, 8) && mac.write(40, 8));          // or it would count as a card whose transfers do not end
    }
    mac.board.late = 0;
    CHECK(mac.read(0, 8));
}

TEST(interrupts_that_belong_to_nothing)
{
    Mac mac;
    CHECK(mac.start());
    mac.board.noise = 3;
    unsigned amid = 0, others = 0;
    for (int i = 0; i < 100; i++) {
        CHECK(i % 2 ? mac.read(uint64_t(i), 20) : mac.write(uint64_t(i), 20));
        CHECK(mac.board.falseAmid >= amid + 3);             // while this very request was under way
        amid = mac.board.falseAmid;
        IOSleep(1);                                         // nothing is under way: one comes, and then the line is masked until the next request looks
        CHECK(mac.board.falseElse > others);
        others = mac.board.falseElse;
    }
    CHECK(amid >= 300 && others >= 100 && mac.board.node->interrupts >= amid + others + 100);
    mac.stop();
}

TEST(waits_without_the_processor)
{
    Mac mac;
    CHECK(mac.start() && mac.read(0, 1024));
    mac.board.reads = 0;
    mac.board.late = 1'000'000'000;                         // the card takes a second
    CHECK(mac.read(0, 1024));
    CHECK(mac.board.reads < 20);
}

// MARK: The end

/// Each request that was taken has its one completion before stop() is through, whatever state it was in.
TEST(stops_with_requests_waiting)
{
    for (int round = 0; round < 12; round++) {
        Mac mac;
        CHECK(mac.start());
        std::vector<std::unique_ptr<Io>> all;
        for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(i % 2, i, 1, i * 512)); }
        std::atomic<size_t> sent { 0 };
        std::vector<IOReturn> results(all.size());
        std::vector<standin::Thread> threads;
        for (size_t t = 0; t < 4; t++) {
            threads.emplace_back([&, t] { for (size_t i = t; i < all.size(); i += 4) { results[i] = all[i]->send(*mac.disk); sent++; } });
        }
        { standin::Idle rest; while (sent < size_t(round * 9)) { std::this_thread::yield(); } }
        mac.stop();
        std::vector<int> before;
        for (auto &io : all) { before.push_back(io->completions); }
        for (auto &thread : threads) { thread.join(); }
        for (size_t i = 0; i < all.size(); i++) {
            CHECK(all[i]->completions == (results[i] == kIOReturnSuccess ? 1 : 0) && before[i] == all[i]->completions);
            if (all[i]->completions) { CHECK(all[i]->status == kIOReturnSuccess || (all[i]->status == kIOReturnNotAttached && all[i]->bytes == 0)); }
        }
        Io late(false, 0, 1, 0);
        CHECK(late.send(*mac.disk) != kIOReturnSuccess && late.completions == 0);
    }
}

/// Somebody is still in doAsyncReadWrite() when the disk stops.
TEST(stops_while_memory_is_prepared)
{
    Mac mac;
    CHECK(mac.start());
    Io io(false, 0, 1, 0);
    std::atomic<bool> inside { false }, go { false };
    io.memory->whilePreparing = [&] { inside = true; { standin::Idle rest; while (!go) { std::this_thread::yield(); } } return kIOReturnSuccess; };
    IOReturn result = kIOReturnSuccess;
    standin::Thread caller([&] { result = io.send(*mac.disk); });
    { standin::Idle rest; while (!inside) { std::this_thread::yield(); } }
    std::atomic<bool> stopped { false };
    standin::Thread stopper([&] { mac.stop(); stopped = true; });
    { standin::Idle rest; std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
    CHECK(!stopped);                                        // not before the caller is out
    go = true;
    caller.join();
    stopper.join();
    CHECK(result == kIOReturnNotAttached && io.completions == 0 && io.memory->prepared == 0);
}

// MARK: The fast modes


TEST(runs_as_fast_as_it_may)
{
    struct { int bootArgument; std::vector<uint8_t> node; const char *line; } cases[] = {
        { -1, { 3, 0, 0, 0 }, "high speed at 50 MHz" }, { -1, { 0x3f, 0, 0, 0 }, "SDR104 at 200 MHz" }, { -1, { 0x13, 0, 0, 0 }, "SDR50 at 100 MHz" }, { -1, { 0x3f }, "high speed at 50 MHz" },
        { 0x0b, {}, "DDR50 at 50 MHz" }, { 0x3f, {}, "SDR104 at 200 MHz" }, { 5, {}, "SDR25 at 50 MHz" }, { 1, { 0x3f, 0, 0, 0 }, "default speed at 25 MHz" }, { 0x3f, { 1, 0, 0, 0 }, "SDR104 at 200 MHz" } };
    for (auto &c : cases) {
        Mac mac;
        makeFast(mac);
        standin_modes = c.bootArgument;
        mac.board.node->removeProperty("modes");
        if (!c.node.empty()) { mac.board.setTree("modes", c.node); }
        CHECK(mac.start());
        const auto log = takeLog();
        CHECK(says(log, c.line) && lines(log, "SDHCI: modes 0x") == 1 && says(log, c.bootArgument >= 0 ? ", as the boot argument sd-modes says" : c.node.size() == 4 ? ", as the node's modes say" : "modes 0x03, as the node's modes cannot be read"));
        standin_modes = -1;
        CHECK(mac.read(5, 1500) && mac.write(5, 1500));
    }
}

/// Nobody says which modes: it goes by the chip's step.
TEST(modes_by_the_chip)
{
    auto modes = [](std::vector<uint8_t> bytes, bool there = true, bool data = true) {
        const char *why = nullptr;
        const uint32_t result = SD::modesByChip({ there, there && data ? bytes.data() : nullptr, uint32_t(bytes.size()) }, why);
        CHECK(why && strlen(why) > 5 && (result == 0x0b) == !strcmp(why, "as the chip is a D0"));
        return result;
    };
    CHECK(modes({ 'd', '0', 0 }) == 0x0b && modes({ 'c', '0', 0 }) == 0x03);
    for (const std::vector<uint8_t> &other : std::vector<std::vector<uint8_t>> { {}, { 0 }, { 'd' }, { 'd', '0' }, { 'd', 0 }, { 'd', 0, 0 }, { 'd', '0', 0, 0 }, { 'd', '0', ' ' }, { 'd', '0', 'x', 0 }, { 'D', '0', 0 }, { 'd', '1', 0 }, { 'c', '1', 0 }, { 'c', '0' },
             { 'e', '0', 0 }, { 0, 'd', '0' }, { ' ', 'd', '0', 0 }, { 'd', '0', 0, 'c', '0', 0 }, { 'c', '0', 0, 'd', '0', 0 }, { 0xff, 0xff, 0xff }, { 0, 0, 0, 0 } }) { CHECK(modes(other) == 0x03); }
    CHECK(modes({}, false) == 0x03 && modes({ 'd', '0', 0 }, true, false) == 0x03 && modes({ 'd', '0', 0 }, false) == 0x03);

    struct { const char *chip; bool noGpio; const char *line, *mode; } cases[] = {
        { "d0", false, "modes 0x0b, as the chip is a D0", "DDR50 at 50 MHz" }, { "c0", false, "modes 0x03, as the chip is a C0 or C1, where nobody has tried 1.8 V", "high speed at 50 MHz" },
        { "d1", false, "modes 0x03, as the device tree names a chip that is not known here", "high speed at 50 MHz" }, { "", false, "modes 0x03, as the device tree names a chip that is not known here", "high speed at 50 MHz" },
        { nullptr, false, "modes 0x03, as the device tree does not say which chip this is", "high speed at 50 MHz" }, { "d0", true, "modes 0x03, as the device tree does not say which chip this is", "high speed at 50 MHz" } };
    for (auto &c : cases) {
        Mac mac;
        makeFast(mac);
        mac.board.node->removeProperty("modes");
        if (c.chip) { mac.board.chip(c.chip); } else { mac.board.gpio->removeProperty("pin-layout"); }
        mac.board.noGpio = c.noGpio;
        CHECK(mac.start());
        const auto log = takeLog();
        CHECK(lines(log, "SDHCI: modes 0x") == 1 && lines(log, c.line) == 1 && lines(log, c.mode) == 1 && lines(log, "given up") == 0);
        const bool writes = c.chip && !strcmp(c.chip, "d0") && !c.noGpio;
        CHECK(mac.read(5, 1500) && says(log, writes ? ", writable" : ", read-only") && (!writes || mac.write(5, 1500)));
    }
}

/// A D0 as people have it, and macOS runs from the card: DDR50 begins to fail while many requests wait. Each of them ends once and well, what was written is there, and no mode is
/// chosen that is not allowed. As long as the card can be spoken to at 1.8 V its power stays.
TEST(down_from_DDR50_while_requests_wait)
{
    for (int fails = 0; fails < 3; fails++) {               // the data at 50 MHz; writes break off there, and the card stores a part; all that is said at 1.8 V
        for (uint64_t needs : { 0, 900000 }) {
            if (fails < 2 && needs) { continue; }           // there is no cut
            Mac mac;
            makeFast(mac);
            mac.board.node->removeProperty("modes");
            mac.board.chip("d0");
            CHECK(mac.start() && says(takeLog(), "DDR50 at 50 MHz"));
            SDModel &model = mac.board.model;
            const uint64_t from = model.moved + 300;
            const unsigned cuts = model.cuts;
            bool others = false;
            { std::lock_guard hold(mac.board.lock);
              model.needsOff = needs;
              model.damages = [&, fails, from](int, uint32_t function, uint32_t mhz) { others |= model.low() && function && function != 4; return fails == 0 && model.low() && mhz > 250 && model.moved > from; };
              model.deafens = [&, fails, from](int, uint32_t, uint32_t) { return fails == 2 && model.low() && model.moved > from; };
              if (fails == 1) { model.stopStores = 20000; model.breaksOff = [&, from](int command, uint32_t mhz) { return command == 25 && model.low() && mhz > 250 && model.moved > from; }; } }
            std::vector<std::unique_ptr<Io>> all;
            mac.fill(0, 400 * 4, 1);
            for (uint64_t i = 0; i < 400; i++) { all.push_back(std::make_unique<Io>(i % 3 != 0, i * 40, 4, i * 2048)); }
            for (auto &io : all) { CHECK(io->send(*mac.disk) == kIOReturnSuccess); }
            for (auto &io : all) { CHECK(io->good() && mac.holds(io->memory->at, io->block, 4)); }
            const auto log = takeLog();
            CHECK(says(log, fails == 2 ? "Now high speed at 50 MHz and 3.3 V" : "Now default speed at 25 MHz and 1.8 V") && !says(log, "GONE") && !says(log, "no more writes"));
            CHECK((mac.board.model.cuts > cuts) == (fails == 2) && !others);
            CHECK(mac.write(20000, 1500) && mac.read(20000, 1500));
        }
    }
}

/// The mode fails while many requests wait: all of them end well, and the log says it once for each step.
TEST(down_while_requests_wait)
{
    for (bool toTheEnd : { false, true }) {
        Mac mac;
        makeFast(mac);
        CHECK(mac.start());
        takeLog();
        SDModel &model = mac.board.model;
        const uint64_t from = model.moved + 100;
        { std::lock_guard hold(mac.board.lock);
          model.damages = [&model, from, toTheEnd](int, uint32_t function, uint32_t mhz) { return model.low() && mhz > 250 && (function == 3 || toTheEnd) && model.moved > from; }; }
        std::vector<std::unique_ptr<Io>> all;
        mac.fill(0, 400 * 4, 1);
        for (uint64_t i = 0; i < 400; i++) { all.push_back(std::make_unique<Io>(i % 2, i * 10, 4, i * 2048)); }
        for (auto &io : all) { CHECK(io->send(*mac.disk) == kIOReturnSuccess); }
        for (auto &io : all) { CHECK(io->good() && mac.holds(io->memory->at, io->block, 4)); }
        const auto log = takeLog();
        CHECK(std::count_if(log.begin(), log.end(), [](auto &line) { return line.find("too many failures on the lines") != std::string::npos; }) == 1);
        CHECK(says(log, toTheEnd ? "in SDR104 (the last: host 0x00208001). Now default speed at 25 MHz and 1.8 V; 1 steps down so far" : "in SDR104 (the last: host 0x00208001). Now SDR50 at 100 MHz and 1.8 V; 1 steps down so far"));
    }
}

TEST(another_card)
{
    Mac mac;
    makeFast(mac);
    CHECK(mac.start() && mac.write(0, 10));
    takeLog();
    SDModel &model = mac.board.model;
    { std::lock_guard hold(mac.board.lock); model.otherAfterCut = true; model.deafens = [&model](int, uint32_t, uint32_t) { return model.low(); }; }
    const size_t before = mac.written();
    Io first(true, 100, 10, 0);
    CHECK(first.send(*mac.disk) == kIOReturnSuccess && first.wait() && first.status == kIOReturnNoMedia && first.bytes == 0);
    for (int i = 0; i < 6; i++) {
        Io io(i % 2 == 0, 100, 10, 0);
        CHECK(io.send(*mac.disk) == kIOReturnNoMedia && io.completions == 0);
    }
    const auto log = takeLog();
    CHECK(std::count_if(log.begin(), log.end(), [](auto &line) { return line.find("ANOTHER CARD") != std::string::npos; }) == 1);
    CHECK(mac.written() == before);
    for (auto &line : log) { CHECK(line.find("123456") == std::string::npos); }
}

// MARK: A card that fails

/// What sits above the disk: IOStorageFamily's driver, as far as it matters here
struct Above : IOService {
    BroadcomBCM2712SDCard *disk;
    std::atomic<int> offline { 0 }, parameters { 0 };
    std::atomic<bool> present { true }, isProtected { false };
    std::function<void()> then;
    explicit Above(BroadcomBCM2712SDCard *disk) : disk(disk) { disk->clients.push_back(this); }
    IOReturn message(uint32_t type, IOService *provider, void *argument) override
    {
        CHECK(provider == disk);
        bool yes = true, changed = false;
        if (type == kIOMessageMediaStateHasChanged) { CHECK(argument == nullptr); disk->reportMediaState(&yes, &changed); present = yes; CHECK(changed); offline++; }
        if (type == kIOMessageMediaParametersHaveChanged) { disk->reportWriteProtection(&yes); isProtected = yes; parameters++; }
        if (then) { then(); }
        standin::wake(this);
        return kIOReturnSuccess;
    }
};

/// 100 requests wait, and the card is gone from some point on: all have their one completion within 11 s, macOS hears of it once, and what comes later ends at once.
TEST(card_that_goes)
{
    for (int fast = 0; fast < 2; fast++) {
        for (int way = 0; way < 3; way++) {                 // silent, pulled out, the same with a switch that sees nothing
            for (uint64_t after : { 0ull, 30ull, 200ull, 1000ull, 3600 * kSecond }) {
                Mac mac;
                if (fast) { makeFast(mac); }
                CHECK(mac.start());
                Above *above = new Above(mac.disk);
                SDModel &model = mac.board.model;
                mac.fill(0, 800, 1);
                takeLog();
                {
                    std::lock_guard hold(mac.board.lock);
                    model.detects = way != 2;
                    if (way == 0) { model.silentFrom = model.now + after; }
                    else { mac.board.look = [&model, from = model.now + after] { if (model.present && model.now >= from) { model.pull(); } }; }
                }
                if (after > kSecond) { IOSleep(uint32_t(after / 1000)); }
                std::vector<std::unique_ptr<Io>> all;
                for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(i % 2, i * 10, 8, i * 4096)); }
                unsigned refused = 0;
                for (auto &io : all) { const IOReturn result = io->send(*mac.disk); refused += result != kIOReturnSuccess; CHECK(result == kIOReturnSuccess || result == kIOReturnNoMedia); }
                uint64_t first = ~0ull, last = 0;
                for (auto &io : all) {
                    if (!io->accepted) { continue; }
                    CHECK(io->wait() && (io->status == kIOReturnSuccess || (io->status == kIOReturnNoMedia && io->bytes == 0)));
                    if (io->status != kIOReturnSuccess) { first = std::min(first, io->ended.load()); last = std::max(last, io->ended.load()); }
                }
                uint64_t ignored;
                { std::lock_guard hold(mac.board.lock); ignored = mac.board.start + model.ignoredAt; }
                CHECK(standin::waitFor(above, 20 * kSecond, [&] { return above->offline > 0; }) && !above->present);
                CHECK(last == 0 || (last - ignored < 11 * kSecond && last - first < kSecond));
                CHECK(refused == 0 || after > kSecond || way == 1);       // the switch tells it at once, perhaps while the requests are still coming
                const uint64_t now = standin::micros;
                for (int i = 0; i < 10; i++) { Io io(i % 2, 5, 5, 0); CHECK(io.send(*mac.disk) == kIOReturnNoMedia && !io.completions); }
                bool yes = true, changed = true;
                CHECK(mac.disk->reportMediaState(&yes, &changed) == kIOReturnSuccess && !yes && !changed);
                CHECK(standin::micros - now < 1000);
                { std::lock_guard hold(mac.board.lock); mac.board.look = nullptr; model.silentFrom = ~0ull; if (way) { model.put(); } }
                IOSleep(20000);
                { Io io(false, 5, 5, 0); CHECK(io.send(*mac.disk) == kIOReturnNoMedia); }
                const auto log = takeLog();
                CHECK(lines(log, "the card is GONE") == 1 && log.size() < 40 && above->offline == 1 && mac.disk->word("AppleNANDStatus") == "(none)");
                CHECK(lines(log, "was out of the slot") == (way == 1) && lines(log, "gives no answer") == (way != 1));
                mac.stop();
                above->release();
            }
        }
    }
}

/// A card that the Pi was not started from, writable: people's disk in the slot.
static void makeExternal(Mac &mac, bool fast)
{
    if (fast) { makeFast(mac); }
    mac.board.node->removeProperty("modes");
    mac.board.chip("d0");
    mac.board.started(false);
}

/// A mode is given up while macOS may be writing to this very disk: log and registry say it with the same words, macOS gets no message of it, and the disk's own thread asks for no
/// memory that may have to be waited for (the stand-in complains if it does).
TEST(given_up_in_use_is_told_elsewhere)
{
    for (int round = 0; round < 6; round++) {
        Mac mac;
        makeExternal(mac, true);
        CHECK(mac.start() && !mac.slot->getProperty("ModesGivenUp"));
        Above *above = new Above(mac.disk);
        takeLog();
        SDModel &model = mac.board.model;
        const bool gone = round % 3 == 2;                   // and right after it the card is pulled out: both are said
        { std::lock_guard hold(mac.board.lock); model.damages = [&model](int, uint32_t, uint32_t mhz) { return model.low() && mhz > 250; }; }
        mac.fill(0, 100 * 8, 3);
        std::vector<std::unique_ptr<Io>> all;
        for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(i % 2, i * 10, 8, i * 4096)); CHECK(all.back()->send(*mac.disk) == kIOReturnSuccess); }
        CHECK(all[20]->wait());
        if (gone) { std::lock_guard hold(mac.board.lock); model.pull(); }
        for (auto &io : all) { CHECK(gone ? io->wait() : io->good()); }
        if (gone) { CHECK(standin::waitFor(above, 20 * kSecond, [&] { return mac.disk->terminated > 0; })); }
        IOSleep(100);
        OSArray *list = dynamic_cast<OSArray *>(mac.slot->getProperty("ModesGivenUp"));
        const auto log = takeLog();
        CHECK(list && list->getCount() == 1 && lines(log, "given up: DDR50: it had worked, and then failed too often; the card has 0x1f; 50 MHz asked for") == 1);
        if (list) { CHECK(lines(log, dynamic_cast<OSString *>(list->values[0])->value.c_str()) == 1); }
        CHECK(above->parameters == 0 && above->offline == 0 && mac.disk->terminated == int(gone));
        mac.stop();
        above->release();
    }
}

/// It is ejected: what waits is done, the card is left as after power-on and gets nothing any more, and it can be taken out without a word and without a message.
TEST(ejected)
{
    for (bool fast : { false, true }) {
        for (int way = 0; way < 5; way++) {                 // it rests; writes are under way; it is busy by itself for a second; for a minute; it is ejected twice, by two at a time
            Mac mac;
            makeExternal(mac, fast);
            CHECK(mac.start() && mac.write(5, 1500) && mac.disk->word("AppleNANDStatus") == "(none)");
            Above *above = new Above(mac.disk);
            takeLog();
            SDModel &model = mac.board.model;
            std::vector<std::unique_ptr<Io>> all;
            if (way == 1) {
                mac.fill(0, 100 * 8, 3);
                for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(true, i * 10, 8, i * 4096)); }
                for (auto &io : all) { CHECK(io->send(*mac.disk) == kIOReturnSuccess); }
            }
            if (way == 2 || way == 3) { std::lock_guard hold(mac.board.lock); model.busyByItself(way == 2 ? 1000000 : 60000000); }
            IOReturn other = kIOReturnError;
            std::unique_ptr<standin::Thread> second;
            if (way == 4) { second = std::make_unique<standin::Thread>([&] { other = mac.disk->doEjectMedia(); }); }
            const uint64_t before = standin::micros;
            const IOReturn result = mac.disk->doEjectMedia();
            if (second) { second->join(); }
            CHECK(standin::micros - before < 3 * kSecond && (way != 4 || other == kIOReturnSuccess));
            CHECK((result == kIOReturnSuccess) == (way != 3));
            for (auto &io : all) { CHECK(io->good() && mac.holds(io->memory->at, io->block, 8)); }
            size_t commands;
            { std::lock_guard hold(mac.board.lock); commands = model.commands.size(); CHECK(way == 3 || (!model.low() && (model.readPins() & 0x18) == 0x10 && !model.storing())); }
            for (int i = 0; i < 4; i++) { Io io(i % 2, 5, 5, 0); CHECK(io.send(*mac.disk) == kIOReturnNoMedia && !io.completions); }
            bool present = true, changed = true;
            CHECK(mac.disk->reportMediaState(&present, &changed) == kIOReturnSuccess && !present && !changed && mac.disk->doEjectMedia() == (way == 3 ? kIOReturnIOError : kIOReturnSuccess));
            if (way != 3) { std::lock_guard hold(mac.board.lock); model.pull(); }
            IOSleep(20000);
            { std::lock_guard hold(mac.board.lock); CHECK(model.commands.size() == commands); }
            const auto log = without(takeLog());
            CHECK(log.size() == 1 && says(log, way == 3 ? "it may still be storing" : "the card is ejected: all is stored, and it can be taken out") && above->offline == 0);
            mac.stop();
            above->release();
        }
    }
    // The one that the Pi was started from stays, also when the family calls this at the end of the system.
    Mac mac;
    CHECK(mac.start() && mac.disk->doEjectMedia() == kIOReturnUnsupported && mac.write(5, 5) && mac.read(5, 5));
}

/// Ejected while the system ends, while it goes to sleep, and after the card has gone: each call comes back.
TEST(ejected_at_a_bad_moment)
{
    for (int way = 0; way < 3; way++) {
        for (int round = 0; round < 10; round++) {
            Mac mac;
            makeExternal(mac, round % 2);
            CHECK(mac.start() && mac.write(5, 5));
            if (way == 2) { { std::lock_guard hold(mac.board.lock); mac.board.model.pull(); } Io io(true, 5, 5, 0); CHECK(io.send(*mac.disk) == kIOReturnSuccess && io.wait() && io.status == kIOReturnNoMedia); }
            standin::Thread second([&] {
                if (way == 0) { mac.slot->systemWillShutdown(kIOMessageSystemWillPowerOff); }
                if (way == 1) { mac.slot->sleepNow(); mac.slot->wakeUp(); }
            });
            const IOReturn result = mac.disk->doEjectMedia();
            second.join();
            CHECK(result == kIOReturnSuccess);
            Io io(true, 5, 5, 0);
            const IOReturn late = io.send(*mac.disk);
            CHECK(late == kIOReturnNoMedia || late == kIOReturnNotAttached);
            std::lock_guard hold(mac.board.lock);
            CHECK(!mac.board.model.low());
        }
    }
}

/// People's card is pulled out: amid writing, or while nothing is wanted of it. Each request ends once, its object is taken away once, and only the first kind is an alarm.
TEST(external_card_pulled_out)
{
    for (bool fast : { false, true }) {
        for (uint64_t after : { 0ull, 5ull, 100ull, 700ull, 3000ull, ~0ull }) {
            Mac mac;
            makeExternal(mac, fast);
            CHECK(mac.start());
            Above *above = new Above(mac.disk);
            takeLog();
            SDModel &model = mac.board.model;
            const bool idle = after == ~0ull;
            std::vector<std::unique_ptr<Io>> all;
            if (idle) {
                std::lock_guard hold(mac.board.lock);
                model.pull();
            } else {
                mac.fill(0, 800, 1);
                { std::lock_guard hold(mac.board.lock); mac.board.look = [&model, from = model.now + after] { if (model.present && model.now >= from) { model.pull(); } }; }
                for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(i % 4 != 0, i * 10, 8, i * 4096)); }
                for (auto &io : all) { const IOReturn result = io->send(*mac.disk); CHECK(result == kIOReturnSuccess || result == kIOReturnNoMedia); }
                unsigned lost = 0;
                for (auto &io : all) {
                    if (!io->accepted) { lost++; continue; }
                    CHECK(io->wait() && ((io->status == kIOReturnSuccess && mac.holds(io->memory->at, io->block, 8)) || (io->status == kIOReturnNoMedia && io->bytes == 0)));
                    lost += io->status != kIOReturnSuccess;
                }
                CHECK(lost > 0);
            }
            CHECK(standin::waitFor(above, 20 * kSecond, [&] { return mac.disk->terminated > 0; }));
            { std::lock_guard hold(mac.board.lock); mac.board.look = nullptr; }
            IOSleep(10000);
            const auto log = without(takeLog());
            bool present = true;
            CHECK(above->offline == 0 && mac.disk->terminated == 1 && mac.disk->reportMediaState(&present) == kIOReturnSuccess && !present && lines(log, "the card is GONE") == !idle && lines(log, "the card was taken out while nothing was read or written") == idle && (!idle || log.size() == 1));
            CHECK(mac.disk->doEjectMedia() == kIOReturnSuccess);
            {   // the empty slot is ready for the next card: 3.3 V on the lines, and no clock
                std::lock_guard hold(mac.board.lock);
                CHECK((model.readPins() & 0x18) == 0x10 && !(model.read(0x2c) & 4));
            }
            mac.stop();
            above->release();
        }
    }
}

/// It is there again in time: every request that waited ends well, and the log says for how long it was away.
TEST(card_that_comes_back)
{
    for (int fast = 0; fast < 2; fast++) {
        for (uint32_t seconds : { 1, 3, 9 }) {
            for (bool idle : { false, true }) {
                Mac mac;
                if (fast) { makeFast(mac); }
                CHECK(mac.start());
                mac.fill(0, 800, 1);
                takeLog();
                { std::lock_guard hold(mac.board.lock); SDModel &model = mac.board.model; model.silentFrom = model.now + 100; model.silentUntil = model.silentFrom + seconds * kSecond; }
                if (idle) { IOSleep(1000 * seconds + 12000); }
                std::vector<std::unique_ptr<Io>> all;
                for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(i % 2, i * 10, 8, i * 4096)); }
                for (auto &io : all) { CHECK(io->send(*mac.disk) == kIOReturnSuccess); }
                for (auto &io : all) { CHECK(io->good() && mac.holds(io->memory->at, io->block, 8)); }
                const auto log = takeLog();
                if (getenv("SHOW")) { for (auto &line : log) { printf("    %s", line.c_str()); } }
                CHECK(lines(log, "and is back; 1 times so far") == (seconds == 9 ? 1 : lines(log, "is back")) && lines(log, "Now ") == 0 && lines(log, "GONE") == 0);
            }
        }
    }
}

/// Pulled out and put back with other contents while nobody wants anything of it, and no switch that sees it
TEST(put_back_while_nothing_waits)
{
    Mac mac;
    { std::lock_guard hold(mac.board.lock); mac.board.model.detects = false; }
    CHECK(mac.start() && mac.write(5, 5));
    { std::lock_guard hold(mac.board.lock); mac.board.model.pull(); }
    IOSleep(30000);
    { std::lock_guard hold(mac.board.lock); mac.board.model.put(0x3456, 1); }
    IOSleep(30000);
    Io read(false, 5, 5, 0), write(true, 5, 5, 0);
    CHECK(read.send(*mac.disk) == kIOReturnNoMedia && write.send(*mac.disk) == kIOReturnNoMedia && mac.written() == 0);
}

/// Reads go on, writes fail at once, one line in the log, and macOS is told that the disk is write-protected. While it takes the message it reads from this very disk.
TEST(card_that_takes_no_more_writes)
{
    for (int way = 0; way < 3; way++) {
        Mac mac;
        CHECK(mac.start() && mac.disk->word("AppleNANDStatus") == "Ready");
        Above *above = new Above(mac.disk);
        above->then = [&] { CHECK(mac.read(700, 8, 900 * 512)); };
        takeLog();
        {
            std::lock_guard hold(mac.board.lock);
            if (way == 0) { mac.board.model.wornOut = true; }
            if (way == 1) { mac.board.model.neverEnds = 25; }
            if (way == 2) { mac.board.model.storesFor = 45 * kSecond; }
        }
        const uint64_t before = standin::micros;
        std::vector<std::unique_ptr<Io>> all;
        for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(way == 2 || i % 2, i * 10, 8, i * 4096)); }
        for (auto &io : all) { CHECK(io->send(*mac.disk) == kIOReturnSuccess); }
        for (auto &io : all) { CHECK(io->wait() && (io->memory->direction == kIODirectionIn ? io->status == kIOReturnSuccess : io->status == kIOReturnNotWritable || io->status == kIOReturnIOError)); }
        CHECK(standin::micros - before < 41 * kSecond);
        CHECK(standin::waitFor(above, 25 * kSecond, [&] { return above->parameters > 0; }) && above->isProtected && above->present && above->offline == 0);
        const uint64_t now = standin::micros;
        for (int i = 0; i < 10; i++) { Io io(true, 5, 5, 0); CHECK(io.send(*mac.disk) == kIOReturnNotWritable && !io.completions); }
        CHECK(standin::micros - now < 1000);
        CHECK(mac.read(5, 5));
        const auto log = takeLog();
        CHECK(lines(log, "takes no more writes. It can still be read") == 1 && mac.disk->word("AppleNANDStatus") == "(none)");
        mac.stop();
        above->release();
    }
    // One that says so from the start
    Mac mac;
    mac.board.model.saysProtected = true;
    CHECK(mac.start() && says(takeLog(), "the card says that it is write-protected") && mac.disk->word("AppleNANDStatus") == "(none)");
    Io io(true, 5, 5, 0);
    CHECK(io.send(*mac.disk) == kIOReturnNotWritable && mac.read(5, 5));
}

/// It answers, but nothing that it is asked to move ever ends: 41 s for all together.
TEST(card_whose_transfers_never_end)
{
    for (int kinds = 0; kinds < 3; kinds++) {
        Mac mac;
        makeFast(mac);
        CHECK(mac.start());
        takeLog();
        { std::lock_guard hold(mac.board.lock); mac.board.model.neverEnds = 1; }
        const uint64_t before = standin::micros;
        std::vector<std::unique_ptr<Io>> all;
        for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(kinds == 1 || (kinds == 2 && i % 2), i * 10, 8, i * 4096)); }
        for (auto &io : all) { CHECK(io->send(*mac.disk) == kIOReturnSuccess); }
        for (auto &io : all) { CHECK(io->wait() && io->status != kIOReturnSuccess && io->bytes == 0 && io->ended - before < 41 * kSecond); }
        const auto log = takeLog();
        CHECK(lines(log, "GONE: it answers") == (kinds != 1) && lines(log, "takes no more writes. It") == (kinds == 1));
    }
}

TEST(writes_that_the_card_stores_for_long)
{
    for (uint64_t ms : { 300, 1000, 1900, 3000 }) {
        Mac mac;
        CHECK(mac.start());
        { std::lock_guard hold(mac.board.lock); mac.board.model.storesFor = ms * 1000; mac.board.model.hostSeesStoring = ms == 1000; }
        for (uint64_t i = 0; i < 5; i++) { CHECK(mac.write(i * 10, 10)); }
        CHECK(mac.sent(25) == 5);
    }
}

// MARK: Cards that come and go

/// What people do with the slot. `follows`: 1 the host's card detect, 2 the pin of the switch, 3 both, 0 neither
struct Hand {
    Mac &mac;
    Hand(Mac &mac, int follows) : mac(mac)
    {
        std::lock_guard hold(mac.board.lock);
        mac.board.model.detects = follows & 1;
        mac.board.model.pinFollows = follows & 2;
    }
    void out() { std::lock_guard hold(mac.board.lock); mac.board.model.pull(); }
    /// Another serial number is another card. Each has contents of its own.
    void in(int contents, uint32_t serial = 0) { std::lock_guard hold(mac.board.lock); mac.board.model.put(serial ? serial : 0x5000 + uint32_t(contents), contents); }
    size_t written(int contents)
    {
        std::lock_guard hold(mac.board.lock);
        SDModel &model = mac.board.model;
        return model.medium == contents ? model.written.size() : model.shelf[contents].size();
    }
};
/// Waits for the object of the next card, for at most `seconds`.
static bool shows(Mac &mac, unsigned seconds = 10)
{
    BroadcomBCM2712SDCard *before = mac.disk;
    if (before) { before->retain(); }
    bool good = false;
    for (unsigned i = 0; i < seconds * 10 && !good; i++) {
        IOSleep(100);
        mac.newest();
        good = mac.disk && mac.disk != before && mac.disk->registered == 1;
    }
    OSSafeReleaseNULL(before);
    return good;
}

/// The two witnesses: what each says only counts against the other once it was seen to say both, and a card has only come if one of them changed to that.
TEST(what_the_witnesses_say)
{
    constexpr uint32_t in = 0x30000, out = 0x20000, unsure = 0x10000, low = 0, high = 0x20, input = 0x20;
    using Watch = SD::SlotWatch;
    {   // both follow
        Watch slot;
        CHECK(slot.look(out, high, input) && !slot.isEmpty() && !slot.hasCome() && !slot.follows());       // that they say "empty" alone proves nothing
        CHECK(!slot.look(out, high, input) && !slot.hasCome());
        CHECK(slot.look(in, low, input) && !slot.hasCome() && slot.waits() && slot.follows());
        CHECK(!slot.look(in, low, input) && slot.hasCome() && slot.mayHaveCard());
        slot.take();
        CHECK(!slot.hasCome() && !slot.waits() && !slot.look(in, low, input) && !slot.hasCome());
        CHECK(slot.look(out, high, input) && slot.isEmpty() && !slot.mayHaveCard());
        slot.look(in, low, input);                          // in and out again between two looks
        CHECK(slot.look(out, high, input) && !slot.hasCome() && !slot.waits());
    }
    {   // only the pin, and the host always sees a card; then only the host, and the pin is always high, as in a simulator
        Watch pin, host;
        pin.look(in, low, input);
        CHECK(pin.look(in, high, input) && pin.isEmpty() && !pin.mayHaveCard());
        pin.look(in, low, input);
        pin.look(in, low, input);
        CHECK(pin.hasCome());
        host.look(out, high, input);
        host.look(in, high, input);
        host.look(in, high, input);
        CHECK(host.hasCome() && host.mayHaveCard() && host.follows());
        CHECK(host.look(out, high, input) && host.isEmpty());
    }
    {   // both have followed, and then one of them is stuck at "empty": the other one is believed after two looks more
        Watch slot;
        slot.look(in, low, input);
        slot.look(out, high, input);
        for (int i = 0; i < 3; i++) { slot.look(out, low, input); CHECK(!slot.hasCome()); }
        slot.look(out, low, input);
        CHECK(slot.hasCome());
    }
    {   // the host remembers a removal that nobody saw: a card has come, although it says "a card" at each look
        Watch slot;
        slot.look(in, low, input);
        CHECK(!slot.look(in, low, input) && slot.look(in, low, input, true) && slot.waits() && !slot.hasCome());
        CHECK(!slot.look(in, low, input) && slot.hasCome());
        slot.take();
        CHECK(slot.look(out, high, input, true) && slot.isEmpty() && !slot.waits());
    }
    {   // neither: whatever they say all the time, nothing has come and nothing is empty
        for (uint32_t state : { in, out, unsure, ~0u, 0u }) {
            for (uint32_t level : { low, high }) {
                for (uint32_t inputs : { 0u, input }) {
                    Watch slot;
                    for (int i = 0; i < 10; i++) { slot.look(state, level, inputs); CHECK(!slot.hasCome() && !slot.isEmpty() && !slot.follows()); }
                }
            }
        }
    }
}

/// macOS starts with an empty slot. A card that is put in shows within three seconds, as an external disk that can be taken out, also on a Pi that says it was started from a card.
TEST(shows_a_card_that_is_put_in)
{
    for (int follows : { 1, 2, 3 }) {
        for (bool fast : { false, true }) {
            for (const char *word : { "all", "none", "boot" }) {
                Mac mac(true);                              // `boot-mode` says that the Pi was started from the card
                if (fast) { makeFast(mac); }
                mac.board.chip("d0");
                mac.board.setTree("cards", std::vector<uint8_t>(word, word + strlen(word) + 1));
                Hand hand(mac, follows);
                hand.out();
                CHECK(mac.start() && !mac.disk && mac.slot->registered == 1);
                CHECK(says(takeLog(), "no disk yet: no card"));
                IOSleep(5000);
                CHECK(!mac.newest() && without(takeLog()).empty());
                hand.in(1);
                const uint64_t before = standin::micros;
                CHECK(shows(mac));
                CHECK(standin::micros - before < 3 * kSecond && sleepsIfAsked(mac));
                const bool writes = !strcmp(word, "all");
                const auto log = takeLog();
                CHECK(lines(log, "not the card that the Pi was started from, ") == 1 && says(log, writes ? ", writable" : ", read-only") && says(log, fast ? "SDR104" : "high speed"));
                bool removable = false, ejectable = false, present = false;
                CHECK(mac.disk->reportRemovability(&removable) == kIOReturnSuccess && mac.disk->reportEjectability(&ejectable) == kIOReturnSuccess && mac.disk->reportMediaState(&present) == kIOReturnSuccess && removable && ejectable && present);
                CHECK(mac.disk->word("AppleNANDStatus") == "(none)" && mac.disk->word("EmbeddedDeviceTypeRoot") == "(none)" && mac.disk->text("Protocol Characteristics", "Physical Interconnect Location") == "External");
                CHECK(mac.read(5, 100) && (!writes || mac.write(5, 100)));
            }
        }
    }
}

/// Ejected, taken out, and put in again: each time a new disk, also if it is the same card. The object of the one before has nothing any more, for as long as macOS holds it.
TEST(ejected_and_put_in_again)
{
    for (int follows : { 1, 2, 3 }) {
        for (bool same : { true, false }) {
            Mac mac;
            makeExternal(mac, true);
            Hand hand(mac, follows);
            CHECK(mac.start() && mac.write(5, 100));
            std::vector<BroadcomBCM2712SDCard *> old;
            for (int round = 1; round < 4; round++) {
                mac.disk->retain();
                old.push_back(mac.disk);
                takeLog();
                if (round != 2) { CHECK(mac.disk->doEjectMedia() == kIOReturnSuccess); }
                IOSleep(3000);
                CHECK(sleepsIfAsked(mac));
                CHECK(round == 2 || (mac.newest() == old.back() && !old.back()->terminated));      // still in the slot: nothing happens
                hand.out();
                IOSleep(4000);
                CHECK(old.back()->terminated == 1 && !mac.newest() && without(takeLog()).size() == 1);
                hand.in(same ? 0 : round, same ? 0x3456 : 0);
                CHECK(shows(mac));
                CHECK(mac.disk != old.back() && mac.write(uint64_t(round) * 1000, 100) && mac.read(5, 100));
                for (BroadcomBCM2712SDCard *card : old) {
                    bool present = true;
                    Io read(false, 5, 5, 0), write(true, 5, 5, 0);
                    CHECK(read.send(*card) == kIOReturnNoMedia && write.send(*card) == kIOReturnNoMedia && card->reportMediaState(&present) == kIOReturnSuccess && !present && card->doEjectMedia() == kIOReturnSuccess);
                }
                CHECK(mac.read(5, 5));                      // that has not ejected the new one
            }
            for (BroadcomBCM2712SDCard *card : old) { card->release(); }
        }
    }
}

/// Requests for a card that are still on their way when the next one is in the slot: in the queue, and held up before it, while their memory is made ready. None of them reaches it.
TEST(old_requests_never_reach_the_next_card)
{
    for (int follows : { 1, 2, 3 }) {
        for (uint32_t away : { 0u, 300u, 1500u, 12000u }) {     // milliseconds
            for (bool same : { true, false }) {
                Mac mac;
                makeExternal(mac, true);
                Hand hand(mac, follows);
                CHECK(mac.start());
                BroadcomBCM2712SDCard *old = mac.disk;
                old->retain();
                mac.fill(0, 800, 5);
                std::vector<std::unique_ptr<Io>> all;
                for (uint64_t i = 0; i < 50; i++) { all.push_back(std::make_unique<Io>(i % 3 != 0, 1000 + i * 10, 8, i * 4096)); CHECK(all.back()->send(*old) == kIOReturnSuccess); }
                // One that is held up before it is in the queue
                Io late(true, 7000, 8, 0);
                std::atomic<bool> inside { false }, go { false };
                late.memory->whilePreparing = [&] { inside = true; { standin::Idle rest; while (!go) { std::this_thread::yield(); } } return kIOReturnSuccess; };
                IOReturn result = kIOReturnSuccess;
                standin::Thread caller([&] { result = late.send(*old); });
                { standin::Idle rest; while (!inside) { std::this_thread::yield(); } }
                hand.out();
                if (away) { IOSleep(away); }
                const size_t before = hand.written(same ? 0 : 1);
                hand.in(same ? 0 : 1, same ? 0x3456 : 0);
                for (auto &io : all) { CHECK(io->wait() && (io->status == kIOReturnSuccess || io->status == kIOReturnNoMedia)); }
                const bool shown = shows(mac, 30);
                if (!shown && !(follows == 2 && away < 1500)) { failures++; printf("  %s: follows %d, away %u ms, same %d: no new disk\n", current, follows, away, same); for (auto &l : takeLog()) { printf("     %s", l.c_str()); } }      // a switch that is only looked at now and then may miss a card that was away for a moment
                go = true;
                caller.join();
                if (shown) {
                    CHECK(result == kIOReturnNoMedia && late.completions == 0 && mac.disk != old && hand.written(same ? 0 : 1) == before);
                    CHECK(mac.write(9000, 8) && mac.read(9000, 8));
                    { std::lock_guard hold(mac.board.lock); CHECK(mac.board.model.content(7000) == (same ? SDModel::fresh(7000, 0) : SDModel::fresh(7000, 1))); }
                } else {
                    CHECK(result == kIOReturnNoMedia || late.wait());
                }
                old->release();
            }
        }
    }
}

/// One card is ejected and taken out. The next one is used at 3.3 V and pulled out while nothing is wanted of it: its object goes as well, and a third one shows. With calls of the
/// kernel's threads that come late, and at once.
TEST(one_ejected_then_one_pulled_out)
{
    for (int late : { 0, 3 }) {
        for (int round = 0; round < 5; round++) {
            standin::callsWait = late;
            Mac mac;
            makeExternal(mac, false);
            mac.board.setTree("modes", { 3, 0, 0, 0 });
            Hand hand(mac, 3);
            CHECK(mac.start() && mac.write(5, 5) && mac.disk->doEjectMedia() == kIOReturnSuccess);
            hand.out();
            IOSleep(3000);
            for (int card = 1; card < 4; card++) {
                hand.in(card);
                CHECK(shows(mac) && mac.write(5, 5));
                BroadcomBCM2712SDCard *disk = mac.disk;
                disk->retain();
                hand.out();
                IOSleep(5000);
                CHECK(disk->terminated == 1 && !mac.newest());
                disk->release();
            }
            standin::callsWait = 0;
        }
    }
}

/// There is no memory for more records. A caller for the first card is held up while it asks for some; meanwhile the second card is in the slot, and somebody waits there for a record.
/// That one gets its turn, whatever becomes of the first.
TEST(waits_for_a_record_of_the_next_card)
{
    constexpr uint64_t kAtOnce = 256;
    Mac mac;
    makeExternal(mac, false);
    Hand hand(mac, 3);
    CHECK(mac.start());
    BroadcomBCM2712SDCard *first = mac.disk;
    first->retain();
    standin::noMemory = true;
    std::atomic<bool> holds { true }, inside { false }, go { false };
    standin::atMalloc = [&] { if (holds.exchange(false)) { inside = true; standin::Idle rest; while (!go) { std::this_thread::yield(); } } };
    mac.board.deaf = true;                                  // so that nothing ends meanwhile
    std::vector<std::unique_ptr<Io>> all;
    for (uint64_t i = 0; i < kAtOnce; i++) { all.push_back(std::make_unique<Io>(false, i, 1, i * 512)); CHECK(all.back()->send(*first) == kIOReturnSuccess); }
    Io late(false, 5, 1, 0);
    IOReturn result = kIOReturnSuccess;
    standin::Thread caller([&] { result = late.send(*first); });
    { standin::Idle rest; while (!inside) { std::this_thread::yield(); } }
    hand.out();
    for (auto &io : all) { CHECK(io->wait()); }
    IOSleep(3000);
    mac.board.deaf = false;
    hand.in(1);
    CHECK(shows(mac) && mac.disk != first);
    mac.board.deaf = true;
    std::vector<std::unique_ptr<Io>> more;
    for (uint64_t i = 0; i < kAtOnce; i++) { more.push_back(std::make_unique<Io>(false, i, 1, i * 512)); CHECK(more.back()->send(*mac.disk) == kIOReturnSuccess); }
    Io waiting(false, 6, 1, 0);
    std::atomic<int> back { 0 };
    standin::Thread other([&] { if (waiting.send(*mac.disk) == kIOReturnSuccess) { waiting.wait(); } back++; });
    IOSleep(1);
    go = true;
    caller.join();
    CHECK(result == kIOReturnNoMedia && late.completions == 0);
    mac.board.deaf = false;
    for (auto &io : more) { CHECK(io->good()); }
    IOSleep(20000);
    const bool good = back == 1;
    CHECK(good && waiting.status == kIOReturnSuccess);
    if (!good) { hand.out(); }                              // or this test would wait for ever, too
    other.join();
    standin::atMalloc = nullptr;
    standin::noMemory = false;
    first->release();
}

/// An ejected card is taken out and put in again in less than a second: a new disk all the same.
TEST(ejected_and_back_in_a_moment)
{
    for (int follows : { 1, 2, 3 }) {
        for (uint32_t away : { 300u, 500u, 700u, 950u }) {
            for (uint32_t after : { 0u, 130u, 1700u }) {
                Mac mac;
                makeExternal(mac, true);
                Hand hand(mac, follows);
                CHECK(mac.start() && mac.write(5, 5) && mac.disk->doEjectMedia() == kIOReturnSuccess);
                if (after) { IOSleep(after); }
                hand.out();
                IOSleep(away);
                hand.in(0, 0x3456);
                CHECK(shows(mac) && mac.read(5, 5));
            }
        }
    }
}

/// Ejected, taken out and put in five times, with short and long pauses, on a host that reports no new card before the removal of the last one was written back, and on one that does.
/// The host remembers a removal by itself, so a tenth of a second is enough.
TEST(ejected_five_times)
{
    for (bool waits : { true, false }) {
        for (int follows : { 1, 3 }) {
            for (uint32_t after : { 600u, 5000u }) {
                for (uint32_t away : { 100u, 300u, 1500u, 10000u }) {
                    Mac mac;
                    makeExternal(mac, true);
                    mac.board.model.waitsForWriteBack = waits;
                    Hand hand(mac, follows);
                    CHECK(mac.start());
                    for (int round = 0; round < 5; round++) {
                        CHECK(mac.write(uint64_t(round) * 10, 5) && mac.disk->doEjectMedia() == kIOReturnSuccess);
                        IOSleep(after);
                        { std::lock_guard hold(mac.board.lock); CHECK(!(mac.board.model.statusNow() & 0xc0)); }
                        hand.out();
                        IOSleep(away);
                        hand.in(round % 2);
                        CHECK(shows(mac));
                    }
                    // And one that is only ejected and stays in the slot does not come back by itself.
                    CHECK(mac.disk->doEjectMedia() == kIOReturnSuccess);
                    const unsigned commands = mac.sent(0);
                    BroadcomBCM2712SDCard *last = mac.disk;
                    IOSleep(30000);
                    CHECK(mac.newest() == last && mac.sent(0) == commands);
                }
            }
        }
    }
}

/// One card is exchanged for another, and the first one is ejected before anybody has noticed: it is no longer there, so it cannot be ejected, and the other one shows.
TEST(exchanged_and_then_ejected)
{
    for (int follows : { 1, 2, 3 }) {
        for (bool waits : { true, false }) {
            for (bool fast : { false, true }) {
                for (uint32_t away : { 50u, 300u }) {
                    Mac mac;
                    makeExternal(mac, fast);
                    mac.board.model.waitsForWriteBack = waits;
                    Hand hand(mac, follows);
                    CHECK(mac.start() && mac.write(5, 5));
                    takeLog();
                    hand.out();
                    IOSleep(away);
                    hand.in(1);
                    IOSleep(100);
                    const IOReturn result = mac.disk->doEjectMedia();
                    CHECK(lines(takeLog(), "the card is ejected") == 0);
                    if (follows & 1) {
                        CHECK(result == kIOReturnNoMedia && shows(mac) && mac.disk->terminated == 0);
                    } else {                                // a switch remembers nothing: that one only shows once it was taken out again
                        CHECK(result != kIOReturnSuccess);
                        IOSleep(3000);
                        hand.out();
                        IOSleep(3000);
                        hand.in(1);
                        CHECK(shows(mac));
                    }
                    CHECK(hand.written(1) == 0 && mac.write(5, 5) && hand.written(1) == 5);
                }
            }
        }
    }
}

/// macOS starts with a card that is no use, and no good one was there yet. It is exchanged for a good one within a moment, at any time.
TEST(a_useless_card_is_exchanged)
{
    for (int follows : { 1, 2, 3 }) {
        for (bool waits : { true, false }) {
            for (uint32_t away : { 300u, 700u, 1500u }) {
                for (uint32_t moment = 0; moment < 1000; moment += 130) {
                    Mac mac;
                    makeExternal(mac, false);
                    mac.board.model.waitsForWriteBack = waits;
                    Hand hand(mac, follows);
                    { std::lock_guard hold(mac.board.lock); mac.board.model.faults = { { Fault::noAnswer, 0, kOften }, { Fault::noAnswer, 8, kOften } }; }
                    CHECK(mac.start() && !mac.disk);
                    IOSleep(3000 + moment);
                    hand.out();
                    { std::lock_guard hold(mac.board.lock); mac.board.model.faults.clear(); }
                    IOSleep(away);
                    hand.in(1);
                    CHECK(shows(mac) && mac.read(5, 5));
                }
            }
        }
    }
}

/// An ejected card is exchanged within a moment for something that does not answer, and that is taken out again: nothing is left of the ejected one.
TEST(nothing_is_left_of_an_ejected_card)
{
    for (int follows : { 1, 3 }) {
        for (uint32_t moment = 0; moment < 260; moment += 50) {
            for (uint32_t stays : { 600u, 1200u, 3000u }) {
                Mac mac;
                makeExternal(mac, false);
                mac.board.model.waitsForWriteBack = false;
                Hand hand(mac, follows);
                CHECK(mac.start() && mac.disk->doEjectMedia() == kIOReturnSuccess);
                IOSleep(2000 + moment);
                hand.out();
                { std::lock_guard hold(mac.board.lock); mac.board.model.faults = { { Fault::noAnswer, 0, kOften }, { Fault::noAnswer, 8, kOften } }; }
                IOSleep(100);
                hand.in(1);
                IOSleep(stays);
                hand.out();
                IOSleep(10000);
                CHECK(!mac.newest());
                { std::lock_guard hold(mac.board.lock); mac.board.model.faults.clear(); }
                hand.in(2);
                CHECK(shows(mac));
            }
        }
    }
}

/// The card is pulled out while it is being ejected and writes wait: nobody says that all is stored. Two eject it at the same time. The time of these tests only goes on when all threads
/// wait, so both are inside when the card goes, however busy the Mac is.
TEST(pulled_out_while_it_is_ejected)
{
    for (uint32_t after : { 1u, 40u, 200u, 350u }) {        // milliseconds
        Mac mac;
        makeExternal(mac, false);
        Hand hand(mac, 3);
        CHECK(mac.start());
        takeLog();
        mac.fill(0, 100, 1);
        std::vector<std::unique_ptr<Io>> all;
        { std::lock_guard hold(mac.board.lock); mac.board.model.storesFor = 100000; }
        for (uint64_t i = 0; i < 5; i++) { all.push_back(std::make_unique<Io>(true, i * 10, 8, i * 4096)); CHECK(all.back()->send(*mac.disk) == kIOReturnSuccess); }
        IOReturn results[2] = { kIOReturnError, kIOReturnError };
        {
            standin::Thread one([&] { results[0] = mac.disk->doEjectMedia(); }), other([&] { results[1] = mac.disk->doEjectMedia(); });
            IOSleep(after);
            hand.out();
            one.join();
            other.join();
        }
        unsigned lost = 0;
        for (auto &io : all) { CHECK(io->wait()); lost += io->status == kIOReturnNoMedia; }
        const auto log = takeLog();
        CHECK(lost > 0 && lines(log, "the card is ejected") == 0 && lines(log, "GONE") == 1);
        CHECK(results[0] == kIOReturnNoMedia && results[1] == kIOReturnNoMedia);
        CHECK(mac.disk->doEjectMedia() == kIOReturnSuccess);        // now there is nothing to eject
    }
}

/// What the registry says of modes that were given up is of the card that is in the slot, not of the one before.
TEST(modes_of_this_card)
{
    Mac mac;
    makeExternal(mac, true);
    Hand hand(mac, 3);
    { std::lock_guard hold(mac.board.lock); mac.board.model.functions = 0x0f; }      // without DDR50
    CHECK(mac.start());
    auto count = [&] { OSArray *list = dynamic_cast<OSArray *>(mac.slot->getProperty("ModesGivenUp")); return list ? int(list->getCount()) : 0; };
    CHECK(count() == 1);
    for (int card = 1; card < 5; card++) {
        hand.out();
        IOSleep(3000);
        { std::lock_guard hold(mac.board.lock); mac.board.model.functions = card % 2 ? 0x1f : 0x0f; }
        hand.in(card);
        CHECK(shows(mac));
        IOSleep(100);
        CHECK(count() == (card % 2 ? 0 : 1));
    }
}

/// Neither witness follows the slot: a card is only found when macOS starts, and one that is gone is gone.
TEST(a_slot_that_says_nothing)
{
    for (bool there : { false, true }) {
        Mac mac;
        makeExternal(mac, true);
        Hand hand(mac, 0);
        if (!there) { hand.out(); }
        CHECK(mac.start() && !!mac.disk == there);
        if (there) { hand.out(); IOSleep(20000); CHECK(!mac.newest()); }
        const unsigned commands = mac.sent(0);
        takeLog();
        for (int i = 0; i < 3; i++) { hand.in(i); IOSleep(20000); hand.out(); IOSleep(20000); }
        CHECK(!mac.newest() && takeLog().empty() && mac.sent(0) == commands);
    }
}

/// The card that the Pi was started from is taken out of a macOS that runs from another disk: its object stays without a medium, and what is put in later is never taken for it.
TEST(after_the_start_card)
{
    Mac mac;
    mac.board.chip("d0");
    Hand hand(mac, 3);
    CHECK(mac.start() && mac.disk->word("AppleNANDStatus") == "Ready");
    Above *above = new Above(mac.disk);
    BroadcomBCM2712SDCard *first = mac.disk;
    first->retain();
    hand.out();
    IOSleep(5000);
    CHECK(above->offline == 1 && !above->present && !first->terminated && first->word("AppleNANDStatus") == "(none)");
    hand.in(0, 0x3456);                                     // the very same one
    CHECK(shows(mac) && mac.disk != first);
    bool removable = false;
    CHECK(mac.disk->reportRemovability(&removable) == kIOReturnSuccess && removable && mac.disk->word("AppleNANDStatus") == "(none)" && mac.disk->word("EmbeddedDeviceTypeRoot") == "(none)" && mac.write(5, 5));
    Io io(true, 6, 5, 0);
    CHECK(io.send(*first) == kIOReturnNoMedia);
    first->release();
    mac.stop();
    above->release();
}

/// Something is in the slot that is no use: it is tried three times and then left alone, with few lines, until it is taken out. The next good card shows.
TEST(something_broken_in_the_slot)
{
    for (int way = 0; way < 6; way++) {
        Mac mac;
        makeExternal(mac, true);
        Hand hand(mac, 3);
        hand.out();
        CHECK(mac.start());
        takeLog();
        {
            std::lock_guard hold(mac.board.lock);
            SDModel &model = mac.board.model;
            if (way == 0) { model.faults = { { Fault::noAnswer, 0, kOften }, { Fault::noAnswer, 8, kOften } }; }        // half in: nothing gets through
            if (way == 1) { model.looksUntilReady = 1 << 30; }
            if (way == 2) { model.locked = true; }
            if (way == 3) { model.damages = [](int, uint32_t, uint32_t) { return true; }; }
            if (way == 4) { model.faults = { { Fault::noAnswer, 9, kOften } }; }
            if (way == 5) { model.highCapacity = false; }
        }
        hand.in(1);
        IOSleep(40000);
        const unsigned commands = mac.sent(0);
        IOSleep(60000);
        CHECK(mac.sent(0) == commands);                     // left alone
        const auto log = takeLog();
        if (way == 3) { CHECK(mac.newest() && says(log, "the card answers but cannot be read")); }
        else { CHECK(!mac.newest() && lines(log, "something was put into the slot, but there is no disk: ") == 1 && log.size() < 8 && sleepsIfAsked(mac)); }
        hand.out();
        IOSleep(3000);
        { std::lock_guard hold(mac.board.lock); SDModel &model = mac.board.model; model.faults.clear(); model.looksUntilReady = 3; model.locked = false; model.damages = [](int, uint32_t, uint32_t) { return false; }; model.highCapacity = true; }
        hand.in(2);
        CHECK(shows(mac) && mac.write(5, 100) && mac.read(5, 100));
    }
}

/// Contacts that only settle after a moment: the card is found at the second or third try, and nobody hears of the first.
TEST(contacts_that_settle)
{
    for (uint32_t milliseconds : { 200u, 1200u, 2200u }) {
        Mac mac;
        makeExternal(mac, true);
        Hand hand(mac, 3);
        hand.out();
        CHECK(mac.start());
        takeLog();
        hand.in(1);
        { std::lock_guard hold(mac.board.lock); SDModel &model = mac.board.model; model.silentFrom = model.now; model.silentUntil = model.now + milliseconds * 1000; }
        CHECK(shows(mac) && mac.write(5, 5) && lines(takeLog(), "there is no disk") == 0);
    }
}

/// The system ends, or this driver is stopped, at any moment while a card is being looked for: within three seconds, and the slot has its power at 3.3 V afterwards.
TEST(the_end_while_a_card_is_looked_for)
{
    for (bool fast : { false, true }) {
        for (bool stop : { false, true }) {
            for (int slow = 0; slow < 2; slow++) {          // a good card; one that never becomes ready
                for (uint32_t after = 0; after < 3000; after += 70) {
                    Mac mac;
                    makeExternal(mac, fast);
                    Hand hand(mac, 3);
                    hand.out();
                    CHECK(mac.start());
                    if (slow) { std::lock_guard hold(mac.board.lock); mac.board.model.looksUntilReady = 1 << 30; }
                    hand.in(1);
                    if (after) { IOSleep(after); }
                    const uint64_t before = standin::micros;
                    if (stop) { mac.stop(); } else { mac.slot->systemWillShutdown(kIOMessageSystemWillRestart); }
                    CHECK(standin::micros - before < 3 * kSecond);
                    std::lock_guard hold(mac.board.lock);
                    CHECK((mac.board.model.readPins() & 0x18) == 0x10 && !mac.board.model.low() && !mac.board.model.mappedTo);
                }
            }
        }
    }
}

/// An empty slot costs a look at two registers once a second, and nothing else: no command, no line, no memory.
TEST(an_empty_slot_costs_little)
{
    Mac mac;
    makeExternal(mac, true);
    Hand hand(mac, 3);
    hand.out();
    CHECK(mac.start());
    IOSleep(3000);
    takeLog();
    const unsigned reads = mac.board.reads, commands = mac.sent(0) + mac.sent(8);
    const int memory = standin::waitsForMemory;
    IOSleep(100000);
    CHECK(mac.board.reads - reads <= 3 * 101 && mac.sent(0) + mac.sent(8) == commands && takeLog().empty() && standin::waitsForMemory == memory && sleepsIfAsked(mac));
    std::lock_guard hold(mac.board.lock);
    CHECK(!(mac.board.model.read(0x2c) & 4) && !mac.board.model.low());      // no clock for the card, and its lines at 3.3 V
}

/// The machine sleeps with an empty slot, and a card is put in meanwhile; or another card is put in while it sleeps; or it goes to sleep while a card is looked for.
TEST(sleeps_with_the_slot)
{
    for (int way = 0; way < 3; way++) {
        for (uint32_t after = 0; after < (way == 2 ? 2500u : 1u); after += 100) {
            Mac mac;
            makeExternal(mac, true);
            Hand hand(mac, 3);
            if (way != 1) { hand.out(); }
            CHECK(mac.start());
            if (way == 1) { CHECK(mac.write(5, 5)); }
            if (way == 2) { hand.in(1); if (after) { IOSleep(after); } }
            CHECK(mac.slot->sleepNow() == kIOPMAckImplied);
            const unsigned commands = mac.sent(0);
            if (way == 1) { hand.out(); }
            if (way < 2) { hand.in(1); }
            IOSleep(30000);
            if (mac.sent(0) != commands) { failures++; printf("  %s: way %d after %u: %u commands while it sleeps\n", current, way, after, mac.sent(0) - commands); }
            CHECK(mac.slot->wakeUp() == kIOPMAckImplied);
            if (way != 2 || !mac.newest()) { CHECK(shows(mac, 30)); }
            CHECK(mac.write(6, 5) && mac.read(6, 5) && hand.written(1) == 5);
        }
    }
}

/// People play with the slot while several threads read and write: cards go in and out at any moment, some for an instant, and now and then one is ejected. Nothing hangs, each request
/// ends once, and what was sent for one card is only on that one. `nights`: the machine sleeps and wakes meanwhile, at any moment, and cards are changed while it sleeps too.
static void play(bool nights)
{
    const unsigned rounds = getenv("ROUNDS") ? unsigned(atoi(getenv("ROUNDS"))) : 12;
    unsigned good = 0, gone = 0;
    for (unsigned round = 0; round < rounds; round++) {
        std::minstd_rand random((getenv("SEED") ? unsigned(atoi(getenv("SEED"))) : 1) * 1000 + round);
        Mac mac;
        makeExternal(mac, round % 2);
        Hand hand(mac, int(1 + round % 3));
        if (round % 4 == 0) { hand.out(); }
        CHECK(mac.start());
        // What is written to a card has that card's serial number in it, and the number of the block.
        std::atomic<bool> play { true }, ends { false };
        std::vector<standin::Thread> threads;
        std::atomic<unsigned> well { 0 }, lost { 0 };
        for (int t = 0; t < 3; t++) {
            threads.emplace_back([&, t] {
                std::minstd_rand own(round * 10 + unsigned(t));
                while (play) {
                    BroadcomBCM2712SDCard *card = nullptr;
                    { std::lock_guard hold(mac.slot->belowLock); if (!mac.slot->below.empty()) { card = static_cast<BroadcomBCM2712SDCard *>(mac.slot->below.back()); card->retain(); } }
                    if (!card) { IOSleep(50); continue; }
                    const std::string serial = card->text("Device Characteristics", "Serial Number");
                    const uint32_t number = uint32_t(strtoul(serial.substr(20, 6).c_str(), nullptr, 16));       // the card's own number
                    for (int i = 0; i < 5; i++) {
                        const uint64_t at = uint64_t(t) * 65536 + own() % 8 * 4096, block = 1000 * uint64_t(t + 1) + own() % 500;
                        const bool write = own() % 3;
                        if (write) { std::lock_guard hold(mac.board.lock); for (uint64_t b = 0; b < 4; b++) { for (uint32_t k = 0; k < 512; k += 4) { const uint32_t word = number ^ uint32_t(block + b) << 8; memcpy(&mac.board.model.caller.cpu[at + b * 512 + k], &word, 4); } } }
                        Io io(write, block, 4, at);
                        if (io.send(*card) != kIOReturnSuccess) { lost++; IOSleep(20); break; }
                        CHECK(io.wait() && (io.status == kIOReturnSuccess || io.status == kIOReturnNoMedia || (ends && io.status == kIOReturnNotAttached)));
                        (io.status == kIOReturnSuccess ? well : lost)++;
                        if (own() % 3 == 0) { IOSleep(own() % 200); }
                    }
                    if (own() % 40 == 0) { card->doEjectMedia(); }
                    card->release();
                }
            });
        }
        for (int i = 0; i < 25; i++) {
            static const uint32_t waits[] = { 0, 1, 20, 300, 1100, 4000, 9000 };
            IOSleep(waits[random() % 7]);
            if (!nights || random() % 2) {
                hand.out();
                const uint32_t wait = waits[random() % 6];
                if (wait) { IOSleep(wait); }
                hand.in(int(random() % 4));
            }
            if (!nights) { continue; }
            const uint64_t before = standin::micros;
            mac.slot->sleepNow();
            CHECK(standin::micros - before < 5 * kSecond);
            mac.board.deaf = true;
            IOSleep(waits[random() % 7]);
            if (random() % 3 == 0) { hand.out(); IOSleep(waits[random() % 4]); if (random() % 4) { hand.in(int(random() % 4)); } else { mac.slot->wakeUp(); mac.board.deaf = false; IOSleep(waits[random() % 5]); hand.in(int(random() % 4)); } }
            mac.board.deaf = false;
            mac.slot->wakeUp();
        }
        IOSleep(5000);
        const uint64_t before = standin::micros;
        if (round % 3 == 0) { ends = true; mac.slot->systemWillShutdown(kIOMessageSystemWillPowerOff); }
        CHECK(standin::micros - before < 3 * kSecond);
        play = false;
        for (auto &thread : threads) { thread.join(); }
        if (round % 3) {                                    // whatever has happened, the slot still works
            for (int i = 0; i < 2; i++) {
                hand.out();
                IOSleep(15000);
                CHECK(!mac.newest());
                hand.in(i);
                CHECK(shows(mac, 20));
            }
        }
        mac.stop();
        good += well;
        gone += lost;
        std::lock_guard hold(mac.board.lock);
        SDModel &model = mac.board.model;
        model.shelf[model.medium] = model.written;
        for (auto &[card, blocks] : model.shelf) {
            for (auto &[block, data] : blocks) {
                uint32_t word;
                memcpy(&word, data.data(), 4);
                const uint32_t number = word ^ uint32_t(block) << 8;
                if (number != 0x125000 + uint32_t(card) && !(card == 0 && number == 0x123456)) { failures++; printf("  %s: block %llu of card %d has 0x%08x\n", current, (unsigned long long)block, card, word); break; }
            }
        }
    }
    printf("  %u requests went well, %u had no card any more\n", good, gone);
    CHECK(good > 100 * rounds);
}

TEST(people_play_with_the_slot) { play(false); }

// MARK: The end, and sleep

/// Whenever the end comes, whatever the card does: at most 3 s, one completion for each request that was taken, and nothing reaches the card afterwards.
TEST(switching_off)
{
    for (int fast = 0; fast < 2; fast++) {
        for (int state = 0; state < 5; state++) {           // well, busy for 1.8 s, busy for 30 s, silent, transfers that never end
            for (uint32_t after = 0; after < 500; after += state ? 111 : 23) {
                Mac mac;
                if (fast) { makeFast(mac); }
                CHECK(mac.start());
                CHECK(mac.slot->inPowerPlane == 2 && sleepsIfAsked(mac));
                SDModel &model = mac.board.model;
                mac.fill(0, 100 * 8, 7);
                {
                    std::lock_guard hold(mac.board.lock);
                    if (state == 1) { model.storesFor = 1800000; }
                    if (state == 2) { model.storesFor = 30 * kSecond; }
                    if (state == 3) { model.silentFrom = model.now + after; }
                    if (state == 4) { model.neverEnds = 25; }
                }
                takeLog();
                std::vector<std::unique_ptr<Io>> all;
                for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(true, i * 10, 8, i * 4096)); }
                for (auto &io : all) { CHECK(io->send(*mac.disk) == kIOReturnSuccess); }
                if (after) { standin::nap(after); }
                const uint64_t before = standin::micros;
                mac.slot->systemWillShutdown(after % 2 ? kIOMessageSystemWillRestart : kIOMessageSystemWillPowerOff);
                CHECK(standin::micros - before <= 3 * kSecond && mac.slot->acknowledged == 1);
                std::map<uint64_t, SDModel::Block> stored;
                unsigned commands;
                { std::lock_guard hold(mac.board.lock); stored = model.written; commands = unsigned(model.commands.size()); }
                unsigned bad = 0;
                for (auto &io : all) {
                    CHECK(io->completions == 1);
                    if (io->status == kIOReturnSuccess) { CHECK(mac.holds(io->memory->at, io->block, 8)); } else { bad++; CHECK(io->bytes == 0); }
                }
                CHECK(state == 0 || bad >= 90);
                CHECK(state != 1 || after == 0 || (all[0]->status == kIOReturnSuccess && bad == 99));       // what was under way is stored after 1.8 s: that has to be waited for
                Io late(true, 5, 5, 0), lateRead(false, 5, 5, 0);
                CHECK(late.send(*mac.disk) == kIOReturnNotAttached && lateRead.send(*mac.disk) == kIOReturnNotAttached);
                IOSleep(5000);
                const auto log = takeLog();
                if (getenv("SHOW")) { printf("  -- fast %d state %d after %u\n", fast, state, after); for (auto &line : log) { printf("    %s", line.c_str()); } }
                const bool stays = state == 2 || state == 3;    // it stores, or it is silent
                if (stays && after) { CHECK(lines(log, state == 2 ? (fast ? "left at 1.8 V, its power was not cut: it may still be storing" : "left at 3.3 V, its power was not cut: it may still be storing")
                    : "left at 3.3 V, its power was ") == 1); }
                CHECK((after == 0 || lines(log, "the card is left at") == stays) && (state < 2 || state == 3 || after == 0 || lines(log, "the end came before the card had stored a write") == 1));
                { std::lock_guard hold(mac.board.lock); CHECK(model.written == stored && model.commands.size() == commands && (lines(log, "left at 1.8 V") || (!model.low() && (model.readPins() & 0x18) == 0x10))); }
            }
        }
    }
    // Too early is not the end: other messages change nothing.
    Mac mac;
    CHECK(mac.start());
    mac.slot->systemWillShutdown(kIOMessageSystemPagingOff);
    CHECK(mac.write(5, 5) && mac.slot->acknowledged == 1);
}

/// Nothing is under way when it sleeps, and what waits is done afterwards. If the card was out meanwhile it is done by nobody, also if it is the same card.
TEST(sleeps_all_the_same)
{
    for (int fast = 0; fast < 2; fast++) {
        for (bool out : { false, true }) {
            for (uint32_t after : { 0, 100, 700, 3000 }) {
                Mac mac;
                if (fast) { makeFast(mac); }
                CHECK(mac.start());
                mac.fill(0, 100 * 8, 7);
                std::vector<std::unique_ptr<Io>> all;
                for (uint64_t i = 0; i < 60; i++) { all.push_back(std::make_unique<Io>(i % 3 != 0, i * 3000, i ? 8 : 2500, 0)); }
                for (auto &io : all) { CHECK(io->send(*mac.disk) == kIOReturnSuccess); }
                if (after) { standin::nap(after); }
                CHECK(mac.slot->sleepNow() == kIOPMAckImplied);
                const unsigned commands = mac.sent(18) + mac.sent(25);
                { std::lock_guard hold(mac.board.lock); CHECK(!mac.board.model.mappedTo && !mac.board.model.line()); if (out) { mac.board.model.detects = false; mac.board.model.pull(); } }
                IOSleep(100000);
                CHECK(mac.sent(18) + mac.sent(25) == commands);
                if (out) { std::lock_guard hold(mac.board.lock); mac.board.model.put(); }
                CHECK(mac.slot->wakeUp() == kIOPMAckImplied);
                for (auto &io : all) { CHECK(out ? io->wait() && (io->completions == 1) && (io->status == kIOReturnNoMedia || io->bytes == io->count * 512) : io->good()); }
                CHECK(!out || all.back()->status == kIOReturnNoMedia);
                // Asleep when the end comes
                mac.slot->sleepNow();
                mac.slot->systemWillShutdown(kIOMessageSystemWillPowerOff);
                CHECK(mac.slot->acknowledged == 1);
            }
        }
    }
}

/// A request of three pieces, for each of which the card takes 1.5 s: the machine does not wait for all of them.
TEST(sleeps_between_two_pieces)
{
    Mac mac;
    CHECK(mac.start());
    mac.fill(0, 3000, 1);
    { std::lock_guard hold(mac.board.lock); mac.board.model.storesFor = 1500000; }
    Io io(true, 100, 3000, 0);
    CHECK(io.send(*mac.disk) == kIOReturnSuccess);
    IOSleep(100);
    const uint64_t before = standin::micros;
    mac.slot->sleepNow();
    CHECK(standin::micros - before < 2 * kSecond && !io.completions && mac.sent(25) == 1);
    IOSleep(60000);
    mac.slot->wakeUp();
    CHECK(io.good() && mac.holds(0, 100, 3000));
}

/// 100 requests wait, and more come: the machine waits for the piece that is under way, and for nothing else.
TEST(sleep_does_not_wait_for_the_queue)
{
    for (uint64_t blocks : { 8, 1200 }) {
        Mac mac;
        CHECK(mac.start());
        { std::lock_guard hold(mac.board.lock); mac.board.model.storesFor = 1500000; }
        std::vector<std::unique_ptr<Io>> all;
        for (uint64_t i = 0; i < 100; i++) { all.push_back(std::make_unique<Io>(true, i * 2000, i < 3 ? blocks : 8, 0)); }
        for (size_t i = 0; i < 50; i++) { CHECK(all[i]->send(*mac.disk) == kIOReturnSuccess); }
        IOSleep(100);
        standin::Thread more([&] { for (size_t i = 50; i < all.size(); i++) { CHECK(all[i]->send(*mac.disk) == kIOReturnSuccess); IOSleep(20); } });
        const uint64_t before = standin::micros;
        mac.slot->sleepNow();
        CHECK(standin::micros - before < 2 * kSecond && mac.sent(25) == 1);
        more.join();
        IOSleep(60000);
        CHECK(mac.sent(25) == 1);
        mac.slot->wakeUp();
        for (auto &io : all) { CHECK(io->good()); }
    }
}

/// The machine is about to sleep and waits for the piece under way, the last one or the only one, when the end of the system comes: whoever waits for the sleep is let go.
TEST(the_end_while_it_goes_to_sleep)
{
    for (int more = 0; more < 2; more++) {
        for (bool gone : { false, true }) {
            Mac mac;
            CHECK(mac.start());
            { std::lock_guard hold(mac.board.lock); mac.board.model.storesFor = gone ? 30 * kSecond : 1500000; }
            Io first(true, 5, 5, 0), second(true, 50, 5, 0);
            CHECK(first.send(*mac.disk) == kIOReturnSuccess && (!more || second.send(*mac.disk) == kIOReturnSuccess));
            IOSleep(100);
            std::atomic<uint64_t> slept { 0 };
            const uint64_t before = standin::micros;
            standin::Thread sleeper([&] { mac.slot->sleepNow(); slept = standin::micros - before; standin::wake(&slept); });
            IOSleep(100);
            mac.slot->systemWillShutdown(kIOMessageSystemWillPowerOff);
            CHECK(standin::micros - before < 4 * kSecond && first.completions == 1 && second.completions == more);
            const bool back = standin::waitFor(&slept, 5 * kSecond, [&] { return slept > 0; });
            CHECK(back && slept < 4 * kSecond);
            if (!back) { printf("  the thread that waits for the sleep is never woken\n"); fflush(stdout); _exit(1); }
            sleeper.join();
        }
    }
}

/// One message to macOS is being delivered and a second one waits when the disk stops: the second is taken back, and the first is waited for.
TEST(stops_while_a_message_is_under_way)
{
    Mac mac;
    CHECK(mac.start());
    Above *above = new Above(mac.disk);
    std::atomic<bool> inside { false }, go { false }, stopped { false };
    above->then = [&] { inside = true; standin::Idle rest; while (!go) { std::this_thread::yield(); } };
    { std::lock_guard hold(mac.board.lock); mac.board.model.wornOut = true; }
    for (int i = 0; i < 2; i++) { Io io(true, 5, 5, 0); CHECK(io.send(*mac.disk) == kIOReturnSuccess && io.wait()); }
    { standin::Idle rest; while (!inside) { std::this_thread::yield(); } }
    standin::callsWait = 500;
    { std::lock_guard hold(mac.board.lock); mac.board.model.pull(); }
    { Io io(false, 5, 5, 0); CHECK(io.send(*mac.disk) == kIOReturnSuccess && io.wait() && io.status == kIOReturnNoMedia); }
    standin::Thread stopper([&] { mac.stop(); stopped = true; });
    { standin::Idle rest; std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
    CHECK(!stopped);
    go = true;
    stopper.join();
    CHECK(above->parameters == 1 && above->offline == 0);
    standin::callsWait = 0;
    above->release();
}

/// "Ready" is said by a disk from which blocks were read. Some that are bad do not matter; if all are, there is a line and no "Ready".
TEST(ready_only_if_it_can_be_read)
{
    for (int fast = 0; fast < 2; fast++) {
        {
        Mac some;
        if (fast) { makeFast(some); }
        some.board.model.badTo = 5000;
        CHECK(some.start() && some.disk->word("AppleNANDStatus") == "Ready" && !says(takeLog(), "cannot be read") && some.read(9000, 5));
        }
        Mac none;
        if (fast) { makeFast(none); }
        none.board.model.badTo = none.board.model.sectors;
        CHECK(none.start() && none.disk->word("AppleNANDStatus") == "(none)");
        CHECK(lines(takeLog(), "the card answers but cannot be read") == 1);
    }
}

/// The host does not stop. The request ends like any other, its memory given back before macOS hears of it, for a file system's memory must not be kept: xnu panics when it is freed.
/// Only our own buffer is kept when the disk stops.
TEST(memory_of_a_host_that_never_stops)
{
    for (bool write : { false, true }) {
        Mac mac;
        CHECK(mac.start());
        takeLog();
        { std::lock_guard hold(mac.board.lock); mac.board.model.neverEnds = 1; mac.board.model.resets = false; }
        Io io(write, 5, 5, 0), waiting(!write, 50, 5, 4096), later(false, 5, 5, 0);
        CHECK(io.send(*mac.disk) == kIOReturnSuccess && waiting.send(*mac.disk) == kIOReturnSuccess);
        CHECK(io.wait() && io.status == kIOReturnNoMedia && io.bytes == 0 && waiting.wait() && waiting.status == kIOReturnNoMedia);
        CHECK(later.send(*mac.disk) == kIOReturnNoMedia && lines(takeLog(), "GONE: the host does not come out of its reset") == 1);
        mac.stop();
        CHECK(mac.board.buffers == 1 && mac.board.prepared == 1 && !mac.board.mapped && !mac.board.hosts && !mac.board.pins);
        CHECK((mac.board.model.readPins() & 0x18) == 0x10);
        mac.board.buffer->complete();                       // the tests clean up after themselves
        mac.board.buffer->release();
    }
}

/// Only the last reset of all hangs, when the system ends: nothing is lost by it, and one line says so.
TEST(the_last_reset_hangs)
{
    for (int fast = 0; fast < 2; fast++) {
        Mac mac;
        if (fast) { makeFast(mac); }
        CHECK(mac.start() && mac.write(5, 5));
        takeLog();
        { std::lock_guard hold(mac.board.lock); mac.board.model.resets = false; }
        const uint64_t before = standin::micros;
        mac.slot->systemWillShutdown(kIOMessageSystemWillPowerOff);
        CHECK(standin::micros - before < 3 * kSecond);
        const auto log = takeLog();
        CHECK(log.size() == 1 && says(log, fast ? "left at 3.3 V, its power was cut and is back: the host does not come out of its reset" : "left at 3.3 V, its power was not cut: the host does not come out of its reset") && (mac.board.model.readPins() & 0x18) == 0x10);
    }
}

/// A second start of the driver in the same run of macOS may find another card: only the first one believes that the Pi was started from it, whatever it found.
TEST(started_from_it_only_once)
{
    for (int first = 0; first < 3; first++) {               // it starts; there is no card; the device tree is wrong
        Mac mac;
        if (first == 1) { mac.board.model.present = false; }
        if (first == 2) { mac.board.arm->removeProperty("ranges"); }
        CHECK(mac.start() == (first != 2));                 // without a card it waits for one
        CHECK(first != 0 || mac.disk->word("AppleNANDStatus") == "Ready");
        mac.stop();
        OSSafeReleaseNULL(mac.disk);
        mac.slot->release();
        mac.slot = new BroadcomBCM2712SDHCI;
        mac.board.model.present = true;
        mac.board.model.newSystem();
        mac.board.setTree("ranges", { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10, 0, 0, 0 }, mac.board.arm);
        takeLog();
        CHECK(mac.start());
        const auto log = takeLog();
        CHECK(says(log, "not the card that the Pi was started from, writable") && mac.disk->word("EmbeddedDeviceTypeRoot") == "(none)" && mac.disk->word("AppleNANDStatus") == "(none)");
        bool removable = false;                             // an external disk like any other
        CHECK(mac.disk->reportRemovability(&removable) == kIOReturnSuccess && removable && mac.write(5, 5) && mac.read(5, 5));
        for (auto &[key, value] : mac.board.node->properties) { CHECK(key.find("0353") == std::string::npos && mac.board.node->word(key.c_str()).find("0353") == std::string::npos); }
    }
}

/// The caller's memory and the buffer, byte by byte
TEST(compares_with_the_callers_memory)
{
    Mac mac;
    SD::Hardware hardware;
    CHECK(hardware.prepare(mac.board.node));
    SD::MemoryRequest request;
    IOMemoryDescriptor *memory = new IOMemoryDescriptor;
    request.memory = memory;
    memory->prepared = 1;
    memory->length = 20000;
    mac.fill(0, 40, 3);
    CHECK(hardware.copyIn(request, 100, 10000) && hardware.compare(request, 100, 10000) == 10000);
    for (uint32_t at : { 0, 511, 512, 5000, 9999 }) {
        hardware.buffer()[at] ^= 0x40;
        CHECK(hardware.compare(request, 100, 10000) == at);
        hardware.buffer()[at] ^= 0x40;
    }
    CHECK(hardware.compare(request, 19000, 5000) < 1024);   // past its end nothing is the same
    hardware.release();
    memory->prepared = 0;
    memory->release();
}

// MARK: Nights

/// 0: high speed at 3.3 V; 1: DDR50, what people get on a D0; 2: SDR104, with tuning
static void makeKind(Mac &mac, int kind, bool external = true)
{
    if (kind) { makeFast(mac); }
    if (kind == 1) { mac.board.node->removeProperty("modes"); }
    mac.board.started(!external);
}

/// Going to sleep and waking, as the kernel has it: no interrupt while it sleeps, and five seconds at most on the way down. What the slot, the card and the host do meanwhile says `meanwhile`.
struct Night {
    Mac &mac;
    uint64_t took = 0;                                      ///< setPowerState(), on the way down
    explicit Night(Mac &mac) : mac(mac) {}
    void sleep()
    {
        const uint64_t before = standin::micros;
        CHECK(mac.slot->sleepNow() == kIOPMAckImplied);
        took = standin::micros - before;
        CHECK(took < 5 * kSecond);
        mac.board.deaf = true;
    }
    void wake()
    {
        mac.board.deaf = false;
        const uint64_t before = standin::micros;
        CHECK(mac.slot->wakeUp() == kIOPMAckImplied && standin::micros - before < 1000);
    }
    void all(uint32_t milliseconds = 30000, const std::function<void(SDModel &)> &meanwhile = nullptr)
    {
        sleep();
        if (meanwhile) { std::lock_guard hold(mac.board.lock); meanwhile(mac.board.model); }
        if (milliseconds) { IOSleep(milliseconds); }
        wake();
    }
};

/// Requests of 8 blocks, each with its own blocks and its own memory: what becomes of them, and of the blocks.
struct Batch {
    Mac &mac;
    std::vector<std::unique_ptr<Io>> all;
    std::map<uint64_t, SDModel::Block> before;              ///< What was written to the card when remember() was called
    explicit Batch(Mac &mac) : mac(mac) {}
    /// `kinds`: 'r' or 'w' for each, in turn
    void send(unsigned count, const char *kinds, uint64_t blocks = 8)
    {
        const size_t first = all.size();
        for (size_t i = first; i < first + count; i++) {
            const bool write = kinds[i % strlen(kinds)] == 'w';
            if (write) { mac.fill(i * 8192, blocks, uint32_t(i + 77)); }
            all.push_back(std::make_unique<Io>(write, 1000 + i * 5000, blocks, i * 8192));
            const IOReturn result = all.back()->send(*mac.disk);
            CHECK(result == kIOReturnSuccess || result == kIOReturnNoMedia);
        }
    }
    void remember() { std::lock_guard hold(mac.board.lock); before = mac.board.model.written; }
    unsigned over() const { return unsigned(std::count_if(all.begin(), all.end(), [](auto &io) { return io->completions > 0; })); }
    /// Each ended well, once, and its data are right.
    void good() { for (auto &io : all) { CHECK(io->good() && mac.holds(io->memory->at, io->block, io->count)); } }
    /// Each ended once: well, and then its data were right on the card that is `contents`; or with "no media" and nothing of it done. The first `may` of those may have got something to the card.
    void lost(size_t may = 0)
    {
        size_t bad = 0;
        for (auto &io : all) {
            if (!io->accepted) { bad++; continue; }
            CHECK(io->wait());
            if (io->status == kIOReturnSuccess) { CHECK(!bad && io->bytes == io->count * 512); continue; }
            CHECK(io->status == kIOReturnNoMedia && io->bytes == 0);
            if (bad++ >= may && io->memory->direction == kIODirectionOut) {
                for (uint64_t b = 0; b < io->count; b++) { CHECK(!before.count(io->block + b)); }
            }
        }
        CHECK(all.empty() || bad > 0);
    }
};
/// Whether the card with these contents has just these blocks
static bool untouched(Mac &mac, int contents, const std::map<uint64_t, SDModel::Block> &wanted)
{
    std::lock_guard hold(mac.board.lock);
    SDModel &model = mac.board.model;
    return (model.medium == contents ? model.written : model.shelf[contents]) == wanted;
}

/// The two counts in the registry, if they come to these within two seconds
static bool counts(Mac &mac, uint64_t wakes, uint64_t same)
{
    auto is = [&] { std::lock_guard hold(mac.slot->propertyLock); return mac.slot->number("Wakes") == wakes && mac.slot->number("Same Card After Wake") == same; };
    for (int i = 0; i < 19 && !is(); i++) { IOSleep(100); }
    return is();
}

/// Every row of the table: what has become of card and host in the sleep, with and without requests that wait, sent before the sleep and during it.
TEST(what_the_sleep_has_done)
{
    enum Way { stays, seenToGo, pulled, sameAgain, changedElsewhere, other, hostWiped, bothWiped, silent, ways };
    for (int kind = 0; kind < 3; kind++) for (int way = 0; way < ways; way++) for (const char *kinds : { "", "r", "w", "rw" }) for (bool external : { true, false }) {
        if (kind == 2 && (way == silent || way == other) && !external) { continue; }
        for (int follows : { 3, 0 }) {
            if (follows == 0 && way != sameAgain && way != changedElsewhere) { continue; }
            Mac mac;
            makeKind(mac, kind, external);
            Hand hand(mac, follows);
            CHECK(mac.start() && mac.write(5, 100) && mac.read(5, 100));
            BroadcomBCM2712SDCard *old = mac.disk;
            old->retain();
            Above *above = new Above(old);
            SDModel &model = mac.board.model;
            takeLog();
            unsigned cuts, commands, asked, writes;
            std::atomic<uint64_t> goneAt { 0 }, cutAt { 0 };
            standin_logged = [&](const std::string &line) { if (line.find("GONE") != std::string::npos) { goneAt = standin::micros.load(); } };
            Batch batch(mac);
            Night night(mac);
            night.sleep();
            CHECK(night.took < 1000);                       // nothing is under way, and nothing waits for a fixed time
            batch.remember();
            {
                std::lock_guard hold(mac.board.lock);
                cuts = model.cuts;
                model.pinsChange = [&](uint32_t from, uint32_t to) { if (from & 0x10 && !(to & 0x10) && !cutAt) { cutAt = mac.board.start + model.now; } };
                if (way == seenToGo) { model.sayRemoved(); model.writePins(model.readPins()); }
                if (way == pulled || way == sameAgain || way == changedElsewhere || way == other) { model.pull(); }
                if (way == sameAgain) { model.put(); }
                if (way == changedElsewhere) { model.put(0x3456, 1); }
                if (way == other) { model.put(0x7777, 2); }
                if (way == hostWiped || way == bothWiped) { model.loseHost(); }
                if (way == bothWiped) { model.loseCard(); }
                if (way == silent) { model.silentFrom = model.now; }
            }
            if (*kinds) { batch.send(20, kinds); }          // the kernel's own threads go on until the processor stops, and programs run again before the driver
            commands = mac.sent(18) + mac.sent(25) + mac.sent(0);
            asked = mac.sent(13);
            writes = mac.sent(25);
            IOSleep(30000);
            CHECK(batch.over() == 0 && mac.sent(13) == asked && mac.sent(18) + mac.sent(25) + mac.sent(0) == commands);
            const uint64_t woke = standin::micros;
            night.wake();
            CHECK(counts(mac, 1, way == stays || way == seenToGo));          // also while the card is still being asked
            if (way == stays || way == seenToGo) {
                if (!*kinds) { IOSleep(500); CHECK(mac.sent(13) == asked + 1 && mac.sent(18) + mac.sent(25) + mac.sent(0) == commands); }
                batch.good();
                CHECK(without(takeLog()).empty() && mac.newest() == old && old->terminated == 0 && above->offline == 0);
                { std::lock_guard hold(mac.board.lock); CHECK(model.cuts == cuts && model.low() == (kind != 0)); }
                CHECK(mac.write(50, 10) && mac.read(5, 100));
            } else {
                batch.lost();
                CHECK(standin::waitFor(above, 12 * kSecond, [&] { return external ? old->terminated > 0 : above->offline > 0; }));
                const uint64_t gone = goneAt - woke;
                // At 1.8 V a card that has just got its power hears nothing, and one that is silent is asked for ten seconds.
                const bool slow = way == silent || ((way == sameAgain || way == changedElsewhere || way == other) && kind);
                CHECK(slow ? gone >= 10 * kSecond && gone < 10600000 : gone < 500000);
                CHECK(mac.sent(25) == writes && (!cutAt || cutAt >= goneAt));
                const bool there = way != pulled && way != silent;
                const int contents = way == changedElsewhere ? 1 : way == other ? 2 : 0;
                CHECK(untouched(mac, contents, contents ? std::map<uint64_t, SDModel::Block>() : batch.before) && untouched(mac, 0, batch.before));
                if (there) {                                // what is in the slot is a new disk, whichever card it is
                    if (mac.newest() == old || !mac.disk) { CHECK(shows(mac)); }
                    CHECK(mac.disk && mac.disk != old && mac.read(5, 100) && mac.write(300, 10) && mac.disk->word("AppleNANDStatus") == "(none)");
                } else {
                    IOSleep(8000);
                    CHECK(mac.newest() == nullptr || mac.disk == old);
                }
                const auto log = takeLog();
                CHECK(lines(log, "the card is GONE") == 1 && lines(log, way == hostWiped || way == bothWiped ? "the host is not as it was left" : "after the sleep it does not answer at its address") == 1);
                CHECK(lines(log, "there is no disk") == 0 && lines(log, "3456") == 0);
                Io late(true, 5, 5, 0);
                CHECK(late.send(*old) == kIOReturnNoMedia);
            }
            standin_logged = nullptr;
            { std::lock_guard hold(mac.board.lock); model.pinsChange = nullptr; }
            mac.stop();
            above->release();
            old->release();
        }
    }
}

/// The slot's switch bounces, with the card in place, and the host takes back the card's clock and its own bit for the power: in the sleep, up to a second before it, at both times, and while
/// the card is asked. The card still knows its address, so it is the same disk. If it was really out the line in the log says that, and not that the host had no power.
TEST(the_switch_bounces)
{
    for (int kind = 0; kind < 3; kind++) for (uint32_t before : { ~0u, 0u, 1u, 300u, 900u }) for (int in = 0; in < 4; in++) for (const char *kinds : { "", "rw" }) for (bool writeBack : { true, false }) {
        if (before == ~0u && !in) { continue; }
        Mac mac;
        makeKind(mac, kind);
        Hand hand(mac, 1);
        SDModel &model = mac.board.model;
        model.waitsForWriteBack = writeBack;
        CHECK(mac.start() && mac.write(5, 100) && mac.read(5, 100));
        IOSleep(10);                                        // from here on it is known when the card is looked at by itself
        BroadcomBCM2712SDCard *old = mac.disk;
        takeLog();
        const unsigned cuts = model.cuts;
        { std::lock_guard hold(mac.board.lock); model.takesBack = true; if (before != ~0u) { model.bounce(); } }
        if (before && before != ~0u) { IOSleep(before); }
        Night night(mac);
        Batch batch(mac);
        night.sleep();
        batch.remember();
        if (in) { std::lock_guard hold(mac.board.lock); if (in == 3) { model.pull(); model.put(0x3456, 1); } else { model.bounce(); } if (in == 2) { model.faults = { { Fault::noAnswer, 13, 3 } }; } }
        if (*kinds) { batch.send(6, kinds); }
        IOSleep(10000);
        night.wake();
        if (in == 2) { standin::nap(15000); std::lock_guard hold(mac.board.lock); CHECK(!model.faults.empty() && model.faults[0].times > 0); model.bounce(); }     // it has lost two answers by then
        const auto what = takeLog();
        if (in != 3) {
            batch.good();
            CHECK(counts(mac, 1, 1) && model.cuts == cuts && mac.newest() == old && old->terminated == 0 && lines(takeLog(), "GONE") + lines(what, "GONE") == 0);
            CHECK(mac.write(50, 10) && mac.read(5, 100));
        } else {
            batch.lost();
            CHECK(counts(mac, 1, 0) && untouched(mac, 1, {}));
            IOSleep(11000);
            auto log = takeLog();
            log.insert(log.end(), what.begin(), what.end());
            CHECK(lines(log, "GONE: after the sleep it does not answer at its address") == 1 && lines(log, "the host is not as it was left") == 0);
        }
    }
}

/// The card is gone, and macOS takes its time with each request that ends: those that are left end before the machine sleeps, if that is possible in time, also when the card is only
/// found gone after a wake and the next sleep comes at once.
TEST(requests_of_a_card_that_is_gone_end_before_the_sleep)
{
    for (int kind = 0; kind < 2; kind++) for (bool asleep : { false, true }) for (uint32_t each : { 0u, 50u, 400u }) {
        Mac mac;
        makeKind(mac, kind);
        Hand hand(mac, 3);
        CHECK(mac.start() && mac.write(5, 20));
        SDModel &model = mac.board.model;
        takeLog();
        Batch batch(mac);
        Night night(mac);
        auto slowly = [&] { for (auto &io : batch.all) { io->then = [each](Io &) { if (each) { IOSleep(each); } }; } };
        if (asleep) {
            night.sleep();
            { std::lock_guard hold(mac.board.lock); model.pull(); }
            batch.send(20, "rw");
            slowly();
            IOSleep(5000);
            night.wake();
        } else {
            { std::lock_guard hold(mac.board.lock); model.pull(); }
            batch.send(20, "rw");
            slowly();
        }
        CHECK(batch.all[0]->accepted && standin::waitFor(&*batch.all[0], 12 * kSecond, [&] { std::lock_guard hold(standin::logLock); return says(standin::lines, "GONE"); }));
        IOSleep(1);
        unsigned reads = 0;
        night.sleep();
        const unsigned over = batch.over(), taken = unsigned(std::count_if(batch.all.begin(), batch.all.end(), [](auto &io) { return io->accepted; }));
        reads = mac.board.reads;
        CHECK(each < 400 ? over == taken : over < taken && over > 5);
        IOSleep(5000);
        CHECK(batch.over() <= over + 1 && mac.board.reads == reads);
        night.wake();
        for (auto &io : batch.all) { if (io->accepted) { CHECK(io->wait() && io->status == kIOReturnNoMedia); } }
        IOSleep(500);
    }
}

/// An empty slot, and one whose card was ejected: what is put in during the sleep shows as if it had been put in while awake. What stays ejected does not come back by a sleep.
TEST(a_slot_that_serves_nobody_sleeps)
{
    for (int kind = 0; kind < 2; kind++) for (int follows : { 1, 2, 3 }) for (int way = 0; way < 4; way++) {
        if (way == 3 && follows == 2) { continue; }         // a pin remembers nothing: what was exchanged between two looks at it nobody can know
        Mac mac;
        makeKind(mac, kind);
        Hand hand(mac, follows);
        if (way == 0) { hand.out(); }                       // empty; ejected and stays; ejected and taken out; ejected and exchanged
        CHECK(mac.start());
        if (way) { CHECK(mac.write(5, 5) && mac.disk->doEjectMedia() == kIOReturnSuccess); }
        if (way == 2) { hand.out(); }
        IOSleep(3000);
        mac.newest();
        takeLog();
        const unsigned commands = mac.sent(0) + mac.sent(8) + mac.sent(13);
        for (int i = 0; i < 3; i++) { Night(mac).all(5000); IOSleep(way == 1 ? 3000 : 100); }
        CHECK(mac.sent(0) + mac.sent(8) + mac.sent(13) == commands && without(takeLog()).empty() && counts(mac, 0, 0));       // there was no card that was served
        if (way == 1) { continue; }
        if (way != 3 && kind) { Night(mac).all(5000, [](SDModel &model) { model.loseHost(); }); }      // with nobody to serve it does not matter what the host has lost
        Night(mac).all(5000, [&](SDModel &model) { if (way == 3) { model.pull(); } model.put(0x5001, 1); });
        CHECK(shows(mac) && mac.write(6, 5) && mac.read(6, 5) && hand.written(1) == 5 && counts(mac, 0, 0));
        Night(mac).all(5000);
        CHECK(counts(mac, 1, 1));
    }
}

/// Amid reads and writes, also while the card stores: the piece comes to its end, nothing else begins, and all goes on afterwards. A card that answers costs no time.
TEST(goes_down_amid_requests)
{
    for (int kind = 0; kind < 3; kind++) for (const char *kinds : { "r", "w", "rw" }) for (uint64_t stores : { 0ull, 300000ull, 1900000ull, 3000000ull }) {
        if (stores && kinds[0] == 'r' && !kinds[1]) { continue; }
        for (uint32_t after = 0; after < 1500; after += stores ? 331 : 67) {
            Mac mac;
            makeKind(mac, kind);
            CHECK(mac.start());
            SDModel &model = mac.board.model;
            { std::lock_guard hold(mac.board.lock); model.storesFor = stores; }
            takeLog();
            Batch batch(mac);
            batch.send(stores ? 6 : 30, kinds, stores ? 8 : 16);
            if (after) { standin::nap(after); }
            const unsigned writes = mac.sent(25);
            Night night(mac);
            night.sleep();
            CHECK(night.took < 20000 + (stores ? stores + stores / 8 : 0) && mac.sent(25) <= writes + 1);
            const unsigned over = batch.over(), moved = mac.sent(18) + mac.sent(25), asked = mac.sent(13);
            { std::lock_guard hold(mac.board.lock); CHECK(!model.mappedTo && !model.isStuck() && !model.storing()); }
            IOSleep(20000);
            CHECK(batch.over() == over && mac.sent(18) + mac.sent(25) == moved && mac.sent(13) == asked);
            night.wake();
            batch.good();
            CHECK(mac.sent(25) == unsigned(std::count_if(batch.all.begin(), batch.all.end(), [](auto &io) { return io->memory->direction == kIODirectionOut; })));     // none was sent twice
            CHECK(without(takeLog()).size() <= 1);          // the line about the first read
        }
    }
}

/// A card that hangs in a read or a write, one that stores for ever, and a host that does not come out of its reset: the machine sleeps after five seconds, and the request stays open, with
/// its memory. They go on during the sleep, right after the wake, or never; and then nothing late happens. If the card was pulled out meanwhile the request ends with an error.
TEST(hangs_across_a_sleep)
{
    enum { read, write, stores, hostRead, hostWrite, hostReadSlowly, whats };
    enum { inTheSleep, afterTheWake, never, pulledOut, wiped, whens };
    for (int kind = 0; kind < 3; kind++) for (int what = 0; what < whats; what++) for (int when = 0; when < whens; when++) for (uint32_t sooner : { 100u, 3000u }) {
        const bool writes = what == write || what == stores || what == hostWrite, host = what >= hostRead;
        Mac mac;
        makeKind(mac, kind);
        Hand hand(mac, 3);
        CHECK(mac.start() && mac.write(5, 20));
        SDModel &model = mac.board.model;
        takeLog();
        {
            std::lock_guard hold(mac.board.lock);
            if (what == stores) { model.storesFor = ~0ull; } else { model.neverEnds = writes ? 25 : 18; }
            if (host) { model.resets = false; }
        }
        Batch batch(mac);
        batch.send(5, writes ? "wr" : "rw");
        IOSleep(sooner);
        Night night(mac);
        night.sleep();
        CHECK(night.took > 500000 && batch.over() == 0);    // it was waited for, and then not
        const Io &first = *batch.all[0];
        CHECK(first.memory->prepared == 1);                 // kept, whoever still uses it
        { std::lock_guard hold(mac.board.lock); CHECK(model.isStuck() == host && (model.mappedTo != 0) == host && (!host || model.mappedFrom == first.memory->at)); }
        CHECK(without(takeLog()).size() == 1);              // that the time was over, its own or the one before the sleep
        batch.remember();
        const unsigned cuts = model.cuts, sent = mac.sent(25);
        auto goesOn = [&] { std::lock_guard hold(mac.board.lock); model.storesFor = 0; model.storesStill(20000); model.goOn(); };
        if (when != wiped) { IOSleep(5000); }               // that one is short: the card may still be storing when it is looked for anew
        if (when == inTheSleep) { goesOn(); }
        if (when == pulledOut) { hand.out(); goesOn(); }
        if (when == wiped) { std::lock_guard hold(mac.board.lock); model.loseHost(); model.resets = true; model.neverEnds = 0; if (what == stores) { model.storesFor = 0; model.storesStill(1000); } }
        IOSleep(when == wiped ? 20 : 5000);
        CHECK(batch.over() == 0 && first.memory->prepared == 1 && mac.sent(25) == sent);
        night.wake();
        if (when == afterTheWake) { IOSleep(1500); CHECK(batch.over() == 0); goesOn(); }
        const auto log = [&] { for (auto &io : batch.all) { io->wait(); } IOSleep(100); return takeLog(); }();
        if (when == inTheSleep || when == afterTheWake) {
            batch.good();
            CHECK(model.cuts == cuts && lines(log, "GONE") == 0 && mac.read(5, 20) && batch.all[0]->ended <= batch.all[1]->ended);     // before anything that waits
        } else if (when == pulledOut) {
            batch.lost(1);
            CHECK(lines(log, "GONE") == 1 && untouched(mac, 0, batch.before));
        } else if (when == wiped) {                         // the card may have been out or not; if not, it may have got a part of the write, and its power is not cut too soon
            batch.lost(1);
            CHECK(lines(log, "GONE: after the sleep the host is not as it was left") == 1 && shows(mac) && mac.read(5, 20) && mac.write(700, 5));
        } else if (host) {                                  // nobody can ask the card: as with such a host while it is awake, after the ten seconds
            batch.lost(1);
            CHECK(lines(log, "GONE: the host does not come out of its reset") == 1);
        } else {                                            // it answers, so it is the same card; and then it is one that hangs, as while it is awake
            for (auto &io : batch.all) { CHECK(io->completions == 1 && io->status != kIOReturnInvalid); }
            CHECK(batch.all[0]->status == kIOReturnIOError);
        }
        CHECK(lines(log, "the machine goes to sleep, and after") == 0);
        // Nothing late: what the card has now it has for good, and no memory is used any more.
        std::map<uint64_t, SDModel::Block> now;
        { std::lock_guard hold(mac.board.lock); now = model.written; CHECK(!model.mappedTo); }
        if (when != never) { continue; }
        goesOn();
        IOSleep(20000);
        if (batch.over() == batch.all.size()) { CHECK(untouched(mac, 0, now)); }
        if (host) {
            mac.stop();
            CHECK(mac.board.buffers == 1 && mac.board.prepared == 1);
            mac.board.buffer->complete();                   // the tests clean up after themselves
            mac.board.buffer->release();
        }
    }
}

/// While a card is looked for, at each moment of it; also one that never becomes ready. The search begins anew afterwards.
TEST(goes_down_while_it_looks)
{
    for (int kind = 0; kind < 2; kind++) for (bool slow : { false, true }) for (uint32_t after = 0; after < 2600; after += 90) {
        Mac mac;
        makeKind(mac, kind);
        Hand hand(mac, 3);
        hand.out();
        CHECK(mac.start());
        takeLog();
        if (slow) { std::lock_guard hold(mac.board.lock); mac.board.model.looksUntilReady = 1 << 30; }
        hand.in(1);
        if (after) { IOSleep(after); }
        Night night(mac);
        for (int i = 0; i < 4; i++) {                       // and again before it is through
            night.sleep();
            CHECK(night.took < kSecond / 2);
            const unsigned commands = mac.sent(0) + mac.sent(8);
            IOSleep(10000);
            CHECK(mac.sent(0) + mac.sent(8) == commands);
            night.wake();
            if (i < 3) { IOSleep(60); }
        }
        if (slow) { std::lock_guard hold(mac.board.lock); mac.board.model.looksUntilReady = 3; }
        if (!mac.newest()) { CHECK(shows(mac, 30)); }
        const auto log = takeLog();
        CHECK(mac.disk && mac.write(6, 5) && mac.read(6, 5) && hand.written(1) == 5 && lines(log, "GONE") == 0 && lines(log, "there is no disk") == 0);
    }
}

/// While a card is ejected, with writes that wait, or one that is busy by itself: whoever ejects gets an answer, and afterwards the card is at rest.
TEST(goes_down_while_it_ejects)
{
    for (int kind = 0; kind < 2; kind++) for (int way = 0; way < 3; way++) for (uint32_t after = 0; after < 4000; after += after < 1000 ? 130 : 700) {
        Mac mac;
        makeKind(mac, kind);
        CHECK(mac.start());
        SDModel &model = mac.board.model;
        Batch batch(mac);
        if (way == 1) { batch.send(20, "w"); }
        if (way == 2) { std::lock_guard hold(mac.board.lock); model.busyByItself(1000000); }
        std::atomic<bool> back { false };
        standin::Thread other([&] { CHECK(mac.disk->doEjectMedia() == kIOReturnSuccess); back = true; standin::wake(&back); });
        if (after) { standin::nap(after); }
        Night night(mac);
        night.all(20000);
        CHECK(standin::waitFor(&back, 20 * kSecond, [&] { return back.load(); }));
        other.join();
        batch.good();
        std::lock_guard hold(mac.board.lock);
        CHECK(!model.low() && !model.storing() && (model.readPins() & 0x18) == 0x10);
    }
}

/// A card that has fallen silent is being brought back, or is on its way to a slower mode: it comes to an end. What was not back before the sleep and has no address any more was out.
TEST(goes_down_while_it_is_brought_back)
{
    unsigned same = 0, gone = 0;
    for (int kind = 0; kind < 3; kind++) for (int what = 0; what < 3; what++) for (uint32_t after = 0; after < 4000; after += after < 200 ? 20 : 310) {
        const bool steps = what == 2;                       // silent for 3.5 s from the middle of a transfer on, or for 8 s from before it; or its lines fail in the mode that it is in
        if (steps && !kind) { continue; }
        Mac mac;
        makeKind(mac, kind);
        Hand hand(mac, 3);
        CHECK(mac.start() && mac.write(5, 20));
        SDModel &model = mac.board.model;
        const uint32_t function = model.function();
        takeLog();
        {
            std::lock_guard hold(mac.board.lock);
            if (steps) { model.damages = [&model, function](int, uint32_t f, uint32_t mhz) { return model.low() && f == function && mhz > 250; }; }
            else { model.silentFrom = model.now + (what ? 0 : 50); model.silentUntil = model.now + (what ? 8000000 : 3500000); }
        }
        Batch batch(mac);
        batch.send(10, "wr");
        if (after) { IOSleep(after); }
        BroadcomBCM2712SDCard *old = mac.disk;
        old->retain();
        Night night(mac);
        for (int i = 0; i < 3; i++) { night.all(i * 700); standin::nap(300); }
        for (auto &io : batch.all) { CHECK(io->wait()); }
        const auto log = takeLog();
        if (lines(log, "GONE")) {                           // we had cut its power ourselves, and it was not back in time
            CHECK(!steps && after > 900 && lines(log, "GONE") == 1);
            batch.lost(1);
            if (mac.newest() == old || !mac.disk) { CHECK(shows(mac, 20)); }
            CHECK(mac.disk && mac.disk != old);
            gone++;
        } else {
            batch.good();
            CHECK(mac.newest() == old);
            same++;
        }
        { std::lock_guard hold(mac.board.lock); model.damages = [](int, uint32_t, uint32_t) { return false; }; }
        CHECK(mac.write(600, 20) && mac.read(600, 20));
        old->release();
    }
    printf("  %u times it was the same card, %u times it was out\n", same, gone);
    CHECK(same > 40 && gone > 10);
}

/// Twenty sleeps while people write and compare; then fifty with nothing asked: one question to the card each, no cut of its power, no change of the mode, no line in the log.
TEST(a_whole_night)
{
    for (int kind = 0; kind < 3; kind++) {
        Mac mac;
        makeKind(mac, kind);
        CHECK(mac.start() && mac.read(5, 5));
        SDModel &model = mac.board.model;
        const unsigned cuts = model.cuts;
        const uint32_t function = model.function();
        takeLog();
        std::atomic<bool> writes { true };
        std::vector<standin::Thread> threads;
        for (uint64_t t = 0; t < 3; t++) {
            threads.emplace_back([&, t] {
                for (uint64_t i = 0; writes; i++) {
                    const uint64_t block = (t + 1) * 10000 + i % 50 * 40, at = t * 0x40000;
                    mac.fill(at, 40, uint32_t(t * 1000 + i));
                    Io write(true, block, 40, at), read(false, block, 40, at + 0x20000);
                    CHECK(write.run(*mac.disk) && read.run(*mac.disk) && mac.holds(at, block, 40) && mac.holds(at + 0x20000, block, 40));
                    if (i % 4 == t) { IOSleep(uint32_t(i % 7 * 30)); }
                }
            });
        }
        Night night(mac);
        for (uint32_t i = 0; i < 20; i++) { night.all(i % 3 * 40000); IOSleep(i % 5 * 130 + 1); }
        writes = false;
        for (auto &thread : threads) { thread.join(); }
        CHECK(takeLog().empty());
        night.all(0);                                       // from here on it is known when the slot's thread looks at the card by itself
        IOSleep(10);
        const unsigned asked = mac.sent(13), moved = mac.sent(18) + mac.sent(25);
        size_t trace;
        { std::lock_guard hold(mac.board.lock); trace = size_t(std::count_if(model.trace.begin(), model.trace.end(), [](auto &e) { return e.kind == 'w' && (e.a == 0x2c || e.a == 0x28 || e.a == 0x3c); })); }
        for (uint32_t i = 0; i < 50; i++) {
            night.all(600000);
            CHECK(night.took < 1000);
            IOSleep(400);
        }
        CHECK(mac.sent(13) == asked + 50 && mac.sent(18) + mac.sent(25) == moved && model.cuts == cuts && model.function() == function && takeLog().empty());
        { std::lock_guard hold(mac.board.lock); CHECK(trace == size_t(std::count_if(model.trace.begin(), model.trace.end(), [](auto &e) { return e.kind == 'w' && (e.a == 0x2c || e.a == 0x28 || e.a == 0x3c); }))); }
        // One right after the other
        Batch batch(mac);
        batch.send(30, "rw", 16);
        for (uint32_t i = 0; i < 40; i++) { night.all(0); if (i % 3) { standin::nap(i * 40); } }
        batch.good();
        CHECK(takeLog().empty() && mac.read(5, 5));
    }
}

/// The card loses answers after the wake, one, two or some more, also while the switch and the host say that it was taken out: an answer outweighs them, and it is the same disk.
TEST(one_lost_answer_proves_nothing)
{
    for (int kind = 0; kind < 3; kind++) for (int times : { 1, 2, 3, 7, 30 }) for (int says : { 0, 1, 2 }) for (Fault::Kind how : { Fault::noAnswer, Fault::badCRC, Fault::silent }) {
        if (says == 2 && times > 3) { continue; }           // then nothing is in the slot, by all that can be known
        Mac mac;
        makeKind(mac, kind);
        Hand hand(mac, 3);
        CHECK(mac.start() && mac.write(5, 20));
        SDModel &model = mac.board.model;
        const unsigned cuts = model.cuts;
        takeLog();
        Batch batch(mac);
        Night night(mac);
        night.sleep();
        batch.send(4, "wr");
        {
            std::lock_guard hold(mac.board.lock);
            model.faults = { { how, 13, times } };
            if (says) { model.sayRemoved(); }
            if (says == 2) { model.neverInserted = true; }
        }
        IOSleep(10000);
        night.wake();
        batch.good();
        CHECK(model.cuts == cuts && mac.newest() && mac.disk->terminated == 0 && lines(takeLog(), "GONE") == 0);
        std::lock_guard hold(mac.board.lock);
        model.neverInserted = false;
        model.faults.clear();
    }
}

/// Dark wakes of two seconds each, and a card that never answers: it is gone after ten seconds of time awake, not after ten in one wake, and not by the time asleep. One that answers after
/// seven is the same disk, and nothing was done for anybody before.
TEST(the_limit_counts_over_the_wakes)
{
    for (int kind = 0; kind < 3; kind++) for (bool answers : { false, true }) for (bool before : { false, true }) {
        Mac mac;
        makeKind(mac, kind);
        CHECK(mac.start() && mac.write(5, 20));
        SDModel &model = mac.board.model;
        const unsigned cuts = model.cuts;
        takeLog();
        Batch batch(mac);
        Night night(mac);
        if (before) {                                       // it has been silent for a while when the machine goes to sleep, and was not asked for so long that its power is cut
            { std::lock_guard hold(mac.board.lock); model.silentFrom = model.now; }
            batch.send(4, "rw");
            IOSleep(700);
        }
        night.sleep();
        if (!before) { std::lock_guard hold(mac.board.lock); model.silentFrom = model.now; }
        IOSleep(900000);
        if (!before) { batch.send(4, "rw"); }
        const unsigned moved = mac.sent(25) + mac.sent(18);
        uint64_t awake = before ? 700000 : 0;
        int wakes = 0;
        while (wakes < 10 && !batch.over()) {
            wakes++;
            if (wakes == 4 && answers) { std::lock_guard hold(mac.board.lock); model.silentFrom = ~0ull; }
            night.wake();
            const uint64_t from = standin::micros;
            standin::waitFor(&*batch.all[0], 2 * kSecond, [&] { return batch.over() > 0; });
            awake += standin::micros - from;
            if (batch.over()) { break; }
            CHECK(mac.sent(25) + mac.sent(18) == moved && model.cuts == cuts);
            night.sleep();
            CHECK(night.took < 200000);                     // nobody waits for it now: the question stays open
            IOSleep(900000);
        }
        if (answers) { CHECK(wakes == 4); batch.good(); CHECK(model.cuts == cuts && lines(takeLog(), "GONE") == 0); continue; }
        batch.lost();
        CHECK((wakes == 5 || wakes == 6) && awake >= 9600000 && awake < 10600000);
        IOSleep(5000);
        CHECK(lines(takeLog(), "GONE") == 1);
    }
}

/// The end of the system, or of this driver, while the machine goes to sleep, sleeps, and right after the wake, with and without a card that answers. Each request ends once.
TEST(the_end_around_a_sleep)
{
    for (int kind = 0; kind < 3; kind++) for (bool stop : { false, true }) for (int when = 0; when < 4; when++) for (int what = 0; what < 6; what++) {
        Mac mac;
        makeKind(mac, kind);
        Hand hand(mac, 3);
        CHECK(mac.start() && mac.write(5, 20));
        SDModel &model = mac.board.model;
        takeLog();
        Batch batch(mac);
        {
            std::lock_guard hold(mac.board.lock);
            if (what == 1) { model.neverEnds = 1; }         // well; hangs; hangs with its host; silent; pulled out; the host is wiped
            if (what == 2) { model.neverEnds = 1; model.resets = false; }
        }
        batch.send(6, "wr");
        standin::nap(200);
        Night night(mac);
        std::atomic<uint64_t> slept { 0 };
        const uint64_t began = standin::micros;
        standin::Thread sleeper([&] { mac.slot->sleepNow(); slept = standin::micros - began + 1; standin::wake(&slept); });
        if (when) { CHECK(standin::waitFor(&slept, 6 * kSecond, [&] { return slept > 0; })); IOSleep(3000); } else { standin::nap(100); }
        {
            std::lock_guard hold(mac.board.lock);
            if (what == 3) { model.silentFrom = model.now; }
            if (what == 4) { model.pull(); }
            if (what == 5 && when) { model.loseHost(); }
        }
        const unsigned sent = mac.sent(25);
        if (when >= 2) { mac.slot->wakeUp(); }
        if (when == 3) { standin::nap(150); }
        const uint64_t before = standin::micros;
        if (stop) { mac.stop(); } else { mac.slot->systemWillShutdown(kIOMessageSystemWillPowerOff); }
        CHECK(standin::micros - before < 3200000 + (stop ? 5 * kSecond : 0));
        CHECK(standin::waitFor(&slept, 6 * kSecond, [&] { return slept > 0; }));
        sleeper.join();
        for (auto &io : batch.all) {
            CHECK(io->wait());
            if (io->status == kIOReturnSuccess && what < 4) { CHECK(mac.holds(io->memory->at, io->block, io->count)); }
            CHECK(what || when > 0 || io->status == kIOReturnSuccess || io->status == kIOReturnNotAttached);
        }
        CHECK((what != 3 && what != 4 && !(what == 5 && when)) || when < 2 || mac.sent(25) == sent);
        std::map<uint64_t, SDModel::Block> now;
        { std::lock_guard hold(mac.board.lock); now = model.written; CHECK(!model.mappedTo && (model.readPins() & 0x10)); if (what != 3) { CHECK(!model.low()); } }
        { std::lock_guard hold(mac.board.lock); model.goOn(); }
        mac.slot->wakeUp();
        IOSleep(20000);
        CHECK(untouched(mac, 0, now));
        mac.stop();
        if (mac.board.buffers) {
            CHECK(what == 2);
            mac.board.buffer->complete();
            mac.board.buffer->release();
        }
    }
}

TEST(people_play_while_it_sleeps_and_wakes) { play(true); }

/// The slot's thread is held up by macOS, in a completion, for the whole sleep: the machine sleeps all the same, and the thread still asks before it does anything.
TEST(held_up_for_the_whole_sleep)
{
    for (int kind = 0; kind < 2; kind++) for (int way = 0; way < 3; way++) {      // the card stays; it was changed elsewhere; the host was without power
        const bool out = way == 1;
        Mac mac;
        makeKind(mac, kind);
        CHECK(mac.start() && mac.write(5, 20));
        SDModel &model = mac.board.model;
        takeLog();
        std::atomic<bool> inside { false }, go { false };
        Io first(false, 5, 5, 0);
        first.then = [&](Io &) { inside = true; standin::wake(&inside); standin::waitFor(&go, 100 * kSecond, [&] { return go.load(); }); };
        CHECK(first.send(*mac.disk) == kIOReturnSuccess);
        CHECK(standin::waitFor(&inside, kSecond, [&] { return inside.load(); }));
        Batch batch(mac);
        batch.send(4, "wr");
        batch.remember();
        Night night(mac);
        night.sleep();
        CHECK(night.took > 4 * kSecond && batch.over() == 0);
        IOSleep(5000);
        if (out) { std::lock_guard hold(mac.board.lock); model.pull(); model.put(0x3456, 1); }
        if (way == 2) { std::lock_guard hold(mac.board.lock); model.loseHost(); }
        IOSleep(5000);
        const unsigned asked = mac.sent(13), cuts = model.cuts;
        night.wake();
        IOSleep(1000);
        CHECK(mac.sent(13) == asked);
        go = true;
        standin::wake(&go);
        CHECK(first.good());
        if (way) { batch.lost(); CHECK(untouched(mac, out, out ? std::map<uint64_t, SDModel::Block>() : batch.before)); } else { batch.good(); CHECK(model.cuts == cuts); }
        CHECK(lines(takeLog(), "the machine goes to sleep, and") == 1);
    }
}

// MARK: SD::Hardware

TEST(memory_that_lies_anywhere)
{
    Mac mac;
    SD::Hardware hardware;
    hardware.release();
    CHECK(hardware.prepare(mac.board.node) && hardware.usesDMA());
    SD::MemoryRequest request;
    IOMemoryDescriptor *memory = new IOMemoryDescriptor;
    request.memory = memory;
    memory->prepared = 1;
    memory->length = 0x20000;
    // Pages of 16 KiB: below 4 GiB, above it, across the border, some of them one behind the other
    memory->pieces = { { 0x1000'4000, 0x4000 }, { 0x1'6000'8000, 0x4000 }, { 0x1'6000'c000, 0x4000 }, { 0xffff'c000, 0x4000 }, { 0x1'0000'0000, 0x4000 }, { 0x3'8000'0000, 0xc000 } };
    SD::Segment got[8];
    CHECK(hardware.map(request, 0, 0x20000, got, 8) == 4);
    CHECK(got[0].address == 0x1000'4000 && got[0].length == 0x4000 && got[1].address == 0x1'6000'8000 && got[1].length == 0x8000);
    CHECK(got[2].address == 0xffff'c000 && got[2].length == 0x8000 && got[3].address == 0x3'8000'0000 && got[3].length == 0xc000);
    CHECK(memory->flushes.size() == 1 && memory->flushes[0] == std::pair(uint64_t(0), uint64_t(0x20000)));
    hardware.unmap(request);
    CHECK(memory->flushes.size() == 2 && memory->flushes[1] == memory->flushes[0]);
    hardware.unmap(request);
    CHECK(memory->flushes.size() == 2);                     // once
    // A part of it, from the middle of one page to the middle of another
    CHECK(hardware.map(request, 0x6200, 0x3a00, got, 8) == 1 && got[0].address == 0x1'6000'a200 && got[0].length == 0x3a00);
    CHECK(memory->flushes.back() == std::pair(uint64_t(0x6200), uint64_t(0x3a00)));
    hardware.unmap(request);
    const size_t before = memory->flushes.size();
    CHECK(hardware.map(request, 0, 0x20000, got, 3) == 0 && hardware.map(request, 0, 0x20000, got, 4) == 4);
    hardware.unmap(request);
    CHECK(memory->flushes.size() == before + 2);
    CHECK(hardware.map(request, 0x1c000, 0x8000, got, 8) == 0 && hardware.map(request, 0, 0, got, 8) == 0);     // past its end; nothing
    memory->flushing = kIOReturnUnsupported;
    CHECK(hardware.map(request, 0, 512, got, 8) == 0 && hardware.unmap(request));
    memory->flushing = kIOReturnSuccess;
    memory->length = 100;
    CHECK(!hardware.copyIn(request, 0, 512) && !hardware.copyOut(request, 0, 512));
    // Pins: only those that are named, and not at all if there is nothing to do
    { std::lock_guard hold(mac.board.lock); mac.board.model.trace.clear(); }
    hardware.changePins(0, 8);
    hardware.changePins(0, 8);
    hardware.changePins(8, 0);
    { std::lock_guard hold(mac.board.lock); CHECK(std::count_if(mac.board.model.trace.begin(), mac.board.model.trace.end(), [](auto &e) { return e.kind == 'p'; }) == 2 && mac.board.model.readPins() == 0x214); }
    const uint64_t now = hardware.now();
    hardware.delay(50);
    hardware.sleep(3);
    CHECK(hardware.now() - now >= 3050 && hardware.now() - now < 3200);
    hardware.release();
    hardware.release();
    CHECK(!hardware.usesDMA() && hardware.map(request, 0, 512, got, 8) == 0);
    memory->prepared = 0;
    memory->release();
    // What the node says
    OSString *text = OSString::withCString("text");
    mac.board.node->setProperty("words", text);
    text->release();
    mac.board.setTree("bytes", { 1, 2, 3 });
    const SD::Property none = SD::property(mac.board.node, "nothing"), words = SD::property(mac.board.node, "words"), bytes = SD::property(mac.board.node, "bytes");
    CHECK(!none.there && words.there && !words.bytes && bytes.there && bytes.length == 3 && bytes.bytes[2] == 3);
}

// MARK: All at once

TEST(many_threads_and_many_failures)
{
    for (int round = 0; round < 6; round++) {
        Mac mac;
        CHECK(mac.start());
        std::atomic<unsigned> good { 0 }, bad { 0 };
        std::atomic<bool> over { false };
        std::vector<standin::Thread> threads;
        constexpr uint64_t kThreads = 8, kSpace = SDModel::kPage * SDModel::kPages / kThreads, kArea = 100000;
        for (uint64_t t = 0; t < kThreads; t++) {
            threads.emplace_back([&, t] {
                std::mt19937 random(uint32_t(round * 100 + t));
                std::map<uint64_t, uint32_t> last;              // the seed of what this thread wrote last, for each of its places
                for (int i = 0; i < 60; i++) {
                    const uint64_t place = random() % 8, count = random() % 40 + 1, block = t * kArea + place * 100, at = t * kSpace + random() % 3 * 64 + random() % 2;
                    const bool write = random() % 2;
                    if (write) { mac.fill(at, count, random()); }
                    Io io(write, block, count, at);
                    if (io.send(*mac.disk) != kIOReturnSuccess) { CHECK(false); continue; }
                    CHECK(io.wait());
                    if (io.status == kIOReturnSuccess) {
                        good++;
                        CHECK(io.bytes == count * 512 && mac.holds(at, block, count));      // nobody else writes to these blocks
                    } else {
                        bad++;
                        CHECK(io.bytes < count * 512);
                    }
                }
            });
        }
        standin::Thread trouble([&] {
            std::mt19937 random { uint32_t(round) };
            while (!over) {
                std::vector<Fault> list;
                for (int i = 0; i < 4; i++) {
                    const int commands[] = { 18, 25, 13, 12, SDModel::kAutomatic12 };
                    const int command = commands[random() % 5];
                    list.push_back({ command == SDModel::kAutomatic12 ? Fault::cardSays : Fault::Kind(random() % 10), command, int(random() % 5 + 1), int(random() % 4), 1u << 19 });
                }
                mac.faults(list);
                mac.board.noise = random() % 2;
                if (random() % 8 == 0) { mac.board.lose = 1; }
                IOSleep(3);
            }
        });
        for (auto &thread : threads) { thread.join(); }
        over = true;
        trouble.join();
        mac.faults({});
        mac.board.noise = false;
        mac.board.lose = 0;
        CHECK(good > 100 && mac.read(0, 5));
        for (auto &[block, data] : mac.board.model.written) { CHECK(block % kArea < 800 && block / kArea < kThreads); }
    }
}

int main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    unsigned run = 0, failed = 0;
    for (auto &test : tests()) {
        if (argc > 1 && !strstr(test.name, argv[1])) { continue; }
        current = test.name;
        const unsigned before = failures;
        const auto start = Clock::now();
        test.run();
        run++;
        if (failures != before) { failed++; printf("FAILED %s\n", test.name); }
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
        if (failed && getenv("FIRST")) { fflush(stdout); _exit(1); }
        if (getenv("TIMES")) { printf("%6lld ms %s\n", (long long)ms, test.name); }
    }
    printf("%u of %u tests pass\n", run - failed, run);
    return failed != 0;
}
