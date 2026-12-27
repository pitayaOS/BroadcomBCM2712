//
//  Link.hpp
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The link between the root port and the drive while it is in use: counts its errors at both ends, and lowers its speed when there are too many.
//
//  Lowering the speed is what the PCI Express standard provides for: the root port gets another target speed and trains the link again. Requests that
//  are under way wait and are repeated by the link itself, and the drive is not reset. So it can be done while macOS runs from the drive.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac against a model of both ends. `Ports` is any type with
//  `uint32_t read(End, uint32_t offset)`, `void write16(End, uint32_t offset, uint16_t)`, `void write32(End, uint32_t offset, uint32_t)` for the two
//  configuration spaces, offsets from 0 to 0xfff, and `void sleep(uint32_t milliseconds)`. An end that does not answer reads as all ones.
//
//  Source: the PCI Express Base Specification, for places and meanings of all fields.
//

#ifndef Link_hpp
#define Link_hpp

#include <stdint.h>

namespace PCIe {

enum class End : uint8_t { port, drive };

/// What the errors of a link are, in the order of the counts
enum class LinkError : uint8_t { receiver, badPacket, badLinkPacket, repeatedTooOften, answerLate, count };

template <class Ports>
class Link {
public:
    static constexpr uint32_t kDefaultSpeed = 2, kHighestSpeed = 3;     ///< Generations: 5 and 8 GT/s
    static constexpr uint32_t kLooks = 60, kLimit = 6;                  ///< So many of the last so many looks with an error are too many
    static constexpr uint32_t kTrainingLimit = 1000, kTrainingPause = 5;    ///< Milliseconds

    enum class Found : uint8_t { nothing, errors, tooMany };

    struct Counts {
        uint64_t looks, withErrors;                                     ///< An error that comes twice between two looks shows once
        uint64_t errors[2][static_cast<int>(LinkError::count)];         ///< By End and LinkError: looks that found it
    };

    explicit Link(Ports ports = {}) : ports(ports) {}

    /// Finds the registers of both ends, and clears what is left from the start: training makes errors of its own. False if there is no drive or the
    /// root port lacks them. A drive may lack those for errors, which are an option: then only the root port's count.
    bool begin()
    {
        _express = 0;
        const uint32_t express = expressCapability(End::port);
        _errors[0] = errorCapability(End::port);
        _errors[1] = errorCapability(End::drive);
        if (express == 0 || _errors[0] == 0 || ports.read(End::drive, 0) == 0xffffffff) {
            return false;
        }
        _express = express;
        _driveExpress = expressCapability(End::drive);
        takeErrors(End::port);
        takeErrors(End::drive);
        _recent = 0;
        return true;
    }
    bool isKnown() const { return _express != 0; }
    bool countsDrive() const { return isKnown() && _errors[1] != 0; }

    /// To be called about once a second. Only errors that say something about the link count: not those about a request that nobody takes.
    Found look()
    {
        bool any = false;
        for (int e = 0; e < 2; e++) {
            const uint32_t found = takeErrors(static_cast<End>(e));
            for (int i = 0; i < static_cast<int>(LinkError::count); i++) {
                if ((found & bitOf(static_cast<LinkError>(i))) != 0) {
                    counts.errors[e][i]++;
                    any = true;
                }
            }
        }
        counts.looks++;
        counts.withErrors += any;
        _recent = (_recent << 1 | static_cast<uint64_t>(any)) & ((1ull << kLooks) - 1);
        return !any ? Found::nothing : recent() >= kLimit ? Found::tooMany : Found::errors;
    }
    uint32_t recent() const { return static_cast<uint32_t>(__builtin_popcountll(_recent)); }

    uint32_t speed() { return isKnown() ? ports.read(End::port, _express + kLinkControl) >> 16 & 0xf : 0; }
    uint32_t width() { return isKnown() ? ports.read(End::port, _express + kLinkControl) >> 20 & 0x3f : 0; }

    /// What the link may do at one end when nothing is to be sent. 1: L0s, 2: L1. IOPCIFamily sets it, if a driver asks for it
    uint32_t sleepStates(End end)
    {
        const uint32_t express = !isKnown() ? 0 : end == End::port ? _express : _driveExpress;
        const uint32_t control = express != 0 ? ports.read(end, express + kLinkControl) : 0;
        return control == 0xffffffff ? 0 : control & 3;
    }

    /// Trains the link again with another highest speed. The link may choose a lower one. False if it was busy or has not come back in time.
    bool setSpeed(uint32_t generation)
    {
        if (!isKnown() || generation < 1 || generation > kHighestSpeed || !waitForTraining()) {
            return false;
        }
        const uint32_t base = _express;
        ports.write16(End::port, base + kLinkControl2, static_cast<uint16_t>((ports.read(End::port, base + kLinkControl2) & 0xfff0) | generation));
        ports.write16(End::port, base + kLinkControl, static_cast<uint16_t>((ports.read(End::port, base + kLinkControl) & 0xffff) | kTrainAgain));
        ports.sleep(kTrainingPause);
        const bool back = waitForTraining();
        takeErrors(End::port);                                          // those of the training
        takeErrors(End::drive);
        _recent = 0;
        return back && ports.read(End::drive, 0) != 0xffffffff;
    }

    Ports ports;
    Counts counts = { };

private:
    static constexpr uint32_t kLinkControl = 0x10, kLinkControl2 = 0x30;        ///< In the Express capability; the link's status is the first one's upper half
    static constexpr uint32_t kTrainAgain = 1 << 5, kTraining = 1u << 27;
    static constexpr uint32_t kCorrectable = 0x10;                              ///< In the error capability; written ones clear

    static constexpr uint32_t bitOf(LinkError error)
    {
        constexpr uint32_t bits[] = { 1 << 0, 1 << 6, 1 << 7, 1 << 8, 1 << 12 };
        return bits[static_cast<int>(error)];
    }

    bool waitForTraining()
    {
        for (uint32_t waited = 0; (ports.read(End::port, _express + kLinkControl) & kTraining) != 0; waited += kTrainingPause) {
            if (waited >= kTrainingLimit) {
                return false;
            }
            ports.sleep(kTrainingPause);
        }
        return true;
    }

    /// The link's errors at one end since the last time. Only these are cleared.
    uint32_t takeErrors(End end)
    {
        constexpr uint32_t kOurs = 1 << 0 | 1 << 6 | 1 << 7 | 1 << 8 | 1 << 12;
        if (_errors[static_cast<int>(end)] == 0) {
            return 0;
        }
        const uint32_t at = _errors[static_cast<int>(end)] + kCorrectable, all = ports.read(end, at), found = all == 0xffffffff ? 0 : all & kOurs;
        if (found != 0) {
            ports.write32(end, at, found);
        }
        return found;
    }

    uint32_t expressCapability(End end)
    {
        const uint32_t status = ports.read(end, 0x04);
        if (status == 0xffffffff || (status >> 16 & 0x10) == 0) {
            return 0;
        }
        uint32_t at = ports.read(end, 0x34) & 0xfc;
        for (int i = 0; i < 48 && at >= 0x40; i++) {
            const uint32_t head = ports.read(end, at);
            if ((head & 0xff) == 0x10) {
                return at;
            }
            at = head >> 8 & 0xfc;
        }
        return 0;
    }

    uint32_t errorCapability(End end)
    {
        uint32_t at = 0x100;
        for (int i = 0; i < 960 && at >= 0x100; i++) {
            const uint32_t head = ports.read(end, at);
            if (head == 0 || head == 0xffffffff) {
                return 0;
            }
            if ((head & 0xffff) == 0x0001) {
                return at;
            }
            at = head >> 20 & 0xffc;
        }
        return 0;
    }

    uint32_t _driveExpress = 0;                                         ///< 0: it has none
    uint32_t _express = 0;                                              ///< The root port's Express capability; 0 until begin() has found all
    uint32_t _errors[2] = { };                                          ///< Both ends' capability for errors; 0 if there is none
    uint64_t _recent = 0;                                               ///< One bit for each of the last looks
};

/// The generation that a node's `max-link-speed` asks for. Without the property, or with a value that is none, the default.
constexpr uint32_t speedAsked(const uint32_t *property) { return property != nullptr && *property >= 1 && *property <= 3 ? *property : 2; }

} // namespace PCIe

#endif /* Link_hpp */
