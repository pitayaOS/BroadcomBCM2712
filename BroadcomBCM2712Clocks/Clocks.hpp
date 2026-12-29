//
//  Clocks.hpp
//  BroadcomBCM2712Clocks
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  When the Raspberry Pi 5's firmware is asked for the full clocks, and when not, without the kernel, for the unit tests.
//
//  A look asks two short questions: whether the firmware slows the board down, and which rate it names for ARM. Measuring a clock takes the firmware about 11 ms, and
//  the platform expert waits for it on the processor, so that is done seldom: when one of the two short answers has changed, and otherwise
//  after pauses that grow from 15 seconds to 5 minutes. That is 2 questions of about 1.3 ms in 15 s and 23 ms in 5 minutes: 0.025 % of one core. If the answers change all the time
//  or take long, looks and measurements become rarer, so that it stays at 0.05 %.
//
//  Only one tag that changes something is used here, 0x00038002, set a clock's rate, and for two purposes: to the largest rate that the firmware has named itself, and at the driver's
//  end to the smallest. Without `wanted` neither is sent. Heat and low voltage are the firmware's business: while it slows the board down, and for a while after, nothing is asked for.
//  The firmware's bits for "since the board's start" stay set, so only the first short slowdown shows in them. Once one is set, every later fall
//  of the clock is treated as a slowdown, too: the driver waits before it asks again.
//

#ifndef Clocks_hpp
#define Clocks_hpp

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifdef KERNEL
#include <libkern/libkern.h>
#else
#include <stdio.h>
#endif

namespace Clocks {

// The tags, from the firmware's wiki
constexpr uint32_t kRateTag = 0x00030002, kLargestTag = 0x00030004, kTemperatureTag = 0x00030006, kSmallestTag = 0x00030007, kMeasureTag = 0x00030047, kTextTag = 0x00030080;
constexpr uint32_t kSetTag = 0x00038002;                        ///< Clock, rate, and whether to leave the other settings of the turbo alone
constexpr uint32_t kArm = 3, kCore = 4;                         ///< The firmware's numbers
constexpr uint32_t kTextWords = 58;                             ///< A result code and a text, as BroadcomBCM2712Mailbox sends them

constexpr uint32_t kMHz = 1'000'000;
constexpr uint32_t kLeastRate = 100 * kMHz, kMostRate = 4'000 * kMHz;     ///< What is believed of a clock: the Pi 5's are 500 to 2400 MHz, a little more if somebody overclocks
constexpr uint32_t margin(uint32_t rate) { return rate / 50; }  ///< 2 %: 2400 MHz are measured as 2400.03

// Microseconds, as all times in this file
constexpr uint64_t kSecond = 1'000'000, kMinute = 60 * kSecond;
constexpr uint64_t kPause = 15 * kSecond;                       ///< Between two looks
constexpr uint64_t kShortPause = 4 * kSecond;                   ///< The same after a request, and in the last minute before one that has waited for calm: a short low voltage is to be seen
constexpr uint32_t kShortPauses = 3;                            ///< So many after a request
constexpr uint64_t kLongestPause = 15 * kMinute;                ///< Between two looks at a firmware that is silent or slow
constexpr uint64_t kAtOnce = 500'000;                           ///< So long may all questions take together. What is more is paid for with a pause
constexpr uint64_t kTimesPause = 2000;                          ///< this many times as long: 0.05 % of a core. Time that passes pays as well
constexpr uint64_t kFirstMeasure = 15 * kSecond, kLongestMeasure = 5 * kMinute;      ///< Between two measurements when nothing has changed: twice as long each time
constexpr uint64_t kSettles = 5 * kSecond;                      ///< After a request for ARM: so long the core clock may take to follow
constexpr uint64_t kFirstAgain = 15 * kSecond;                  ///< Before a clock that has fallen is asked for again: twice as long each time
constexpr uint32_t kTries = 4;                                  ///< So often in a row
constexpr uint64_t kFirstCalm = kMinute, kLongestCalm = 16 * kMinute;     ///< So long after heat or low voltage nothing is asked for: twice as long each time
constexpr uint64_t kForgets = 60 * kMinute;                     ///< After so long without trouble all these begin anew
constexpr uint64_t kRestTimes = 3, kShortestRest = 1'000, kLongestRest = kSecond;    ///< After each question others get to the platform expert, as in BroadcomBCM2712Mailbox
constexpr uint32_t kLines = 4;                                  ///< Lines in the log about changes that are not ours, and one more every 5 minutes
constexpr uint64_t kNextLine = 5 * kMinute;

/// What the boot argument bcm2712-full-clocks says, if it is there at all: 0 leaves the clocks as they are. Without it, and with any other number, the full clocks are wanted
constexpr bool isWanted(bool isGiven, uint32_t number) { return !isGiven || number != 0; }

enum class Outcome { good, timeout, unsupported };

enum class State { begins, reads, holds, waits, slowed, leftAlone, notBelieved, noThrottling, notMeasured, onlyArm, silent, noWay };

constexpr const char *kStates[] = {
    "not looked yet", "only reads", "full clocks", "asked, waits", "slowed down by the firmware", "left alone: the firmware does not keep the rate", "nothing asked: the firmware's rates are not believable",
    "nothing asked: the firmware does not say if it slows down", "nothing asked: the clock cannot be measured", "full clock for ARM, core is not known", "the firmware does not answer",
    "nothing asked: no question reaches the firmware",
};

/// Rates in Hz; 0 is not known
struct Clock {
    uint32_t number;
    const char *name;
    uint32_t smallest = 0, largest = 0;                         ///< As the firmware names them
    uint32_t asked = 0, measured = 0;                           ///< The last ones
    uint32_t said = 0;                                          ///< The one last in the log
    uint32_t requests = 0;
    uint32_t tries = 0;                                         ///< How often it was asked for again in a row, without a reason that the firmware named
    uint64_t askedAt = 0;
    uint64_t fellAt = 0;                                        ///< When it was first measured too low, after the last request if there was one; 0: it is not
    bool explained = false;                                     ///< Heat or low voltage may have taken it down: asking again is no try
    bool leftAlone = false;                                     ///< For good

    bool isBelievable() const { return smallest >= kLeastRate && largest >= smallest && largest <= kMostRate; }
};

/// THE RULE: which rate a clock should have, one of the two that the firmware names. A later rule that goes by the load decides here, and only here.
constexpr uint32_t rateFor(const Clock &clock) { return clock.largest; }

inline bool isBelow(const Clock &clock) { return clock.measured != 0 && clock.measured < rateFor(clock) - margin(rateFor(clock)); }

/// "throttled=0x50000": false if it is anything else
inline bool parseThrottled(const char *text, uint32_t &value)
{
    constexpr char begin[] = "throttled=0x";
    if (strncmp(text, begin, sizeof(begin) - 1) != 0) {
        return false;
    }
    uint32_t v = 0;
    int digits = 0;
    for (text += sizeof(begin) - 1; *text != 0 && *text != '\n'; text++, digits++) {
        const char c = *text;
        const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0 || digits == 8) {
            return false;
        }
        v = v << 4 | static_cast<uint32_t>(digit);
    }
    value = v;
    return digits != 0;
}

/// For the registry
struct Shown {
    State state = State::begins;
    uint32_t temperature = 0;                                   ///< Thousandths of a degree
    uint32_t throttled = 0;                                     ///< Bits 0 to 3 now, 16 to 19 since the board's start
    uint64_t requests = 0, again = 0, slowdowns = 0;
    uint64_t looks = 0, lastLook = 0, lastMeasured = 0;
    uint64_t questions = 0, silences = 0, all = 0, longest = 0;
};

struct Line { char text[200]; };

/// What bits 0 to 3 say, in words
inline Line reasons(uint32_t bits)
{
    static constexpr const char *names[] = { "low voltage", "ARM limited", "throttled", "soft temperature limit" };
    Line line = {};
    for (uint32_t i = 0; i < 4; i++) {
        if ((bits >> i & 1) != 0) {
            strlcat(line.text, line.text[0] != 0 ? ", " : "", sizeof(line.text));
            strlcat(line.text, names[i], sizeof(line.text));
        }
    }
    return line;
}

/// `Firmware` has ask(tag, words, count), which gives good, timeout or unsupported; microseconds(), which never goes back; sleep(microseconds); ending(), true once the driver
/// ends; and log(text) and detail(text), a line each, the second only for who wants to know everything.
template <typename Firmware>
class Keeper
{
public:
    Firmware firmware;
    Shown shown;

    explicit Keeper(bool wanted) : _wanted(wanted) {}

    const Clock &arm() const { return _arm; }
    const Clock &core() const { return _core; }

    /// One look, by one thread at a time. Gives the pause until the next. It may take as long as the firmware lets it.
    uint64_t look()
    {
        const uint64_t began = firmware.microseconds();
        const uint64_t paid = (began - _owedAt) / kTimesPause;
        _owed -= paid < _owed ? paid : _owed;
        _owedAt = began;
        _fresh = _closely = false;
        const bool answers = examine();
        if (firmware.ending()) {
            return kPause;
        }
        shown.looks++;
        shown.lastLook = began;
        _silent = !answers;
        if (_silent) {
            shown.state = State::silent;
            _changed = true;
            _heard = false;
        }
        tell();
        if (_silent) {
            if (began - _lastSilence >= kForgets) {             // not at the first answer: one that falls silent again and again would cost 0.5 s each time
                _silentLooks = 0;
            }
            _lastSilence = began;
            const uint64_t pause = kPause << _silentLooks;
            _silentLooks += pause < kLongestPause;
            return pause < kLongestPause ? pause : kLongestPause;
        }
        if (_shortPauses != 0) {
            _shortPauses--;
            _closely = true;
        }
        const uint64_t pause = _owed > kAtOnce ? (_owed - kAtOnce) * kTimesPause : 0, least = _closely ? kShortPause : kPause;
        return pause < least ? least : pause < kLongestPause ? pause : kLongestPause;
    }

    /// At the driver's end, after the last look: the clocks that were asked for go back to the smallest rate, as they would be without the driver. The
    /// firmware's own heat protection does not need that, and a firmware that is silent is not asked.
    void giveBack()
    {
        if (_arm.requests + _core.requests == 0) {
            return;
        }
        _givesBack = true;
        if (_silent) {
            say("ended: the firmware does not answer, the clocks stay as they are");
            return;
        }
        Clock *const both[] = { &_core, &_arm };                // a refusal of one says nothing about the other
        for (Clock *clock : both) {
            if (clock->requests == 0 || !rested()) {
                continue;
            }
            uint32_t words[3] = { clock->number, clock->smallest, 0 };
            clock->asked = clock->smallest;
            const Outcome outcome = put(kSetTag, words, 3);
            if (outcome == Outcome::good) {
                say("ended: %s asked for %u MHz, its smallest rate", clock->name, inMHz(clock->smallest));
            } else {
                say("ended: the firmware did not take %s's smallest rate, %u MHz: %s", clock->name, inMHz(clock->smallest), outcome == Outcome::timeout ? "no answer, nothing more is asked" : "refused");
            }
            if (outcome == Outcome::timeout) {
                return;
            }
        }
    }

private:
    enum class Step { holds, waits, asks, leftAlone };

    const bool _wanted;
    Clock _arm { kArm, "ARM" }, _core { kCore, "core" };
    bool _reached = false;                                      ///< A question has come through: answered, or left without an answer
    bool _started = false;                                      ///< The first line is in the log
    uint32_t _named = 0;                                        ///< ARM's rate as the short question gives it: the one last asked for, by whomever
    bool _throttledKnown = false;
    bool _heard = false;                                        ///< The look before has heard about throttling, too,
    uint64_t _heardSince = 0;                                   ///< and all since then
    bool _slow = false;                                         ///< The firmware slows the board down, or did a moment ago
    uint64_t _lastSlow = 0, _calm = 0;
    uint64_t _trouble = 0;                                      ///< When something last went otherwise than wished
    bool _fresh = false;                                        ///< Measured in this look
    bool _changed = false;                                      ///< Something is different: worth a measurement before its time
    uint64_t _measureFrom = 0, _measurePause = kFirstMeasure;
    bool _closely = false;                                      ///< The next look comes soon
    uint32_t _shortPauses = 0;
    bool _silent = false;
    uint32_t _silentLooks = 0;
    uint64_t _lastSilence = 0;
    bool _givesBack = false;
    uint64_t _owed = 0, _owedAt = 0;                            ///< What the answered questions took, less what has been paid for
    uint64_t _restUntil = 0;
    bool _saidSlow = false, _saidSilent = false;
    uint32_t _saidOnce = 0;                                     ///< A bit for each state
    uint32_t _lines = kLines;
    uint64_t _lineAt = 0;

    static constexpr uint32_t inMHz(uint32_t rate) { return rate / kMHz + (rate % kMHz >= kMHz / 2); }

    // MARK: Questions

    /// The rest after the last question is over. False: the driver ends, nothing more is to be asked.
    bool rested()
    {
        const uint64_t time = firmware.microseconds();
        if (_restUntil > time) {
            firmware.sleep(_restUntil - time);
        }
        return !firmware.ending() || _givesBack;
    }

    Outcome question(uint32_t tag, uint32_t *words, uint32_t count) { return rested() ? put(tag, words, count) : Outcome::timeout; }

    Outcome put(uint32_t tag, uint32_t *words, uint32_t count)
    {
        const uint64_t began = firmware.microseconds();
        const Outcome outcome = firmware.ask(tag, words, count);
        const uint64_t ended = firmware.microseconds(), took = ended - began, rest = kRestTimes * took;
        shown.questions++;
        shown.silences += outcome == Outcome::timeout;
        shown.all += took;
        shown.longest = took > shown.longest ? took : shown.longest;
        if (!_reached && outcome != Outcome::unsupported) {
            _reached = true;
            _measureFrom = 0;                                   // what was refused before is asked again at once
        }
        _owed += outcome != Outcome::timeout ? took : 0;        // silence has pauses of its own
        _restUntil = ended + (rest < kShortestRest ? kShortestRest : rest > kLongestRest ? kLongestRest : rest);
        return outcome;
    }

    /// A question about one thing, with one number as the answer: 0 if the firmware refuses it or speaks of something else. False: no answer.
    /// An answer repeats what was asked about, except a measurement's: the firmware has 0 there, whichever clock it was.
    bool number(uint32_t tag, uint32_t about, uint32_t &value)
    {
        uint32_t words[2] = { about, 0 };
        const Outcome outcome = question(tag, words, 2);
        value = outcome == Outcome::good && (words[0] == about || (tag == kMeasureTag && words[0] == 0)) ? words[1] : 0;
        return outcome != Outcome::timeout;
    }

    bool readRange(Clock &clock) { return number(kLargestTag, clock.number, clock.largest) && number(kSmallestTag, clock.number, clock.smallest); }

    bool measure()
    {
        if (!number(kTemperatureTag, 0, shown.temperature) || !number(kMeasureTag, kArm, _arm.measured) || !number(kMeasureTag, kCore, _core.measured)) {
            return false;
        }
        _fresh = true;
        _changed = false;
        shown.lastMeasured = firmware.microseconds();
        Clock *const both[] = { &_arm, &_core };
        for (Clock *clock : both) {
            clock->fellAt = !isBelow(*clock) ? 0 : clock->fellAt != 0 ? clock->fellAt : shown.lastMeasured;
        }
        _measureFrom = shown.lastMeasured + _measurePause;
        _measurePause = 2 * _measurePause < kLongestMeasure ? 2 * _measurePause : kLongestMeasure;
        firmware.detail(line().text);
        return true;
    }

    /// Bits: 0 low voltage, 1 ARM's rate limited, 2 throttled, 3 soft limit of the temperature; the same from 16 on for what has been since the board's start.
    bool readThrottled()
    {
        uint32_t words[kTextWords + 1] = {}, value = 0;         // one more, which stays 0, so that the text has an end
        strlcpy(reinterpret_cast<char *>(words + 1), "get_throttled", 4 * (kTextWords - 1));
        const Outcome outcome = question(kTextTag, words, kTextWords);
        if (outcome == Outcome::timeout) {
            return false;
        }
        _throttledKnown = outcome == Outcome::good && words[0] == 0 && parseThrottled(reinterpret_cast<const char *>(words + 1), value);
        if (!_throttledKnown) {
            _heard = false;
            return true;
        }
        const uint64_t time = firmware.microseconds();
        const bool missed = !_heard;
        _heard = true;
        const uint32_t before = shown.throttled;
        const bool is = (value & 0xf) != 0, was = (before & 0xf) != 0;
        const bool begins = !was && (is || (value >> 16 & ~(before >> 16) & 0xf) != 0);     // or it came and went between two looks
        _changed = _changed || value != before;
        shown.throttled = value;
        if (!_slow && time - _trouble >= kForgets) {            // not while it lasts: the firmware may not have said anything for an hour
            _calm = 0;
            _arm.tries = _core.tries = 0;
        }
        if (begins) {
            shown.slowdowns++;
            if (!_slow) {
                _slow = true;
                _calm = _calm == 0 ? kFirstCalm : 2 * _calm < kLongestCalm ? 2 * _calm : kLongestCalm;
            }
        }
        if (is || was || begins || (_slow && missed)) {         // the first look that finds it over, too: it may have ended just before. And who has not heard for a while does not know
            _lastSlow = _trouble = time;
        }
        _heardSince = missed ? time : _heardSince;
        if (_slow && time - _lastSlow >= _calm) {
            _slow = false;
            _arm.explained = _core.explained = true;
            _changed = true;
        }
        return true;
    }

    // MARK: A look

    /// False: no answer
    bool examine()
    {
        uint32_t named = 0;
        if (!readThrottled()) {
            return false;
        }
        const bool due = firmware.microseconds() >= _measureFrom;
        if (due && ((!_arm.isBelievable() && !readRange(_arm)) || (!_core.isBelievable() && !readRange(_core)))) {
            return false;                                       // one that is not believable is read again with each measurement: it may have been a refusal for the moment
        }
        if (!number(kRateTag, kArm, named)) {
            return false;
        }
        if (named != _named) {
            _named = named;
            _changed = true;
        }
        if ((due || (_changed && _owed < kAtOnce / 2)) && !measure()) {     // answers that change all the time are no reason to measure each time
            return false;
        }
        if (!_reached) {
            return noWay();
        }
        if (!_started) {
            sayStart();
        }
        if (!_wanted) {
            shown.state = State::reads;
            return true;
        }
        return decide();
    }

    /// Every question so far was refused: a kernel without the function does that. Asked again with each look
    bool noWay()
    {
        shown.state = State::noWay;
        const uint32_t bit = 1u << static_cast<uint32_t>(State::noWay);
        if ((_saidOnce & bit) == 0) {
            _saidOnce |= bit;
            say("no question reaches the firmware, the kernel may lack bcm2712-firmware: nothing is asked for");
        }
        return true;
    }

    /// Only here is anything changed. False: no answer
    bool decide()
    {
        if (!_throttledKnown) {                                 // it might be hot
            return nothing(State::noThrottling, _arm, "the firmware does not say if it slows the board down");
        }
        if (_slow) {
            shown.state = State::slowed;
            _closely = (shown.throttled & 0xf) == 0 && isLastMinute(_lastSlow + _calm);
            return true;
        }
        if (!_arm.isBelievable() || _arm.measured > _arm.largest + margin(_arm.largest)) {
            return nothing(State::notBelieved, _arm, "the firmware's rates for ARM are not believable");
        }
        if (_arm.measured == 0) {
            return nothing(State::notMeasured, _arm, "the firmware does not measure ARM's clock");
        }
        Step arm = Step::holds, core = Step::holds;
        if (!care(_arm, arm)) {
            return false;
        }
        // The core clock follows ARM's as a rule. Only if it does not, though ARM has its rate, is it asked for as well
        if (arm == Step::holds && (!_core.isBelievable() || _core.measured == 0)) {
            return nothing(State::onlyArm, _core, _core.isBelievable() ? "the firmware does not measure the core clock" : "the firmware's rates for the core clock are not believable");
        }
        if (arm == Step::holds) {
            if (firmware.microseconds() - _arm.askedAt >= kSettles) {
                if (!care(_core, core)) {
                    return false;
                }
            } else if (isBelow(_core)) {
                core = Step::waits;
            }
        }
        shown.state = _slow ? State::slowed : arm == Step::leftAlone || core == Step::leftAlone ? State::leftAlone : arm == Step::waits || core == Step::waits ? State::waits : State::holds;
        return true;
    }

    bool nothing(State state, const Clock &clock, const char *why)
    {
        shown.state = state;
        const uint32_t bit = 1u << static_cast<uint32_t>(state);
        if ((_saidOnce & bit) == 0) {
            _saidOnce |= bit;
            say("%s: %s stays as it is (%u to %u MHz, measured %u)", why, clock.name, inMHz(clock.smallest), inMHz(clock.largest), inMHz(clock.measured));
        }
        return true;
    }

    /// ARM is asked for once in any case: the firmware's first turbo, with the same rate, ends by itself. The core clock only if it is too low.
    Step next(const Clock &clock)
    {
        if (!isBelow(clock) && (clock.requests != 0 || &clock == &_core)) {
            return Step::holds;
        }
        if (clock.leftAlone) {
            return Step::leftAlone;
        }
        const uint64_t time = firmware.microseconds();
        uint64_t from = isSuspicious(clock) ? clock.fellAt + (kFirstCalm << clock.tries) : clock.requests != 0 ? clock.askedAt + (kFirstAgain << clock.tries) : 0;
        if (hasSlowed() && from < _heardSince + kFirstCalm) {   // what was while there was no answer nobody knows
            from = _heardSince + kFirstCalm;
        }
        if (time >= from) {
            return Step::asks;
        }
        _closely = _closely || (hasSlowed() && isLastMinute(from));
        return Step::waits;
    }

    /// Since the board's start
    bool hasSlowed() const { return (shown.throttled >> 16 & 0xf) != 0; }

    /// The firmware says nothing now, but it has slowed the board down before: a short time of that since then would show in nothing but the fall
    bool isSuspicious(const Clock &clock) const { return !clock.explained && hasSlowed(); }

    /// Before a request at this time. An ordinary pause would still come before it
    bool isLastMinute(uint64_t request) { return firmware.microseconds() + kPause + kMinute >= request; }

    /// False: no answer
    bool care(Clock &clock, Step &step)
    {
        step = next(clock);
        if (step == Step::asks && !_fresh) {                    // not on an old measurement
            if (!measure()) {
                return false;
            }
            step = next(clock);
        }
        if (step != Step::asks) {
            clock.explained = clock.explained && step != Step::holds;
            return true;
        }
        // Heat may be what has just taken it down, after this look's first question
        if (!readThrottled()) {
            return false;
        }
        if (_slow || !_throttledKnown) {
            step = Step::waits;
            return true;
        }
        if (clock.requests != 0 && !clock.explained && clock.tries == kTries) {
            clock.leftAlone = true;
            step = Step::leftAlone;
            say("%s does not stay at %u MHz, though asked for %u times in a row: left alone%s%s. %s", clock.name, inMHz(rateFor(clock)), kTries + 1,
                isSuspicious(clock) ? ", perhaps because of what has been since the board's start: " : "", isSuspicious(clock) ? reasons(shown.throttled >> 16).text : "", now().text);
            return true;
        }
        if (!request(clock)) {
            return false;
        }
        step = isBelow(clock) ? Step::waits : Step::holds;
        return true;
    }

    bool request(Clock &clock)
    {
        if (!rested()) {
            return false;
        }
        const uint32_t before = clock.measured;
        const bool again = clock.requests != 0, explained = clock.explained, suspicious = isSuspicious(clock);
        uint32_t words[3] = { clock.number, rateFor(clock), 0 };        // 0: with the voltage and the other clocks that belong to it, as the firmware does it by itself
        clock.asked = words[1];
        clock.requests++;
        clock.askedAt = firmware.microseconds();
        shown.requests++;
        if (again) {
            shown.again++;
            clock.tries += !explained;
            _trouble = clock.askedAt;
        }
        clock.explained = false;
        clock.fellAt = 0;
        _shortPauses = kShortPauses;
        const Outcome outcome = put(kSetTag, words, 3);
        _measurePause = kFirstMeasure;
        if (outcome == Outcome::timeout || !measure()) {        // it may have been set all the same: the next look measures
            return false;
        }
        _saidSlow = false;
        const char *const refused = outcome == Outcome::good ? "" : ", refused";
        if (again) {
            char which[60] = "after the slowdown";
            if (!explained) {
                snprintf(which, sizeof(which), "try %u of %u%s", clock.tries, kTries, suspicious ? ", perhaps after a slowdown" : "");
            }
            say("%s had fallen to %u MHz, asked for %u MHz again (%s)%s: %s", clock.name, inMHz(before), inMHz(clock.asked), which, refused, now().text);
        } else {
            say("%s asked for %u MHz, before %u%s: %s", clock.name, inMHz(clock.asked), inMHz(before), refused, now().text);
        }
        return true;
    }

    // MARK: The log

    __attribute__((format(printf, 2, 3))) void say(const char *format, ...)
    {
        char line[400];
        va_list arguments;
        va_start(arguments, format);
        vsnprintf(line, sizeof(line), format, arguments);
        va_end(arguments);
        firmware.log(line);
    }

    /// What was measured last, which counts as said
    Line now()
    {
        _arm.said = _arm.measured;
        _core.said = _core.measured;
        _saidSilent = false;
        return line();
    }

    Line line() const
    {
        Line line;
        snprintf(line.text, sizeof(line.text), "ARM %u MHz, core %u MHz, %u.%u C, throttled 0x%x", inMHz(_arm.measured), inMHz(_core.measured), shown.temperature / 1000, shown.temperature / 100 % 10,
                 shown.throttled);
        return line;
    }

    void sayStart()
    {
        _started = true;
        say("started, %s: %s; the firmware gives ARM %u to %u MHz, core %u to %u", _wanted ? "asks for the full clocks" : "only reads", now().text, inMHz(_arm.smallest), inMHz(_arm.largest),
            inMHz(_core.smallest), inMHz(_core.largest));
    }

    static bool differs(const Clock &clock)
    {
        const uint32_t more = clock.said > clock.measured ? clock.said - clock.measured : clock.measured - clock.said;
        return more > margin(clock.said);
    }

    /// What has changed by itself since it was last said. A firmware that changes all the time gets a few lines, then one in five minutes, and that says how it is then.
    void tell()
    {
        const uint64_t time = firmware.microseconds();
        if (!_started && _silent) {
            _started = _saidSilent = true;
            say("started, %s: the firmware does not answer yet", _wanted ? "asks for the full clocks" : "only reads");
        }
        const bool slow = _slow != _saidSlow && _fresh, moved = _fresh && !_slow && (differs(_arm) || differs(_core));
        if (_silent == _saidSilent && !slow && !moved) {
            return;
        }
        for (; _lines < kLines && time - _lineAt >= kNextLine; _lines++) {
            _lineAt += kNextLine;
        }
        if (_lines == 0) {
            firmware.detail("a change that is not in the log, as there were many");
            return;
        }
        if (_lines-- == kLines) {
            _lineAt = time;
        }
        if (_silent && !_saidSilent) {
            _saidSilent = true;
            say("the firmware does not answer");
        } else if (slow && _slow) {
            _saidSlow = true;
            say("the firmware slows the board down (%s): %s", reasons((shown.throttled & 0xf) != 0 ? shown.throttled : shown.throttled >> 16).text, now().text);
        } else if (slow) {
            _saidSlow = false;
            say("the firmware no longer slows the board down: %s", now().text);
        } else if (_saidSilent) {
            say("the firmware answers again: %s", now().text);
        } else {
            say("now %s", now().text);
        }
    }
};

} // namespace Clocks

#endif /* Clocks_hpp */
