//
//  MailboxTests.mm
//  BroadcomBCM2712Mailbox
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Mailbox.hpp against a firmware that answers with the bytes that vcgencmd prints on a Raspberry Pi 5 under Linux. The
//  clock is the test's own.
//

#import <XCTest/XCTest.h>
#include <functional>
#include <atomic>
#include <condition_variable>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "../../BroadcomBCM2712Mailbox/Mailbox.hpp"

namespace {

using Mailbox::Outcome;

const char *const kTable[] = {
    " 3V7_WL_SW_A current(0)=0.07612254A", "   3V3_SYS_A current(1)=0.06733918A", "   1V8_SYS_A current(2)=0.12589500A", "  DDR_VDD2_A current(3)=0.00097593A",
    "  DDR_VDDQ_A current(4)=0.00000000A", "   1V1_SYS_A current(5)=0.24691030A", "    0V8_SW_A current(6)=0.22446390A", "  VDD_CORE_A current(7)=0.67867990A",
    "   3V3_DAC_A current(17)=0.00000000A", "   3V3_ADC_A current(18)=0.00000000A", "   0V8_AON_A current(16)=0.00305250A", "      HDMI_A current(22)=0.00818070A",
    " 3V7_WL_SW_V volt(8)=3.71555200V", "   3V3_SYS_V volt(9)=3.32209700V", "   1V8_SYS_V volt(10)=1.80512600V", "  DDR_VDD2_V volt(11)=1.10769100V",
    "  DDR_VDDQ_V volt(12)=0.60183090V", "   1V1_SYS_V volt(13)=1.10586000V", "    0V8_SW_V volt(14)=0.80146440V", "  VDD_CORE_V volt(15)=0.87274640V",
    "   3V3_DAC_V volt(20)=3.32325700V", "   3V3_ADC_V volt(21)=3.31409900V", "   0V8_AON_V volt(19)=0.80234350V", "      HDMI_V volt(23)=5.14560000V",
    "     EXT5V_V volt(24)=5.13890000V", "      BATT_V volt(25)=3.05811700V",
};
const char *const kVersion = "2026/05/11 12:20:02 \nCopyright (c) 2012 Broadcom\nversion 66f33f7e (release) (embedded)";
const char *const kNotKnown = "error=1 error_msg=\"Command not registered\"";

/// The settings of an invented Pi, with a line of each kind, and what the driver makes of them. No newline at the end: the driver takes those away
const std::string kSettings = "[all]\nBOOT_UART=1\n# of an invented Pi\nBOOT_ORDER=0xf461\nMAC_ADDRESS=02:00:5e:12:34:56\nPARTITION=192.0.2.77\n[0x10000000deadbeef]\nPOWER_OFF_ON_HALT=0";
const std::string kSettingsFiltered = "[all]\nBOOT_UART=1\n#hidden\nBOOT_ORDER=0xf461\nMAC_ADDRESS=hidden\nPARTITION=hidden\n[hidden]\nPOWER_OFF_ON_HALT=0";
const std::string kBootloader = "2026/12/02 07:14:07\nversion 8f7662130123456789abcdef0123456789abcdef (release)\ntimestamp 1796195647\nupdate-time 0\ncapabilities 0x0000007f";

struct Firmware {
    struct Lock {
        std::mutex mutex;
        bool valid() const { return true; }
        void lock() { mutex.lock(); }
        void unlock() { mutex.unlock(); }
    };
    std::atomic<int> waits { 0 };                               ///< How often somebody began to wait
    std::atomic<bool> holds { false };                          ///< The question at the platform expert stays there until this is false again
    Lock expert;                                                ///< The platform expert's: one message at a time
    bool taken = false;
    std::atomic<int> here { 0 }, most { 0 };                    ///< How many of our questions are at the platform expert's at once
    std::atomic<uint64_t> busy { 0 }, slept { 0 };              ///< Milliseconds
    std::atomic<uint64_t> now { 10'000 };
    uint64_t takes = 0;                                         ///< Milliseconds for each question
    std::map<std::string, uint64_t> hiccups;                    ///< Milliseconds more for this question, once
    std::atomic<int> questions { 0 };
    std::vector<std::string> asked;
    std::map<std::string, std::string> answers;                 ///< In place of what is below
    std::map<std::string, int32_t> codes;                       ///< Its own result code, 0 otherwise
    std::map<std::string, Outcome> fails;
    std::set<std::string> unknownChannels;
    bool ends = false;                                          ///< An answer that is too long has a zero at its end, too, in the place of its 228th character
    std::atomic<bool> varies { false };                         ///< The settings are others each time
    std::vector<std::string> wrong;                             ///< What a firmware must never see
    struct FlagsAsked { uint32_t tag, word; int number; std::thread::id by; };
    uint32_t flags = 0;                                         ///< With the one for one start in bit 0
    std::vector<FlagsAsked> flagsAsked;                         ///< The questions about them; `number` counts all questions
    std::function<Outcome(uint32_t tag, uint32_t &word)> plays; ///< In place of the usual answer to them. What it leaves in `word` comes back
    static thread_local bool isRoot;                            ///< Whether the program whose thread this is has the rights of root, now
    std::mutex wiping;                                          ///< For what follows
    std::map<void *, size_t> notWiped;                          ///< Where a text of the firmware's still is, and how many bytes

    bool callerIsRoot() const { return isRoot; }
    void wipe(void *at, size_t size)
    {
        const std::lock_guard<std::mutex> held(wiping);
        memset(at, 0, size);
        if (const auto found = notWiped.find(at); found != notWiped.end() && size >= found->second) { notWiped.erase(found); }
    }
    bool allWiped() { const std::lock_guard<std::mutex> held(wiping); return notWiped.empty(); }

    uint64_t microseconds() const { return now * 1000; }

    // The time is a pretended one. It stands while any thread does something, and when all of them wait it goes to the next moment that one of them waits for. So what a
    // call takes, and who comes first, does not depend on how busy the Mac is.
    struct Sleeper {
        uint64_t until;                                         ///< Milliseconds
        const void *event;
        bool woken = false, over = false;
        std::condition_variable goes = {};
    };
    static constexpr uint64_t kNever = ~0ull / 1000;
    std::mutex time;                                            ///< For what follows; taken after a Lock, never before one
    std::list<Sleeper *> sleepers;
    std::function<bool()> dawdles;                              ///< If set: whose time is over takes the lock again only when this is true
    int running = 1;                                            ///< Threads that do not wait for the time: at first the test's own

    void release(auto which, bool woken)
    {
        for (auto s = sleepers.begin(); s != sleepers.end();) {
            Sleeper *one = *s;
            if (which(*one)) {
                (woken ? one->woken : one->over) = true;
                running++;
                one->goes.notify_one();
                s = sleepers.erase(s);
            } else {
                s++;
            }
        }
    }
    void nextMoment()
    {
        if (running == 0 && !sleepers.empty()) {
            uint64_t next = kNever;
            for (const Sleeper *one : sleepers) { next = std::min(next, one->until); }
            if (next > now) { now = next; }
            release([&](const Sleeper &one) { return one.until <= now; }, false);
        }
    }
    void comes() { const std::lock_guard<std::mutex> held(time); running++; }
    void goes() { const std::lock_guard<std::mutex> held(time); running--; nextMoment(); }
    /// By the test itself, while its threads wait
    void moves(uint64_t milliseconds)
    {
        const std::lock_guard<std::mutex> held(time);
        now += milliseconds;
        release([&](const Sleeper &one) { return one.until <= now; }, false);
    }

    bool waits_(Lock *lock, const void *event, uint64_t until)
    {
        std::unique_lock<std::mutex> held(time);
        Sleeper me { until, event };
        if (until > now) {
            sleepers.push_back(&me);
            running--;
            waits += lock != nullptr && lock != &expert;
            nextMoment();
            if (lock != nullptr) { lock->unlock(); }
            me.goes.wait(held, [&] { return me.woken || me.over; });
            held.unlock();
            if (me.over && dawdles && lock != nullptr && lock != &expert) {
                while (!dawdles()) { std::this_thread::sleep_for(std::chrono::microseconds(100)); }
            }
            if (lock != nullptr) { lock->lock(); }
        }
        return me.woken;
    }
    void passes(uint64_t milliseconds) { waits_(nullptr, nullptr, now + milliseconds); }
    void sleep(uint64_t microseconds) { slept += (microseconds + 999) / 1000; passes((microseconds + 999) / 1000); }
    bool wait(Lock &lock, const void *event, uint64_t until) { return waits_(&lock, event, std::min(kNever, until / 1000 + (until % 1000 != 0))); }
    void wake(Lock &, const void *event)
    {
        const std::lock_guard<std::mutex> held(time);
        release([&](const Sleeper &one) { return one.event == event; }, true);
    }

    std::string answerTo(const std::string &question, int32_t &code)
    {
        if (varies && question == "bootloader_config") {
            const int which = questions % 3;
            return which == 0 ? "BOOT_UART=1" : which == 1 ? kSettings : std::string(300, 'x');
        }
        if (const auto found = answers.find(question); found != answers.end()) {
            return found->second;
        }
        if (question == "measure_temp") { return "temp=40.6'C"; }
        if (question == "get_throttled") { return "throttled=0x0"; }
        if (question == "measure_clock arm") { return "frequency(0)=2400027136"; }
        if (question.starts_with("measure_clock ")) { return "frequency(0)=910007424"; }
        if (question.starts_with("measure_volts ")) { return "volt=0.8658V"; }
        if (question == "version") { return kVersion; }
        if (question == "get_config usb_max_current_enable") { return "usb_max_current_enable=1"; }
        if (question == "bootloader_config") { return kSettings + "\n"; }
        if (question == "bootloader_version") { return kBootloader + "\n"; }
        if (question.starts_with("get_config ")) { return question.substr(11) + "=" + std::to_string(question.size()); }
        if (question.starts_with("pmic_read_adc ")) {
            const std::string name = question.substr(14);
            std::string all;
            for (const char *line : kTable) {
                const std::string l = line;
                if (l.find(name + " ") != std::string::npos && !unknownChannels.contains(name)) {
                    return l;
                }
                all += l + "\n";
            }
            return all;                                         // as the firmware does for a channel that does not exist
        }
        code = -1;
        return kNotKnown;
    }

    Outcome ask(uint32_t tag, uint32_t *words, uint32_t count)
    {
        const int with = ++here;
        if (with > most) { most = with; }
        struct Guest {                                          // alone from here to the end
            Firmware &f;
            Guest(Firmware &firmware) : f(firmware)
            {
                f.expert.lock();
                while (f.taken) { f.wait(f.expert, &f.taken, ~0ull); }
                f.taken = true;
                f.expert.unlock();
            }
            ~Guest()
            {
                f.expert.lock();
                f.taken = false;
                f.wake(f.expert, &f.taken);
                f.expert.unlock();
                f.here--;
            }
        } guest(*this);
        questions++;
        while (holds) { std::this_thread::sleep_for(std::chrono::microseconds(100)); }
        passes(takes);
        busy += takes;
        if (tag == 0x00010002) {
            if (count != 1) { wrong.push_back("count for the revision"); }
            if (fails.contains("revision")) { return fails["revision"]; }
            words[0] = 0xd04171;
            return Outcome::good;
        }
        if (tag == 0x00030064 || tag == 0x00038064) {
            if (count != 1) { wrong.push_back("count for the flags"); }
            flagsAsked.push_back({ tag, words[0], questions, std::this_thread::get_id() });
            if (tag == 0x00038064 && words[0] > 1) { wrong.push_back("flags that are not ours"); }
            if (plays) { return plays(tag, words[0]); }
            flags = tag == 0x00038064 ? words[0] : flags;
            words[0] = flags;
            return Outcome::good;
        }
        if (tag != 0x00030080 || count != 58 || words[0] != 0) {
            wrong.push_back("tag, count or first word");
            return Outcome::unsupported;
        }
        const char *text = reinterpret_cast<const char *>(words + 1);
        if (strnlen(text, 228) == 228) { wrong.push_back("a question without an end"); return Outcome::unsupported; }
        const std::string question = text;
        asked.push_back(question);
        {
            const std::lock_guard<std::mutex> held(wiping);
            if (!notWiped.emplace(words, 4 * count).second) { wrong.push_back("memory with the answer before still in it"); }
        }
        if (const auto found = hiccups.find(question); found != hiccups.end()) {
            passes(found->second);
            busy += found->second;
            hiccups.erase(found);
        }
        if (const auto found = fails.find(question); found != fails.end()) {
            memset(words + 1, 'x', 100);                        // something may be there all the same: it is no answer
            return found->second;
        }
        int32_t code = 0;
        const std::string answer = answerTo(question, code);
        if (const auto found = codes.find(question); found != codes.end()) { code = found->second; }
        words[0] = static_cast<uint32_t>(code);
        memset(words + 1, 0xee, 228);                           // what is after the answer's end is anything
        memcpy(words + 1, answer.data(), std::min<size_t>(answer.size(), 228));
        if (answer.size() < 228 || ends) { reinterpret_cast<char *>(words + 1)[std::min<size_t>(answer.size(), 227)] = 0; }
        return Outcome::good;
    }
};

thread_local bool Firmware::isRoot = false;

struct Answer {
    Outcome outcome;
    std::string text;
    int32_t code = 77;
    uint64_t age = 77;
    uint32_t flags = 77;
};

struct Machine {
    std::unique_ptr<Mailbox::Answers<Firmware>> answers = std::make_unique<Mailbox::Answers<Firmware>>();
    Firmware &firmware = answers->firmware;

    enum class Way { read, whole, open };

    Answer read(uint64_t request, size_t room = 2048) { return get(request, room, Way::read); }
    Answer whole(uint64_t request, size_t room = 2048) { return get(request, room, Way::whole); }
    Answer open(uint64_t request, size_t room = 2048) { return get(request, room, Way::open); }
    /// By a program of root's, which gives its rights up after it
    Answer asRoot(uint64_t request, size_t room = 2048, Way way = Way::open)
    {
        Firmware::isRoot = true;
        const Answer a = get(request, room, way);
        Firmware::isRoot = false;
        return a;
    }
    ~Machine() { XCTAssertTrue(firmware.allWiped()); }
    Answer get(uint64_t request, size_t room, Way way)
    {
        std::vector<char> buffer(room + 16, 0x55);
        uint32_t length = 7777;
        Answer a;
        a.outcome = way == Way::open ? answers->readOpen(request, buffer.data(), room, length, a.code, a.age, a.flags) : way == Way::whole ? answers->readWhole(request, buffer.data(), room, length, a.code, a.age, a.flags)
            : answers->read(request, buffer.data(), room, length, a.code, a.age);
        const size_t used = a.outcome == Outcome::good ? length : 0;
        XCTAssertLessThanOrEqual(used, room);
        if (a.outcome != Outcome::good) {
            XCTAssertTrue(length == 7777 && a.code == 77 && a.age == 77 && a.flags == 77);       // an error leaves no trace
        }
        for (size_t i = used; i < buffer.size(); i++) {
            XCTAssertEqual(buffer[i], 0x55);
        }
        a.text.assign(buffer.data(), used);
        return a;
    }
    struct Flags {
        Outcome outcome;
        uint32_t flags = 0x77777777;                            ///< That is, nothing was given
    };
    /// The call for one start, by a program of root's
    Flags tryboot(uint64_t wanted, bool isRoot = true)
    {
        Flags f;
        Firmware::isRoot = isRoot;
        f.outcome = answers->tryboot(wanted, f.flags);
        Firmware::isRoot = false;
        XCTAssertTrue(f.outcome == Outcome::good || f.flags == 0x77777777);      // an error leaves no trace
        return f;
    }
    /// The questions about the flags since the last time: "r" for reading and "0" or "1" for what was written
    std::string flagsAsked()
    {
        std::string all;
        for (const auto &one : firmware.flagsAsked) { all += one.tag == 0x00030064 ? "r" : std::to_string(one.word); }
        firmware.flagsAsked.clear();
        return all;
    }
    void wait(uint64_t milliseconds) { firmware.moves(milliseconds); }
};

/// Threads that live in the pretended time
struct Crew {
    Firmware &firmware;
    std::vector<std::thread> threads = {};
    void add(auto work)
    {
        firmware.comes();
        threads.emplace_back([this, work] { work(); firmware.goes(); });
    }
    void join()
    {
        firmware.goes();                                        // the test itself only waits for them
        for (std::thread &thread : threads) { thread.join(); }
        threads.clear();
        firmware.comes();
    }
};

/// For what other threads do; ends the test if it does not come
void until(auto condition)
{
    for (int i = 0; !condition(); i++) {
        if (i == 300'000) { fprintf(stderr, "what was waited for did not come\n"); abort(); }
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
}

std::string table(const std::set<std::string> &without = {})
{
    std::string all;
    for (const char *line : kTable) {
        const std::string l = line, name = l.substr(l.find_first_not_of(' '), l.find(' ', l.find_first_not_of(' ')) - l.find_first_not_of(' '));
        if (!without.contains(name)) {
            all += (all.empty() ? "" : "\n") + l;
        }
    }
    return all;
}

} // namespace

@interface MailboxTests : XCTestCase
@end

@implementation MailboxTests

/// The number, the text that goes out and the text that comes back, each written out here: they are the contract.
- (void)testEachRequestAsksItsOwnQuestion
{
    const struct { uint64_t request; std::string question, answer; } all[] = {
        { 0, "measure_temp", "temp=40.6'C" }, { 1, "get_throttled", "throttled=0x0" }, { 2, "measure_clock arm", "frequency(0)=2400027136" },
        { 3, "measure_clock core", "frequency(0)=910007424" }, { 4, "measure_clock h264", "frequency(0)=910007424" }, { 5, "measure_clock isp", "frequency(0)=910007424" },
        { 6, "measure_clock v3d", "frequency(0)=910007424" }, { 7, "measure_clock uart", "frequency(0)=910007424" }, { 8, "measure_clock pwm", "frequency(0)=910007424" },
        { 9, "measure_clock emmc", "frequency(0)=910007424" }, { 10, "measure_clock pixel", "frequency(0)=910007424" }, { 11, "measure_clock vec", "frequency(0)=910007424" },
        { 12, "measure_clock hdmi", "frequency(0)=910007424" }, { 13, "measure_clock dpi", "frequency(0)=910007424" }, { 14, "measure_volts core", "volt=0.8658V" },
        { 15, "measure_volts sdram_c", "volt=0.8658V" }, { 16, "measure_volts sdram_i", "volt=0.8658V" }, { 17, "measure_volts sdram_p", "volt=0.8658V" },
        { 19, "version", kVersion }, { 20, "get_config usb_max_current_enable", "usb_max_current_enable=1" },
        { 21, "bootloader_config", kSettingsFiltered }, { 22, "bootloader_version", kBootloader }, { 23, "get_config arm_freq", "arm_freq=19" }, { 24, "get_config v3d_freq", "v3d_freq=19" },
        { 25, "get_config over_voltage_delta", "over_voltage_delta=29" }, { 26, "get_config temp_limit", "temp_limit=21" }, { 27, "get_config force_turbo", "force_turbo=22" },
    };
    for (const auto &one : all) {
        Machine m;
        const Answer a = m.read(one.request);
        XCTAssertEqual(a.outcome, Outcome::good);
        XCTAssertTrue(a.text == one.answer, @"%llu: %s", one.request, a.text.c_str());
        XCTAssertEqual(a.code, 0);
        XCTAssertTrue(m.firmware.asked == std::vector<std::string> { one.question });
        const Answer whole = m.whole(one.request);
        XCTAssertTrue(whole.outcome == Outcome::good && whole.text == one.answer && whole.code == 0);
        XCTAssertEqual(whole.flags, one.request == 21 ? 2u : 0u);
        XCTAssertEqual(m.firmware.questions.load(), 1);         // both ways give the same kept answer
        XCTAssertTrue(m.firmware.wrong.empty());
    }
    XCTAssertEqual(static_cast<int>(kMailboxRequests), 28);
    XCTAssertEqual(static_cast<int>(kMailboxReadWhole), 3);
    XCTAssertTrue(kMailboxPerhapsCut == 1 && kMailboxSomethingHidden == 2);
    Machine m;
    for (uint64_t none : { 28ull, 29ull, 1ull << 32, (1ull << 32) + 21, ~0ull }) {
        XCTAssertEqual(m.read(none).outcome, Outcome::badArgument);
        XCTAssertEqual(m.whole(none).outcome, Outcome::badArgument);
    }
    XCTAssertEqual(m.firmware.questions.load(), 0);
}

- (void)testThePowerChipsTableIsTheFirmwares
{
    Machine m;
    m.firmware.takes = 3;
    const Answer a = m.read(18);
    XCTAssertEqual(a.outcome, Outcome::good);
    XCTAssertTrue(a.text == table(), @"%s", a.text.c_str());
    XCTAssertEqual(a.code, 0);
    XCTAssertEqual(a.age, 26 * 3 + 25 * 9ull);                  // of its oldest line, with the rests
    XCTAssertEqual(m.firmware.questions.load(), 26);
    for (const std::string &question : m.firmware.asked) {
        XCTAssertTrue(question.starts_with("pmic_read_adc ") && question.size() > 14, @"%s", question.c_str());
    }
    // channels that this firmware does not know: it answers with everything
    Machine other;
    other.firmware.unknownChannels = { "3V7_WL_SW_A", "3V3_DAC_A", "BATT_V" };
    XCTAssertTrue(other.read(18).text == table(other.firmware.unknownChannels));
    // or with a short table, or another's line, or an error
    Machine odd;
    odd.firmware.answers = { { "pmic_read_adc HDMI_A", "      HDMI_A current(22)=0.1A\n      HDMI_V volt(23)=5.1V" }, { "pmic_read_adc HDMI_V", "      HDMI_A current(22)=0.1A" },
        { "pmic_read_adc EXT5V_V", "     EXT5V_VX volt(24)=5.1V" }, { "pmic_read_adc 1V8_SYS_A", "   1V8_SYS_A" }, { "pmic_read_adc 1V8_SYS_V", "" } };
    odd.firmware.fails = { { "pmic_read_adc BATT_V", Outcome::unsupported } };
    XCTAssertTrue(odd.read(18).text == table({ "HDMI_A", "HDMI_V", "EXT5V_V", "1V8_SYS_A", "1V8_SYS_V", "BATT_V" }));
    Machine none;
    for (const char *line : kTable) {
        const std::string l = line;
        none.firmware.unknownChannels.insert(l.substr(l.find_first_not_of(' '), l.find(' ', l.find_first_not_of(' ')) - l.find_first_not_of(' ')));
    }
    XCTAssertEqual(none.firmware.unknownChannels.size(), 26u);
    XCTAssertEqual(none.read(18).outcome, Outcome::unsupported);
    // lines so long that the table would not fit
    Machine lengthy;
    for (const char *name : { "3V7_WL_SW_A", "3V3_SYS_A", "1V8_SYS_A", "DDR_VDD2_A", "DDR_VDDQ_A", "1V1_SYS_A", "0V8_SW_A", "VDD_CORE_A", "3V3_DAC_A", "3V3_ADC_A" }) {
        lengthy.firmware.answers[std::string("pmic_read_adc ") + name] = std::string(name) + " " + std::string(200, '7');
    }
    XCTAssertEqual(lengthy.read(18).outcome, Outcome::unsupported);
}

/// However many ask, the firmware hears each question once in its time.
- (void)testAnswersAreKept
{
    for (uint64_t request = 0; request < kMailboxRequests; request++) {
        const uint64_t fresh = request == 18 ? 1000 : 500;
        const int each = request == 18 ? 26 : 1;
        const uint64_t own = request == 18 ? 25 : 0;            // the table's rests, a millisecond each, after its oldest line
        Machine m;
        for (int i = 0; i < 100; i++) {
            const Answer a = m.read(request);
            XCTAssertEqual(a.outcome, Outcome::good);
            XCTAssertEqual(a.age, own);
        }
        XCTAssertEqual(m.firmware.questions.load(), each);
        m.wait(fresh - 1);
        XCTAssertEqual(m.read(request).age, fresh - 1 + own);
        XCTAssertEqual(m.firmware.questions.load(), each);
        m.wait(1);
        XCTAssertEqual(m.read(request).age, own);
        XCTAssertEqual(m.firmware.questions.load(), 2 * each);
    }
    Machine m;                                                  // the new answer, not the old one
    XCTAssertTrue(m.read(0).text == "temp=40.6'C");
    m.firmware.answers["measure_temp"] = "temp=9.1'C";
    XCTAssertTrue(m.read(0).text == "temp=40.6'C");
    m.wait(500);
    XCTAssertTrue(m.read(0).text == "temp=9.1'C");
    Machine slow;                                               // one that takes longer than its answers are kept is still not asked for each call
    slow.firmware.takes = 600;
    slow.read(0);
    XCTAssertEqual(slow.read(0).age, 600u);
    XCTAssertEqual(slow.firmware.questions.load(), 1);
}

- (void)testABufferThatIsTooSmall
{
    Machine m;
    XCTAssertEqual(m.read(0, 10).outcome, Outcome::noSpace);
    XCTAssertEqual(m.read(0, 0).outcome, Outcome::noSpace);
    XCTAssertTrue(m.read(0, 11).text == "temp=40.6'C");
    XCTAssertEqual(m.read(18, table().size() - 1).outcome, Outcome::noSpace);
    XCTAssertTrue(m.read(18, table().size()).text == table());
    XCTAssertEqual(m.firmware.questions.load(), 27);
}

- (void)testWhatTheFirmwareRefusesOrCutsOff
{
    Machine m;                                                  // its own words, with its own code
    m.firmware.answers = { { "version", kVersion + std::string("\n\n") }, { "get_throttled", "" }, { "measure_volts core", std::string(227, 'x') }, { "measure_volts sdram_c", std::string(228, 'x') },
        { "measure_volts sdram_i", std::string(500, 'x') } };
    XCTAssertTrue(m.read(19).text == kVersion);
    const Answer empty = m.read(1);
    XCTAssertTrue(empty.outcome == Outcome::good && empty.text.empty());
    XCTAssertEqual(m.read(14).outcome, Outcome::unsupported);
    XCTAssertEqual(m.read(15).outcome, Outcome::unsupported);
    XCTAssertEqual(m.read(16).outcome, Outcome::unsupported);

    Machine older;                                              // an error is told in its words and with its code
    older.firmware.answers = { { "get_config usb_max_current_enable", kNotKnown }, { "get_throttled", "" }, { "pmic_read_adc BATT_V", "      BATT_V volt(25)=0V" } };
    older.firmware.codes = { { "get_config usb_max_current_enable", -1 }, { "get_throttled", 0x0a0a0a0a }, { "pmic_read_adc BATT_V", -1 } };
    const Answer unknown = older.read(20);
    XCTAssertTrue(unknown.outcome == Outcome::good && unknown.code == -1 && unknown.text == kNotKnown);
    XCTAssertEqual(older.read(20).code, -1);                    // the kept one, too
    const Answer nothing = older.read(1);
    XCTAssertTrue(nothing.outcome == Outcome::good && nothing.code == 0x0a0a0a0a && nothing.text.empty());
    XCTAssertTrue(older.read(18).text == table({ "BATT_V" }));

    Machine refusing;
    refusing.firmware.fails = { { "measure_temp", Outcome::unsupported } };
    XCTAssertEqual(refusing.read(0).outcome, Outcome::unsupported);
    XCTAssertEqual(refusing.read(0).outcome, Outcome::unsupported);
    XCTAssertEqual(refusing.firmware.questions.load(), 1);             // a refusal is kept, too
    XCTAssertEqual(refusing.read(1).outcome, Outcome::good);    // and says nothing of the others

    Machine wordy;                                              // a table that has no room is given up in its middle, and the next one's turn comes
    for (const char *line : kTable) {
        const std::string l = line, name = l.substr(l.find_first_not_of(' '), l.find(' ', l.find_first_not_of(' ')) - l.find_first_not_of(' '));
        wordy.firmware.answers["pmic_read_adc " + name] = l + std::string(150, '0');
    }
    XCTAssertEqual(wordy.read(18, 4096).outcome, Outcome::unsupported);
    XCTAssertGreaterThan(wordy.firmware.questions.load(), 5);
    XCTAssertLessThan(wordy.firmware.questions.load(), 26);
    std::atomic<bool> good { false };
    Crew crew { wordy.firmware };
    crew.add([&] { good = wordy.read(0).outcome == Outcome::good; });   // from another stack, where nothing left behind can fit by chance
    crew.join();
    XCTAssertTrue(good.load());
    wordy.firmware.answers.clear();                             // and what there was of it is not gone on with
    wordy.wait(1000);
    const int before = wordy.firmware.questions;
    XCTAssertTrue(wordy.read(18).text == table());
    XCTAssertEqual(wordy.firmware.questions.load(), before + 26);
}

/// Every question without an answer costs everybody half a second, so after one there is a rest, for all requests.
- (void)testAFirmwareThatFallsSilent
{
    Machine m;
    XCTAssertEqual(m.read(1).outcome, Outcome::good);
    m.firmware.fails = { { "measure_temp", Outcome::timeout } };
    m.firmware.takes = 500;
    XCTAssertEqual(m.read(0).outcome, Outcome::timeout);
    const int before = m.firmware.questions.load();
    m.firmware.takes = 0;
    for (uint64_t request = 0; request < kMailboxRequests; request++) {
        XCTAssertEqual(m.read(request).outcome, Outcome::timeout, @"%llu", request);     // also 1, whose answer has grown old: never an old one
    }
    XCTAssertEqual(m.answers->boardRevision(), 0u);
    m.wait(4849);
    XCTAssertEqual(m.read(2).outcome, Outcome::timeout);
    XCTAssertEqual(m.firmware.questions.load(), before);
    m.firmware.fails.clear();
    m.wait(1);                                                  // the last 150 ms are waited for; and nothing is left of the refusal a moment ago
    XCTAssertEqual(m.read(2).outcome, Outcome::good);
    XCTAssertEqual(m.firmware.slept.load(), 1 + 150u);          // and the 1 after the very first
    for (uint64_t request = 0; request < kMailboxRequests; request++) {
        XCTAssertEqual(m.read(request).outcome, Outcome::good);
    }
    XCTAssertEqual(m.answers->boardRevision(), 0xd04171u);
    Machine table;                                              // in the middle of the table: no half table
    table.firmware.fails = { { "pmic_read_adc 1V1_SYS_A", Outcome::timeout } };
    XCTAssertEqual(table.read(18).outcome, Outcome::timeout);
    XCTAssertEqual(table.firmware.questions.load(), 6);
}

/// Everybody at once, each with another question, and no answer: the first one is asked, and nobody after it.
- (void)testAllAtOnceWithASilentFirmware
{
    Machine m;
    for (uint64_t request = 0; request < kMailboxRequests; request++) {
        m.read(request);                                        // the questions are known to work
    }
    m.wait(1000);
    const int before = m.firmware.questions;
    for (const char *question : { "measure_temp", "get_throttled", "version", "get_config usb_max_current_enable", "pmic_read_adc 3V7_WL_SW_A", "bootloader_config", "bootloader_version", "get_config arm_freq",
             "get_config v3d_freq", "get_config over_voltage_delta", "get_config temp_limit", "get_config force_turbo" }) {
        m.firmware.fails[question] = Outcome::timeout;
    }
    for (const char *what : { "clock arm", "clock core", "clock h264", "clock isp", "clock v3d", "clock uart", "clock pwm", "clock emmc", "clock pixel", "clock vec", "clock hdmi", "clock dpi",
             "volts core", "volts sdram_c", "volts sdram_i", "volts sdram_p" }) {
        m.firmware.fails[std::string("measure_") + what] = Outcome::timeout;
    }
    m.firmware.takes = 500;
    std::atomic<int> others { 0 };
    Crew crew { m.firmware };
    for (uint64_t request = 0; request < kMailboxRequests; request++) {
        crew.add([&, request] {
            char buffer[2048];
            uint32_t length = 0;
            int32_t code = 0;
            uint64_t age = 0;
            others += m.answers->read(request, buffer, sizeof(buffer), length, code, age) != Outcome::timeout;
        });
    }
    crew.join();
    XCTAssertEqual(others.load(), 0);
    XCTAssertEqual(m.firmware.questions - before, 1);
    XCTAssertEqual(m.firmware.busy.load(), 500u);
}

/// However slow the firmware is, three quarters of the mailbox's time are the others', and none of them finds more than one of our questions before its own.
- (void)testASlowFirmwareIsLeftToOthersToo
{
    for (uint64_t takes : { 1u, 7u, 20u, 45u, 55u, 200u, 499u }) {
        Machine m;
        m.firmware.takes = takes;
        const uint64_t start = m.firmware.now;
        int good = 0, late = 0, tables = 0;
        for (int i = 0; m.firmware.now < start + 60'000; i++) {
            const uint64_t before = m.firmware.now;
            const Outcome outcome = m.read(static_cast<uint64_t>(i) % kMailboxRequests).outcome;
            good += outcome == Outcome::good;
            late += outcome == Outcome::timeout;
            tables += outcome == Outcome::timeout && i % kMailboxRequests == 18;
            XCTAssertLessThan(m.firmware.now - before, 5500u, @"%llu ms", takes);     // nobody is held for longer than the header says
            m.wait(1);
        }
        const uint64_t passed = m.firmware.now - start;
        XCTAssertLessThanOrEqual(m.firmware.busy.load() * 4, passed + 4 * takes, @"%llu ms", takes);
        XCTAssertGreaterThan(good, 20, @"%llu ms", takes);
        XCTAssertEqual(late, tables, @"%llu ms", takes);         // what one question answers is always answered
        XCTAssertEqual(late == 0, takes < 50, @"%llu ms", takes);     // the table's 26 only if they fit into a call
        XCTAssertTrue(m.firmware.wrong.empty());
    }
    Machine quick;                                              // one that answers at once is hardly waited for
    for (uint64_t request = 0; request < kMailboxRequests; request++) {
        quick.read(request);
    }
    XCTAssertEqual(quick.firmware.slept.load(), kMailboxRequests - 1 + 25u);           // but for a millisecond each, in which others get to the platform expert
    Machine just, over;                                         // the last question may be put 5000 ms after the call, not later
    just.firmware.takes = 50;
    XCTAssertTrue(just.read(18).text == table());
    over.firmware.takes = 51;
    XCTAssertEqual(over.read(18).outcome, Outcome::timeout);
    XCTAssertEqual(over.firmware.questions.load(), 25);
    XCTAssertEqual(over.read(0).outcome, Outcome::good);        // and what one question answers still comes, at once after the rest
}

/// The limit of a call to the millisecond, with a rest of 1 ms that was left from before
- (void)testTheLastQuestionOfACall
{
    Machine m;
    m.firmware.takes = 50;
    XCTAssertEqual(m.read(0).outcome, Outcome::good);
    m.wait(149);
    XCTAssertEqual(m.read(18).outcome, Outcome::timeout);       // the 26th would come after 5001 ms
    XCTAssertEqual(m.firmware.questions.load(), 26);
}

/// One answer that takes long, as when something else has the processor, is no error for those who come next, whatever they ask.
- (void)testOneSlowAnswerIsNoError
{
    for (uint64_t hiccup : { 1u, 50u, 51u, 60u, 200u, 499u, 999u, 1000u, 1001u, 1700u, 10'000u, 60'000u }) {
        Machine m;
        m.firmware.hiccups["measure_temp"] = hiccup;
        XCTAssertEqual(m.read(0).age, hiccup);
        const Answer next = m.read(1);
        XCTAssertEqual(next.outcome, Outcome::good, @"%llu ms", hiccup);
        XCTAssertEqual(next.age, 0u);                           // it is new, however long its caller has waited
        XCTAssertEqual(m.firmware.slept.load(), std::min<uint64_t>(3 * hiccup, 3000));
        Machine start;                                          // as in the driver's start: nobody asks for the revision a second time
        start.firmware.hiccups["version"] = hiccup;
        XCTAssertEqual(start.read(19).outcome, Outcome::good);
        XCTAssertEqual(start.answers->boardRevision(), 0xd04171u, @"%llu ms", hiccup);
        Machine middle;
        middle.firmware.hiccups["pmic_read_adc 1V1_SYS_A"] = hiccup;
        if (hiccup < 2000) {
            XCTAssertTrue(middle.read(18).text == table(), @"%llu ms", hiccup);
        }
    }
    Machine silent;                                             // silence is another matter, also after an answer, and is over with the next answer
    silent.firmware.fails["measure_temp"] = Outcome::timeout;
    XCTAssertEqual(silent.read(1).outcome, Outcome::good);
    XCTAssertEqual(silent.read(0).outcome, Outcome::timeout);
    XCTAssertEqual(silent.read(2).outcome, Outcome::timeout);
    silent.wait(5000);
    silent.firmware.hiccups["measure_clock arm"] = 200;
    XCTAssertEqual(silent.read(2).outcome, Outcome::good);
    XCTAssertEqual(silent.read(3).outcome, Outcome::good);
    XCTAssertEqual(silent.firmware.slept.load(), 601u);
}

/// Many at once with a slow firmware: some get their answer, the others an error in time. The time waited for others counts.
- (void)testNobodyWaitsForever
{
    for (const bool same : { false, true }) {
        Machine m;
        m.firmware.takes = same ? 60 : 400;
        std::atomic<int> good { 0 }, other { 0 };
        std::atomic<uint64_t> longest { 0 };
        Crew crew { m.firmware };
        for (uint64_t t = 0; t < kMailboxRequests; t++) {
            crew.add([&, t] {
                std::vector<char> buffer(2048);
                uint32_t length = 0;
                int32_t code = 0;
                uint64_t age = 0;
                const uint64_t came = m.firmware.now;
                const Outcome outcome = m.answers->read(same ? 18 : t, buffer.data(), buffer.size(), length, code, age);
                const uint64_t took = m.firmware.now - came;
                for (uint64_t l = longest; took > l && !longest.compare_exchange_weak(l, took);) { }
                good += outcome == Outcome::good;
                other += outcome != Outcome::good && outcome != Outcome::timeout;
            });
        }
        crew.join();
        XCTAssertEqual(other.load(), 0);
        XCTAssertGreaterThanOrEqual(good.load(), same ? 0 : 2);
        XCTAssertLessThanOrEqual(longest.load(), 5000 + m.firmware.takes);      // the call's 5000, and the question that it had begun by then
        XCTAssertEqual(m.firmware.most.load(), 1);
    }
}

- (void)testTheBoardsRevision
{
    Machine m;
    XCTAssertEqual(m.answers->boardRevision(), 0xd04171u);
    XCTAssertTrue(m.firmware.wrong.empty());
    m.wait(3'600'000);
    XCTAssertEqual(m.answers->boardRevision(), 0xd04171u);
    XCTAssertEqual(m.firmware.questions.load(), 1);             // it never changes
    for (const Outcome fault : { Outcome::unsupported, Outcome::timeout }) {
        Machine late;                                           // not known at first: asked for again, but not each time
        late.firmware.fails["revision"] = fault;
        for (int i = 0; i < 10; i++) {
            XCTAssertEqual(late.answers->boardRevision(), 0u);
        }
        XCTAssertEqual(late.firmware.questions.load(), 1);
        late.firmware.fails.clear();
        late.wait(4999);
        XCTAssertEqual(late.answers->boardRevision(), 0u);
        late.wait(1);
        XCTAssertEqual(late.answers->boardRevision(), 0xd04171u);
        XCTAssertEqual(late.firmware.questions.load(), 2);
    }
}

/// First come, first served; and between two channels of the table one other call has the turn, not none and not all.
- (void)testTheLineKeepsItsOrder
{
    Machine m;
    m.firmware.holds = true;
    std::atomic<int> good { 0 };
    Crew crew { m.firmware };
    const auto comes = [&](uint64_t request, int waits) {
        crew.add([&, request] {
            char buffer[2048];
            uint32_t length = 0;
            int32_t code = 0;
            uint64_t age = 0;
            good += m.answers->read(request, buffer, sizeof(buffer), length, code, age) == Outcome::good;
        });
        until([&] { return m.firmware.questions == 1 && m.firmware.waits == waits; });
    };
    comes(0, 0);
    comes(5, 1);
    comes(1, 2);
    comes(18, 3);
    comes(9, 4);
    comes(3, 5);
    comes(4, 6);
    comes(1, 7);                                                // the same as another: not in the line, it waits for that one
    m.firmware.holds = false;
    crew.join();
    XCTAssertEqual(good.load(), 8);
    const std::vector<std::string> begins = { "measure_temp", "measure_clock isp", "get_throttled", "pmic_read_adc 3V7_WL_SW_A", "measure_clock emmc", "pmic_read_adc 3V3_SYS_A", "measure_clock core",
        "pmic_read_adc 1V8_SYS_A", "measure_clock h264", "pmic_read_adc DDR_VDD2_A", "pmic_read_adc DDR_VDDQ_A" };
    XCTAssertEqual(m.firmware.asked.size(), 6u + 26);
    for (size_t i = 0; i < begins.size() && i < m.firmware.asked.size(); i++) {
        XCTAssertTrue(m.firmware.asked[i] == begins[i], @"%zu: %s", i, m.firmware.asked[i].c_str());
    }
}

/// Who has waited for five seconds gets an error then, also while somebody else's question still stands; the others stay in the line.
- (void)testWhoWaitsGivesUpInTime
{
    Machine m;
    m.firmware.holds = true;
    std::atomic<int> ended[4] = {};                             // 1: good, 2: timeout, 3: anything else
    Crew crew { m.firmware };
    const uint64_t requests[] = { 0, 0, 1, 2 };                 // the first one asks, the second one wants the same, the others stand in the line
    for (int t = 0; t < 4; t++) {
        crew.add([&, t] {
            char buffer[2048];
            uint32_t length = 0;
            int32_t code = 0;
            uint64_t age = 0;
            const Outcome outcome = m.answers->read(requests[t], buffer, sizeof(buffer), length, code, age);
            ended[t] = outcome == Outcome::good ? 1 : outcome == Outcome::timeout ? 2 : 3;
        });
        until([&] { return m.firmware.questions == 1 && m.firmware.waits == t; });
        if (t == 2) {
            m.wait(4000);
        }
    }
    m.wait(999);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    XCTAssertTrue(ended[1] == 0 && ended[2] == 0 && ended[3] == 0);
    m.wait(1);
    until([&] { return ended[1] != 0 && ended[2] != 0; });
    XCTAssertTrue(ended[0] == 0 && ended[1] == 2 && ended[2] == 2 && ended[3] == 0);
    m.firmware.holds = false;
    crew.join();
    XCTAssertTrue(ended[0] == 1 && ended[3] == 1);
    XCTAssertTrue(m.firmware.asked == (std::vector<std::string> { "measure_temp", "measure_clock arm" }));
    XCTAssertEqual(m.read(1).outcome, Outcome::good);           // and the line is in order
}

/// Several want the same, and the one that asks for them runs out of time in the line: the next of them asks, in the time that it has left itself.
- (void)testTheNextOneAsksWhenTheAskerGivesUp
{
    Machine m;
    m.firmware.hiccups["version"] = 4500;                       // and a rest of three seconds after it: until 7500
    Outcome first = Outcome::good, second = Outcome::timeout;
    Crew crew { m.firmware };
    crew.add([&] { m.read(19); });
    crew.add([&] { m.firmware.passes(1); first = m.read(1).outcome; });
    crew.add([&] { m.firmware.passes(3000); second = m.read(1).outcome; });
    crew.join();
    XCTAssertEqual(first, Outcome::timeout);
    XCTAssertEqual(second, Outcome::good);
    XCTAssertTrue(m.firmware.asked == (std::vector<std::string> { "version", "get_throttled" }));
}

/// Its time is over, but until it has the lock again the answer is there: that is an answer, not an error.
- (void)testAnAnswerAtTheLastMoment
{
    Machine m;
    m.firmware.hiccups["measure_temp"] = 5000;
    std::atomic<bool> there { false };
    m.firmware.dawdles = [&] { return there.load(); };
    Outcome second = Outcome::timeout;
    Crew crew { m.firmware };
    crew.add([&] { m.read(0); there = true; });
    until([&] { return m.firmware.questions == 1; });
    crew.add([&] { second = m.read(0).outcome; });
    crew.join();
    XCTAssertEqual(second, Outcome::good);
    XCTAssertEqual(m.firmware.questions.load(), 1);
}

/// The question for the board stands in the same line, with the same limit.
- (void)testTheBoardWaitsNoLongerThanOthers
{
    Machine m;
    m.firmware.hiccups["version"] = 4500;
    uint32_t revision = 1;
    uint64_t took = 0;
    Crew crew { m.firmware };
    crew.add([&] { m.read(19); });
    crew.add([&] {
        m.firmware.passes(1);
        const uint64_t came = m.firmware.now;
        revision = m.answers->boardRevision();
        took = m.firmware.now - came;
    });
    crew.join();
    XCTAssertEqual(revision, 0u);
    XCTAssertLessThanOrEqual(took, 5000u);
    XCTAssertEqual(m.firmware.questions.load(), 1);
    m.wait(5000);
    XCTAssertEqual(m.answers->boardRevision(), 0xd04171u);
}

/// Two want the board's revision at once: one question.
- (void)testTheBoardIsAskedForOnce
{
    Machine m;
    m.firmware.takes = 10;
    Crew crew { m.firmware };
    crew.add([&] { m.answers->boardRevision(); });
    crew.add([&] { m.firmware.passes(5); XCTAssertEqual(m.answers->boardRevision(), 0u); });
    crew.join();
    XCTAssertEqual(m.firmware.questions.load(), 1);
}

/// Two apps want the table from a firmware so slow that it takes nearly a call's time: who takes over goes on where the other had to stop, and does not begin anew.
- (void)testTheTableGoesOnWhereItStopped
{
    Machine m;
    m.firmware.takes = 40;
    m.firmware.hiccups["pmic_read_adc 3V7_WL_SW_A"] = 400;      // with the rest after it, 1.6 s more than one call has
    Outcome first = Outcome::good;
    Answer second;
    Crew crew { m.firmware };
    crew.add([&] { first = m.read(18).outcome; });
    crew.add([&] { m.firmware.passes(2000); second = m.read(18); });
    crew.join();
    XCTAssertEqual(first, Outcome::timeout);
    XCTAssertEqual(second.outcome, Outcome::good);
    XCTAssertTrue(second.text == table());
    XCTAssertEqual(m.firmware.questions.load(), 26);
    XCTAssertGreaterThan(second.age, 5000u);                    // the oldest line's, which the other call had asked for
    XCTAssertLessThan(second.age, 7000u);
    // Two calls one after the other, no other in between: every channel is there once
    Machine slow;
    slow.firmware.takes = 60;                                   // too slow for one call
    XCTAssertEqual(slow.read(18).outcome, Outcome::timeout);
    XCTAssertTrue(slow.read(18).text == table());
    XCTAssertEqual(slow.firmware.questions.load(), 26);
    // The limit is ten seconds from its first question, that moment included
    for (const uint64_t age : { 10'000, 10'001 }) {
        Machine at;
        at.firmware.takes = 60;
        const uint64_t begun = at.firmware.now;
        XCTAssertEqual(at.read(18).outcome, Outcome::timeout);
        const int asked = at.firmware.questions;
        at.wait(begun + age - at.firmware.now);
        at.firmware.takes = 0;
        const Answer whole = at.read(18);
        XCTAssertTrue(whole.text == table());
        XCTAssertEqual(at.firmware.questions.load(), age > 10'000 ? asked + 26 : 26, @"%llu", age);
    }
    // After a silence it is begun anew, also if it was the answer to somebody else that did not come
    for (const char *silent : { "pmic_read_adc 3V7_WL_SW_V", "measure_temp" }) {
        Machine s;
        const bool other = silent[0] == 'm';
        if (other) {
            s.firmware.takes = 60;
            XCTAssertEqual(s.read(18).outcome, Outcome::timeout);
            s.firmware.takes = 1;
        }
        s.firmware.fails = { { silent, Outcome::timeout } };
        XCTAssertEqual(s.read(other ? 0 : 18).outcome, Outcome::timeout);
        s.firmware.fails.clear();
        s.wait(5000);
        const int asked = s.firmware.questions;
        const Answer whole = s.read(18);
        XCTAssertTrue(whole.text == table(), @"%s", silent);
        XCTAssertEqual(s.firmware.questions.load(), asked + 26, @"%s", silent);
        XCTAssertLessThan(whole.age, 1000u);
    }
    // The first channel is refused: the age counts from its question all the same, and not from an earlier table's
    Machine refused;
    XCTAssertTrue(refused.read(18).text == table());
    refused.wait(60'000);
    refused.firmware.fails = { { "pmic_read_adc 3V7_WL_SW_A", Outcome::unsupported } };
    const Answer rest = refused.read(18);
    XCTAssertEqual(rest.outcome, Outcome::good);
    XCTAssertLessThan(rest.age, 1000u);
    // All are refused: the next call asks again
    Machine none;
    for (const char *line : kTable) {
        std::string name = line;
        name.erase(0, name.find_first_not_of(' '));
        none.firmware.unknownChannels.insert(name.substr(0, name.find(' ')));
    }
    XCTAssertEqual(none.read(18).outcome, Outcome::unsupported);
    none.firmware.unknownChannels.clear();
    none.wait(1001);
    XCTAssertTrue(none.read(18).text == table());
    // What was begun long ago is not gone on with
    Machine old;
    old.firmware.takes = 60;                                    // too slow for one call
    XCTAssertEqual(old.read(18).outcome, Outcome::timeout);
    const int before = old.firmware.questions;
    old.wait(10'001);
    old.firmware.takes = 1;
    XCTAssertTrue(old.read(18).text == table());
    XCTAssertEqual(old.firmware.questions.load(), before + 26);
}

- (void)testHowLongQuestionsTake
{
    const uint64_t times[] = { 0, 999, 1000, 4999, 5000, 9999, 10'000, 29'999, 30'000, ~0ull };
    for (uint32_t i = 0; i < 10; i++) {
        XCTAssertEqual(Mailbox::timeClass(times[i]), i / 2);
    }
}

/// Everybody asks everything again and again for a pretended minute: up to 15 ms a question nobody is shut out, neither by the table nor by the others, and at no speed anybody waits for longer than a call may.
- (void)testAMinuteOfEverybody
{
    for (const uint64_t takes : { 1u, 10u, 15u, 60u, 400u }) {
        Machine m;
        m.firmware.takes = takes;
        const uint64_t start = m.firmware.now;
        std::atomic<int> good[kMailboxRequests] = {}, late[kMailboxRequests] = {};
        std::atomic<uint64_t> longest { 0 };
        Crew crew { m.firmware };
        for (uint64_t request = 0; request < kMailboxRequests; request++) {
            crew.add([&, request] {
                std::vector<char> buffer(2048);
                while (m.firmware.now < start + 60'000) {
                    uint32_t length = 0;
                    int32_t code = 0;
                    uint64_t age = 0;
                    const uint64_t came = m.firmware.now;
                    const Outcome outcome = m.answers->read(request, buffer.data(), buffer.size(), length, code, age);
                    const uint64_t took = m.firmware.now - came;
                    for (uint64_t l = longest; took > l && !longest.compare_exchange_weak(l, took);) { }
                    (outcome == Outcome::good ? good : late)[request]++;
                    m.firmware.passes(25);
                }
            });
        }
        crew.join();
        for (int request = 0; request < kMailboxRequests; request++) {
            if (takes <= 15) {                                  // the table: 20 others before it, one between each two of its 26, and a rest after each
                XCTAssertEqual(late[request].load(), 0, @"%d at %llu ms", request, takes);
                XCTAssertGreaterThan(good[request].load(), 5, @"%d at %llu ms", request, takes);
            }
        }
        XCTAssertLessThanOrEqual(longest.load(), 5000 + takes, @"%llu ms", takes);
        XCTAssertEqual(m.firmware.most.load(), 1);
        XCTAssertLessThanOrEqual(m.firmware.busy.load() * 4, m.firmware.now - start + 4 * takes);
        XCTAssertTrue(m.firmware.wrong.empty());
    }
}

/// Who comes while the table is only half there waits for it, and gets the same one: nobody asks twice, and nobody sees half of it.
- (void)testWhoComesInTheMiddle
{
    Machine m;
    m.firmware.takes = 10;
    std::atomic<int> right { 0 };
    Crew crew { m.firmware };
    for (int t = 0; t < 4; t++) {
        crew.add([&, t] {
            m.firmware.passes(55 * static_cast<uint64_t>(t));  // while the table is being read
            std::vector<char> buffer(2048);
            uint32_t length = 0;
            int32_t code = 0;
            uint64_t age = 0;
            right += m.answers->read(18, buffer.data(), buffer.size(), length, code, age) == Outcome::good && std::string(buffer.data(), length) == table();
        });
    }
    crew.join();
    XCTAssertEqual(right.load(), 4);
    XCTAssertEqual(m.firmware.questions.load(), 26);
}

/// Sixteen threads for a while, with a clock that runs: each gets whole answers, and the firmware is asked no more than time allows.
- (void)testManyAtOnce
{
    Machine m;
    m.firmware.takes = 5;
    std::atomic<int> wrong { 0 }, reads { 0 };
    const uint64_t start = m.firmware.now;
    Crew crew { m.firmware };
    for (unsigned t = 0; t < 16; t++) {
        crew.add([&, t] {
            std::vector<char> buffer(2048);
            for (unsigned i = t; m.firmware.now < start + 10'000; i += 7) {
                const uint64_t request = i % kMailboxRequests;
                uint32_t length = 0;
                int32_t code = 0;
                uint64_t age = 0;
                const bool good = m.answers->read(request, buffer.data(), buffer.size(), length, code, age) == Outcome::good;
                const std::string text(buffer.data(), good ? length : 0);
                wrong += !good || code != 0 || (request == 18 ? text != table() : request == 19 ? text != kVersion : request == 0 ? text != "temp=40.6'C" : text.empty());
                reads++;
                m.firmware.passes(3 + i % 5);
            }
        });
    }
    crew.join();
    const uint64_t passed = m.firmware.now - start;
    XCTAssertEqual(wrong.load(), 0);
    XCTAssertGreaterThan(reads.load(), 1000);
    XCTAssertEqual(m.firmware.most.load(), 1);
    XCTAssertLessThanOrEqual(m.firmware.questions.load(), static_cast<int>((kMailboxRequests - 1) * (passed / 500 + 1) + 26 * (passed / 1000 + 1)));
    XCTAssertTrue(m.firmware.wrong.empty());
}

/// All the room is 227 characters: an answer that takes it is perhaps cut, whatever its last ones are. kMailboxRead refuses it, and with the flag its last line is only there if it has its end
- (void)testAnAnswerThatIsPerhapsCut
{
    const auto settings = [](size_t size) {                     // so many characters of whole and harmless lines, without a newline at the end
        const size_t more = size % 12, some = more / 2;
        std::string text = "BOOT_UART=1" + std::string(some, '0') + "\nBOOT_ORDER=1" + std::string(more - some, '0');
        while (text.size() < size) { text += "\nPARTITION=1"; }
        XCTAssertEqual(text.size(), size);
        return text;
    };
    for (const int kind : { 0, 1, 2, 3 }) {
        const uint64_t request = kind < 2 ? 14 : 21;
        const std::string question = request == 21 ? "bootloader_config" : "measure_volts core";
        const auto check = [&](const std::string &answer, const std::string &text, bool cut, int line) {
            Machine m;
            m.firmware.ends = kind % 2 == 1;
            m.firmware.answers[question] = answer;
            const Answer whole = m.whole(request), read = m.read(request);
            XCTAssertTrue(whole.outcome == Outcome::good && whole.code == 0, @"line %d", line);
            XCTAssertTrue(whole.text == text, @"line %d: %s", line, whole.text.c_str());
            XCTAssertEqual(whole.flags & 1, cut ? 1u : 0u, @"line %d", line);
            XCTAssertEqual((whole.flags & 2) != 0, whole.text.find("hidden") != std::string::npos, @"line %d", line);
            XCTAssertEqual(read.outcome, cut ? Outcome::unsupported : Outcome::good, @"line %d", line);
            XCTAssertTrue(cut || read.text == text, @"line %d", line);
            XCTAssertEqual(m.firmware.questions.load(), 1);
        };
        // whole, up to the last character that says so
        check(settings(225), settings(225), false, __LINE__);
        check(settings(225) + "\n", settings(225), false, __LINE__);
        check(settings(226), settings(226), false, __LINE__);
        // exactly at the end of a line: its newline is the last character that there is room for
        check(settings(226) + "\n", settings(226), true, __LINE__);
        check(settings(226) + "\nBOOT_ORDER=0xf1", settings(226), true, __LINE__);
        // the newline has no room any more, or the last line's last characters: nobody can tell, so the line goes
        for (const size_t size : { 227u, 228u, 229u, 239u, 500u }) {
            const std::string there = settings(size).substr(0, 227);
            check(settings(size), there.substr(0, there.rfind('\n')), true, __LINE__);
            check(settings(size) + "\n", there.substr(0, there.rfind('\n')), true, __LINE__);
        }
        for (const size_t size : { 226u, 227u, 228u, 229u, 500u }) {
            // in a run of newlines, and with half a line after it
            check(settings(100) + std::string(size - 100, '\n'), settings(100), size > 226, __LINE__);
            check(std::string(size, '\n'), "", size > 226, __LINE__);
            check(settings(100) + std::string(120, '\n') + std::string(size - 220, 'B'), size > 226 ? settings(100) : settings(100) + [&] {
                std::string rest;
                for (int i = 0; i < 119; i++) { rest += "\n"; }
                return rest + (request == 21 ? "\nhidden" : "\nBBBBBB");
            }(), size > 226, __LINE__);
            // one line, whose end is not there: nothing of it is told
            check("PARTITION=" + std::string(size - 10, '1'), size > 226 ? "" : request == 21 ? "PARTITION=hidden" : "PARTITION=" + std::string(216, '1'), size > 226, __LINE__);
        }
    }
}

/// A line of a hidden kind that is the last one and cut: it is not there, so nothing is hidden, but the text is cut. And nothing private comes out wherever the cut is
- (void)testPrivateLinesAtTheCut
{
    for (const std::string line : { "MAC_ADDRESS=02:00:5e:12:34:56", "TFTP_IP=192.0.2.77", "[0x10000000deadbeef]", "# 10000000deadbeef", "BOOT_ORDER=0x10000000deadbeef", "BOOT_ORDER=02005e123456", "PARTITION=1152921508340846319" }) {
        for (size_t kept = 0; kept <= line.size() + 1; kept++) {   // so many of its characters are there
            Machine m;
            std::string text = "[all]\nBOOT_UART=1\n";
            while (text.size() + 12 <= 227 - kept) { text += "PARTITION=1\n"; }
            if (const size_t left = 227 - kept - text.size(); left != 0) {   // no number of more than ten digits
                text.insert(text.size() - 1, left / 2, '1');
                text.insert(text.find("\nPART"), left - left / 2, '1');
            }
            m.firmware.answers["bootloader_config"] = text + line + "\nBOOT_UART=0\n";
            const Answer a = m.whole(21);
            XCTAssertEqual(a.outcome, Outcome::good);
            XCTAssertEqual(a.flags & 1, 1u);
            const bool lineIsThere = kept == line.size() + 1;       // with its newline
            XCTAssertEqual(a.flags & 2, lineIsThere ? 2u : 0u, @"%s, %zu", line.c_str(), kept);
            for (const char *part : { "02:00", "5e1", "192.", "0x1", "1000", "dead", "02005", "115" }) {
                XCTAssertTrue(a.text.find(part) == std::string::npos, @"%s, %zu: %s", line.c_str(), kept, a.text.c_str());
            }
            XCTAssertEqual(a.text.find(lineIsThere ? "hidden" : "BOOT_UART=1") != std::string::npos, true);
            XCTAssertEqual(m.read(21).outcome, Outcome::unsupported);
        }
    }
}

/// Settings that are empty, that end early, that come with an error; and what is hidden stays hidden however it is asked for
- (void)testTheBootloadersAnswers
{
    Machine m;
    m.firmware.answers = { { "bootloader_config", "" }, { "bootloader_version", "\n\n" } };
    for (const uint64_t request : { 21u, 22u }) {
        const Answer a = m.whole(request);
        XCTAssertTrue(a.outcome == Outcome::good && a.text.empty() && a.flags == 0 && a.code == 0);
        XCTAssertTrue(m.read(request).outcome == Outcome::good);
    }
    m.wait(500);
    m.firmware.answers = { { "bootloader_config", std::string("BOOT_UART=1\n\0MAC_ADDRESS=02:00:5e:12:34:56\n", 43) }, { "bootloader_version", std::string("\0serial 10000000deadbeef", 25) } };
    XCTAssertTrue(m.whole(21).text == "BOOT_UART=1" && m.whole(21).flags == 0);         // what is after a zero is anything, and stays here
    XCTAssertTrue(m.whole(22).text.empty() && m.whole(22).flags == 0);

    Machine refused;                                            // a firmware that does not know them
    refused.firmware.answers = { { "bootloader_config", kNotKnown }, { "bootloader_version", kNotKnown }, { "get_config arm_freq", kNotKnown } };
    refused.firmware.codes = { { "bootloader_config", -1 }, { "bootloader_version", -1 }, { "get_config arm_freq", -1 } };
    for (const uint64_t request : { 21u, 22u, 23u }) {
        const Answer a = refused.whole(request);
        XCTAssertTrue(a.outcome == Outcome::good && a.code == -1 && a.text == (request == 23 ? kNotKnown : "hidden") && a.flags == (request == 23 ? 0u : 2u));
    }

    Machine room;                                               // the room that counts is the filtered text's
    XCTAssertEqual(room.whole(21, kSettingsFiltered.size() - 1).outcome, Outcome::noSpace);
    XCTAssertTrue(room.whole(21, kSettingsFiltered.size()).text == kSettingsFiltered);
    room.wait(500);
    room.firmware.answers["bootloader_version"] = std::string(225, '\n') + "x";          // no text becomes longer
    const Answer longest = room.whole(22);
    XCTAssertTrue(longest.outcome == Outcome::good && longest.text.size() == 225 * 7 + 6 && longest.flags == 2 && longest.text.size() <= kMailboxTextLimit);
    room.firmware.answers["bootloader_config"] = std::string(225, '\n') + "[";           // empty lines stay what they are
    const Answer bracket = room.whole(21);
    XCTAssertTrue(bracket.outcome == Outcome::good && bracket.text == std::string(225, '\n') + "[hidden]" && bracket.flags == 2);
    room.wait(500);
    room.firmware.answers["bootloader_config"] = "[all]\n\nBOOT_UART=1\n\n";               // and are no sign that something is hidden
    XCTAssertTrue(room.whole(21).text == "[all]\n\nBOOT_UART=1" && room.whole(21).flags == 0);

    Machine changes;                                            // the flags are the answer's own, and not those of the one before
    changes.firmware.answers["bootloader_config"] = std::string(300, 'x');
    XCTAssertEqual(changes.whole(21).flags, 1u);
    changes.wait(500);
    changes.firmware.answers["bootloader_config"] = "BOOT_UART=1";
    XCTAssertEqual(changes.whole(21).flags, 0u);
    XCTAssertTrue(changes.read(21).text == "BOOT_UART=1");
    changes.wait(500);
    changes.firmware.fails["bootloader_config"] = Outcome::timeout;
    XCTAssertEqual(changes.whole(21).outcome, Outcome::timeout);

    Machine others;                                             // only these two are filtered: an app has the others' words as they are
    others.firmware.answers["version"] = kSettings;
    XCTAssertTrue(others.whole(19).text == kSettings && others.whole(19).flags == 0);
    Machine table;                                              // a channel's line that is perhaps cut is not taken, and the table's flags are 0
    table.firmware.answers["pmic_read_adc HDMI_A"] = "      HDMI_A current(22)=0.1A\n" + std::string(300, 'x');
    XCTAssertTrue(table.whole(18).text == ::table({ "HDMI_A" }) && table.whole(18).flags == 0);
}

/// Two threads for the same cut settings, one for each way: one question, and each gets what is promised for its way
- (void)testBothWaysAtOnce
{
    for (const bool wholeFirst : { false, true }) {
        Machine m;
        m.firmware.takes = 10;
        m.firmware.answers["bootloader_config"] = kSettings + "\n" + std::string(300, 'x');
        Answer whole, read;
        Crew crew { m.firmware };
        crew.add([&] { m.firmware.passes(wholeFirst ? 0 : 5); whole = m.whole(21); });
        crew.add([&] { m.firmware.passes(wholeFirst ? 5 : 0); read = m.read(21); });
        crew.join();
        XCTAssertEqual(m.firmware.questions.load(), 1);
        XCTAssertTrue(whole.outcome == Outcome::good && whole.text == kSettingsFiltered && whole.flags == 3);
        XCTAssertEqual(read.outcome, Outcome::unsupported);
    }
    // for a while, with settings that change: a text and its flags are always of the same answer
    Machine m;
    std::atomic<int> wrong { 0 }, seen[3] = {};
    Crew crew { m.firmware };
    for (int t = 0; t < 2; t++) {
        crew.add([&] {
            for (int i = 0; i < 600; i++) {
                char buffer[2048];
                uint32_t length = 0, flags = 77;
                int32_t code = 0;
                uint64_t age = 0;
                const Outcome outcome = m.answers->readWhole(21, buffer, sizeof(buffer), length, code, age, flags);
                const std::string text(buffer, length);
                const int which = text == "BOOT_UART=1" ? 0 : text == kSettingsFiltered ? 1 : text.empty() ? 2 : 3;
                wrong += outcome != Outcome::good || which == 3 || flags != (which == 0 ? 0u : which == 1 ? 2u : 1u);
                if (which < 3) { seen[which]++; }
                m.firmware.passes(97);
            }
        });
    }
    m.firmware.varies = true;
    crew.join();
    XCTAssertEqual(wrong.load(), 0);
    XCTAssertTrue(seen[0] > 0 && seen[1] > 0 && seen[2] > 0);
}

/// The bootloader's two as the firmware gives them, for root: nothing hidden, nothing said to be hidden, and nothing of it for anybody else, before and after
- (void)testTheOpenTextIsForRootAlone
{
    XCTAssertEqual(static_cast<int>(kMailboxReadOpen), 4);
    Machine m;
    m.firmware.takes = 7;
    const auto everybody = [&] {                                // any program, and root itself by the other two calls
        for (const auto way : { Machine::Way::read, Machine::Way::whole }) {
            for (const Answer &a : { m.get(21, 2048, way), m.asRoot(21, 2048, way) }) {
                XCTAssertTrue(a.outcome == Outcome::good && a.text == kSettingsFiltered && (way == Machine::Way::read || a.flags == 2));
            }
        }
        const Answer refused = m.open(21);
        XCTAssertTrue(refused.outcome == Outcome::notPrivileged && refused.text.empty());
    };
    XCTAssertEqual(m.open(21).outcome, Outcome::notPrivileged);
    XCTAssertEqual(m.firmware.questions.load(), 0);             // refused before anything is asked
    for (int round = 0; round < 3; round++) {                   // with an answer that is kept, and with one that is too old
        const Answer a = m.asRoot(21);
        XCTAssertTrue(a.outcome == Outcome::good && a.text == kSettings && a.code == 0 && a.flags == 0);
        XCTAssertEqual(a.age, 7u);
        everybody();
        m.wait(round == 0 ? 100 : 500);
        everybody();
    }
    const Answer version = m.asRoot(22);
    XCTAssertTrue(version.outcome == Outcome::good && version.text == kBootloader && version.flags == 0);
    XCTAssertTrue(m.firmware.wrong.empty() && m.firmware.allWiped());

    Machine first;                                              // root's look by another call is what is kept: filtered, too
    XCTAssertTrue(first.asRoot(21, 2048, Machine::Way::whole).text == kSettingsFiltered);
    XCTAssertTrue(first.whole(21).text == kSettingsFiltered && first.read(21).text == kSettingsFiltered);
    XCTAssertEqual(first.firmware.questions.load(), 1);
}

/// Who calls is looked at each time, first of all: rights that a program had a moment ago are none
- (void)testRightsAreLookedAtWithEachCall
{
    Machine m;
    for (int i = 0; i < 3; i++) {
        XCTAssertEqual(m.asRoot(21).outcome, Outcome::good);
        const int asked = m.firmware.questions;
        for (uint64_t request = 0; request < kMailboxRequests + 3; request++) {
            XCTAssertEqual(m.open(request).outcome, Outcome::notPrivileged, @"%llu", request);      // also what root may not ask either
        }
        XCTAssertEqual(m.open(21, 0).outcome, Outcome::notPrivileged);
        XCTAssertEqual(m.open(~0ull).outcome, Outcome::notPrivileged);
        XCTAssertEqual(m.firmware.questions.load(), asked);
    }
    m.firmware.fails["bootloader_config"] = Outcome::timeout;
    XCTAssertEqual(m.asRoot(21).outcome, Outcome::timeout);
    XCTAssertEqual(m.open(21).outcome, Outcome::notPrivileged); // also while nothing is asked: the refusal tells nothing of the firmware
    XCTAssertEqual(m.asRoot(22).outcome, Outcome::timeout);
}

- (void)testTheOpenCallHasTwoRequests
{
    Machine m;
    for (uint64_t request = 0; request < kMailboxRequests + 3; request++) {
        XCTAssertEqual(m.asRoot(request).outcome, request == 21 || request == 22 ? Outcome::good : Outcome::badArgument, @"%llu", request);
    }
    for (const uint64_t none : { (1ull << 32) + 21, 1ull << 63, ~0ull }) {
        XCTAssertEqual(m.asRoot(none).outcome, Outcome::badArgument);
    }
    XCTAssertTrue(m.firmware.asked == (std::vector<std::string> { "bootloader_config", "bootloader_version" }));
}

/// A buffer that is too small gets nothing, an error gives nothing, and the text is gone from the driver's memory each time
- (void)testTheOpenTextLeavesNothingBehind
{
    Machine m;
    for (const size_t room : { size_t(0), size_t(1), kSettingsFiltered.size(), kSettings.size() - 1 }) {
        XCTAssertEqual(m.asRoot(21, room).outcome, Outcome::noSpace);      // get() looks at the buffer
        XCTAssertTrue(m.firmware.allWiped());
        XCTAssertTrue(m.whole(21).text == kSettingsFiltered);
    }
    XCTAssertTrue(m.asRoot(21, kSettings.size()).text == kSettings);
    XCTAssertTrue(m.firmware.allWiped());
    for (const Outcome fault : { Outcome::unsupported, Outcome::timeout }) {
        Machine odd;
        odd.firmware.fails = { { "bootloader_config", fault } };
        XCTAssertEqual(odd.asRoot(21).outcome, fault);
        XCTAssertTrue(odd.firmware.allWiped());
        XCTAssertEqual(odd.whole(21).outcome, fault);
        XCTAssertTrue(odd.firmware.allWiped());
    }
    Machine all;                                                // the other calls have the firmware's text in their hands, too
    for (uint64_t request = 0; request < kMailboxRequests; request++) {
        all.whole(request);
        XCTAssertTrue(all.firmware.allWiped(), @"%llu", request);
    }
    Machine changes;                                            // it is new each time, and does not make the kept one new or old
    XCTAssertTrue(changes.whole(21).text == kSettingsFiltered);
    changes.firmware.answers["bootloader_config"] = "TFTP_IP=192.0.2.1";
    XCTAssertTrue(changes.asRoot(21).text == "TFTP_IP=192.0.2.1");
    XCTAssertTrue(changes.whole(21).text == kSettingsFiltered);
    changes.wait(498);                                          // and one for the rest before root's question
    XCTAssertTrue(changes.whole(21).text == kSettingsFiltered);
    changes.wait(1);
    XCTAssertTrue(changes.whole(21).text == "TFTP_IP=hidden");
    changes.firmware.answers["bootloader_config"] = "TFTP_IP=192.0.2.2";
    XCTAssertTrue(changes.asRoot(21).text == "TFTP_IP=192.0.2.2");
    XCTAssertEqual(changes.firmware.questions.load(), 4);
}

/// The flag for "perhaps cut", the line that goes with it, and the firmware's code are as with the filtered text, which has a line for each of the open one's
- (void)testTheOpenTextAtTheCut
{
    const std::string base = kSettings + "\n\n# more\n";
    for (size_t size = base.size(); size <= 240; size++) {
        for (const bool ends : { false, true }) {
            Machine m;
            m.firmware.ends = ends;
            m.firmware.answers["bootloader_config"] = base + std::string(size - base.size(), 'S');
            const Answer open = m.asRoot(21), whole = m.whole(21);
            XCTAssertEqual(open.flags, size >= 227 ? 1u : 0u, @"%zu", size);
            XCTAssertEqual(whole.flags, open.flags | 2, @"%zu", size);
            XCTAssertTrue(open.text == (size >= 227 || size == base.size() ? base.substr(0, base.size() - 1) : base + std::string(size - base.size(), 'S')), @"%zu", size);
            XCTAssertEqual(std::count(open.text.begin(), open.text.end(), '\n'), std::count(whole.text.begin(), whole.text.end(), '\n'));
            XCTAssertEqual(m.asRoot(21, open.text.size()).outcome, Outcome::good);
        }
    }
    Machine odd;
    odd.firmware.answers = { { "bootloader_config", kNotKnown }, { "bootloader_version", "" } };
    odd.firmware.codes = { { "bootloader_config", -1 } };
    const Answer refused = odd.asRoot(21), empty = odd.asRoot(22);
    XCTAssertTrue(refused.outcome == Outcome::good && refused.code == -1 && refused.text == kNotKnown && refused.flags == 0);
    XCTAssertTrue(empty.outcome == Outcome::good && empty.code == 0 && empty.text.empty() && empty.flags == 0);
}

/// Root and others at once, for the same settings: each gets its own, whoever comes first. And root's questions stand in the line and keep the rests like any
- (void)testRootAndOthersAtOnce
{
    for (const uint64_t rootComes : { 0u, 5u, 10u, 15u }) {
        Machine m;
        m.firmware.takes = 10;
        Answer open, whole, refused;
        Crew crew { m.firmware };
        crew.add([&] { m.firmware.passes(rootComes); open = m.asRoot(21); });
        crew.add([&] { m.firmware.passes(7); whole = m.whole(21); });
        crew.add([&] { m.firmware.passes(8); refused = m.open(21); });
        crew.join();
        XCTAssertTrue(open.outcome == Outcome::good && open.text == kSettings && open.flags == 0);
        XCTAssertTrue(whole.outcome == Outcome::good && whole.text == kSettingsFiltered && whole.flags == 2);
        XCTAssertEqual(refused.outcome, Outcome::notPrivileged);
        XCTAssertEqual(m.firmware.questions.load(), 2);
    }
    Machine m;
    m.firmware.takes = 3;
    std::atomic<int> wrong { 0 }, opened { 0 }, filtered { 0 };
    const uint64_t start = m.firmware.now;
    Crew crew { m.firmware };
    for (unsigned t = 0; t < 8; t++) {
        crew.add([&, t] {
            Firmware::isRoot = t < 3;
            for (unsigned i = t; m.firmware.now < start + 20'000; i++) {
                const auto way = i % 3 == 0 ? Machine::Way::open : i % 3 == 1 ? Machine::Way::whole : Machine::Way::read;
                const Answer a = m.get(21, 2048, way);
                if (way == Machine::Way::open && t >= 3) {
                    wrong += a.outcome != Outcome::notPrivileged;
                } else {
                    wrong += a.outcome != Outcome::good || a.text != (way == Machine::Way::open ? kSettings : kSettingsFiltered);
                    (way == Machine::Way::open ? opened : filtered)++;
                }
                m.firmware.passes(1 + i % 5);
            }
        });
    }
    crew.join();
    XCTAssertEqual(wrong.load(), 0);
    XCTAssertTrue(opened > 500 && filtered > 500, @"%d and %d", opened.load(), filtered.load());
    XCTAssertEqual(m.firmware.most.load(), 1);
    XCTAssertLessThanOrEqual(m.firmware.busy.load() * 4, m.firmware.now - start + 12);
    XCTAssertTrue(m.firmware.wrong.empty());
    Machine late;                                               // no longer than any other call
    late.firmware.hiccups["version"] = 4500;
    Answer open;
    uint64_t took = 0;
    Crew two { late.firmware };
    two.add([&] { late.read(19); });
    two.add([&] { late.firmware.passes(1); const uint64_t came = late.firmware.now; open = late.asRoot(21); took = late.firmware.now - came; });
    two.join();
    XCTAssertEqual(open.outcome, Outcome::timeout);
    XCTAssertLessThanOrEqual(took, 5000u);
}

/// What is asked of the firmware for each of the three, and the flags that come back
- (void)testTheFlagForOneStart
{
    XCTAssertTrue(kMailboxTryboot == 5 && kMailboxReadOpen == 4 && kMailboxVersion == 1);
    const struct { uint32_t before; uint64_t wanted; const char *asked; uint32_t after; } all[] = {
        { 0, 2, "r", 0 }, { 1, 2, "r", 1 }, { 0, 0, "r", 0 }, { 1, 1, "r", 1 }, { 0, 1, "r1r", 1 }, { 1, 0, "r0r", 0 },
    };
    for (const auto &one : all) {
        Machine m;
        m.firmware.flags = one.before;
        const auto f = m.tryboot(one.wanted);
        XCTAssertTrue(f.outcome == Outcome::good && f.flags == one.after, @"%u, %llu: %u", one.before, one.wanted, f.flags);
        XCTAssertEqual(m.firmware.flags, one.after);
        const std::string asked = m.flagsAsked();
        XCTAssertTrue(asked == one.asked, @"%u, %llu: %s", one.before, one.wanted, asked.c_str());
        XCTAssertTrue(m.firmware.wrong.empty() && m.firmware.asked.empty());
    }
    Machine m;                                                  // each call asks anew: what somebody else has done to the flag is seen at once
    for (const uint32_t there : { 1u, 0u, 1u, 1u, 0u }) {
        m.firmware.flags = there;
        XCTAssertEqual(m.tryboot(2).flags, there);
        XCTAssertTrue(m.flagsAsked() == "r");
    }
    m.firmware.flags = 1;
    XCTAssertEqual(m.tryboot(0).flags, 0u);
    m.firmware.flags = 1;
    XCTAssertEqual(m.tryboot(0).flags, 0u);
    XCTAssertTrue(m.flagsAsked() == "r0rr0r");
}

/// Nothing but the call itself asks about the flag: not a start, not the other calls, not the end
- (void)testNobodyElseTouchesTheFlag
{
    for (const uint32_t there : { 0u, 1u }) {
        Machine m;
        m.firmware.flags = there;
        m.whole(19);                                            // as the driver's start
        m.answers->boardRevision();
        for (uint64_t request = 0; request < kMailboxRequests; request++) {
            m.asRoot(request);
            m.whole(request);
        }
        m.wait(60'000);
        XCTAssertTrue(m.firmware.flagsAsked.empty() && m.firmware.flags == there);
        XCTAssertEqual(m.tryboot(1).outcome, Outcome::good);
        m.flagsAsked();
        m.wait(60'000);
        for (uint64_t request = 0; request < kMailboxRequests; request++) { m.whole(request); }
        XCTAssertTrue(m.firmware.flagsAsked.empty() && m.firmware.flags == 1);
    }
}

- (void)testTheFlagIsForRootAlone
{
    Machine m;
    for (int i = 0; i < 3; i++) {                               // also right after a call of root's
        for (const uint64_t wanted : { 0ull, 1ull, 2ull, 3ull, 1ull << 32, ~0ull }) {
            XCTAssertEqual(m.tryboot(wanted, false).outcome, Outcome::notPrivileged);
        }
        XCTAssertEqual(m.firmware.questions.load(), i);
        XCTAssertEqual(m.tryboot(2).outcome, Outcome::good);
    }
    m.firmware.plays = [](uint32_t, uint32_t &) { return Outcome::timeout; };
    XCTAssertEqual(m.tryboot(2).outcome, Outcome::timeout);
    XCTAssertEqual(m.tryboot(1, false).outcome, Outcome::notPrivileged);       // the refusal tells nothing of the firmware
    XCTAssertEqual(m.firmware.flags, 0u);
}

- (void)testTheFlagHasThreeValues
{
    Machine m;
    for (const uint64_t wanted : { 3ull, 4ull, 0x80000000ull, 0xffffffffull, 1ull << 32, (1ull << 32) + 1, (1ull << 32) + 2, 1ull << 63, ~0ull }) {
        XCTAssertEqual(m.tryboot(wanted).outcome, Outcome::badArgument, @"%llu", wanted);
    }
    XCTAssertEqual(m.firmware.questions.load(), 0);
}

/// With any flag that is not ours nothing is written, whether ours is on or not; and whoever only reads sees all of them
- (void)testFlagsThatAreNotOurs
{
    for (int bit = 1; bit < 32; bit++) {
        for (const uint32_t ours : { 0u, 1u }) {
            Machine m;
            const uint32_t there = m.firmware.flags = 1u << bit | ours;
            for (const uint64_t wanted : { 0u, 1u }) {
                XCTAssertEqual(m.tryboot(wanted).outcome, Outcome::notPermitted, @"%x", there);
            }
            const auto f = m.tryboot(2);
            XCTAssertTrue(f.outcome == Outcome::good && f.flags == there, @"%x", f.flags);
            XCTAssertTrue(m.flagsAsked() == "rrr" && m.firmware.flags == there);
        }
    }
    Machine all;
    all.firmware.flags = ~0u;
    XCTAssertEqual(all.tryboot(2).flags, ~0u);
    XCTAssertEqual(all.tryboot(0).outcome, Outcome::notPermitted);
}

/// The platform expert's word for an answer without bit 31, and an answer without a value: never "0", at whichever of the questions
- (void)testAnAnswerThatIsNoneForTheFlag
{
    for (const bool isEmpty : { false, true }) {                // empty: bit 31 is there, but the word is what was sent
        for (const uint32_t before : { 0u, 1u }) {
            for (int at = 0; at < 3; at++) {
                Machine m;
                Firmware &f = m.firmware;
                f.flags = before;
                int question = 0;
                f.plays = [&, at](uint32_t tag, uint32_t &word) {
                    if (question++ == at) {
                        if (!isEmpty) { word = 0; return Outcome::unsupported; }     // whatever is there: it is no answer
                        if (tag == 0x00038064) { f.flags = word; }
                        return Outcome::good;
                    }
                    f.flags = tag == 0x00038064 ? word : f.flags;
                    word = f.flags;
                    return Outcome::good;
                };
                const auto given = m.tryboot(1 - before);
                const std::string asked = m.flagsAsked(), whole = before ? "r0r" : "r1r";
                if (isEmpty && at == 1) {                       // to the writing the word is as if it had been answered; what counts is what is read back
                    XCTAssertTrue(given.outcome == Outcome::good && given.flags == 1 - before && asked == whole);
                } else {
                    XCTAssertEqual(given.outcome, Outcome::unsupported, @"%d, %d", isEmpty, at);
                    XCTAssertTrue(asked == whole.substr(0, static_cast<size_t>(at) + 1), @"%s", asked.c_str());
                }
                question = at;
                if (at != 1) { XCTAssertEqual(m.tryboot(2).outcome, Outcome::unsupported); }
                question = 3;
                XCTAssertTrue(m.tryboot(2).flags == f.flags);   // and a refusal is no silence: the next call asks at once
            }
        }
    }
}

/// No answer, to each of the questions: an error, no more questions, and none for five seconds. The firmware may do it all the same, and later
- (void)testNoAnswerIsNotKnown
{
    for (int at = 0; at < 3; at++) {
        for (const bool doesIt : { false, true }) {
            Machine m;
            Firmware &f = m.firmware;
            int question = 0;
            f.plays = [&, at](uint32_t tag, uint32_t &word) {
                const bool isSilent = question++ == at;
                if (tag == 0x00038064 && (!isSilent || doesIt)) { f.flags = word; }
                if (isSilent) { f.passes(500); return Outcome::timeout; }
                word = f.flags;
                return Outcome::good;
            };
            XCTAssertEqual(m.tryboot(1).outcome, Outcome::timeout);
            XCTAssertTrue(m.flagsAsked() == std::string("r1r").substr(0, static_cast<size_t>(at) + 1));
            const uint64_t since = f.now;
            for (const uint64_t wanted : { 0u, 1u, 2u }) { XCTAssertEqual(m.tryboot(wanted).outcome, Outcome::timeout); }
            XCTAssertEqual(m.read(0).outcome, Outcome::timeout);
            m.wait(4849);
            XCTAssertEqual(m.tryboot(2).outcome, Outcome::timeout);
            XCTAssertTrue(m.firmware.flagsAsked.empty() && f.asked.empty());
            m.wait(1);
            const auto after = m.tryboot(2);
            XCTAssertTrue(after.outcome == Outcome::good && after.flags == (at == 2 || (at == 1 && doesIt) ? 1u : 0u));
            XCTAssertEqual(f.now - since, 5000u);
        }
    }
    Machine texts;                                              // and the other way round
    texts.firmware.fails["measure_temp"] = Outcome::timeout;
    XCTAssertEqual(texts.read(0).outcome, Outcome::timeout);
    XCTAssertEqual(texts.tryboot(1).outcome, Outcome::timeout);
    XCTAssertTrue(texts.firmware.flagsAsked.empty());
}

/// What is read back decides, and not what the firmware says to the writing
- (void)testWhatIsReadBack
{
    const struct { uint32_t before; uint64_t wanted; uint32_t says, has; Outcome outcome; } all[] = {
        { 0, 1, 1, 0, Outcome::ioError }, { 1, 0, 0, 1, Outcome::ioError },     // says that it has done it, and has not
        { 0, 1, 1, 3, Outcome::ioError }, { 1, 0, 0, 2, Outcome::ioError }, { 0, 1, 1, 0x80000001, Outcome::ioError },      // more has changed than that
        { 0, 1, 0, 1, Outcome::good }, { 1, 0, 1, 0, Outcome::good }, { 0, 1, 0xffffffff, 1, Outcome::good },
    };
    for (const auto &one : all) {
        Machine m;
        m.firmware.flags = one.before;
        m.firmware.plays = [&](uint32_t tag, uint32_t &word) {
            const bool sets = tag == 0x00038064;
            m.firmware.flags = sets ? one.has : m.firmware.flags;
            word = sets ? one.says : m.firmware.flags;
            return Outcome::good;
        };
        const auto f = m.tryboot(one.wanted);
        XCTAssertEqual(f.outcome, one.outcome, @"%u, %llu, %x", one.before, one.wanted, one.has);
        XCTAssertTrue(f.outcome != Outcome::good || f.flags == one.has);
        XCTAssertTrue(m.flagsAsked() == (one.wanted ? "r1r" : "r0r"));         // once, and not again and again
    }
}

/// The rests, the longest call and the order are those of the texts
- (void)testTheFlagKeepsTheRests
{
    Machine m;
    m.firmware.takes = 10;
    uint64_t begin = m.firmware.now;
    XCTAssertEqual(m.tryboot(1).flags, 1u);
    XCTAssertEqual(m.firmware.now - begin, 10 + 30 + 10 + 30 + 10u);
    XCTAssertEqual(m.read(0).outcome, Outcome::good);
    XCTAssertEqual(m.firmware.now - begin, 90 + 30 + 10u);      // and whoever comes next has one before it, too
    XCTAssertEqual(m.tryboot(2).flags, 1u);
    XCTAssertEqual(m.firmware.now - begin, 130 + 30 + 10u);

    const struct { uint64_t takes; const char *asked; Outcome outcome; uint32_t after; } slow[] = {
        { 600, "r1r", Outcome::good, 1 }, { 625, "r1r", Outcome::good, 1 }, { 626, "r1", Outcome::timeout, 1 }, { 1000, "r1", Outcome::timeout, 1 }, { 1700, "r1", Outcome::timeout, 1 }, { 2000, "r1", Outcome::timeout, 1 },
        { 2001, "r", Outcome::timeout, 0 },                     // nothing is written after the last moment for a question
    };
    for (const auto &one : slow) {
        Machine s;
        s.firmware.takes = one.takes;
        begin = s.firmware.now;
        XCTAssertEqual(s.tryboot(1).outcome, one.outcome, @"%llu ms", one.takes);
        const std::string asked = s.flagsAsked();
        XCTAssertTrue(asked == one.asked && s.firmware.flags == one.after, @"%llu ms: %s", one.takes, asked.c_str());
        XCTAssertLessThanOrEqual(s.firmware.now - begin, 5000 + one.takes);
        s.firmware.takes = 0;
        XCTAssertEqual(s.tryboot(2).outcome, Outcome::good);    // that call has left the line, and it was no silence
    }
}

/// The three questions are one turn: whoever else comes, for the flag or for a text, is heard before them or after them, in the order in which they came
- (void)testTheFlagsQuestionsStayTogether
{
    Machine m;
    m.firmware.takes = 10;
    std::vector<std::string> order;
    std::mutex ordering;
    const auto done = [&](const char *who) { const std::lock_guard<std::mutex> held(ordering); order.push_back(who); };
    Crew crew { m.firmware };
    crew.add([&] { XCTAssertEqual(m.tryboot(1).flags, 1u); done("set"); });
    crew.add([&] { m.firmware.passes(1); XCTAssertEqual(m.read(0).outcome, Outcome::good); done("text"); });
    crew.add([&] { m.firmware.passes(2); XCTAssertEqual(m.tryboot(0).flags, 0u); done("clear"); });
    crew.add([&] { m.firmware.passes(3); XCTAssertEqual(m.tryboot(2).flags, 0u); done("look"); });
    crew.add([&] { m.firmware.passes(4); XCTAssertEqual(m.read(1).outcome, Outcome::good); done("another"); });
    crew.join();
    XCTAssertTrue(order == (std::vector<std::string> { "set", "text", "clear", "look", "another" }));
    std::vector<int> numbers;
    for (const auto &one : m.firmware.flagsAsked) { numbers.push_back(one.number); }
    XCTAssertTrue(numbers == (std::vector<int> { 1, 2, 3, 5, 6, 7, 8 }));
    XCTAssertTrue(m.flagsAsked() == "r1rr0rr");

    Machine table;                                              // a table that is under way lets it go first after the channel that has the turn, with all three of its questions
    table.firmware.takes = 10;
    Crew two { table.firmware };
    two.add([&] { XCTAssertTrue(table.read(18).text == ::table()); });
    two.add([&] { table.firmware.passes(15); XCTAssertEqual(table.tryboot(1).flags, 1u); });
    two.join();
    XCTAssertTrue(table.firmware.flagsAsked.size() == 3 && table.firmware.flagsAsked[0].number == 3 && table.firmware.flagsAsked[2].number == 5);
}

/// Several that want different things at once, for a while, beside others: each gets what it wanted, as nobody comes between, and none is left waiting
- (void)testManyWantTheFlag
{
    Machine m;
    m.firmware.takes = 3;
    std::atomic<int> wrong { 0 }, calls { 0 };
    const uint64_t start = m.firmware.now;
    Crew crew { m.firmware };
    for (unsigned t = 0; t < 8; t++) {
        crew.add([&, t] {
            for (unsigned i = t; m.firmware.now < start + 20'000; i++) {
                if (t < 5) {
                    const uint64_t wanted = i % 3;
                    const auto f = m.tryboot(wanted);
                    wrong += f.outcome != Outcome::good || (wanted < 2 ? f.flags != wanted : f.flags > 1);
                    calls++;
                } else if (t == 5) {
                    wrong += m.tryboot(i % 2, false).outcome != Outcome::notPrivileged;
                } else {
                    wrong += m.read(i % kMailboxRequests).outcome != Outcome::good;
                }
                m.firmware.passes(1 + i % 5);
            }
        });
    }
    crew.join();
    XCTAssertEqual(wrong.load(), 0);
    XCTAssertGreaterThan(calls.load(), 300);
    XCTAssertEqual(m.firmware.most.load(), 1);
    XCTAssertLessThanOrEqual(m.firmware.busy.load() * 4, m.firmware.now - start + 12);
    XCTAssertTrue(m.firmware.wrong.empty());
    const auto &asked = m.firmware.flagsAsked;
    for (size_t i = 0; i < asked.size(); i++) {                 // before what is written and after it stands a question of the same caller's, and nothing else
        if (asked[i].tag == 0x00038064) {
            XCTAssertTrue(i > 0 && i + 1 < asked.size());
            if (i > 0 && i + 1 < asked.size()) {
                XCTAssertTrue(asked[i - 1].number + 1 == asked[i].number && asked[i].number + 1 == asked[i + 1].number);
                XCTAssertTrue(asked[i - 1].by == asked[i].by && asked[i].by == asked[i + 1].by && asked[i - 1].tag == 0x00030064 && asked[i + 1].tag == 0x00030064);
            }
        }
    }
    Machine late;                                               // who waits for its turn for too long gets an error, has written nothing, and leaves the line
    late.firmware.hiccups["version"] = 6000;
    Machine::Flags f { Outcome::good };
    Crew two { late.firmware };
    two.add([&] { late.read(19); });
    two.add([&] { late.firmware.passes(1); f = late.tryboot(1); });
    two.join();
    XCTAssertTrue(f.outcome == Outcome::timeout && late.firmware.flagsAsked.empty());
    XCTAssertEqual(late.tryboot(1).flags, 1u);
}

@end
