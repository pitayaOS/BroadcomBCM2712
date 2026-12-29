//
//  WatchdogChoice.h
//  BroadcomBCM2712Watchdog
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What the watchdog watches. No kernel headers, for the unit tests.
//
//  By itself the kernel only: whoever watches macOS too has watchdogd end a part of it that does not answer in time, and a panic if that does not help, and that also meets a macOS that is only slow or idle.
//

#ifndef WatchdogChoice_h
#define WatchdogChoice_h

#include <stdint.h>

namespace WatchdogChoice {

enum class Way {
    kernelOnly,     ///< the chip's watchdog is on and is patted: a kernel that hangs is reset. Nobody asks whether macOS is well
    macOSToo,       ///< and before each pat Apple's class is asked, which panics if watchdogd has not checked in
    off,
};

/// By Apple's boot arguments: wdt=-1 is off, whatever else is there. Any other number, or -wdt-no-iokit alone, is for whoever wants macOS watched, too
constexpr Way way(bool hasNumber, int64_t number, bool hasNoIOKit)
{
    if (hasNumber) {
        return number != -1 ? Way::macOSToo : Way::off;
    }
    return hasNoIOKit ? Way::macOSToo : Way::kernelOnly;
}

/// The bit of wdt='s number with which Apple's class has macOS watched. Without it checkWatchdog() returns at once, and watchdogd ends
constexpr int64_t kMacOSBit = 1 << 3;

/// What the log says once the watchdog is on, or is wholly off
constexpr const char *said(Way way, bool hasNumber, int64_t number)
{
    switch (way) {
    case Way::off:
        return "not switched on (boot-arg wdt=-1)";
    case Way::kernelOnly:
        return "started for the kernel only, as no boot argument asks for more";
    case Way::macOSToo:
        break;
    }
    if (!hasNumber) {
        return "started, watches macOS too (boot-arg -wdt-no-iokit)";
    }
    return (number & kMacOSBit) != 0 ? "started, watches macOS too (boot-arg wdt)" : "started for the kernel only, as boot-arg wdt has no 8 in it (wdt=-1 is off)";
}

/// A watchdog that somebody has left on before macOS. It may have next to nothing left, and with wdt=-1 nobody will pat it: it would restart the board in the middle of the start. True if there was one
template <typename Hardware, typename Registers>
bool stopWhatIsLeft(const Registers &registers)
{
    if (!Hardware::isOn(registers)) {
        return false;
    }
    Hardware::stop(registers);
    return true;
}

} // namespace WatchdogChoice

#endif /* WatchdogChoice_h */
