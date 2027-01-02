//
//  PortStateTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs PortState.hpp on the Mac: every order of events up to a length, against a world that notes what the steps do to the signal, the properties and what macOS was told.
//

#import <XCTest/XCTest.h>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "../../BroadcomBCM2712Display/Plug.hpp"
#include "../../BroadcomBCM2712Display/PortState.hpp"

namespace {

using namespace Display;

enum Event { pullOut, plugIn, swapQuickly, timerEnds, goDark, wake, firstMode, secondMode, picture, nextLightFails, forgets, nextIsNotReady, askForText, kEvents, machineSleeps = kEvents, machineRuns, machineIsAwake, kAllEvents };
const char *const kNames[kAllEvents] = { "pullOut", "plugIn", "swapQuickly", "timerEnds", "goDark", "wake", "firstMode", "secondMode", "picture", "nextLightFails", "forgets", "nextIsNotReady", "askForText", "machineSleeps", "machineRuns", "machineIsAwake" };

struct World {
    PortState state;
    uint32_t plugs = 0;                                                 // the socket
    bool isIn = false;
    uint32_t refused = 0;                                               // bit n: mode n was taken off the list
    bool lightFails = false, hasFailed = false;                         // the second: just now, and what is left of the signal is not known
    bool isNotReady = false;                                            // the monitor does not take what the next light() tells it
    bool signal = false, published = false, isBlack = false, oldLayer = false, waiting = false, timer = false, told = false;
    uint32_t size = 0, shownMode = 0;
    unsigned restsSinceOut = 1;
    bool hasText = false;                                               ///< The firmware's picture is on yet, with the kernel's text
    bool isMissed = false;                                              ///< macOS has been told that the monitor went, and has not switched the display off since
    bool isDeserted = false;                                            ///< WindowServer has gone, and somebody has asked for the text since
    const char *wrong = nullptr;

    bool isOff() const { return state.dark || state.machine != PortState::Machine::runs; }
    void must(bool right, const char *what) { wrong = right || wrong != nullptr ? wrong : what; }

    uint32_t preferred() const
    {
        for (uint32_t id = 1; id <= 2 && isIn; id++) {
            if ((refused >> id & 1) == 0) {
                return id;
            }
        }
        return 0;
    }

    void run(Steps steps)
    {
        must(steps.count <= sizeof(steps.step) / sizeof(steps.step[0]), "too many steps");
        for (unsigned i = 0; i < steps.count; i++) {
            switch (steps.step[i]) {
            case Step::complete:
                waiting = false;
                break;
            case Step::black:
                must(signal, "black without a signal");
                isBlack = true;
                break;
            case Step::paint:
                must(signal, "painted without a signal");
                isBlack = !oldLayer;
                break;
            case Step::light:
                must(!isOff() && state.plugged, "light while dark, asleep or unplugged");
                must(!waiting, "a swap still waits while the mode changes");
                must(published && size == state.mode, "light before the properties are right");
                must(!signal || shownMode != state.mode, "lit though it is lit");
                if (isNotReady) {                                       // as BroadcomBCM2712Display::lightHasFailed()
                    isNotReady = false;
                    hasFailed = true;
                    run(told ? state.putOff() : state.failed(told));
                    return;
                }
                if (lightFails) {
                    lightFails = false;                                 // whatever was shown before may still be there
                    hasFailed = true;
                    refused |= 1u << state.mode;
                    run(state.failed(told));
                    return;
                }
                must(!state.isAsked, "the kernel's text was asked for, and macOS's mode comes");
                hasText = false;
                signal = true;
                shownMode = state.mode;
                isBlack = false;
                break;
            case Step::text:
                must(!isOff() && state.plugged, "text while dark, asleep or unplugged");
                must(!waiting && !oldLayer, "something of the WindowServer that has gone is left");
                must(published && size == state.mode, "text before the properties are right");
                must(!hasText || signal, "the kernel's text on a port that is off");
                if (isNotReady || lightFails) {                         // as BroadcomBCM2712Display::run()
                    hasFailed = true;
                    const bool isOnlyNow = isNotReady;
                    isNotReady = lightFails = false;
                    state.isAsked = isOnlyNow;
                    run(isOnlyNow && told ? state.putOff() : state.failed(told));
                    return;
                }
                hasText = signal = true;
                shownMode = 99;
                break;
            case Step::darken:
                must(signal || hasFailed, "darken twice");
                must(!waiting, "a swap still waits in the dark");
                signal = hasFailed = hasText = false;
                break;
            case Step::forget:
                oldLayer = false;
                break;
            case Step::publish:
                must(!published, "published twice");
                published = true;
                break;
            case Step::setSize:
                must(published, "size before publish");
                must(!oldLayer, "a layer of the old mode is kept");
                size = state.mode;
                must(size != 0, "size 0 with a monitor");
                break;
            case Step::unpublish:
                must(published, "unpublished twice");
                must(!signal && !hasFailed, "signal without a monitor");
                published = false;
                size = 0;
                break;
            case Step::tellIn:
                must(!told, "told in twice");
                must(published && size != 0, "told in too early");
                must(signal || isOff(), "told in before the signal");
                must(restsSinceOut > 0, "no rest between out and in");
                must(!isMissed, "told in before macOS has switched off the display whose monitor went");
                told = true;
                break;
            case Step::tellOut:
                must(told, "told out twice");
                must(!published && size == 0, "told out too early");
                told = false;
                restsSinceOut = 0;
                isMissed = !state.dark && !isDeserted;
                must(state.awaitsDark == isMissed, "it waits for a WindowServer that is not there, or not for one that is");
                break;
            case Step::tellPower:
                break;
            case Step::rest:
                timer = true;
                break;
            }
        }
    }

    void look()
    {
        run(state.look(plugs, preferred(), hasText || state.isAsked));
        must(!state.plugged || plugs == state.plug, "another monitor was not noticed");
    }

    void happens(Event event)
    {
        const bool wasLit = state.lit;
        switch (event) {
        case pullOut:
            isIn = false;
            look();
            break;
        case plugIn:
        case swapQuickly:                                               // out and in between two looks
            if (isIn == (event == swapQuickly)) {
                isIn = true;
                plugs++;
                refused = 0;
                look();
            }
            break;
        case timerEnds:
            if (timer) {
                restsSinceOut++;
                timer = !state.restOver();
                if (!timer) {
                    look();
                }
            }
            break;
        case goDark:
        case wake:
            isMissed = isMissed && event != goDark;
            run(state.power(event == goDark));
            must(event != wake || wasLit || !signal || state.isWaiting || isBlack == !oldLayer, "after waking there is not what came in the dark");
            break;
        case firstMode:
        case secondMode: {
            const uint32_t id = event == firstMode ? 1 : 2;
            const bool isNew = id != state.mode;
            if (state.plugged && (refused >> id & 1) == 0) {
                isDeserted = isDeserted && !isNew;
                run(state.setMode(id));
                must(!isNew || !signal || isBlack, "something old is left beside the new picture");
            }
            break;
        }
        case askForText:                                                // as BroadcomBCM2712Display::bringText()
            if (state.plugged && !hasText && !(state.isPutOff && state.isAsked)) {
                const bool fails = isNotReady || lightFails;
                isDeserted = true;
                run(state.textAgain());
                must(isOff() || fails || hasText, "it was asked for, and is not there");
            }
            break;
        case picture:
            state.isAsked = state.isLeftAlone = isDeserted = false;     // as receive()
            oldLayer = true;
            if (state.isWaiting) {
                run(state.firstPicture());
                must(!hasText && (!signal || !isBlack), "the first picture is not shown");
            }
            if (state.lit) {
                isBlack = false;
                waiting = true;
            }
            break;
        case nextLightFails:
            lightFails = true;
            break;
        case nextIsNotReady:
            isNotReady = true;
            break;
        case forgets: {                                                 // or the time is over for which it was put off
            const bool wasTold = told, isNow = state.lit || state.isPutOff;
            const uint32_t was = state.mode;
            const bool fails = lightFails && !isNotReady;
            run(state.again());
            must(!isNow || fails || (told == wasTold && state.mode == was), "macOS has heard of it");
            must(!signal || state.isWaiting || isBlack == !oldLayer, "lit anew, and it does not show what was there");
            break;
        }
        case machineSleeps: {
            const bool wasDark = state.dark, wasTold = told, wasText = hasText;
            const unsigned count = [&] { const Steps steps = state.fallsAsleep(hasText); run(steps); return steps.count; }();
            must((count != 0) == (wasLit || wasText), "a port that is off is touched on the way into a sleep");
            must(!signal && state.dark == wasDark && told == wasTold, "asleep with a signal, or macOS has heard of it");
            break;
        }
        case machineRuns:
            must(state.wakes() == (state.machine == PortState::Machine::waking), "nobody looks whether the machine is awake, or for nothing");
            must(!state.dark || state.machine == PortState::Machine::runs, "macOS has it dark, and the sleep is not over");
            break;
        case machineIsAwake: {
            const bool isNow = state.machine == PortState::Machine::waking && state.plugged, fails = lightFails || isNotReady;
            run(state.isAwake());
            must(!isNow || fails || signal, "awake, and black");
            must(!isNow || !signal || state.isWaiting || isBlack == !oldLayer, "awake, and it does not show what was there");
            break;
        }
        case kAllEvents:
            break;
        }
        must(signal == (state.plugged && !isOff() && !state.isPutOff), "the signal is not what it should be");
        must(!state.dark || state.machine != PortState::Machine::waking, "macOS has it dark, and the sleep goes on");
        must(!state.isPutOff || (state.plugged && !state.dark), "put off, and nobody wants a picture");
        must(signal == (state.lit || state.isWaiting) && !(state.lit && state.isWaiting), "lit is wrong");
        must(!(state.isAsked && state.lit), "macOS's mode, and the kernel's text was asked for");
        must(state.isWaiting == hasText, "the kernel's text went without a reason, or stays for ever");
        must(!signal || state.isWaiting || shownMode == state.mode, "another mode is shown than the one published");
        must(told == state.plugged && told == published, "macOS believes something else");
        must(state.resting == timer, "a rest without a timer");
        must(state.plugged || state.resting || preferred() == 0, "a monitor that nobody noticed");
        must(signal || !waiting, "a swap waits for a blank that never comes");
    }
};

/// Every order of `left` more events. Returns how many there are; stops at the first that goes wrong
unsigned long tryAll(const World &world, int left, std::vector<Event> &path, std::string &wrong, int events = kEvents)
{
    if (left == 0) {                                                    // and it always ends well: the timer runs out, macOS switches on
        World end = world;
        end.lightFails = end.isNotReady = false;
        if (events == kAllEvents) {                                     // the machine is used again, and macOS has said nothing of the dark
            end.happens(machineRuns);
            end.happens(machineIsAwake);
            end.must(end.state.machine == PortState::Machine::runs, "the sleep does not end");
        }
        end.happens(forgets);
        end.must(!end.state.isPutOff, "it stays dark");
        end.happens(goDark);
        end.happens(timerEnds);
        end.happens(timerEnds);
        end.happens(wake);
        end.must(end.signal == (end.preferred() != 0), "it does not come back");
        wrong = end.wrong != nullptr ? end.wrong : "";
        return 1;
    }
    unsigned long tried = 0;
    for (int event = 0; event < events && wrong.empty(); event++) {
        World next = world;
        path.push_back(static_cast<Event>(event));
        next.happens(static_cast<Event>(event));
        wrong = next.wrong != nullptr ? next.wrong : "";
        if (wrong.empty()) {
            tried += tryAll(next, left - 1, path, wrong, events);
        }
        if (!wrong.empty()) {
            return tried;                                               // `path` shows how
        }
        path.pop_back();
    }
    return tried;
}

std::vector<Step> list(const Steps &steps) { return { steps.step, steps.step + steps.count }; }

}  // namespace

@interface PortStateTests : XCTestCase
@end

@implementation PortStateTests

- (void)testEveryOrderOfEvents
{
    std::vector<Event> path;
    std::string wrong, how;
    const unsigned long tried = tryAll(World { }, 6, path, wrong);
    for (Event event : path) {
        how += std::string(" ") + kNames[event];
    }
    XCTAssertEqual(wrong, "", @"%s, after%s", wrong.c_str(), how.c_str());
    XCTAssertEqual(tried, 4826809ul);
}

/// The same from the start of a port at which the kernel's text is to be seen: it stays until WindowServer gives a picture, wants another mode or the dark, or the monitor goes
- (void)testEveryOrderOfEventsWithTheKernelsText
{
    World world;
    world.hasText = world.signal = true;
    world.shownMode = 99;                                               // the firmware's
    world.happens(plugIn);
    XCTAssertTrue(world.wrong == nullptr && world.told && world.state.isWaiting && world.shownMode == 99);
    std::vector<Event> path;
    std::string wrong, how;
    const unsigned long tried = tryAll(world, 5, path, wrong);
    for (Event event : path) {
        how += std::string(" ") + kNames[event];
    }
    XCTAssertEqual(wrong, "", @"%s, after%s", wrong.c_str(), how.c_str());
    XCTAssertEqual(tried, 371293ul);
}

/// The same with a machine that falls asleep and wakes at any moment: with a monitor, and with the kernel's text
- (void)testEveryOrderOfEventsWithTheMachinesSleep
{
    for (const bool isText : { false, true }) {
        World world;
        world.hasText = world.signal = isText;
        world.shownMode = isText ? 99 : 0;
        world.happens(plugIn);
        std::vector<Event> path;
        std::string wrong, how;
        const unsigned long tried = tryAll(world, 5, path, wrong, kAllEvents);
        for (Event event : path) {
            how += std::string(" ") + kNames[event];
        }
        XCTAssertEqual(wrong, "", @"%s, after%s", wrong.c_str(), how.c_str());
        XCTAssertEqual(tried, 1048576ul);
    }
}

/// WindowServer has not asked for the dark, or too late; and a wake in which nobody is to see anything
- (void)testTheMachineSleepsWithThePictureOn
{
    const std::vector off { Step::complete, Step::black, Step::darken };
    PortState state;
    (void)state.look(1, 7);
    XCTAssertTrue(list(state.fallsAsleep(false)) == off && !state.lit && !state.dark);
    XCTAssertTrue(state.fallsAsleep(false).count == 0 && state.isAwake().count == 0 && state.again().count == 0 && state.setMode(8).count == 3);      // nothing lights it
    XCTAssertTrue(state.wakes() && state.look(1, 8).count == 0 && !state.lit);
    XCTAssertTrue((list(state.isAwake()) == std::vector { Step::light, Step::paint }) && state.lit);
    XCTAssertTrue(state.isAwake().count == 0 && !state.wakes() && state.lit);

    (void)state.fallsAsleep(false);                                     // the belated wish for the dark, before the machine is awake: from then on all is macOS's
    XCTAssertTrue(state.wakes());
    XCTAssertTrue((list(state.power(true)) == std::vector { Step::tellPower, Step::complete, Step::forget }) && state.dark);
    XCTAssertTrue((list(state.power(false)) == std::vector { Step::tellPower, Step::light, Step::paint }) && state.lit, @"its light does not wait for the machine");

    (void)state.power(true);                                            // dark as ever: nothing is done, and the sleep leaves nothing behind
    XCTAssertEqual(state.fallsAsleep(false).count, 0u);
    XCTAssertFalse(state.wakes());
    XCTAssertTrue((list(state.power(false)) == std::vector { Step::tellPower, Step::light, Step::paint }));

    (void)state.power(true);                                            // light was asked for just before the programs stood still
    (void)state.fallsAsleep(false);
    XCTAssertTrue((list(state.power(false)) == std::vector { Step::tellPower }) && !state.lit);
    XCTAssertTrue(state.wakes() && (list(state.isAwake()) == std::vector { Step::light, Step::paint }));

    PortState root;                                                     // who asks for the kernel's text in such a wake, and does not wait for the machine
    (void)root.look(1, 7);
    (void)root.fallsAsleep(false);
    XCTAssertTrue(list(root.textAgain()) == (std::vector { Step::complete, Step::forget }) && !root.isWaiting);      // asleep nobody can ask, and nothing is lit
    XCTAssertTrue(root.wakes() && list(root.textAgain()) == (std::vector { Step::complete, Step::forget, Step::text }) && root.isWaiting && root.isAwake().count == 0);

    PortState text;                                                     // the kernel's, which nobody has asked for
    (void)text.look(1, 7, true);
    XCTAssertTrue(list(text.fallsAsleep(true)) == off && !text.isWaiting);
    XCTAssertTrue(text.wakes() && (list(text.isAwake()) == std::vector { Step::text }) && text.isWaiting && !text.lit);
}

- (void)testTheKernelsTextStaysUntilTheFirstPicture
{
    PortState state;
    XCTAssertTrue((list(state.look(1, 7, true)) == std::vector { Step::forget, Step::publish, Step::setSize, Step::tellIn }) && state.isWaiting && !state.lit && state.mode == 7);
    XCTAssertTrue(state.look(1, 7, true).count == 0 && state.setMode(7).count == 0 && state.power(false).count == 0 && state.again().count == 0 && state.isWaiting);      // none of these is a picture
    XCTAssertTrue((list(state.firstPicture()) == std::vector { Step::complete, Step::light, Step::paint }) && state.lit && !state.isWaiting);
    XCTAssertEqual(state.firstPicture().count, 0u);
    PortState dark;
    (void)dark.look(1, 7, true);
    XCTAssertTrue((list(dark.power(true)) == std::vector { Step::tellPower, Step::complete, Step::black, Step::darken, Step::forget }) && !dark.isWaiting);
    XCTAssertEqual(dark.firstPicture().count, 0u);
}

/// WindowServer has gone, and root asks for the text
- (void)testTheKernelsTextComesBack
{
    const std::vector again { Step::complete, Step::forget, Step::text };
    PortState state;
    (void)state.look(1, 7);
    XCTAssertTrue((list(state.textAgain()) == again) && state.isWaiting && !state.lit && state.mode == 7);
    XCTAssertTrue((list(state.firstPicture()) == std::vector { Step::complete, Step::light, Step::paint }) && state.lit && !state.isWaiting);      // as after a start
    state.isAsked = state.isLeftAlone = false;                          // as receive() has done just before

    (void)state.textAgain();                                            // the dark, and a light that says nothing of the text
    XCTAssertTrue((list(state.power(true)) == std::vector { Step::tellPower, Step::complete, Step::black, Step::darken, Step::forget }) && !state.isWaiting);
    XCTAssertTrue((list(state.power(false)) == std::vector { Step::tellPower, Step::text }) && state.isWaiting && !state.lit);

    (void)state.look(1, 0);                                             // pulled out and plugged in. Nobody is there who could switch the display off
    XCTAssertTrue(!state.isWaiting && state.restOver());
    XCTAssertTrue((list(state.look(2, 8, true)) == std::vector { Step::forget, Step::publish, Step::setSize, Step::text, Step::tellIn }) && state.isWaiting && !state.lit);
    (void)state.look(2, 0);
    XCTAssertTrue(state.restOver());
    XCTAssertTrue((list(state.look(3, 9, false)) == std::vector { Step::forget, Step::publish, Step::setSize, Step::light, Step::black, Step::tellIn }) && !state.isAsked && state.lit);      // one without the mode
    (void)state.look(3, 0);
    XCTAssertTrue(state.restOver());                                    // and still nobody is there
    (void)state.look(4, 9);
    (void)state.textAgain();
    state.isAsked = false;                                              // the port has refused it, as in run()
    (void)state.failed(true);
    XCTAssertTrue(state.restOver());
    (void)state.look(4, 9);

    (void)state.power(true);                                            // asked for in the dark: with the waking
    XCTAssertTrue((list(state.textAgain()) == std::vector { Step::complete, Step::forget }) && !state.isWaiting);
    XCTAssertTrue((list(state.power(false)) == std::vector { Step::tellPower, Step::text }) && state.isWaiting);
    XCTAssertTrue((list(state.putOff()) == std::vector { Step::darken }) && !state.isWaiting && state.isPutOff);       // the firmware is silent
    XCTAssertTrue((list(state.again()) == std::vector { Step::complete, Step::text }) && state.isWaiting && !state.isPutOff);
    XCTAssertTrue((list(state.again()) == std::vector { Step::complete, Step::text }) && state.isWaiting);             // the signal has gone
    XCTAssertTrue((list(state.setMode(4)) == std::vector { Step::complete, Step::forget, Step::setSize, Step::light, Step::black }) && state.lit && !state.isAsked && !state.isWaiting);
}

/// The monitor does not take the word about the scrambling, at a waking, for another mode and when it is lit anew: macOS hears nothing of it
- (void)testAMonitorThatIsNotReady
{
    PortState state;
    XCTAssertEqual(state.again().count, 0u);
    (void)state.look(1, 7);
    XCTAssertTrue((list(state.again()) == std::vector { Step::complete, Step::darken, Step::light, Step::paint }) && state.lit);
    XCTAssertTrue((list(state.putOff()) == std::vector { Step::darken }) && state.isPutOff && !state.lit && state.plugged && !state.dark);
    XCTAssertEqual(state.look(1, 7).count, 0u);
    XCTAssertTrue((list(state.again()) == std::vector { Step::complete, Step::light, Step::paint }) && state.lit && !state.isPutOff);
    (void)state.putOff();
    XCTAssertTrue((list(state.setMode(8)) == std::vector { Step::complete, Step::forget, Step::setSize, Step::light, Step::black }) && state.lit && !state.isPutOff);
    (void)state.putOff();
    XCTAssertTrue((list(state.power(true)) == std::vector { Step::tellPower, Step::complete, Step::forget }) && !state.isPutOff);
    XCTAssertEqual(state.again().count, 0u);                            // in the dark nothing is lit
    XCTAssertTrue((list(state.power(false)) == std::vector { Step::tellPower, Step::light, Step::paint }));
    (void)state.putOff();
    XCTAssertTrue((list(state.look(2, 8)) == std::vector { Step::complete, Step::forget, Step::unpublish, Step::tellOut, Step::rest }) && !state.isPutOff);
}

/// What happens on a Pi with the firmware's screen
- (void)testStartDarkAwake
{
    PortState state;
    XCTAssertTrue((list(state.look(1, 7)) == std::vector { Step::forget, Step::publish, Step::setSize, Step::light, Step::black, Step::tellIn }));
    XCTAssertTrue(state.plugged && state.lit && !state.dark);
    XCTAssertEqual(state.mode, 7u);
    XCTAssertEqual(state.look(1, 7).count, 0u);                         // nothing new
    XCTAssertEqual(state.setMode(7).count, 0u);                         // macOS sets it again at each waking
    XCTAssertEqual(state.power(false).count, 0u);
    XCTAssertTrue((list(state.power(true)) == std::vector { Step::tellPower, Step::complete, Step::black, Step::darken, Step::forget }));
    XCTAssertTrue(state.dark && !state.lit && state.plugged);
    XCTAssertEqual(state.power(true).count, 0u);                        // Apple's class asks after each swap that ends in the dark
    XCTAssertEqual(state.setMode(7).count, 0u);
    XCTAssertTrue((list(state.power(false)) == std::vector { Step::tellPower, Step::light, Step::paint }));
    XCTAssertTrue(state.lit && !state.dark);
}

- (void)testOutRestAndInAgain
{
    PortState state;
    XCTAssertEqual(state.look(0, 0).count, 0u);                         // no monitor at the start
    XCTAssertFalse(state.plugged);
    (void)state.look(1, 7);
    XCTAssertTrue((list(state.look(2, 8)) == std::vector { Step::complete, Step::darken, Step::forget, Step::unpublish, Step::tellOut, Step::rest }));      // another monitor
    XCTAssertEqual(state.mode, 0u);
    XCTAssertEqual(state.look(2, 8).count, 0u);                         // it has to wait
    for (uint32_t n = 1; n < PortState::kMostRests; n++) {
        XCTAssertFalse(state.restOver());                               // for macOS to switch the display off, but not for ever
        XCTAssertEqual(state.look(2, 8).count, 0u);
    }
    XCTAssertTrue(state.restOver() && state.awaitsDark);
    XCTAssertTrue((list(state.look(2, 8)) == std::vector { Step::forget, Step::publish, Step::setSize, Step::light, Step::black, Step::tellIn }));
    XCTAssertEqual(state.mode, 8u);
}

- (void)testTheNextOneComesOnceMacOSHasSwitchedOff
{
    for (uint32_t rests = 0; rests < 5; rests++) for (const bool wasDark : { false, true }) {
        PortState state;
        (void)state.look(1, 7);
        if (wasDark) { (void)state.power(true); }
        (void)state.look(1, 0);
        for (uint32_t n = 0; n < rests && !wasDark; n++) { XCTAssertFalse(state.restOver()); }
        (void)state.power(true);
        XCTAssertEqual(state.look(2, 8).count, 0u);                     // the timer still runs
        XCTAssertTrue(state.restOver() && !state.awaitsDark);
        XCTAssertTrue((list(state.look(2, 8)) == std::vector { Step::forget, Step::publish, Step::setSize, Step::tellIn }));
        XCTAssertTrue((list(state.power(false)) == std::vector { Step::tellPower, Step::light, Step::paint }));
        (void)state.look(2, 0);                                         // and the time is counted anew for each
        XCTAssertTrue(state.awaitsDark && !state.restOver());
    }
}

/// The port cannot show it after all. At the start macOS has not been told of the monitor yet
- (void)testLightFails
{
    PortState state;
    (void)state.look(1, 7);
    XCTAssertTrue((list(state.failed(false)) == std::vector { Step::complete, Step::darken, Step::forget, Step::unpublish, Step::rest }));
    XCTAssertTrue(!state.plugged && !state.lit && state.resting);
    state.restOver();
    (void)state.look(1, 8);
    (void)state.setMode(9);
    XCTAssertTrue((list(state.failed(true)) == std::vector { Step::complete, Step::darken, Step::forget, Step::unpublish, Step::tellOut, Step::rest }));
}

- (void)testAnotherFormOfColourIsAnotherMode
{
    const uint32_t number = modeNumber(kRGB8, 1000), deep = modeNumber(k422, 1000);
    XCTAssertEqual(formOf(deep), k422);
    XCTAssertEqual(timingOf(deep), 1000u);
    XCTAssertEqual(formOf(modeNumber(k420x12, 1031)), k420x12);
    XCTAssertEqual(timingOf(modeNumber(k420x12, 1031)), 1031u);
    PortState state;
    (void)state.look(1, number);
    XCTAssertTrue((list(state.setMode(deep)) == std::vector { Step::complete, Step::forget, Step::setSize, Step::light, Step::black }));
    XCTAssertEqual(state.mode, deep);
}

/// To the nanosecond; and 60 Hz if nobody knows the rate
- (void)testTimeOfAPicture
{
    XCTAssertEqual(pictureTime(60 << 16), 16666667u);
    XCTAssertEqual(pictureTime(50 << 16), 20000000u);
    XCTAssertEqual(pictureTime(30 << 16), 33333333u);
    XCTAssertEqual(pictureTime(24 << 16), 41666667u);
    XCTAssertEqual(pictureTime(120 << 16), 8333333u);
    XCTAssertEqual(pictureTime(0xf00000), 4166667u);                    // 240
    XCTAssertEqualWithAccuracy(pictureTime(timingOfCode(3)->rate), 16683333u, 3u);      // 27 MHz for 858 x 525: 59.94 Hz
    XCTAssertEqual(pictureTime(0), 16666667u);                          // nobody knows
    XCTAssertEqual(pictureTime(0xffff), 16666667u);                     // less than one a second is nonsense
    XCTAssertEqual(pictureTime(1 << 16), 1000000000u);
}

/// Another plugging or another EDID is another monitor
- (void)testAnotherMonitor
{
    auto one = std::make_unique<Plug>(), two = std::make_unique<Plug>();
    memset(static_cast<void *>(one.get()), 0, sizeof(Plug));
    one->isIn = true;
    one->count = 3;
    one->bytes = 256;
    one->edid[255] = 7;
    *two = *one;
    XCTAssertTrue(two->isSameAs(*one));
    two->edid[256] = 1;                                                 // behind the EDID anything may lie
    XCTAssertTrue(two->isSameAs(*one));
    two->edid[255] = 8;
    XCTAssertFalse(two->isSameAs(*one));
    two->edid[255] = 7;
    two->count = 4;
    XCTAssertFalse(two->isSameAs(*one));
    two->count = 3;
    two->bytes = 128;
    XCTAssertFalse(two->isSameAs(*one));
    XCTAssertFalse(one->isSameAs(*two));
    two->bytes = 256;
    two->isFixed = true;
    XCTAssertFalse(two->isSameAs(*one));
    one->isFixed = true;
    one->bytes = 512;
    two->bytes = 100000;                                                // a port that says too much: nothing behind the room for it is read
    XCTAssertEqual(two->size(), 512u);
    XCTAssertEqual(one->size(), 512u);
    one->edid[256] = 1;
    XCTAssertTrue(two->isSameAs(*one));
    two->edid[511] = 1;
    XCTAssertFalse(two->isSameAs(*one));
}

@end
