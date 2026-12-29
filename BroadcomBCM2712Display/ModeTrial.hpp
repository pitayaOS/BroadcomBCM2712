//
//  ModeTrial.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Which modes a port may show while nobody knows yet whether our switching works on a real one (bcm2712-display-modes=2). At first the firmware's own, which runs already. Then the one that somebody asks for,
//  and only for some seconds: whoever sees the picture says so, else the firmware's mode comes back by itself. No kernel dependencies.
//

#ifndef ModeTrial_hpp
#define ModeTrial_hpp

#include "Monitor.hpp"

namespace Display {

class ModeTrial
{
public:
    static constexpr uint32_t kSeconds = 20, kLeast = 5, kMost = 600;

    /// "3840x2160@60", or "@59.94": width, height, pictures a second with at most three digits after the point. False if it is anything else, and then nothing changes. The time counts from here
    bool ask(const char *text, uint32_t seconds, bool isTry, uint64_t now)
    {
        uint32_t width = 0, height = 0, whole = 0, thousandths = 0;
        if (seconds < kLeast || seconds > kMost || !number(text, width) || *text++ != 'x' || !number(text, height) || *text++ != '@' || !number(text, whole)) {
            return false;
        }
        if (*text == '.') {
            uint32_t digits = 0;
            for (text++; digits < 3 && *text >= '0' && *text <= '9'; digits++) {
                thousandths = 10 * thousandths + static_cast<uint32_t>(*text++ - '0');
            }
            for (uint32_t i = digits; i < 3; i++) {
                thousandths *= 10;
            }
            whole = digits == 0 ? 0 : whole;
        }
        if (*text != 0 || width == 0 || height == 0 || whole == 0 || whole > 999) {
            return false;
        }
        _width = width;
        _height = height;
        _rate = 1000 * whole + thousandths;
        _isTry = isTry;
        _wasAsked = _isOnTrial = true;
        _until = now + 1'000'000ull * seconds;
        return true;
    }
    /// The picture is there. False if nothing is on trial, or it came too late
    bool keep(uint64_t now)
    {
        const bool isInTime = _isOnTrial && now < _until;
        _isOnTrial = _isOnTrial && !isInTime;
        return isInTime;
    }
    /// True once for each trial that nobody has answered: from then on only the firmware's mode is allowed, as at the start
    bool isOver(uint64_t now)
    {
        if (!_isOnTrial || now < _until) {
            return false;
        }
        _isOnTrial = _isTry = false;
        _width = _height = _rate = 0;
        return true;
    }

    /// Whatever was asked for: only the firmware's mode again, but one that we set
    void end()
    {
        _isOnTrial = _isTry = false;
        _width = _height = _rate = 0;
        _wasAsked = true;
    }

    bool isOnTrial() const { return _isOnTrial; }
    /// Since the start: from then on the firmware's mode, too, is one that we set
    bool wasAsked() const { return _wasAsked; }
    /// With the signal's strength of another rate
    bool isTry() const { return _isTry; }
    bool allows(const Timing &timing, bool isFirmwares) const
    {
        if (_width == 0) {
            return isFirmwares;
        }
        const uint32_t rate = static_cast<uint32_t>((1000ull * timing.rate + 0x8000) >> 16), apart = rate > _rate ? rate - _rate : _rate - rate;
        return timing.h.active == _width && timing.v.active == _height && apart <= 10;       // 59.94 is not 60
    }

private:
    uint32_t _width = 0, _height = 0, _rate = 0;        ///< Asked for, the rate in thousandths; 0: the firmware's mode
    bool _isTry = false, _isOnTrial = false, _wasAsked = false;
    uint64_t _until = 0;                                ///< Microseconds

    static bool number(const char *&text, uint32_t &value)
    {
        const char *begin = text;
        for (value = 0; *text >= '0' && *text <= '9' && text - begin < 5; text++) {
            value = 10 * value + static_cast<uint32_t>(*text - '0');
        }
        return text != begin;
    }
};

} // namespace Display

#endif /* ModeTrial_hpp */
