//
//  PortRunner.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs a PortProgram, and has the two groups of settings that such a program has no numbers for: read from the port that the firmware has switched on, before anybody writes there. So they are the
//  board's own, and no number of them is in this file.
//
//  What our own recording says of them: the output's are the same for every mode and at both ports; the signal's strength is the
//  same for every rate up to 202.5 MHz, and other for faster ones. So a strength that was read at such a rate is used for all of them. A faster one has the numbers of RecordedStrength.hpp,
//  or the firmware's if somebody asks for a try.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef PortRunner_hpp
#define PortRunner_hpp

#include "PortProgram.hpp"
#include "RecordedStrength.hpp"

namespace Display {

/// What the firmware has left at its port
struct PortSettings {
    static constexpr uint32_t kOutputs = 10, kStrengths = 5;
    static constexpr uint16_t kOutputPlaces[kOutputs] = { 0xd60, 0xd64, 0xd68, 0xd6c, 0xd70, 0xd74, 0xd78, 0xd7c, 0xd80, 0xd1c };       ///< In the order in which they are written
    static constexpr uint16_t kStrengthPlaces[kStrengths] = { 0xd08, 0xd0c, 0xd10, 0xd14, 0xd54 };
    uint32_t output[kOutputs] = {}, strength[kStrengths] = {};
    uint32_t rate = 0;                          ///< The data rate that the strength belongs to; 0: nothing was read

    /// The port must be on, by the caller's own look. `rate`: what the firmware sends there. Nothing is taken from a port without an oscillator, or if one of the groups is empty: then nobody has set it up
    template <typename World>
    static PortSettings of(World &world, uint32_t rate)
    {
        PortSettings s;
        uint32_t outputs = 0, strengths = 0;
        for (uint32_t i = 0; i < kOutputs; i++) {
            outputs |= s.output[i] = world.read(PortStep::kPort, kOutputPlaces[i]);
        }
        for (uint32_t i = 0; i < kStrengths; i++) {
            strengths |= s.strength[i] = world.read(PortStep::kPort, kStrengthPlaces[i]);
        }
        const bool runs = (world.read(PortStep::kPort, Port::kOscillator) & 0x7fffffff) != 0;
        s.rate = runs && outputs != 0 && strengths != 0 ? rate : 0;
        return s;
    }
    /// Whatever rates they were read at
    constexpr bool areSameAs(const PortSettings &other) const
    {
        uint32_t apart = 0;
        for (uint32_t i = 0; i < kOutputs; i++) {
            apart |= output[i] ^ other.output[i];
        }
        for (uint32_t i = 0; i < kStrengths; i++) {
            apart |= strength[i] ^ other.strength[i];
        }
        return apart == 0;
    }
    static constexpr uint32_t kSlow = 202'500'000;
    /// For a mode of this rate: by the firmware's own strength, or with RecordedStrength.hpp's, some of whose places are the firmware's for the slow rates
    constexpr bool areFor(uint32_t wanted) const { return isOwn(wanted) || (rate != 0 && rate <= kSlow && RecordedStrength::of(wanted) != nullptr); }
    /// The same settings with the strength for that rate; as they are if theirs is right or none is known
    constexpr PortSettings with(uint32_t wanted) const
    {
        PortSettings s = *this;
        const RecordedStrength *recorded = isOwn(wanted) ? nullptr : RecordedStrength::of(wanted);
        for (uint32_t i = 0; recorded != nullptr && i < kStrengths; i++) {
            s.strength[i] = (recorded->firmwares >> i & 1) != 0 ? strength[i] : recorded->words[i];
        }
        return s;
    }

private:
    static_assert(RecordedStrength::kPlaces == kStrengths);
    constexpr bool isOwn(uint32_t wanted) const { return rate != 0 && (wanted == rate || (wanted <= kSlow && rate <= kSlow)); }
};

/// The mode in which a port runs, read back from its words
struct PortNow {
    uint32_t size, line, field, back, rate;                     ///< The rate as the clock's words give it; 0: no clock

    template <typename World>
    static PortNow of(World &world)
    {
        const uint64_t steps = world.read(PortStep::kPort, Port::kOscillator) & 0x7fffffff, divider = world.read(PortStep::kPort, Port::kDivider) & 0x3f;
        return { world.read(PortStep::kPort, Port::kSize), world.read(PortStep::kPort, Port::kLine), world.read(PortStep::kPort, Port::kField0), world.read(PortStep::kPort, Port::kBack0),
            divider != 0 ? static_cast<uint32_t>((steps * PortClock::kReference >> 22) / (5 * divider)) : 0 };
    }
    /// The lines before the vertical pulse are not looked at: the firmware writes 0 there, and 4 in the valve
    constexpr bool is(const Timing &t) const
    {
        const PortTiming wanted = PortTiming::of(t);
        const uint32_t apart = rate > t.clock ? rate - t.clock : t.clock - rate;
        return rate != 0 && apart <= t.clock / 400 && size == wanted.size && line == wanted.line && (field & 0xff00ffff) == (wanted.field & 0xff00ffff) && (back & 0xffff) == wanted.back0;
    }
};

/// What the firmware says when it is asked about the HDMI clock. `none`: it did not answer in time, or has yet to answer somebody who gave up. That passes by itself, so it is no refusal
enum class ClockAnswer : uint32_t { yes, no, none };

/// Asks until there is an answer, `since` being when the first of the questions began that share the time. The kernel waits half a second for an answer, and as long before it if an earlier one is still owed. So nobody
/// waits for longer than `last` and a second more; three questions if the firmware is silent throughout, and one with kOnce
constexpr uint32_t kLast = 1'200'000, kOnce = 400'000;          // microseconds: no question begins later
template <typename World, typename Ask>
ClockAnswer untilAnswered(World &world, uint64_t since, Ask &&ask, uint32_t last = kLast)
{
    constexpr uint32_t kRest = 50'000;
    while (world.microseconds() - since < last) {
        if (const ClockAnswer answer = ask(); answer != ClockAnswer::none) {
            return answer;
        }
        world.wait(kRest);
    }
    return ClockAnswer::none;
}

/// World: uint32_t read(PortStep::Block, uint32_t offset); void write(PortStep::Block, uint32_t offset, uint32_t value); void wait(uint32_t microseconds), at least so long;
/// uint64_t microseconds(), a clock; ClockAnswer setClock(uint32_t hertz), the firmware's answer; bool tellMonitor(bool isScrambled), false if the monitor does not take it
template <typename World>
class PortRunner
{
public:
    enum class End : uint32_t { done, tooLong, noSettings, noClock, clockUnanswered, monitorSilent, tooLate, gone };
    static constexpr const char *text(End end)
    {
        switch (end) {
        case End::done: return "done";
        case End::tooLong: return "the program is too long";
        case End::noSettings: return "the firmware has left no settings for that data rate";
        case End::noClock: return "the firmware does not give the clock";
        case End::clockUnanswered: return "the firmware does not answer for the clock; it is tried again";
        case End::monitorSilent: return "the monitor does not take the scrambled signal";
        case End::tooLate: return "the port does not do in time what it was told";
        case End::gone: return "the port is off";
        }
        return "?";
    }

    explicit PortRunner(World &world) : _world(world) {}

    /// The program stops at the first step that fails; then the port is to be switched off. If settings are missing, nothing has been written
    /// `isTry`: with the strength that the firmware has left, whatever its rate, to see whether the monitor can do with it. Only for somebody who sits in front of it
    End light(PortPlace at, const PortMode &mode, uint32_t list, const PortSettings &settings, bool isTry = false)
    {
        if (isTry && settings.rate != 0) {
            return run(PortProgram::on(at, mode, list), settings);
        }
        return settings.areFor(mode.rate()) ? run(PortProgram::on(at, mode, list), settings.with(mode.rate())) : End::noSettings;
    }
    /// Goes on to the end whatever fails: a monitor that is pulled out takes no words any more
    End darken(PortPlace at, bool isScrambledNow) { return run(PortProgram::off(at, isScrambledNow), PortSettings()); }
    /// Another list of steps for the same port, without the output's settings: the sound's. isThere() is asked before each word that is read or written: from the first no on none is touched any more
    template <typename Program, typename There>
    End play(const Program &program, There &&isThere) { return run(program, PortSettings(), isThere); }

private:
    World &_world;

    template <typename Program>
    End run(const Program &program, const PortSettings &settings) { return run(program, settings, [] { return true; }); }
    template <typename Program, typename There>
    End run(const Program &program, const PortSettings &settings, There &&isThere)
    {
        if (program.count > Program::kMost) {
            return End::tooLong;
        }
        for (uint32_t i = 0; i < program.count; i++) {
            const PortStep &s = program.steps[i];
            if (!isThere()) {
                return End::gone;
            }
            switch (s.kind) {
            case PortStep::kWrite:
                _world.write(s.block, s.offset, s.value);
                break;
            case PortStep::kChange: {
                const uint32_t now = _world.read(s.block, s.offset);
                if (!isThere()) {
                    return End::gone;
                }
                _world.write(s.block, s.offset, (now & ~s.mask) | (s.value & s.mask));
                break;
            }
            case PortStep::kUntil:
                if (const End end = until(s, isThere); end != End::done) {
                    return end;
                }
                break;
            case PortStep::kWait:
                _world.wait(s.value);
                break;
            case PortStep::kClock:
                if (const ClockAnswer answer = _world.setClock(s.value); answer != ClockAnswer::yes) {
                    return answer == ClockAnswer::no ? End::noClock : End::clockUnanswered;
                }
                break;
            case PortStep::kTellMonitor:
                if (!_world.tellMonitor(s.value != 0) && s.value != 0) {
                    return End::monitorSilent;
                }
                break;
            case PortStep::kOutput:
                for (uint32_t k = 0; k < PortSettings::kOutputs; k++) {
                    _world.write(PortStep::kPort, PortSettings::kOutputPlaces[k], settings.output[k]);
                }
                break;
            case PortStep::kStrength:
                for (uint32_t k = 0; k < PortSettings::kStrengths; k++) {
                    _world.write(PortStep::kPort, PortSettings::kStrengthPlaces[k], settings.strength[k]);
                }
                break;
            }
        }
        return End::done;
    }

    /// Looks once more when the time is over: this thread may not have run meanwhile
    template <typename There>
    End until(const PortStep &s, There &&isThere)
    {
        const uint64_t since = _world.microseconds();
        for (bool isOver = false;;) {
            if (!isThere()) {
                return End::gone;
            }
            if ((_world.read(s.block, s.offset) & s.mask) == (s.value & s.mask)) {
                return End::done;
            }
            if (isOver) {
                return End::tooLate;
            }
            _world.wait(100);
            isOver = _world.microseconds() - since > s.most;
        }
    }
};

} // namespace Display

#endif /* PortRunner_hpp */
