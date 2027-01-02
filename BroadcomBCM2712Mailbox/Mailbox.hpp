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
//  and holds everybody else's messages up meanwhile. So only the texts below and the flag for one start are ever sent, one at a time, not again while the last answer is fresh, and with a rest after each that is
//  three times as long as it took. Callers wait in a queue: first come, first served, and not for longer than kLongestCall. The kernel's locks promise neither, so the only one here is held for moments, never while somebody waits.
//
//  The flag for one start ("tryboot") has two messages of its own, one word there and back: 0x00030064 reads the flags, 0x00038064 sets them. The second is the only one here that changes anything.
//

#ifndef Mailbox_hpp
#define Mailbox_hpp

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "BootloaderFilter.hpp"
#include "MailboxCalls.h"

namespace Mailbox {

constexpr uint32_t kTextTag = 0x00030080, kRevisionTag = 0x00010002;
constexpr uint32_t kFlagsTag = 0x00030064, kSetFlagsTag = 0x00038064;
constexpr uint32_t kTryboot = 1 << 0;                           ///< Of the flags. All others are not ours
/// Put into the question for the flags. The platform expert looks at bit 31 of the message's code and of the length, but does not say how long the answer is: if this comes back, the firmware has given no value
constexpr uint32_t kNoFlags = 0xa5a5a5a5;
constexpr uint32_t kWords = 58;                                 ///< What the platform expert takes in one message
constexpr uint32_t kTextRoom = 4 * (kWords - 1);                ///< After the result code; with the zero at the end
static_assert(filteredLimit(kTextRoom) <= kMailboxTextLimit);   // the filter makes texts longer, but never too long for an app's buffer
constexpr uint64_t kRestTimes = 3;                              ///< The rest after an answer, in times that it took: a quarter of the mailbox's time at most is ours
// Microseconds, as all times in this file
constexpr uint64_t kShortestRest = 1'000;                       ///< So that whoever waits at the platform expert's lock gets it, however quick the answer was
constexpr uint64_t kLongestRest = 3'000'000;                    ///< Well below kLongestCall: an answer that took very long is no error for the next call
constexpr uint64_t kLongestCall = 5'000'000;                    ///< After a call came: up to then a question may still be put for it, and no longer does it wait
/// For the counts in the registry: under 1, 5, 10 and 30 ms, and the rest
constexpr uint32_t kTimeClasses = 5;
constexpr uint32_t timeClass(uint64_t microseconds) { return microseconds < 1'000 ? 0 : microseconds < 5'000 ? 1 : microseconds < 10'000 ? 2 : microseconds < 30'000 ? 3 : 4; }
constexpr uint64_t kLongestWait = 150'000;                      ///< After a question without an answer: only so much of the rest is waited for

enum class Outcome { good, badArgument, noSpace, unsupported, timeout, notPrivileged, notPermitted, ioError };

/// By number, as in MailboxCalls.h. All of them only read.
constexpr const char *kTexts[] = {
    "measure_temp", "get_throttled",
    "measure_clock arm", "measure_clock core", "measure_clock h264", "measure_clock isp", "measure_clock v3d", "measure_clock uart", "measure_clock pwm",
    "measure_clock emmc", "measure_clock pixel", "measure_clock vec", "measure_clock hdmi", "measure_clock dpi",
    "measure_volts core", "measure_volts sdram_c", "measure_volts sdram_i", "measure_volts sdram_p",
    "pmic_read_adc", "version", "get_config usb_max_current_enable",
    "bootloader_config", "bootloader_version",
    "get_config arm_freq", "get_config v3d_freq", "get_config over_voltage_delta", "get_config temp_limit", "get_config force_turbo",
};
static_assert(sizeof(kTexts) / sizeof(kTexts[0]) == kMailboxRequests);

/// The two whose answers can hold what identifies the board or its owner: any program gets them filtered, root alone as they are
constexpr bool isBootloaders(uint64_t request) { return request == kMailboxBootloaderConfig || request == kMailboxBootloaderVersion; }

/// The power chip's channels in the firmware's own order. The whole table does not fit into one message.
constexpr const char *kChannels[] = {
    "3V7_WL_SW_A", "3V3_SYS_A", "1V8_SYS_A", "DDR_VDD2_A", "DDR_VDDQ_A", "1V1_SYS_A", "0V8_SW_A", "VDD_CORE_A", "3V3_DAC_A", "3V3_ADC_A", "0V8_AON_A", "HDMI_A",
    "3V7_WL_SW_V", "3V3_SYS_V", "1V8_SYS_V", "DDR_VDD2_V", "DDR_VDDQ_V", "1V1_SYS_V", "0V8_SW_V", "VDD_CORE_V", "3V3_DAC_V", "3V3_ADC_V", "0V8_AON_V", "HDMI_V",
    "EXT5V_V", "BATT_V",
};

/// `Firmware` has ask(tag, words, count), which gives good, timeout or unsupported; microseconds(), which never goes back; sleep(microseconds); a `Lock` with
/// valid(), lock() and unlock(); wait(lock, event, until), which gives the lock back while it sleeps and is false when that time has come; and wake(lock, event).
/// callerIsRoot() says whether the program whose call this is has the effective user 0, now; wipe(at, size) makes zeros of memory that nobody reads any more.
template <typename Firmware>
class Answers
{
public:
    Firmware firmware;

    bool valid() const { return _lock.valid(); }

    /// What the firmware says, or said a moment ago. Only `good` gives a text, and all of it. The age is in milliseconds. An answer that is perhaps cut is `unsupported`.
    Outcome read(uint64_t request, char *text, size_t room, uint32_t &length, int32_t &code, uint64_t &age)
    {
        uint32_t flags = 0;
        return give(request, false, text, room, length, code, age, flags);
    }

    /// The same, but one that is perhaps cut is `good`, too, and `flags` says so, and whether something is hidden: those of kMailboxReadWhole
    Outcome readWhole(uint64_t request, char *text, size_t room, uint32_t &length, int32_t &code, uint64_t &age, uint32_t &flags)
    {
        return give(request, true, text, room, length, code, age, flags);
    }

    /// The bootloader's settings or version as the firmware gives them, for root alone. Each call is looked at, and before anything is asked: a program can open its
    /// connection as root and then give its rights up. The text goes from the message straight to the caller. It is never in `_kept`, so no other call can come upon it, and each call has a question of its own
    Outcome readOpen(uint64_t request, char *text, size_t room, uint32_t &length, int32_t &code, uint64_t &age, uint32_t &flags)
    {
        if (!firmware.callerIsRoot()) {
            return Outcome::notPrivileged;
        }
        if (!isBootloaders(request)) {
            return Outcome::badArgument;
        }
        Message message(firmware);
        Turn turn;
        uint64_t put = 0;
        if (const Outcome outcome = askMessage(firmware.microseconds() + kLongestCall, turn, false, kTexts[request], message, put); outcome != Outcome::good) {
            return outcome;
        }
        if (message.length > room) {
            return Outcome::noSpace;
        }
        memcpy(text, message.text(), message.length);
        length = static_cast<uint32_t>(message.length);
        code = message.code();
        flags = message.isCut ? kMailboxPerhapsCut : 0;
        age = (firmware.microseconds() - put) / 1000;
        return Outcome::good;
    }

    /// The firmware's flag for one start, for root alone: 0 takes it away, 1 sets it, 2 only reads. `flags` are the firmware's own after that, all of them. Reading, writing and reading back are done in one turn, so that nobody's
    /// question comes between. Nothing is kept. After `timeout` nobody knows whether it was done
    Outcome tryboot(uint64_t wanted, uint32_t &flags)
    {
        if (!firmware.callerIsRoot()) {
            return Outcome::notPrivileged;
        }
        if (wanted > 2) {
            return Outcome::badArgument;
        }
        const uint64_t until = firmware.microseconds() + kLongestCall;
        Turn turn;
        turn.keeps = true;
        uint32_t now = 0;
        Outcome outcome = askFlags(until, turn, now);
        if (outcome == Outcome::good && wanted != 2) {
            if ((now & ~kTryboot) != 0) {
                outcome = Outcome::notPermitted;
            } else if (now != wanted) {
                uint32_t words[1] = { static_cast<uint32_t>(wanted) };
                uint64_t put = 0;
                outcome = ask(until, turn, false, kSetFlagsTag, words, 1, put);
                if (outcome == Outcome::good) {
                    outcome = askFlags(until, turn, now);       // what the firmware says to the writing is not looked at
                }
                if (outcome == Outcome::good && now != wanted) {
                    outcome = Outcome::ioError;
                }
            }
        }
        _lock.lock();
        leave(turn);
        _lock.unlock();
        if (outcome == Outcome::good) {
            flags = now;
        }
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
        uint32_t flags = 0;                                     ///< Those of kMailboxReadWhole
        uint32_t next = 0;                                      ///< The table's: the channel with which the next call goes on, if a call's time was over there
        uint32_t silences = 0;                                  ///< The table's: how often the firmware had fallen silent when it was begun
        char text[kMailboxTextLimit];
    };
    /// A question with its answer, as the firmware gives it: unfiltered. However its owner is left, nothing of it stays in the memory that it had
    struct Message {
        Firmware &firmware;
        uint32_t words[kWords] = {};
        size_t length = 0;                                      ///< The answer's, without half a line at the cut and without newlines at the end
        bool isCut = false;

        explicit Message(Firmware &asked) : firmware(asked) {}
        Message(const Message &) = delete;
        Message &operator=(const Message &) = delete;
        ~Message() { firmware.wipe(words, sizeof(words)); }

        int32_t code() const { return static_cast<int32_t>(words[0]); }
        const char *text() const { return reinterpret_cast<const char *>(words + 1); }
    };
    struct Turn {
        Turn *next = nullptr;
        bool inLine = false;
        bool keeps = false;                                     ///< From one question to the next: its owner leaves the line itself
    };

    typename Firmware::Lock _lock;                              ///< For all that follows. Held for moments only
    Kept _kept[kMailboxRequests];
    Turn *_first = nullptr;                                     ///< Who has to ask, in their order. The first one has the turn: one question at a time
    uint64_t _restUntil = 0;
    bool _silent = false;                                       ///< The last question got no answer
    uint32_t _silences = 0;                                     ///< How many did not
    uint32_t _revision = 0;
    uint64_t _revisionFrom = 0;                                 ///< Not asked for before that

    Outcome give(uint64_t request, bool takesCut, char *text, size_t room, uint32_t &length, int32_t &code, uint64_t &age, uint32_t &flags)
    {
        if (request >= kMailboxRequests) {
            return Outcome::badArgument;
        }
        const uint64_t until = firmware.microseconds() + kLongestCall;
        Kept &kept = _kept[request];
        _lock.lock();
        Outcome outcome = fresh(kept, request, until);
        if (outcome == Outcome::good && !takesCut && (kept.flags & kMailboxPerhapsCut) != 0) {
            outcome = Outcome::unsupported;
        }
        if (outcome == Outcome::good && kept.length > room) {
            outcome = Outcome::noSpace;
        }
        if (outcome == Outcome::good) {
            memcpy(text, kept.text, kept.length);
            length = kept.length;
            code = kept.code;
            flags = kept.flags;
            age = (firmware.microseconds() - kept.put) / 1000;
        }
        _lock.unlock();
        return outcome;
    }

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
        kept.flags = 0;
        Turn turn;
        const Outcome outcome = isTable ? askTable(until, turn, kept) : askText(until, turn, false, request, kTexts[request], kept.text, sizeof(kept.text), kept.length, kept.code, kept.put, kept.flags);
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
        if (turn.keeps) {
            _lock.unlock();
            return outcome;
        }
        leave(turn);
        if (again && outcome != Outcome::timeout) {
            join(turn, true);
        }
        _lock.unlock();
        return outcome;
    }

    Outcome askFlags(uint64_t until, Turn &turn, uint32_t &flags)
    {
        uint32_t words[1] = { kNoFlags };
        uint64_t put = 0;
        const Outcome outcome = ask(until, turn, false, kFlagsTag, words, 1, put);
        if (outcome != Outcome::good) {
            return outcome;
        }
        if (words[0] == kNoFlags) {
            return Outcome::unsupported;
        }
        flags = words[0];
        return Outcome::good;
    }

    /// Only `good` has a text
    Outcome askMessage(uint64_t until, Turn &turn, bool again, const char *question, Message &message, uint64_t &put)
    {
        const size_t size = strlen(question);
        if (size >= kTextRoom) {
            return Outcome::badArgument;
        }
        memcpy(message.words + 1, question, size);
        if (const Outcome outcome = ask(until, turn, again, kTextTag, message.words, kWords, put); outcome != Outcome::good) {
            return outcome;
        }
        const char *const answer = message.text();
        size_t end = strnlen(answer, kTextRoom - 1);            // the last byte is the zero's; if something else is there, it is not the text's
        const bool isCut = end == kTextRoom - 1;                // all the room is taken, also by newlines: so before any of them goes
        while (isCut && end > 0 && answer[end - 1] != '\n') {   // half a line can say something else than the whole one
            end--;
        }
        while (end > 0 && answer[end - 1] == '\n') {
            end--;
        }
        message.length = end;
        message.isCut = isCut;
        return Outcome::good;
    }

    /// `text` has `room` bytes. What only root may see is hidden before anything is written there
    Outcome askText(uint64_t until, Turn &turn, bool again, uint64_t request, const char *question, char *text, size_t room, uint32_t &length, int32_t &code, uint64_t &put, uint32_t &flags)
    {
        Message message(firmware);
        if (const Outcome outcome = askMessage(until, turn, again, question, message, put); outcome != Outcome::good) {
            return outcome;
        }
        Filtered filtered { text, room };
        if (isBootloaders(request)) {
            filter(message.text(), message.length, request == kMailboxBootloaderVersion, filtered);
        } else {
            filtered.adds(message.text(), message.length);
        }
        if (filtered.isFull) {
            return Outcome::unsupported;
        }
        length = static_cast<uint32_t>(filtered.length);
        code = message.code();
        flags = (message.isCut ? kMailboxPerhapsCut : 0) | (filtered.hides ? kMailboxSomethingHidden : 0);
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
            uint32_t length = 0, flags = 0;
            int32_t code = 0;
            uint64_t put = 0;
            const Outcome outcome = askText(until, turn, kept.next + 1 < channels, kMailboxPowerChip, question, line, sizeof(line), length, code, put, flags);
            if (outcome == Outcome::timeout) {
                return outcome;                                 // the next call goes on here
            }
            if (kept.next == 0) {
                kept.put = put;                                 // the oldest line's
            }
            if (outcome != Outcome::good || code != 0 || flags != 0 || !isLineOf(channel, line, length)) {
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
