//
//  Mailbox.hpp
//  BroadcomBCM2712Mailbox
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The questions to the Raspberry Pi 5's firmware and the answers that are kept, without the kernel, for the unit tests.
//
//  A question is a property message with one tag, 0x00030080: a result code and a text of at most 227 characters, there and back (vcgencmd's source, BSD). The platform
//  expert sends one message at a time and waits up to half a second for the answer. If an earlier question is still without one, it first waits as long for that, so a call can take a second,
//  and holds everybody else's messages up meanwhile. So only the texts below are ever sent, one at a time, not again while the last answer is fresh, and with a rest after each that is
//  three times as long as it took. Callers wait in a queue: first come, first served, and not for longer than kLongestCall. The kernel's locks promise neither, so the only one here is held for moments, never while somebody waits.
//

#ifndef Mailbox_hpp
#define Mailbox_hpp

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "MailboxCalls.h"

namespace Mailbox {

constexpr uint32_t kTextTag = 0x00030080, kRevisionTag = 0x00010002;
constexpr uint32_t kWords = 58;                                 ///< What the platform expert takes in one message
constexpr uint32_t kTextRoom = 4 * (kWords - 1);                ///< After the result code; with the zero at the end
constexpr uint64_t kRestTimes = 3;                              ///< The rest after an answer, in times that it took: a quarter of the mailbox's time at most is ours
// Microseconds, as all times in this file
constexpr uint64_t kShortestRest = 1'000;                       ///< So that whoever waits at the platform expert's lock gets it, however quick the answer was
constexpr uint64_t kLongestRest = 3'000'000;                    ///< Well below kLongestCall: an answer that took very long is no error for the next call
constexpr uint64_t kLongestCall = 5'000'000;                    ///< After a call came: up to then a question may still be put for it, and no longer does it wait
/// For the counts in the registry: under 1, 5, 10 and 30 ms, and the rest
constexpr uint32_t kTimeClasses = 5;
constexpr uint32_t timeClass(uint64_t microseconds) { return microseconds < 1'000 ? 0 : microseconds < 5'000 ? 1 : microseconds < 10'000 ? 2 : microseconds < 30'000 ? 3 : 4; }
constexpr uint64_t kLongestWait = 150'000;                      ///< After a question without an answer: only so much of the rest is waited for

enum class Outcome { good, badArgument, noSpace, unsupported, timeout };

/// By number, as in MailboxCalls.h. All of them only read.
constexpr const char *kTexts[] = {
    "measure_temp", "get_throttled",
    "measure_clock arm", "measure_clock core", "measure_clock h264", "measure_clock isp", "measure_clock v3d", "measure_clock uart", "measure_clock pwm",
    "measure_clock emmc", "measure_clock pixel", "measure_clock vec", "measure_clock hdmi", "measure_clock dpi",
    "measure_volts core", "measure_volts sdram_c", "measure_volts sdram_i", "measure_volts sdram_p",
    "pmic_read_adc", "version", "get_config usb_max_current_enable",
};
static_assert(sizeof(kTexts) / sizeof(kTexts[0]) == kMailboxRequests);

/// The power chip's channels in the firmware's own order, as a Pi gave them. The whole table does not fit into one message.
constexpr const char *kChannels[] = {
    "3V7_WL_SW_A", "3V3_SYS_A", "1V8_SYS_A", "DDR_VDD2_A", "DDR_VDDQ_A", "1V1_SYS_A", "0V8_SW_A", "VDD_CORE_A", "3V3_DAC_A", "3V3_ADC_A", "0V8_AON_A", "HDMI_A",
    "3V7_WL_SW_V", "3V3_SYS_V", "1V8_SYS_V", "DDR_VDD2_V", "DDR_VDDQ_V", "1V1_SYS_V", "0V8_SW_V", "VDD_CORE_V", "3V3_DAC_V", "3V3_ADC_V", "0V8_AON_V", "HDMI_V",
    "EXT5V_V", "BATT_V",
};

/// `Firmware` has ask(tag, words, count), which gives good, timeout or unsupported; microseconds(), which never goes back; sleep(microseconds); a `Lock` with
/// valid(), lock() and unlock(); wait(lock, event, until), which gives the lock back while it sleeps and is false when that time has come; and wake(lock, event).
template <typename Firmware>
class Answers
{
public:
    Firmware firmware;

    bool valid() const { return _lock.valid(); }

    /// What the firmware says, or said a moment ago. Only `good` gives a text, and all of it. The age is in milliseconds.
    Outcome read(uint64_t request, char *text, size_t room, uint32_t &length, int32_t &code, uint64_t &age)
    {
        if (request >= kMailboxRequests) {
            return Outcome::badArgument;
        }
        const uint64_t until = firmware.microseconds() + kLongestCall;
        Kept &kept = _kept[request];
        _lock.lock();
        Outcome outcome = fresh(kept, request, until);
        if (outcome == Outcome::good && kept.length > room) {
            outcome = Outcome::noSpace;
        }
        if (outcome == Outcome::good) {
            memcpy(text, kept.text, kept.length);
            length = kept.length;
            code = kept.code;
            age = (firmware.microseconds() - kept.put) / 1000;
        }
        _lock.unlock();
        return outcome;
    }

    /// The board's revision code; 0 if the firmware does not say. It never changes, so it is asked for until it is known, but not all the time.
    uint32_t boardRevision()
    {
        const uint64_t now = firmware.microseconds();
        _lock.lock();
        const bool asks = _revision == 0 && now >= _revisionFrom;
        if (asks) {
            _revisionFrom = now + kMailboxSilentFor * 1000ull;
        }
        uint32_t revision = _revision;
        _lock.unlock();
        if (asks) {
            uint32_t words[1] = { 0 };
            uint64_t put = 0;
            Turn turn;
            if (ask(now + kLongestCall, turn, false, kRevisionTag, words, 1, put) == Outcome::good) {
                revision = words[0];
                _lock.lock();
                _revision = revision;
                _lock.unlock();
            }
        }
        return revision;
    }

private:
    struct Kept {
        bool asked = false;                                     ///< There is an answer or a refusal
        bool busy = false;                                      ///< Somebody is getting a new one: the rest of this is theirs until then
        Outcome outcome = Outcome::timeout;
        uint64_t put = 0, ended = 0;                            ///< When its (first) question was put, and when all was there
        int32_t code = 0;
        uint32_t length = 0;
        uint32_t next = 0;                                      ///< The table's: the channel with which the next call goes on, if a call's time was over there
        uint32_t silences = 0;                                  ///< The table's: how often the firmware had fallen silent when it was begun
        char text[kMailboxTextLimit];
    };
    struct Turn {
        Turn *next = nullptr;
        bool inLine = false;
    };

    typename Firmware::Lock _lock;                              ///< For all that follows. Held for moments only
    Kept _kept[kMailboxRequests];
    Turn *_first = nullptr;                                     ///< Who has to ask, in their order. The first one has the turn: one question at a time
    uint64_t _restUntil = 0;
    bool _silent = false;                                       ///< The last question got no answer
    uint32_t _silences = 0;                                     ///< How many did not
    uint32_t _revision = 0;
    uint64_t _revisionFrom = 0;                                 ///< Not asked for before that

    /// With the lock: `kept` is as new as promised after this if it says so, and stays that as long as the lock is held. Gives the lock back meanwhile. One caller
    /// asks, and those who want the same wait for that.
    Outcome fresh(Kept &kept, uint64_t request, uint64_t until)
    {
        const bool isTable = request == kMailboxPowerChip;
        for (bool late = false;;) {
            if (kept.asked && firmware.microseconds() - kept.ended < (isTable ? kMailboxPowerChipFreshFor : kMailboxFreshFor) * 1000ull) {
                return kept.outcome;
            }
            if (!kept.busy) {
                break;
            }
            if (late) {
                return Outcome::timeout;
            }
            late = !firmware.wait(_lock, &kept, until);
        }
        kept.busy = true;
        kept.asked = false;
        _lock.unlock();
        kept.code = 0;
        Turn turn;
        const Outcome outcome = isTable ? askTable(until, turn, kept) : askText(until, turn, false, kTexts[request], kept.text, kept.length, kept.code, kept.put);
        _lock.lock();
        if (turn.inLine) {
            leave(turn);
        }
        kept.outcome = outcome;
        kept.ended = firmware.microseconds();
        kept.asked = outcome != Outcome::timeout;               // the rest after it is what holds the next one back
        kept.busy = false;
        firmware.wake(_lock, &kept);
        return outcome;
    }

    /// With the lock. At the end of the line, or `second`: right behind the one who has the turn.
    void join(Turn &turn, bool second)
    {
        Turn **place = &_first;
        for (int before = 0; *place != nullptr && !(second && before == 1); before++) {
            place = &(*place)->next;
        }
        turn.next = *place;
        turn.inLine = true;
        *place = &turn;
    }

    /// With the lock, from wherever in the line
    void leave(Turn &turn)
    {
        const bool hadTheTurn = _first == &turn;
        Turn **place = &_first;
        while (*place != &turn) {
            place = &(*place)->next;
        }
        *place = turn.next;
        turn.inLine = false;
        if (hadTheTurn && _first != nullptr) {
            firmware.wake(_lock, _first);
        }
    }

    /// Each question keeps a processor and everybody else's messages busy until it is answered, or for up to a second. So there is a rest after each, and
    /// a long one after a question without an answer. Who comes after a slow answer waits: one that took 60 ms, because something else had the processor, is no
    /// reason for an error. Who comes after silence does not. `put` is when the question was put, not when its caller came. With `again` the caller has more to ask:
    /// one other then has the turn before it, if any waits.
    Outcome ask(uint64_t until, Turn &turn, bool again, uint32_t tag, uint32_t *words, uint32_t count, uint64_t &put)
    {
        Outcome outcome = Outcome::timeout;
        _lock.lock();
        if (!turn.inLine) {
            join(turn, false);
        }
        for (bool late = false; _first != &turn && !late;) {
            late = !firmware.wait(_lock, &turn, until);
        }
        const uint64_t now = firmware.microseconds(), wait = _restUntil > now ? _restUntil - now : 0;
        if (_first == &turn && now + wait <= until && !(_silent && wait > kLongestWait)) {
            _lock.unlock();
            if (wait != 0) {
                firmware.sleep(wait);
            }
            put = firmware.microseconds();
            outcome = firmware.ask(tag, words, count);
            const uint64_t ended = firmware.microseconds();
            _lock.lock();
            _silent = outcome == Outcome::timeout;
            _silences += _silent;
            const uint64_t rest = kRestTimes * (ended - put);
            _restUntil = ended + (_silent ? kMailboxSilentFor * 1000ull : rest < kShortestRest ? kShortestRest : rest > kLongestRest ? kLongestRest : rest);
        }
        leave(turn);
        if (again && outcome != Outcome::timeout) {
            join(turn, true);
        }
        _lock.unlock();
        return outcome;
    }

    /// `text` must have kTextRoom bytes.
    Outcome askText(uint64_t until, Turn &turn, bool again, const char *question, char *text, uint32_t &length, int32_t &code, uint64_t &put)
    {
        uint32_t words[kWords] = {};
        const size_t size = strlen(question);
        if (size >= kTextRoom) {
            return Outcome::badArgument;
        }
        memcpy(words + 1, question, size);
        if (const Outcome outcome = ask(until, turn, again, kTextTag, words, kWords, put); outcome != Outcome::good) {
            return outcome;
        }
        const char *const answer = reinterpret_cast<const char *>(words + 1);
        size_t end = strnlen(answer, kTextRoom);
        if (end == kTextRoom) {                                 // cut off: more than fits into a message
            return Outcome::unsupported;
        }
        while (end > 0 && answer[end - 1] == '\n') {
            end--;
        }
        memcpy(text, answer, end);
        length = static_cast<uint32_t>(end);
        code = static_cast<int32_t>(words[0]);
        return Outcome::good;
    }

    /// Channel by channel, a line each. To a name that it does not know, the firmware answers with the whole table, cut off. Between two channels one other call
    /// gets the turn if any waits: so nobody waits for the whole table, and the table does not wait for everybody 26 times.
    Outcome askTable(uint64_t until, Turn &turn, Kept &kept)
    {
        constexpr uint32_t channels = sizeof(kChannels) / sizeof(kChannels[0]);
        _lock.lock();
        const uint32_t silences = _silences;
        _lock.unlock();
        // After a silence too it is begun anew: the five seconds without questions would lie between its lines, and the firmware is not slow
        if (kept.next == 0 || kept.silences != silences || firmware.microseconds() - kept.put > 2 * kLongestCall) {
            kept.next = 0;
            kept.length = 0;
            kept.silences = silences;
        }
        for (; kept.next < channels; kept.next++) {
            const char *const channel = kChannels[kept.next];
            char question[40] = "pmic_read_adc ", line[kTextRoom];
            strlcat(question, channel, sizeof(question));
            uint32_t length = 0;
            int32_t code = 0;
            uint64_t put = 0;
            const Outcome outcome = askText(until, turn, kept.next + 1 < channels, question, line, length, code, put);
            if (outcome == Outcome::timeout) {
                return outcome;                                 // the next call goes on here
            }
            if (kept.next == 0) {
                kept.put = put;                                 // the oldest line's
            }
            if (outcome != Outcome::good || code != 0 || !isLineOf(channel, line, length)) {
                continue;
            }
            if (kept.length + 1 + length > sizeof(kept.text)) {
                kept.next = 0;
                return Outcome::unsupported;
            }
            if (kept.length != 0) {
                kept.text[kept.length++] = '\n';
            }
            memcpy(kept.text + kept.length, line, length);
            kept.length += length;
        }
        kept.next = 0;
        return kept.length != 0 ? Outcome::good : Outcome::unsupported;
    }

    /// One line that begins with the channel's name, after spaces.
    static bool isLineOf(const char *channel, const char *line, uint32_t length)
    {
        const size_t size = strlen(channel);
        uint32_t at = 0;
        while (at < length && line[at] == ' ') {
            at++;
        }
        return length - at > size && memcmp(line + at, channel, size) == 0 && line[at + size] == ' ' && memchr(line, '\n', length) == nullptr;
    }
};

} // namespace Mailbox

#endif /* Mailbox_hpp */
