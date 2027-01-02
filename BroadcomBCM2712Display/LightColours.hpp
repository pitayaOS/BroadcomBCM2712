//
//  LightColours.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2027 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Two things that macOS asks of a display beside its colour filters, as far as the port's one matrix can do them:
//
//  | From macOS, as 27.3.1 sends it | Here |
//  |---|---|
//  | Night Shift: set_matrix() with place 9, a matrix for LINEAR light, some 50 to 110 of them for one soft change | NightShift::of(): each row is turned to what the monitor's encoded numbers need |
//  | The system's gamma, by which f.lux and games change colours: set_block(), a curve at place 0x10 for each colour | SystemGamma: a plain factor for each colour, else refused |
//
//  The port reckons with encoded numbers. For a grey a factor f in linear light is the factor encoded(f) there, exactly for white and nearly for the others; so each row is scaled by encoded(r) / r, with r
//  as the sum of the row, which is what becomes of white. Strong colours come near, not exactly.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef LightColours_hpp
#define LightColours_hpp

#include "PictureColours.hpp"

namespace Display {

/// sRGB's curve at 0/256 to 256/256, with 30 bits after the point, reckoned from its formula
inline constexpr uint32_t kEncoded[257] = {
    0x0, 0x32dc7f6, 0x56bff93, 0x711519c, 0x86a7c84, 0x9943654, 0xa9ce1b8, 0xb8ce3a5, 0xc69a00c, 0xd36c9b4, 0xdf70a9f, 0xeac60d4,
    0xf585537, 0xffc1dd8, 0x1098b459, 0x112ee523, 0x11bf5a05, 0x124aa1d3, 0x12d13604, 0x13537ee2, 0x13d1d6b9, 0x144c8c54, 0x14c3e4ee, 0x15381db9,
    0x15a96d19, 0x161803ae, 0x16840d1b, 0x16edb0ba, 0x1755122b, 0x17ba51ce, 0x181d8d25, 0x187edf30, 0x18de60b2, 0x193c2875, 0x19984b7d, 0x19f2dd37,
    0x1a4befa5, 0x1aa39383, 0x1af9d861, 0x1b4eccc3, 0x1ba27e3a, 0x1bf4f976, 0x1c464a5d, 0x1c967c1b, 0x1ce59932, 0x1d33ab84, 0x1d80bc67, 0x1dccd4a8,
    0x1e17fc9c, 0x1e623c22, 0x1eab9ab3, 0x1ef41f64, 0x1f3bd0ee, 0x1f82b5b8, 0x1fc8d3d6, 0x200e3113, 0x2052d2f7, 0x2096bec5, 0x20d9f986, 0x211c880a,
    0x215e6eeb, 0x219fb28e, 0x21e0572c, 0x222060d0, 0x225fd35b, 0x229eb284, 0x22dd01df, 0x231ac4db, 0x2357fec7, 0x2394b2ce, 0x23d0e402, 0x240c9554,
    0x2447c99b, 0x24828394, 0x24bcc5e5, 0x24f69319, 0x252feda7, 0x2568d7f1, 0x25a15443, 0x25d964d7, 0x26110bd3, 0x26484b4d, 0x267f2548, 0x26b59bb8,
    0x26ebb083, 0x2721657d, 0x2756bc6e, 0x278bb710, 0x27c0570f, 0x27f49e0c, 0x28288d9a, 0x285c2741, 0x288f6c81, 0x28c25eca, 0x28f4ff86, 0x29275013,
    0x295951c7, 0x298b05ec, 0x29bc6dc7, 0x29ed8a92, 0x2a1e5d7f, 0x2a4ee7b9, 0x2a7f2a62, 0x2aaf2698, 0x2adedd6d, 0x2b0e4fef, 0x2b3d7f26, 0x2b6c6c12,
    0x2b9b17ae, 0x2bc982ee, 0x2bf7aec0, 0x2c259c0f, 0x2c534bbd, 0x2c80bea9, 0x2cadf5ac, 0x2cdaf19c, 0x2d07b347, 0x2d343b79, 0x2d608af8, 0x2d8ca286,
    0x2db882e2, 0x2de42cc6, 0x2e0fa0e8, 0x2e3adff9, 0x2e65eaa9, 0x2e90c1a2, 0x2ebb658c, 0x2ee5d70a, 0x2f1016bc, 0x2f3a2541, 0x2f640333, 0x2f8db127,
    0x2fb72fb4, 0x2fe07f6a, 0x3009a0d6, 0x30329486, 0x305b5b02, 0x3083f4d1, 0x30ac6276, 0x30d4a473, 0x30fcbb47, 0x3124a76f, 0x314c6964, 0x317401a0,
    0x319b7098, 0x31c2b6c1, 0x31e9d48b, 0x3210ca67, 0x323798c4, 0x325e400c, 0x3284c0a9, 0x32ab1b05, 0x32d14f86, 0x32f75e90, 0x331d4886, 0x33430dcb,
    0x3368aebd, 0x338e2bbb, 0x33b38521, 0x33d8bb4b, 0x33fdce92, 0x3422bf4f, 0x34478dd9, 0x346c3a84, 0x3490c5a4, 0x34b52f8e, 0x34d97891, 0x34fda0ff,
    0x3521a925, 0x35459153, 0x356959d4, 0x358d02f4, 0x35b08cfd, 0x35d3f839, 0x35f744ee, 0x361a7365, 0x363d83e4, 0x366076ae, 0x36834c08, 0x36a60436,
    0x36c89f78, 0x36eb1e10, 0x370d803e, 0x372fc642, 0x3751f059, 0x3773fec1, 0x3795f1b6, 0x37b7c975, 0x37d98637, 0x37fb2838, 0x381cafb0, 0x383e1cd9,
    0x385f6fe9, 0x3880a918, 0x38a1c89b, 0x38c2ceaa, 0x38e3bb78, 0x39048f39, 0x39254a22, 0x3945ec64, 0x39667632, 0x3986e7be, 0x39a74138, 0x39c782d0,
    0x39e7acb7, 0x3a07bf1b, 0x3a27ba2a, 0x3a479e13, 0x3a676b02, 0x3a872125, 0x3aa6c0a7, 0x3ac649b5, 0x3ae5bc79, 0x3b05191d, 0x3b245fcc, 0x3b4390b0,
    0x3b62abf1, 0x3b81b1b8, 0x3ba0a22d, 0x3bbf7d78, 0x3bde43bf, 0x3bfcf52a, 0x3c1b91de, 0x3c3a1a02, 0x3c588dbb, 0x3c76ed2d, 0x3c95387d, 0x3cb36fcf,
    0x3cd19347, 0x3cefa308, 0x3d0d9f35, 0x3d2b87f0, 0x3d495d5b, 0x3d671f99, 0x3d84ceca, 0x3da26b10, 0x3dbff48b, 0x3ddd6b5a, 0x3dfacf9f, 0x3e182179,
    0x3e356106, 0x3e528e66, 0x3e6fa9b8, 0x3e8cb319, 0x3ea9aaa7, 0x3ec69080, 0x3ee364c1, 0x3f002788, 0x3f1cd8f0, 0x3f397916, 0x3f560817, 0x3f72860e,
    0x3f8ef316, 0x3fab4f4a, 0x3fc79ac6, 0x3fe3d5a5, 0x40000000,
};

/// What linear light `part`, 0 to 1 with 32 bits after the point, is for the monitor; the same form
constexpr int64_t encoded(int64_t part)
{
    if (part <= 0) {
        return 0;
    }
    if (part >= PictureColours::kOne) {
        return PictureColours::kOne;
    }
    const int64_t step = part >> 24, rest = part & 0xffffff, low = kEncoded[step];
    return (low << 2) + ((kEncoded[step + 1] - low) * rest >> 22);
}

struct NightShift {
    static constexpr uint32_t kPlace = 9;

    /// False: no such matrix, or one that makes white brighter than it can be
    static constexpr bool of(const unsigned long long (&given)[3][3], PictureColours &to)
    {
        PictureColours c;
        for (int row = 0; row < 3; row++) {
            int64_t sum = 0;
            for (int column = 0; column < 3; column++) {
                const auto value = static_cast<int64_t>(given[row][column]);
                if (value < -kLargest || value > kLargest) {
                    return false;
                }
                c.factors[row][column] = value;
                sum += value;
            }
            if (sum < kDarkest || sum > kOne + kSlack) {
                return false;
            }
            const int64_t light = encoded(sum) >> 12, by = sum >> 12;   // 20 bits are enough, and no product is too large
            for (int column = 0; column < 3; column++) {
                c.factors[row][column] = by == light ? c.factors[row][column] : c.factors[row][column] * light / by;
            }
        }
        to = c;
        return true;
    }

private:
    static constexpr int64_t kOne = PictureColours::kOne, kLargest = 2 * kOne, kDarkest = kOne / 256, kSlack = kOne / 100;
};

/// Three curves make one change, one for each colour or one for several. They belong together by the number that comes with them, the swap's
class SystemGamma
{
public:
    static constexpr uint32_t kPlace = 0x10;
    enum class Says : uint32_t {
        waits,              ///< Taken, and there are more to come
        complete,           ///< Taken, and factors() are the new ones
        refused,            ///< No plain factor
        refusedAll,         ///< As one of the three was none, all are at an end: factors() are 1
    };

    /// `words`: the block from its third word on: the kind, and for kind 3 exponent, factor and what is added, as 32-bit floating point
    constexpr Says take(uint64_t swap, uint32_t colours, const uint32_t (&words)[4])
    {
        if (colours == 0 || colours > 7) {
            return Says::refused;
        }
        if (swap != _swap || (_have & colours) != 0) {
            _swap = swap;
            _have = 0;
            _isPlain = true;
        }
        int64_t factor = 0;
        const bool isPlain = words[0] == 3 && words[1] == 0x3f800000 && words[3] == 0 && fixed(words[2], factor);
        for (uint32_t i = 0; i < 3; i++) {
            _next[i] = (colours >> i & 1) != 0 ? factor : _next[i];
        }
        _isPlain = _isPlain && isPlain;
        _have |= colours;
        if (_have != 7) {
            return isPlain ? Says::waits : Says::refused;
        }
        for (uint32_t i = 0; i < 3; i++) {
            _factors[i] = _isPlain ? _next[i] : PictureColours::kOne;
        }
        _have = 0;
        return _isPlain ? Says::complete : Says::refusedAll;
    }
    constexpr PictureColours colours() const
    {
        PictureColours c;
        for (uint32_t i = 0; i < 3; i++) {
            c.factors[i][i] = _factors[i];
        }
        return c;
    }

    /// A number from 0 to 1 in 32-bit floating point. The kernel has no such numbers
    static constexpr bool fixed(uint32_t bits, int64_t &to)
    {
        const uint32_t power = bits >> 23;                              // with the sign
        if (bits > 0x3f800000) {
            return false;
        }
        const int64_t all = (bits & 0x7fffff) | 0x800000;
        to = power < 95 ? 0 : power >= 118 ? all << (power - 118) : all >> (118 - power);
        return true;
    }

private:
    uint64_t _swap = ~0ull;
    uint32_t _have = 0;
    bool _isPlain = true;
    int64_t _next[3] = {}, _factors[3] = { PictureColours::kOne, PictureColours::kOne, PictureColours::kOne };
};

} // namespace Display

#endif /* LightColours_hpp */
