//
//  WatchdogSleep.h
//  BroadcomBCM2712Watchdog
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The watchdog over a sleep of the whole machine. No kernel headers, for the unit tests.
//
//  In sleep no timer runs, and the counter would restart the board after 16 s. So the kernel sets it back: it calls functions of drivers every 30 ms in sleep ("wake checks"), and
//  ours does only that. A machine that hangs on its last steps down, asleep or on its first steps back calls nobody, and the board restarts.
//

#ifndef WatchdogSleep_h
#define WatchdogSleep_h

#include <stdint.h>

template <class Hardware> class WatchdogSleep {
public:
    enum class Way {
        fed,        ///< it goes on, and the kernel sets it back
        unwanted,   ///< it is off when the machine is awake, too
        alone,      ///< stopped: this kernel calls nobody in sleep, or has no place left
        image,      ///< stopped: the kernel writes the memory to the disk, which may take longer than 16 s. If it gives that up and sleeps, it calls us, and the watchdog goes on
    };

    bool isAsleep() const { return _isAsleep; }
    uint32_t feeds() const { return _feeds; }               ///< in the last sleep
    uint32_t leastLeft() const { return _leastLeft; }       ///< ms, the least that was left in the last sleep or at its end. UINT32_MAX: nobody set it back

    /// A place among those whom the kernel calls. It is kept. `ask` is called with nothing and says whether there was one
    template <class Ask> bool takePlace(Ask ask)
    {
        _hasPlace = _hasPlace || ask();
        return _hasPlace;
    }
    bool hasPlace() const { return _hasPlace; }

    /// The last thing before the cores go down. From here on nobody else starts or stops it.
    template <class Registers, class Ask> Way begin(const Registers &registers, bool isOn, bool isHeld, bool writesImage, Ask ask)
    {
        const bool isWanted = isOn || isHeld;               // a guard has to hold also if the watchdog is off otherwise
        _isAsleep = true;
        _feeds = 0;
        _leastLeft = UINT32_MAX;
        _isFed = isWanted && takePlace(ask);
        if (_isFed && !writesImage) {
            Hardware::run(registers, Hardware::kLongest);
            return Way::fed;
        }
        Hardware::stop(registers);
        return !isWanted ? Way::unwanted : _isFed ? Way::image : Way::alone;
    }

    /// From the kernel in sleep, with interrupts off: registers and our own memory only
    template <class Registers> void feed(const Registers &registers)
    {
        if (count()) {
            noteLeft(registers);
            Hardware::run(registers, Hardware::kLongest);
        }
    }

    /// What of it can be done without registers
    bool count()
    {
        if (_isAsleep && _isFed) {
            _feeds++;
            return true;
        }
        return false;
    }

    /// The first thing once the cores are back. A guard gets `guardLongest` ms: its holder takes it back or arms it anew.
    template <class Registers> void end(const Registers &registers, bool isOn, bool isHeld, uint32_t guardLongest)
    {
        if (!_isAsleep) {
            return;
        }
        if (_feeds != 0) {
            noteLeft(registers);
        }
        _isAsleep = _isFed = false;
        if (isHeld) {
            Hardware::run(registers, guardLongest);
        } else if (isOn) {
            Hardware::run(registers, Hardware::kLongest);
        } else {
            Hardware::stop(registers);
        }
    }

    enum class Guard { tryAgain, takenBack, notHeld };
    /// Threads run until the cores go down. Nobody new gets the guard then; who has it can give it back, and end() does the rest
    static constexpr Guard guard(bool takesBack, bool isHeld)
    {
        return !takesBack ? Guard::tryAgain : isHeld ? Guard::takenBack : Guard::notHeld;
    }

private:
    template <class Registers> void noteLeft(const Registers &registers)
    {
        const uint32_t left = Hardware::left(registers);
        if (Hardware::isOn(registers) && left < _leastLeft) {       // it is off at the first call after an image that was given up
            _leastLeft = left;
        }
    }

    bool _isAsleep, _isFed, _hasPlace;                      // all zero at first, as IOKit's objects are
    uint32_t _feeds, _leastLeft;
};

#endif /* WatchdogSleep_h */
