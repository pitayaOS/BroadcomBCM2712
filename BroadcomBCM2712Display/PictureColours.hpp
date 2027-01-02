//
//  PictureColours.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What becomes of a picture's colours on the way to the cable: macOS's colour filter (ColorMatrix.hpp), and then the range of the mode. The port has one matrix for
//  both (PortColours), so the two are made into one, and rounded once. What the port's numbers do not hold is refused and never cut.
//
//  THE BLOCK COUNTS ITS COLOURS ONE PLACE ON. Measured at the cable on a D0 with fields of known colours, for RGB with the order word 0x354021: what comes out for colour i of colour j is the number in row
//  i + 1 and column j + 1 of the block, cyclic, with red, green and blue as 0, 1 and 2. So words() puts each number there. A mode's own words have the same number for each colour, and a grey filter
//  makes three equal rows: neither shows it. An offset goes with its row; that is not measured.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef PictureColours_hpp
#define PictureColours_hpp

#include "ColorMatrix.hpp"
#include "PortWords.hpp"

namespace Display {

/// What the port's matrix holds now, as it was read: a mode's own words, or somebody else's
struct ColoursNow {
    static constexpr uint32_t kWords = 8;
    /// From dvp +0x100 or +0x180 on: the switch, the six with two numbers each, and the one apart
    static constexpr uint32_t offset(uint32_t i) { return i < 7 ? 4 * i : 0x2c; }
    uint32_t words[kWords];

    static constexpr uint32_t word(const PortColours &c, uint32_t i) { return i == 0 ? c.control : i < 7 ? c.words[i - 1] : c.extra; }
    /// The first word that is not this mode's; kWords if all are
    constexpr uint32_t other(bool isLimited) const
    {
        const PortColours range = PortColours::rgb(isLimited);
        for (uint32_t i = 0; i < kWords; i++) {
            if (words[i] != word(range, i)) {
                return i;
            }
        }
        return kWords;
    }
};

/// 32 bits after the point, as macOS's
struct PictureColours {
    int64_t factors[3][3] = { { kOne, 0, 0 }, { 0, kOne, 0 }, { 0, 0, kOne } };
    int64_t offsets[3] = {};                                    ///< In the picture's whole range

    static constexpr int64_t kOne = Compositor::ColorMatrix::kOne, kMost = 4 * kOne;

    /// False if a number is beyond what any filter needs: then the sums below could not be trusted
    static constexpr bool of(const Compositor::ColorMatrix *filter, PictureColours &to)
    {
        PictureColours c;
        if (filter != nullptr) {
            for (int row = 0; row < 3; row++) {
                if (!isSmall(filter->before[row]) || !isSmall(filter->after[row])) {
                    return false;
                }
                __int128 offset = static_cast<__int128>(filter->after[row]) * kOne;
                for (int column = 0; column < 3; column++) {
                    if (!isSmall(filter->factors[row][column]) || !isSmall(filter->before[column])) {
                        return false;
                    }
                    c.factors[row][column] = filter->factors[row][column];
                    offset += static_cast<__int128>(filter->factors[row][column]) * filter->before[column];
                }
                c.offsets[row] = divided(offset, kOne);
            }
        }
        to = c;
        return true;
    }

    /// This one, and then `next`. False if the numbers grow beyond all use; nothing is changed then
    constexpr bool follow(const PictureColours &next)
    {
        PictureColours c;
        for (int row = 0; row < 3; row++) {
            __int128 offset = static_cast<__int128>(next.offsets[row]) * kOne;
            for (int column = 0; column < 3; column++) {
                __int128 sum = 0;
                for (int k = 0; k < 3; k++) {
                    sum += static_cast<__int128>(next.factors[row][k]) * factors[k][column];
                }
                c.factors[row][column] = divided(sum, kOne);
                offset += static_cast<__int128>(next.factors[row][column]) * offsets[column];
                if (!isSmall(c.factors[row][column])) {
                    return false;
                }
            }
            c.offsets[row] = divided(offset, kOne);
            if (!isSmall(c.offsets[row] / 4)) {
                return false;
            }
        }
        *this = c;
        return true;
    }

    constexpr bool changesNothing() const
    {
        for (int row = 0; row < 3; row++) {
            for (int column = 0; column < 3; column++) {
                if (factors[row][column] != (row == column ? kOne : 0)) {
                    return false;
                }
            }
            if (offsets[row] != 0) {
                return false;
            }
        }
        return true;
    }

    /// The port's words for a mode with RGB. Without a change they are PortColours::rgb()'s own. False: the port has no such number
    constexpr bool words(bool isLimited, PortColours &result) const
    {
        const PortColours range = PortColours::rgb(isLimited);
        if (changesNothing()) {
            result = range;
            return true;
        }
        const int64_t part = isLimited ? 219 : 255, black = isLimited ? 16 * 64 : 0;                    // of 255 steps, and in 64ths of one
        int32_t f[3][3] = {}, offset[3] = {};                                                           // as the block counts
        for (int row = 0; row < 3; row++) {
            const int to = (row + 1) % 3;
            for (int column = 0; column < 3; column++) {
                int32_t &factor = f[to][(column + 1) % 3];
                factor = static_cast<int32_t>(divided(static_cast<__int128>(factors[row][column]) * PortColours::kOne * part, static_cast<__int128>(kOne) * 255));
                if (!holds(factor)) {
                    return false;
                }
            }
            offset[to] = static_cast<int32_t>(black + divided(static_cast<__int128>(offsets[row]) * 64 * part, kOne));
            if (!holds(offset[to])) {
                return false;
            }
        }
        result = PortColours::packed(f, offset, false);
        return true;
    }

private:
    static constexpr bool isSmall(int64_t value) { return value >= -kMost && value <= kMost; }
    static constexpr bool holds(int32_t value) { return value >= -0x8000 && value <= 0x7fff; }
    static constexpr int64_t divided(__int128 value, __int128 by) { return static_cast<int64_t>((value >= 0 ? value + by / 2 : value - by / 2) / by); }
};

} // namespace Display

#endif /* PictureColours_hpp */
