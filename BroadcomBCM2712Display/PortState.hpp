//
//  PortState.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What has to be done, and in which order, when a monitor comes or goes, WindowServer switches the display off or on, or asks for a mode.
//  When the whole machine sleeps the port is off, too, whatever macOS has asked for: WindowServer may hear of a sleep too late for that, or not at all. That is no dark of macOS's: `dark` stays as it is, and nobody is told.
//
//  | The machine | The port | Until |
//  |---|---|---|
//  | runs | as `dark` says | |
//  | asleep | is off, and nothing lights it: whoever still wants something gets it later | wakes() |
//  | waking | is off: this may be a wake in which nobody is to see anything, and WindowServer does not know that its picture has gone | when macOS asks for the dark, root for the kernel's text, or the machine is awake for a person: isAwake() |
//
//  This only decides; the framebuffer does the steps, one after the other, with its gate closed. The state has changed before the first step
//  is done, so whoever asks again meanwhile, as Apple's class does about power, gets no steps.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac: every order of events up to a length.
//

#ifndef PortState_hpp
#define PortState_hpp

#include <stdint.h>

namespace Display {

enum class Step : uint8_t {
    complete,           ///< A swap that waits for its vertical blank ends now
    black,              ///< The picture's memory is black, also where the pointer was. Not for a port that keeps its picture
    paint,              ///< The layers that came while it was dark, or black if there are none
    light,              ///< port->light(): mode and signal. If it fails: stop here and do the steps of failed()
    darken,             ///< port->darken()
    forget,             ///< Layers, mapped surfaces, what was shown last
    publish,            ///< IOMFBUUID, DisplayAttributes, Transport, ColorElements, TimingElements
    setSize,            ///< Width and height in Apple's class, DisplayWidth, DisplayHeight, DPTimingModeId: those of `mode`
    unpublish,          ///< All of publish and setSize away
    tellIn, tellOut,    ///< hotPlug_notify(1), hotPlug_notify(0)
    tellPower,          ///< powerstate_notify(true, dark)
    rest,               ///< Start the timer; when it ends: restOver(), then look() again
    text,               ///< port->lightText(): the firmware's mode, and the kernel's text in it. If it fails: as with light
};

struct Steps {
    Step step[10];
    unsigned count = 0;

    void add(Step s) { step[count++] = s; }
};

class PortState {
public:
    bool plugged = false, dark = false, lit = false, resting = false;
    bool awaitsDark = false;            ///< macOS has been told that the monitor has gone, and has not switched the display off yet
    bool isPutOff = false;              ///< Dark for a moment, though macOS wants a picture: the monitor was not ready to be told of the mode. again() has to come
    bool isWaiting = false;             ///< The port still shows the firmware's picture, in its mode, with the kernel's text in it, and not `mode`: that comes with WindowServer's first picture. `lit` is false until then
    bool isAsked = false;               ///< Somebody has asked for the kernel's text, as no WindowServer is there: it comes whenever `mode` would, until there is a picture. Then isWaiting, and never `lit`
    enum class Machine : uint8_t { runs, asleep, waking } machine = Machine::runs;       ///< See above
    bool isLeftAlone = false;           ///< As long as nobody is there who would switch the display off: since somebody has asked for that text, until there is a picture, or macOS sets a mode
    uint32_t rests = 0;                 ///< How often the timer has run for that
    uint32_t plug = 0, mode = 0;        ///< Which plugging-in it was; the current mode's number, 0 without a monitor. Any number that is another one for another timing or colour

    /// What the port says now. `preferred` is the first mode's number, 0 if there is no monitor or none of its modes can be shown.
    /// `hasText`: the kernel's text is to be seen at the port, and would not be in that mode. It stays then until firstPicture(): if macOS never gets that far, that text says why.
    /// With isAsked: the port can show it
    Steps look(uint32_t nowPlug, uint32_t preferred, bool hasText = false)
    {
        Steps s;
        if (plugged && (preferred == 0 || nowPlug != plug)) {
            leave(s, true);
        } else if (!plugged && preferred != 0 && !resting) {
            plugged = true;
            plug = nowPlug;
            mode = preferred;
            s.add(Step::forget);        // a swap may have brought a layer while nothing was plugged in
            s.add(Step::publish);
            s.add(Step::setSize);
            isWaiting = !isOff() && hasText;
            isAsked = isAsked && hasText;
            if (isWaiting && isAsked) {
                s.add(Step::text);
            }
            if (!isOff() && !hasText) {
                s.add(Step::light);
                s.add(Step::black);
                lit = true;
            }
            s.add(Step::tellIn);
        }
        return s;
    }

    /// WindowServer has given one, and isWaiting: now the port gets the mode that macOS has been told
    Steps firstPicture()
    {
        Steps s;
        if (isWaiting) {
            isWaiting = false;
            s.add(Step::complete);
            s.add(Step::light);
            s.add(Step::paint);
            lit = true;
        }
        return s;
    }

    /// WindowServer has gone, and somebody wants the kernel's text in place of its last picture. In the dark it comes with the waking, but not if only the machine's sleep
    /// has made it dark: whoever asks is there. Without a monitor: refuse, do not call.
    Steps textAgain()
    {
        Steps s;
        machine = machine == Machine::waking ? Machine::runs : machine;
        isAsked = isLeftAlone = true;
        s.add(Step::complete);
        s.add(Step::forget);
        if (!isOff()) {
            lightAsked(s);
        }
        return s;
    }

    /// The timer of Step::rest has ended. Whether look() may come now, or the timer is to run again, for a short time. After a monitor has gone macOS switches its display off, and only then WindowServer has forgotten its size. If
    /// the next monitor is told before, and is smaller, WindowServer's own renderer, the one that it uses without a GPU, does not bear that, and WindowServer ends
    bool restOver()
    {
        if (awaitsDark && ++rests < kMostRests) {
            return false;
        }
        resting = false;
        return true;
    }
    static constexpr uint32_t kMostRests = 100;

    /// The base class calls again without a change.
    Steps power(bool nowDark)
    {
        Steps s;
        if (nowDark == dark) {
            return s;
        }
        dark = nowDark;
        s.add(Step::tellPower);
        if (dark) {
            awaitsDark = isPutOff = false;
            machine = machine == Machine::waking ? Machine::runs : machine;        // macOS has it dark now, as in any dark
            s.add(Step::complete);
            if (lit || isWaiting) {
                s.add(Step::black);
                s.add(Step::darken);
                lit = isWaiting = false;
            }
            s.add(Step::forget);
        } else {
            lightAgain(s);
        }
        return s;
    }

    /// The machine falls asleep, and the port goes off if it is not. What is to be shown stays as it is. `keepsText`: the kernel's text is to be seen there, and Step::text brings it back
    Steps fallsAsleep(bool keepsText)
    {
        Steps s;
        machine = Machine::asleep;
        isPutOff = false;               // awake it is tried anew
        if (lit || isWaiting) {
            s.add(Step::complete);
            s.add(Step::black);
            s.add(Step::darken);
            lit = isWaiting = false;
            isAsked = isAsked || keepsText;
        }
        return s;
    }

    /// It runs again. Whether isAwake() is to come
    bool wakes()
    {
        machine = machine == Machine::runs || dark ? Machine::runs : Machine::waking;
        return machine == Machine::waking;
    }

    /// It is awake for a person, and macOS has not asked for the dark: so it has the display on, and sends nothing by itself. All is as before the sleep
    Steps isAwake()
    {
        Steps s;
        if (machine == Machine::waking) {
            machine = Machine::runs;
            lightAgain(s);
        }
        return s;
    }

    /// The caller has found the mode in the list, or refuses itself. Without a monitor: refuse, do not call.
    Steps setMode(uint32_t number)
    {
        Steps s;
        if (number == mode) {
            return s;
        }
        isAsked = isLeftAlone = false;  // a WindowServer is there
        mode = number;
        s.add(Step::complete);
        s.add(Step::forget);
        s.add(Step::setSize);
        if (!isOff()) {
            s.add(Step::light);
            s.add(Step::black);
            lit = true;                 // it may have been put off
            isPutOff = isWaiting = false;
        }
        return s;
    }

    /// The monitor has forgotten something, or did not get the signal: the same mode once more, and macOS hears nothing
    Steps again()
    {
        Steps s;
        if (isAsked && (isPutOff || isWaiting)) {
            s.add(Step::complete);
            lightAsked(s);
        } else if (lit || isPutOff) {
            s.add(Step::complete);
            if (lit) {
                s.add(Step::darken);
            }
            s.add(Step::light);
            s.add(Step::paint);
            lit = true;
            isPutOff = false;
        }
        return s;
    }

    /// light() failed, as the monitor was not ready to be told of the mode, and macOS knows the monitor already. It hears nothing yet: the port is dark, layers that come are kept as in any dark, and after a while comes again()
    Steps putOff()
    {
        Steps s;
        s.add(Step::darken);
        lit = isWaiting = false;
        isPutOff = true;
        return s;
    }

    /// light() failed. The caller has taken that mode off the list: the monitor goes, and after the rest comes back without it. `wasTold`: whether tellIn has been done.
    /// `lit` is true here since the step was asked for, so darken() follows: what the port has left of the signal nobody knows, another mode's picture perhaps.
    Steps failed(bool wasTold)
    {
        Steps s;
        leave(s, wasTold);
        return s;
    }

private:
    bool isOff() const { return dark || machine != Machine::runs; }

    /// After a dark. Nothing as long as the machine sleeps
    void lightAgain(Steps &s)
    {
        if (!plugged || isOff()) {
            return;
        }
        if (isAsked) {
            lightAsked(s);
        } else {
            s.add(Step::light);
            s.add(Step::paint);
            lit = true;
        }
    }

    void lightAsked(Steps &s)
    {
        s.add(Step::text);
        lit = isPutOff = false;
        isWaiting = true;
    }

    void leave(Steps &s, bool wasTold)
    {
        s.add(Step::complete);
        if (lit || isWaiting) {
            s.add(Step::darken);
        }
        s.add(Step::forget);
        s.add(Step::unpublish);
        if (wasTold) {
            s.add(Step::tellOut);
        }
        s.add(Step::rest);
        awaitsDark = wasTold && !dark && !isLeftAlone;
        rests = 0;
        plugged = lit = isPutOff = isWaiting = false;
        mode = 0;
        resting = true;
    }
};

}  // namespace Display

#endif /* PortState_hpp */
