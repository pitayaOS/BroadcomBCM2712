//
//  ModeJudge.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Whether the monitor shows a mode that macOS has chosen. System Settings does not ask "keep this resolution?" for a display like ours, so if a monitor cannot do what its EDID promises the screen would stay dark for
//  good. The monitor is asked on its data line (address 0x54): it says whether it has the signal's clock and understands the three channels, and above 340 MHz whether it sees that the signal is scrambled and still knows
//  that it was told so. All of that is "the signal in full".
//
//  | What it says | What becomes of the mode |
//  |---|---|
//  | the signal in full, twice in a row | It is good |
//  | above 340 MHz: it has forgotten what it was told, as it may whenever its line drops. It has read the word back to us before each lighting, so it did know | The port goes dark and is lit anew at once, which tells it again. If the word is gone again: a second after the light, then two, and so on up to six. If it has the signal and sees the scrambling, and only the word is missing again, the mode is good all the same |
//  | above 340 MHz: an answer, but not the signal in full | The port is lit anew, too, after 3 s, then after 4 more, then after 6: Trial, below |
//  | up to 340 MHz: an answer, but not the signal, for eight seconds, or sixteen if it has shown the mode before in this run | It is refused, and macOS has to choose another one. If it is faster than the firmware's, so is all that is as fast: a cable that does not carry one does not carry the other. But not what this monitor has shown |
//  | no answer for fifteen seconds, or thirty, from its last one on | The same. Longer than it takes to hear that the monitor has gone (HotPlug.hpp), so nobody refuses a mode because the cable is out |
//  | it does not even take the word that the signal will be scrambled, six times, a second apart | The same at once: without the word there is no such signal. A mode that it has shown before is tried for half a minute; and as long as the monitor does not answer at all, nobody counts (BroadcomBCM2712Display::lightHasFailed()) |
//  | it has never answered, or has never said yet that it has a signal | Then its word is not known to mean anything, and modes up to the firmware's rate are not refused. Many monitors for HDMI 1.4 have nothing at that address: they get no mode that is faster |
//
//  **Trial.** How often the port is lit anew above 340 MHz before anything else happens, and how long it takes at worst, without the lightings themselves (0.1 to 0.2 s each) and the second until the next mode is lit:
//
//  | The mode | Lit anew for want of the signal | Then |
//  |---|---|---|
//  | new to this monitor | 2 times | Refused after 13 s; if its line drops meanwhile after 20 s at most, and no later than 6 s after the line's last drop |
//  | shown before in this run of macOS, but not since it was plugged in | 4 times | Refused after 25 s, or 34 with drops |
//  | shown since it was plugged in | 4 times | Refused for now: after 25 s if the monitor is awake, else after 45 s, or 60 with drops. Awake is one that has a clock, or whose line has come back meanwhile. One that does not answer at all keeps the mode |
//  | the only one, or the firmware's | 4 times | It stays. The monitor is asked every ten seconds. If it has more of the signal than before, the port is lit anew at once, and after a drop of its line, too, but then a minute after the last time at the soonest |
//
//  A monitor that is switched off, sleeps or shows another input answers just like one with a bad cable. Nobody can tell the two apart while they last, and one of them has a user in front of a black screen, so both get another
//  mode. But a sleeper gives itself away: it does not have the other mode either, and later it does. If that took longer than twelve seconds, what was refused for now is offered again at once, and macOS has the fast mode
//  back some seconds after the monitor has woken. For this a slower mode is asked about after each waking, too, as long as something is refused for now. If the
//  mode after the refused one gets no signal either, all that is faster than the firmware's goes with it: macOS hears of two changes, not of one for each mode.
//
//  **One try while the port is lit.** A bad contact can come right by itself, and then it is often in a slower mode that this shows. So a mode that this monitor has shown is offered again once after its first refusal:
//
//  | The slower mode that is right now | The refused one is offered again |
//  |---|---|
//  | lacked the signal for four seconds or longer, up to 340 MHz | At once |
//  | had it sooner, or is one above 340 MHz | After ten seconds in which its line has not dropped |
//
//  Modes that were refused meanwhile do not stand in its way. If it is refused again, it has to wait for the dark. A mode that the monitor has never shown gets no such try: with a weak cable that is one black screen more for nothing. Neither
//  does a picture that comes and goes, see below: it was right in between all the time, so a slower mode that is right says nothing of it.
//
//  A picture that comes and goes is refused, too, for now. Each time that it goes counts for five minutes, and twelve are too many: at one every 5 s that is a minute, at one a minute a quarter of an hour, and one in five
//  minutes is never too many. The first ten seconds after macOS has switched the display on do not count, as a monitor that wakes drops its line then.
//
//  **A refusal ends** when the monitor is plugged in anew. One of a mode that this monitor has shown in this run is for now only, as nothing but time has passed: the mode is offered again once a slower one is right,
//  see above, or in the dark, where nobody sees the list change, at the soonest after a minute. Each time that the same mode is refused again both wait eight times longer, up to eight hours, until it was right for two minutes
//  on end. So is one of a mode for which the monitor never even had a clock, once, and only if it has shown another mode: it may have slept.
//
//  Why nothing less than the signal in full will do. With 0x60f, clock, channels and the word, but the scrambling not seen, the screen says "out of range" for as long as that lasts. 0x600, the word and nothing else, can
//  last, too, and then the mode is lost if the port is not lit anew. 0x10f, all but the word, looks good at the first look, and the monitor has forgotten that the signal is scrambled. Lighting anew helps against a word that
//  was forgotten. That it helps against the other two is likely, and not known.
//
//  The firmware's own mode is never refused, and neither is the last one of the list: they are the way back. A monitor that cannot say anything, and is pulled out twice within half a minute after the same mode was new to it, has
//  given its user's answer: that mode does not come back with it. Once may be its own line. Nothing here depends on the kernel.
//

#ifndef ModeJudge_hpp
#define ModeJudge_hpp

#include <stdint.h>
#include "Monitor.hpp"

namespace Display {

class ModeJudge
{
public:
    enum class Verdict : uint8_t { waits, good, refused, lost };                               ///< lost: the port is to be lit anew, and why() says for what
    enum class Why : uint8_t { hasForgotten, hasNoSignal };
    static constexpr uint64_t kFirst = 700'000, kEvery = 1'000'000, kPatience = 8'000'000, kSilence = 15'000'000, kNew = 30'000'000;      ///< Microseconds: the first question after the lighting, from one to the next, until the monitor has a signal that is not scrambled, until it answers, and until a mode is not new any more
    static constexpr uint64_t kWaits[] = { 3'000'000, 4'000'000, 6'000'000 };                  ///< Until it has a scrambled one in full: after the first lighting, the second, and each later one. One that shows the mode has it after 1.6 to 2.2 s
    static constexpr uint32_t kMostAnew = 2, kMostAnewOfKnown = 4;                             ///< Lightings anew for want of the signal: of a mode that is new to the monitor, and of one that is not
    static constexpr uint64_t kTrial = 14'000'000, kLongTrial = 28'000'000, kSlowTrial = 60'000'000;      ///< From the first lighting on; after that no other one, and the line's drops give no more time. The second: of a mode that the monitor has shown before. The third: up to 340 MHz
    static constexpr uint64_t kBlack = 45'000'000;                                             ///< The same for a mode shown since the plugging, from when it was right last: so long a screen may be black
    static constexpr uint64_t kSlept = 12'000'000, kSeldom = 10'000'000;                       ///< Whoever has a signal only after so long has slept; and from one question to the next then
    static constexpr uint64_t kLate = 4'000'000, kSteady = 10'000'000;                         ///< For the one try while the port is lit: whoever lacks a plain signal for so long is no healthy monitor, which has it 1.6 to 2.2 s after the light, and has said so twice a second later; and how long any other mode has to be right first
    static constexpr uint64_t kPause = 60'000'000;                                             ///< Between the lightings anew of a monitor that says the same as before, if there is no other mode
    static constexpr uint64_t kPardon = 60'000'000, kDark = 5'000'000, kProves = 120'000'000;  ///< When a refusal may end, how long the port has to be dark by then, and how long the mode has to be right until the refusal is forgotten
    static constexpr uint32_t kMostLosses = 12;                                                ///< Of a good mode that comes and goes
    static constexpr uint64_t kLoss = 300'000'000, kWakes = 10'000'000;                        ///< How long each counts; and after macOS's own lighting none does
    static constexpr uint64_t kStale = 60'000'000;                                             ///< A lighting anew that comes later than so is one of its own
    static constexpr uint32_t kMostRefused = Monitor::kMostModes + 3;                          ///< With those that Monitor offers if there is nothing else
    static constexpr uint32_t kMostShown = 8;                                                  ///< Modes that the monitor is known to have shown

    /// Another monitor: nothing is known of it. `answers`: it says something at that address; and if there was a signal of the firmware's just then, that it has it
    void begin(bool answers)
    {
        *this = {};
        _answers = answers;
    }
    /// The same monitor, plugged in again, perhaps with another cable: all is open again but what its user has refused, and what it has shown is remembered
    void beginAgain(bool answers)
    {
        const Timing pulled = _pulled, lasted = _lasted;
        const uint32_t pulls = _pulls, count = _shownCount;
        const bool hasLasted = _hasLasted;
        Timing shown[kMostShown];
        for (uint32_t i = 0; i < kMostShown; i++) {
            shown[i] = _shown[i];
        }
        begin(answers);
        _pulled = pulled;
        _pulls = pulls;
        _lasted = lasted;
        _hasLasted = hasLasted;
        _shownCount = count;
        for (uint32_t i = 0; i < kMostShown; i++) {
            _shown[i] = shown[i];
        }
    }
    /// It is pulled out
    void pulledOut(uint64_t now)
    {
        const bool wasLit = _isLit;
        ends(now);
        if (wasLit && !_answers && !_isLast && !(_hasLasted && _lasted.isSameAs(_timing))) {
            _pulls = _pulls != 0 && _pulled.isSameAs(_timing) ? _pulls + 1 : 1;
            _pulled = _timing;
        }
    }
    static constexpr bool isLocked(uint32_t state) { return (state & 0xf) == 0xf; }
    /// All that a monitor can say of a signal that is right
    static constexpr bool isRight(uint32_t state, bool isScrambled) { return isLocked(state) && (!isScrambled || (seesScrambling(state) && knowsWord(state))); }
    /// Whether it may be offered. `firmwares`: the data rate of the firmware's mode
    bool allows(const Timing &timing, uint32_t firmwares) const
    {
        for (uint32_t i = 0; i < _count; i++) {
            if (bars(_refused[i], timing, firmwares)) {
                return false;
            }
        }
        if (_pulls >= 2 && _pulled.isSameAs(timing)) {
            return false;
        }
        return _answers || !isFaster(timing, firmwares);
    }
    /// The port shows it since now. `isLast`: the firmware's own, or there is no other; `firmwares`: the data rate of the firmware's; `isScrambled`: the monitor has just been told so
    void lit(const Timing &timing, bool isLast, uint32_t firmwares, bool isScrambled, uint64_t now)
    {
        ends(now);
        const bool isSame = _timing.isSameAs(timing);
        const bool isAnew = _isAnew && isSame && now - _lost < kStale;
        _isAnew = false;
        if (!isAnew) {                                          // macOS wants it: a trial begins
            begins(now);
            _wanted = now;
            _anew = 0;
            _seen = 0;
            _lacks = 0;
            _hasClock = _isToldAgain = _wasRight = false;
            _losses = isSame ? _losses : 0;
        }
        _isCertain = isLast || (_hasGood && _good.isSameAs(timing)) || (isScrambled && hasShown(timing, true));
        _isUnderWay = _answers && (!_isCertain || isAnew || isScrambled || awaits());           // the last: whether it has woken since, pardons()
        _isLast = isLast;
        _isFast = isFaster(timing, firmwares);
        _isScrambled = isScrambled;
        _isLit = true;
        _timing = timing;
        _since = _from = _heard = _spoke = now;
        _quick = now + kSlept;
        _next = now + kFirst;
        _rights = 0;
    }
    /// The port is dark, or the monitor has gone
    void ends(uint64_t now)
    {
        if (_isLit) {
            settles(now);
            if (now - _since >= kNew) {
                _lasted = _timing;
                _hasLasted = true;
            }
            _dark = now;
        }
        _isUnderWay = _isLit = false;
        _offersAt = 0;
    }
    /// macOS has switched the display off, whether the port was lit or not: what is lit after it is no lighting anew
    void rests() { _isAnew = false; }
    /// After a short gap: it may have forgotten what it was told. A mode that is not known to be good yet has its time anew, as long as its trial lasts
    void doubts(uint64_t now)
    {
        if (!_isLit || !_answers) {
            return;
        }
        if (_wasRight && !_isUnderWay) {                        // so far all was well, and this is the next trial. Whether it goes off or has just woken nobody knows
            settles(now);
            begins(now);
            _seen = 0;
        } else {
            _hasSign = true;
        }
        _isUnderWay = true;
        _isToldAgain = false;
        _isOwed = _isSpent;
        _rights = 0;
        _next = now;
        _quick = now + kSlept;
        if (now - _begun < (_isCertain ? kBlack : _isScrambled ? trial() : kSlowTrial)) {
            _from = _heard = now;
        }
    }
    /// Whether to ask the monitor now, and then to call word()
    bool asks(uint64_t now) const { return _isUnderWay && now >= _next; }
    /// Refused only once for each lighting: then the caller takes the mode away. `state`: DataLine::look()'s
    Verdict word(bool isAnswered, uint32_t state, uint64_t now)
    {
        _next = now + kEvery;
        if (isAnswered) {
            if (_isCertain && _isScrambled && now - _spoke >= kSilence) {
                speaks(now);
            }
            _heard = _spoke = now;
            _hasClock = _hasClock || (state & 1) != 0;
            _hasLocked = _hasLocked || isLocked(state);
        }
        if (isAnswered && (_isScrambled ? isRight(state, true) || (_isToldAgain && isLocked(state) && seesScrambling(state)) : isLocked(state))) {
            return ++_rights >= 2 ? good(now) : Verdict::waits;
        }
        _rights = 0;
        _lacks = _lacks != 0 ? _lacks : now;
        if (isAnswered && _isScrambled) {
            const Why why = knowsWord(state) ? Why::hasNoSignal : Why::hasForgotten;
            _hasSign = _hasSign || (state & 1) != 0;
            const bool isMore = (state & kSignal & ~_seen) != 0;
            _seen |= state & kSignal;
            if (_isSpent) {
                return isMore || (_isOwed && (!_isLast || now >= _resumes)) ? tries(why, now) : stays(now);
            }
            if (const uint64_t until = _from + wait(why); now < until) {
                _next = until < _next ? until : _next;
                return Verdict::waits;
            }
            return loses(why, now);
        }
        if (_isCertain) {                                       // only asked whether it has forgotten something, or has woken
            _isUnderWay = _isScrambled || awaits() || now - _from < (isAnswered ? kPatience : kSilence);
            _next = now + (now < _quick || now - _heard < kSilence ? kEvery : kSeldom);
            _wasRight = _wasRight && _isUnderWay;
            return Verdict::waits;
        }
        const uint64_t times = isKnown() ? 2 : 1;
        const bool isOver = isAnswered ? now - _from >= times * kPatience : now - _heard >= times * kSilence;
        return !isOver || (!_isFast && !_hasLocked) ? Verdict::waits : refuses(now);
    }
    /// It could not even be told of this mode, several times: as if it had refused it without ever having a clock
    void tookNothing(const Timing &timing, uint32_t firmwares, uint64_t now)
    {
        if (isFaster(timing, firmwares)) {                      // the firmware's own never goes
            note({ timing, now, 0, true, true, false, false, false });
        }
    }
    bool answers() const { return _answers; }
    /// Before in this run, perhaps with another cable
    bool hasShown(const Timing &timing, bool isSincePlugged = false) const
    {
        for (uint32_t i = 0; i < kMostShown && i < _shownCount; i++) {
            if (_shown[i].isSameAs(timing)) {
                return !isSincePlugged || (_shownNow >> i & 1) != 0;
            }
        }
        return false;
    }

    // For the log
    Why why() const { return _why; }
    /// It does not have the signal, the mode stays, and nothing is done about it until the monitor says something else
    bool isLeftAlone() const { return _isLit && _rights == 0 && (!_isUnderWay ? !_wasRight : _isCertain && (_isSpent || _next - _heard >= kSilence)); }
    uint32_t anew() const { return _anew; }                     ///< How often it was lit anew since macOS wanted it, or since it was good last
    uint64_t litFor(uint64_t now) const { return now - _since; }

    /// A slower mode is right, and it is time for the one try of what was refused: pardons() is to be called. It costs no question to the monitor
    bool offers(uint64_t now) const { return _isLit && !_isUnderWay && _offersAt != 0 && now >= _offersAt; }
    /// The port has been dark for a while, or a slower mode is right: whether a refusal that was only for now ends, and allows() lets through what it did not
    bool pardons(uint64_t now)
    {
        const bool isTry = offers(now), isLong = !_isLit || _hasWoken;
        if (_isLit ? !_hasWoken && !isTry : now - _dark < kDark) {
            return false;
        }
        for (uint32_t i = 0; i < _count; i++) {
            Refusal &one = _refused[i];
            const uint32_t before = one.times < 4 ? one.times - 1 : 3;
            one.isDue = !one.isOver && _hasGood && isForNow(one) && ((_isLit && before == 0) || now - one.at >= kPardon << 3 * before) && (isLong || hasTry(one));
            one.isMild = one.isMild || isTry;
        }
        _hasWoken = false;
        _offersAt = 0;
        for (bool isChanged = true; isChanged;) {               // one that another refusal still bars has its turn when that one ends
            isChanged = false;
            for (uint32_t i = 0; i < _count; i++) {
                for (uint32_t k = 0; k < _count && _refused[i].isDue; k++) {
                    if (k != i && !_refused[k].isDue && bars(_refused[k], _refused[i].timing, 0)) {
                        _refused[i].isDue = false;
                        isChanged = true;
                    }
                }
            }
        }
        bool is = false;
        for (uint32_t i = 0; i < _count; i++) {
            is = is || _refused[i].isDue;
            _refused[i].isOver = _refused[i].isOver || _refused[i].isDue;
        }
        return is;
    }

private:
    /// Faster than the firmware's; the monitor never had a clock. times: how often until now. isAll: it had no other mode either. isDue: only within pardons(). isOver: it is offered again, and only remembered. isMild: a mode was right since, so isAll does not count against what was shown. isRestless: it came and went
    struct Refusal { Timing timing; uint64_t at; uint32_t times; bool isFast, isBlind, isAll, isDue, isOver, isMild = false, isRestless = false; };
    Refusal _refused[kMostRefused] = {};
    Timing _shown[kMostShown] = {}, _timing = {}, _good = {}, _pulled = {}, _lasted = {};
    uint32_t _count = 0, _shownCount = 0, _shownNow = 0, _rights = 0, _pulls = 0;               ///< _shownNow: a bit for each of _shown that was right since it was plugged in; _pulls: how often _pulled was pulled out while it was new
    uint32_t _anew = 0, _vain = 0, _forgotten = 0, _seen = 0;                                  ///< Since macOS wanted the mode, or it was good last: all lightings anew; those that count for most(); of them those for a word forgotten; and all bits of the signal that it has said
    uint64_t _since = 0, _next = 0, _heard = 0, _from = 0, _spoke = 0, _quick = 0;             ///< This lighting; the next question; its last answer, or the last gap; this lighting or the last gap, for all waits; its last answer; until when it is asked every second
    uint64_t _begun = 0, _wanted = 0, _lost = 0, _resumes = 0, _dark = 0, _right = 0, _lacks = 0;        ///< The trial; macOS's own lighting; the last Verdict::lost; no lighting anew before; the port's dark; when it was good; since when it does not have the signal, or 0
    uint64_t _offersAt = 0;                                     ///< offers(), or 0
    uint64_t _losses = 0, _lossesAt = 0;                        ///< kLoss for each, less the time that has passed, as it was at _lossesAt
    Why _why = Why::hasForgotten;
    bool _answers = false, _isUnderWay = false, _hasGood = false, _hasLasted = false;      ///< The first: it says something at that address; the last: it has shown _lasted for longer than kNew
    bool _isLit = false, _isLast = false, _isFast = false, _isScrambled = false, _isCertain = false;       ///< Of the mode that is lit. The last: it was right since the plugging, or there is no other
    bool _hasClock = false;                                     ///< It has had one in this trial
    bool _hasLocked = false;                                    ///< It has said once that it has a signal: only then its no counts for a slow mode
    bool _isAnew = false;                                       ///< The next lighting is one that we have asked for
    bool _isToldAgain = false;                                  ///< This one was, for a word forgotten, and no gap has been since
    bool _wasRight = false;                                     ///< The mode was good after the last lighting
    bool _hasSign = false;                                      ///< In this trial it had a clock, or its line has come back: it is awake
    bool _isSpent = false, _isOwed = false;                     ///< All lightings anew were in vain; and its line has dropped since
    bool _wasMute = false;                                      ///< It has begun to answer again in this trial
    bool _hasWoken = false;                                     ///< For pardons()

    static constexpr uint32_t kSignal = 0x10f;                  ///< Clock, channels, scrambling
    static constexpr bool seesScrambling(uint32_t state) { return (state >> 8 & 1) != 0; }
    static constexpr bool knowsWord(uint32_t state) { return (state >> 9 & 3) == 3; }
    static constexpr bool isFaster(const Timing &timing, uint32_t firmwares) { return timing.clock > firmwares + firmwares / 400; }           // as PortNow::is(): the rate that is read back is a little less
    /// Not the pause, only whether it ends at all without a plugging
    bool isForNow(const Refusal &one) const { return hasShown(one.timing) || (one.isBlind && one.times == 1); }
    /// Whether it is offered again while the port is lit. Only once: times grows with the next refusal
    bool hasTry(const Refusal &one) const { return !one.isOver && one.times == 1 && !one.isRestless && hasShown(one.timing); }
    bool bars(const Refusal &one, const Timing &timing, uint32_t firmwares) const
    {
        const uint32_t clock = one.timing.clock;
        return !one.isOver && (one.timing.isSameAs(timing) || (one.isAll && isFaster(timing, firmwares) && !(one.isMild && hasShown(timing))) || (one.isFast && timing.clock >= clock - clock / 100 && !hasShown(timing)));
    }
    /// Whether a mode is to come back when the monitor has woken
    bool awaits() const
    {
        bool is = false;
        for (uint32_t i = 0; i < _count; i++) {
            is = is || (!_refused[i].isOver && isForNow(_refused[i]));
        }
        return is;
    }
    bool isKnown() const { return _isCertain || hasShown(_timing); }
    uint32_t most() const { return isKnown() ? kMostAnewOfKnown : kMostAnew; }
    uint64_t trial() const { return isKnown() ? kLongTrial : kTrial; }
    /// From the lighting or the last gap on, until the port is lit anew
    uint64_t wait(Why why) const { return why == Why::hasNoSignal ? kWaits[_vain < 2 ? _vain : 2] : 1'000'000ull * (_forgotten < 6 ? _forgotten : 6); }
    void begins(uint64_t now)
    {
        _begun = now;
        _vain = _forgotten = 0;
        _hasSign = _isSpent = _isOwed = _wasMute = false;
    }
    /// It was right for long enough: what was held against the mode is over, and against slower ones, too. The monitor slept, and they were in the way
    void settles(uint64_t now)
    {
        if (!_wasRight || _isUnderWay || now - _right < kProves) {
            return;
        }
        uint32_t left = 0;
        for (uint32_t i = 0; i < _count; i++) {
            if (!_refused[i].isOver || isFaster(_refused[i].timing, _timing.clock)) {
                _refused[left++] = _refused[i];
            }
        }
        _count = left;
    }
    /// It answers again. The first time in a trial all begins anew: it was off
    void speaks(uint64_t now)
    {
        if (!_wasMute) {
            begins(now);
            _wasMute = true;
        }
        _isOwed = _isSpent;
        _from = now;
        _quick = now + kSlept;
    }
    Verdict good(uint64_t now)
    {
        _isUnderWay = false;
        _good = _timing;
        _hasGood = _isCertain = _wasRight = true;
        _right = now;
        _hasWoken = !_isScrambled && _lacks != 0 && now - _lacks >= kSlept;
        _offersAt = 0;
        for (uint32_t i = 0; i < _count; i++) {
            if (hasTry(_refused[i])) {
                _offersAt = !_isScrambled && _lacks != 0 && now - _lacks >= kLate ? _lacks : now + kSteady;
            }
        }
        _lacks = 0;
        uint32_t at = 0;
        while (at < kMostShown && at < _shownCount && !_shown[at].isSameAs(_timing)) {
            at++;
        }
        if (at == kMostShown || at == _shownCount) {
            at = _shownCount++ % kMostShown;
            _shown[at] = _timing;
        }
        _shownNow |= 1u << at;
        return Verdict::good;
    }
    Verdict loses(Why why, uint64_t now)
    {
        _why = why;
        if (_wasRight && now - _wanted >= kWakes) {
            _losses = _losses > now - _lossesAt ? _losses - (now - _lossesAt) : 0;
            _lossesAt = now;
            if (_losses > (kMostLosses - 1) * kLoss && !_isLast) {                  // the picture comes and goes
                return refuses(now, true);
            }
            _losses += kLoss;
        }
        if (!_isCertain && ((why == Why::hasNoSignal && _vain >= most()) || now - _begun >= trial())) {     // for words forgotten a new mode's trial is limit enough
            return refuses(now);
        }
        if (_isCertain && _vain >= (now - _begun < kBlack ? most() : 1)) {
            _isSpent = true;
            _isOwed = false;
            _resumes = now + kPause;
            return stays(now);
        }
        return relights(why, now);
    }
    Verdict relights(Why why, uint64_t now)
    {
        const bool isForgotten = why == Why::hasForgotten;
        _isUnderWay = false;
        _anew = _wasRight ? 1 : _anew + 1;
        _vain += _isCertain || !isForgotten ? 1 : 0;
        _forgotten += isForgotten ? 1 : 0;
        _isAnew = true;
        _lost = now;
        _isToldAgain = isForgotten;
        _wasRight = false;
        return Verdict::lost;
    }
    /// All was in vain, and now it says more than before, or its line has dropped: it may have woken. Once more
    Verdict tries(Why why, uint64_t now)
    {
        _why = why;
        _isSpent = _isOwed = false;
        _vain = most() - 1;
        _forgotten = 0;
        return relights(why, now);
    }
    /// All was in vain
    Verdict stays(uint64_t now)
    {
        if (!_isLast && (_hasSign || now - _begun >= kBlack)) {
            return refuses(now);
        }
        _next = now + (!_isLast || now < _quick ? kEvery : kSeldom);
        return Verdict::waits;
    }
    Verdict refuses(uint64_t now, bool isRestless = false)
    {
        _isUnderWay = false;
        note({ _timing, now, 0, _isFast, !_hasClock, false, false, false, false, isRestless });
        return Verdict::refused;
    }
    void note(Refusal one)
    {
        uint32_t at = _count, over = _count;
        bool hasOther = false;                                  // refused for now, and nothing has been right since
        for (uint32_t i = 0; i < _count; i++) {
            if (_refused[i].timing.isSameAs(one.timing)) {
                at = i;
            } else if (_refused[i].isOver) {
                over = i;
            } else {
                hasOther = hasOther || (isForNow(_refused[i]) && _refused[i].at >= _right);
            }
        }
        one.times = at < _count ? _refused[at].times + 1 : 1;
        one.isAll = hasOther && one.isFast && isForNow(one);
        at = at < _count ? at : _count < kMostRefused ? _count++ : over < kMostRefused ? over : kMostRefused - 1;
        _refused[at] = one;
    }
};

/// For the log: a channel of the signal that is missing at the monitor while it has the clock and another channel, and that comes back. Only what two answers in a row say, after one lighting: a healthy monitor that wakes may
/// lack a channel at one question. Once for as long as it lasts, however often the port is lit and in whatever mode
class MissingChannels
{
public:
    enum class Says : uint8_t { nothing, missing, back };
    static constexpr uint32_t kCount = 3;
    /// Another lighting: what was said before it is no first answer of two
    void lit()
    {
        for (One &one : _channels) {
            one.answers = 0;
        }
    }
    /// After each answer, for each channel. `state`: DataLine::look()'s
    Says word(uint32_t channel, uint32_t state, uint64_t now)
    {
        One &one = _channels[channel];
        const bool isThere = (state >> (1 + channel) & 1) != 0;
        if ((state & 1) == 0 || (one.isMissing ? !isThere : isThere || (state & 0xe) == 0)) {          // as the log has it, or nobody can tell
            one.answers = 0;
            one.first = 0;
            return Says::nothing;
        }
        one.first = one.first != 0 ? one.first : now;
        if (++one.answers < 2) {
            return Says::nothing;
        }
        one.isMissing = !one.isMissing;
        one.lasted = one.first - one.since;
        one.since = one.first;
        one.answers = 0;
        one.first = 0;
        return one.isMissing ? Says::missing : Says::back;
    }
    /// How long it was missing, after Says::back
    uint64_t lasted(uint32_t channel) const { return _channels[channel].lasted; }

private:
    /// first: the first answer that is not as the log has it; since: when that changed last
    struct One { uint64_t first, since, lasted; uint32_t answers; bool isMissing; } _channels[kCount] = {};
};

} // namespace Display

#endif /* ModeJudge_hpp */
