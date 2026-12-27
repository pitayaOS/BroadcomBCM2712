//
//  Sleep.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Whether the link to the drive may sleep while it has nothing to do (PCI Express's ASPM), and when that is taken back. No kernel dependencies, for
//  the unit tests.
//
//  Off, unless the node of the PCI Express host has `link-sleep` or the boot argument bcm2712-link-sleep asks for it: 1 is L0s, 2 is L1, 3 both, as in
//  the standard's register. What an end does not offer is not used; the BCM2712's root port offers L1.
//
//  A drive may offer L1 and be bad at it. That shows in commands that take long, or in errors of the link. Then the link does not sleep any more
//  until the next start: a drive that is only slow for once loses nothing but that. It also ends when only one end has taken it, and with the driver.
//

#ifndef Sleep_hpp
#define Sleep_hpp

#include <stdint.h>

namespace NVMe {

constexpr uint32_t kSleepStates = 3;                    ///< L0s and L1

/// The boot argument, if there is one, goes before the node. What is not a number from 0 to 3 is no wish.
constexpr uint32_t sleepAsked(const uint32_t *argument, const uint32_t *node)
{
    const uint32_t *wish = argument != nullptr ? argument : node;
    return wish != nullptr && *wish <= kSleepStates ? *wish : 0;
}

/// How long a command has been under way. It may have begun after `now` was read, on another core: then not at all, and not for ever.
constexpr uint64_t openFor(uint64_t now, uint64_t since) { return since < now ? now - since : 0; }

/// Of the wanted states those whose way back is no longer than the drive says that it can bear. The numbers are the standard's classes, each twice as long as
/// the one before; 7 is "any" for what the drive bears. From both ends' link capabilities and the drive's device capabilities.
constexpr uint32_t bearable(uint32_t states, uint32_t driveBears, uint32_t driveLink, uint32_t portLink)
{
    constexpr auto fits = [](uint32_t bears, uint32_t one, uint32_t other) { return (one & 7) <= (bears & 7) && (other & 7) <= (bears & 7); };
    return (fits(driveBears >> 6, driveLink >> 12, portLink >> 12) ? states & 1 : 0) | (fits(driveBears >> 9, driveLink >> 15, portLink >> 15) ? states & 2 : 0);
}

enum class End : uint8_t { port, drive };
enum class Wake : uint8_t { no, slowCommands, linkErrors, oneEnd };

constexpr uint32_t kSilent = 0xffffffff;                ///< What control() gives for an end that does not answer

/// `Link` is any type with
///   bool set(uint32_t states)         both ends, in the standard's order; it reads, changes and writes, and does not look whether the read was answered
///   uint32_t control(End end)         that end's link control register
///   void restore(uint32_t control)    writes the drive's
template <class Link>
struct Sleep {
    Link link;
    uint32_t states = 0;                                ///< On, at one end at least, or not known to be off
    Wake why = Wake::no;                                ///< It was taken back

    /// Returns what both ends have on then
    uint32_t begin(uint32_t asked)
    {
        states = 0;
        why = Wake::no;
        _usual = kSilent;
        if (asked == 0 || link.control(End::port) == kSilent || link.control(End::drive) == kSilent) {
            return 0;
        }
        const bool done = link.set(asked);
        const uint32_t port = link.control(End::port), drive = link.control(End::drive);
        if (port == kSilent || drive == kSilent) {
            states = asked;                             // it may be on, so look() has something to take back
            return states;
        }
        _usual = drive & ~kSleepStates;
        states = (port | drive) & kSleepStates;
        if (states != 0 && (!done || ((port ^ drive) & kSleepStates) != 0)) {
            why = Wake::oneEnd;
            takeBack();
            return 0;
        }
        return states;
    }
    /// From time to time. What it returns is new: the link has just been told not to sleep any more. If the drive does not take that, it is told again each time.
    Wake look(bool slowCommands, bool linkErrors)
    {
        if (states == 0) {
            return Wake::no;
        }
        const bool isNew = why == Wake::no;
        if (isNew) {
            why = slowCommands ? Wake::slowCommands : linkErrors ? Wake::linkErrors : Wake::no;
            if (why == Wake::no) {
                return Wake::no;
            }
        }
        takeBack();
        return isNew ? why : Wake::no;
    }
    /// One try. To a drive that is silent nothing is written: from a read without an answer set() would make a register full of ones.
    void takeBack()
    {
        if (states == 0 || link.control(End::drive) == kSilent || !link.set(0)) {
            return;
        }
        const uint32_t drive = link.control(End::drive);
        if (drive == kSilent) {
            return;
        }
        if (_usual != kSilent && (drive & ~kSleepStates) != _usual) {   // it was silent just then
            link.restore(_usual);
            if (link.control(End::drive) != _usual) {
                return;
            }
        } else if ((drive & kSleepStates) != 0) {
            return;
        }
        if ((link.control(End::port) & kSleepStates) == 0) {            // all ones if it is silent
            states = 0;
        }
    }

private:
    uint32_t _usual = kSilent;                          ///< The drive's register but for the states
};

} // namespace NVMe

#endif /* Sleep_hpp */
