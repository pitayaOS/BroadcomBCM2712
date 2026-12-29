//
//  Refresh.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The port's real refresh, from the only thing that it says of it without an interrupt: the row that it is at. Up to the picture's height, where it stays in the blank. Used with the boot argument
//  bcm2712-display-refresh=1: a swap ends when the port has begun a new picture, and WindowServer is told when that was. Without it a swap ends one picture's time after the one before, by the clock,
//  wherever the port is then.
//

#ifndef Refresh_hpp
#define Refresh_hpp

#include <stdint.h>

namespace Display {

/// Waits for a new picture. All times are microseconds. Asked again after each sleep, as sleeps are longer than they should be
struct Refresh {
    static constexpr uint32_t kNoRow = ~0u;

    enum class End : uint8_t { waits, begun, stands };

    Refresh() = default;
    /// `row` as it is now, or kNoRow; `period`: of one picture
    constexpr Refresh(uint64_t now, uint32_t row, uint32_t height, uint32_t period) : _from(now), _row(row), _height(height), _period(period) {}

    constexpr bool isPossible() const { return _row != kNoRow && _height != 0 && _period != 0; }

    /// How long to sleep before the next look, by the row of the last one: to about the new picture's begin, at least a millisecond
    constexpr uint32_t sleep() const { return longer(sinceBegin(_row, _height, _period)); }

    constexpr End look(uint64_t now, uint32_t row)
    {
        if (row == kNoRow || now - _from > 3ull * _period) {
            return End::stands;
        }
        // Rows only go up in a picture. A sleep that was so long that the port is further than before in the next one is seen by the time
        const bool isNew = row < _row || (row < _height && now - _from >= _period);
        _row = row;
        return isNew && row < _height ? End::begun : End::waits;
    }

    /// How long ago the picture began in which the port is at `row`. The blank is a 24th of the rows with all modes of television, 1080p and 2160p among them, and less with some of computers': wrong by 0.2 ms at most.
    /// In the blank: as if at its begin
    static constexpr uint32_t sinceBegin(uint32_t row, uint32_t height, uint32_t period)
    {
        return static_cast<uint32_t>(static_cast<uint64_t>(period) * 24 * (row < height ? row : height) / (25ull * height));
    }

private:
    uint64_t _from = 0;
    uint32_t _row = kNoRow, _height = 0, _period = 0;

    constexpr uint32_t longer(uint32_t since) const { return _period > since + 1'000 ? _period - since : 1'000; }
};

} // namespace Display

#endif /* Refresh_hpp */
