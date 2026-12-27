//
//  MailboxTests.mm
//  BroadcomBCM2712Mailbox
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Mailbox.hpp against a firmware that answers with the bytes that vcgencmd printed on a Raspberry Pi 5 under Linux. The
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
    std::vector<std::string> wrong;                             ///< What a firmware must never see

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
            return all;                                         // as recorded for a channel that does not exist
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
        if (tag != 0x00030080 || count != 58 || words[0] != 0) {
            wrong.push_back("tag, count or first word");
            return Outcome::unsupported;
        }
        const char *text = reinterpret_cast<const char *>(words + 1);
        if (strnlen(text, 228) == 228) { wrong.push_back("a question without an end"); return Outcome::unsupported; }
        const std::string question = text;
        asked.push_back(question);
        if (const auto found = hiccups.find(question); found != hiccups.end()) {
            passes(found->second);
            busy += found->second;
            hiccups.erase(found);
        }
        if (const auto found = fails.find(question); found != fails.end()) {
            return found->second;
        }
        int32_t code = 0;
        const std::string answer = answerTo(question, code);
        if (const auto found = codes.find(question); found != codes.end()) { code = found->second; }
        words[0] = static_cast<uint32_t>(code);
        memset(words + 1, 0xee, 228);                           // what is after the answer's end is anything
        memcpy(words + 1, answer.data(), std::min<size_t>(answer.size(), 228));
        if (answer.size() < 228) { reinterpret_cast<char *>(words + 1)[answer.size()] = 0; }
        return Outcome::good;
    }
};

struct Answer {
    Outcome outcome;
    std::string text;
    int32_t code = 77;
    uint64_t age = 77;
};

struct Machine {
    std::unique_ptr<Mailbox::Answers<Firmware>> answers = std::make_unique<Mailbox::Answers<Firmware>>();
    Firmware &firmware = answers->firmware;

    Answer read(uint64_t request, size_t room = 2048)
    {
        std::vector<char> buffer(room + 16, 0x55);
        uint32_t length = 7777;
        Answer a;
        a.outcome = answers->read(request, buffer.data(), room, length, a.code, a.age);
        const size_t used = a.outcome == Outcome::good ? length : 0;
        XCTAssertLessThanOrEqual(used, room);
        if (a.outcome != Outcome::good) {
            XCTAssertTrue(length == 7777 && a.code == 77 && a.age == 77);       // an error leaves no trace
        }
        for (size_t i = used; i < buffer.size(); i++) {
            XCTAssertEqual(buffer[i], 0x55);
        }
        a.text.assign(buffer.data(), used);
        return a;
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
    };
    for (const auto &one : all) {
        Machine m;
        const Answer a = m.read(one.request);
        XCTAssertEqual(a.outcome, Outcome::good);
        XCTAssertTrue(a.text == one.answer, @"%llu: %s", one.request, a.text.c_str());
        XCTAssertEqual(a.code, 0);
        XCTAssertTrue(m.firmware.asked == std::vector<std::string> { one.question });
        XCTAssertTrue(m.firmware.wrong.empty());
    }
    Machine m;
    for (uint64_t none : { 21ull, 22ull, 1ull << 32, ~0ull }) {
        XCTAssertEqual(m.read(none).outcome, Outcome::badArgument);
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
    for (uint64_t request = 0; request < 21; request++) {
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
    XCTAssertEqual(m.read(14).text.size(), 227u);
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
    for (uint64_t request = 0; request < 21; request++) {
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
    for (uint64_t request = 0; request < 21; request++) {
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
    for (uint64_t request = 0; request < 21; request++) {
        m.read(request);                                        // the questions are known to work
    }
    m.wait(1000);
    const int before = m.firmware.questions;
    for (const char *question : { "measure_temp", "get_throttled", "version", "get_config usb_max_current_enable", "pmic_read_adc 3V7_WL_SW_A" }) {
        m.firmware.fails[question] = Outcome::timeout;
    }
    for (const char *what : { "clock arm", "clock core", "clock h264", "clock isp", "clock v3d", "clock uart", "clock pwm", "clock emmc", "clock pixel", "clock vec", "clock hdmi", "clock dpi",
             "volts core", "volts sdram_c", "volts sdram_i", "volts sdram_p" }) {
        m.firmware.fails[std::string("measure_") + what] = Outcome::timeout;
    }
    m.firmware.takes = 500;
    std::atomic<int> others { 0 };
    Crew crew { m.firmware };
    for (uint64_t request = 0; request < 21; request++) {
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
            const Outcome outcome = m.read(static_cast<uint64_t>(i) % 21).outcome;
            good += outcome == Outcome::good;
            late += outcome == Outcome::timeout;
            tables += outcome == Outcome::timeout && i % 21 == 18;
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
    for (uint64_t request = 0; request < 21; request++) {
        quick.read(request);
    }
    XCTAssertEqual(quick.firmware.slept.load(), 45u);           // but for a millisecond each, in which others get to the platform expert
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
        for (uint64_t t = 0; t < 21; t++) {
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
        std::atomic<int> good[21] = {}, late[21] = {};
        std::atomic<uint64_t> longest { 0 };
        Crew crew { m.firmware };
        for (uint64_t request = 0; request < 21; request++) {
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
        for (int request = 0; request < 21; request++) {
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
                const uint64_t request = i % 21;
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
    XCTAssertLessThanOrEqual(m.firmware.questions.load(), static_cast<int>(20 * (passed / 500 + 1) + 26 * (passed / 1000 + 1)));
    XCTAssertTrue(m.firmware.wrong.empty());
}

@end
