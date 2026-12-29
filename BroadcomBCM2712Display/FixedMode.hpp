// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The one mode of a screen whose signal the firmware has set up.

#ifndef FIXED_MODE_HPP
#define FIXED_MODE_HPP

#include <stdint.h>

namespace fixed_mode {

struct Direction {
    uint16_t visible;
    uint16_t front;
    uint16_t pulse;
    uint16_t back;
    bool positive;

    friend constexpr bool operator==(const Direction &, const Direction &) = default;
};

struct Mode {
    Direction horizontal;
    Direction vertical;
    uint32_t rate;        // pictures a second, 16 bits after the point
    uint64_t pixelClock;  // 0: not known

    friend constexpr bool operator==(const Mode &, const Mode &) = default;
};

// Without a mode every number is 0.
struct Answer {
    bool exists;
    Mode mode;

    friend constexpr bool operator==(const Answer &, const Answer &) = default;
};

inline constexpr uint32_t kLargestSide = 4096;
inline constexpr uint32_t kRate = 60u << 16;

namespace detail {

struct Listed {
    Direction horizontal;
    Direction vertical;
};

inline constexpr bool kPlus = true;
inline constexpr bool kMinus = false;

// Visible, front, pulse, back: what CTA-861 or VESA's DMT lists.
inline constexpr Listed kListed[] = {
    {{640, 16, 96, 48, kMinus}, {480, 10, 2, 33, kMinus}},
    {{720, 16, 62, 60, kMinus}, {480, 9, 6, 30, kMinus}},
    {{800, 40, 128, 88, kPlus}, {600, 1, 4, 23, kPlus}},
    {{848, 16, 112, 112, kPlus}, {480, 6, 8, 23, kPlus}},
    {{1024, 24, 136, 160, kMinus}, {768, 3, 6, 29, kMinus}},
    {{1280, 110, 40, 220, kPlus}, {720, 5, 5, 20, kPlus}},
    {{1280, 48, 32, 80, kPlus}, {768, 3, 7, 12, kMinus}},
    {{1280, 72, 128, 200, kMinus}, {800, 3, 6, 22, kPlus}},
    {{1280, 96, 112, 312, kPlus}, {960, 1, 3, 36, kPlus}},
    {{1280, 48, 112, 248, kPlus}, {1024, 1, 3, 38, kPlus}},
    {{1360, 64, 112, 256, kPlus}, {768, 3, 6, 18, kPlus}},
    {{1400, 48, 32, 80, kPlus}, {1050, 3, 4, 23, kMinus}},
    {{1440, 48, 32, 80, kPlus}, {900, 3, 6, 17, kMinus}},
    {{1600, 24, 80, 96, kPlus}, {900, 1, 3, 96, kPlus}},
    {{1600, 64, 192, 304, kPlus}, {1200, 1, 3, 46, kPlus}},
    {{1680, 260, 40, 220, kPlus}, {720, 5, 5, 20, kPlus}},
    {{1680, 48, 32, 80, kPlus}, {1050, 3, 6, 21, kMinus}},
    {{1792, 128, 200, 328, kMinus}, {1344, 1, 3, 46, kPlus}},
    {{1856, 96, 224, 352, kMinus}, {1392, 1, 3, 43, kPlus}},
    {{1920, 88, 44, 148, kPlus}, {1080, 4, 5, 36, kPlus}},
    {{1920, 48, 32, 80, kPlus}, {1200, 3, 6, 26, kMinus}},
    {{1920, 128, 208, 344, kMinus}, {1440, 1, 3, 56, kPlus}},
    {{2048, 26, 80, 96, kPlus}, {1152, 1, 3, 44, kPlus}},
    {{2560, 248, 44, 148, kPlus}, {1080, 4, 5, 11, kPlus}},
    {{3840, 176, 88, 296, kPlus}, {2160, 8, 10, 72, kPlus}},
    {{4096, 88, 88, 128, kPlus}, {2160, 8, 10, 72, kPlus}},
};

struct Shape {
    uint32_t across;
    uint32_t down;
    uint32_t pulse;
};

// The first one that fits counts.
inline constexpr Shape kShapes[] = {
    {4, 3, 4}, {16, 9, 5}, {16, 10, 6}, {5, 4, 7}, {15, 9, 7},
};

constexpr uint32_t reducedPulse(uint32_t width, uint32_t height) {
    for (const Shape &shape : kShapes) {
        // Both sides count in steps of 8 pixels, rounded down.
        if (width / 8 == height * shape.across / (shape.down * 8)) {
            return shape.pulse;
        }
    }
    return 10;
}

// n lines last longer than 460 us if n * (50000/3 - 460) / height > 460,
// which is n > height * 69 / 2431 without a remainder left out.
constexpr uint32_t reducedPause(uint32_t height) {
    return height * 69 / 2431 + 1;
}

constexpr Direction reducedVertical(uint32_t width, uint32_t height) {
    constexpr uint32_t front = 3;
    constexpr uint32_t leastBack = 6;
    const uint32_t pulse = reducedPulse(width, height);
    const uint32_t pause = reducedPause(height);
    const uint32_t before = front + pulse;
    const uint32_t back = pause > before + leastBack ? pause - before : leastBack;
    return {static_cast<uint16_t>(height), static_cast<uint16_t>(front),
            static_cast<uint16_t>(pulse), static_cast<uint16_t>(back), kMinus};
}

}  // namespace detail

constexpr Answer modeFor(uint32_t width, uint32_t height) {
    Answer answer{};
    if (width < 1 || width > kLargestSide || height < 1 || height > kLargestSide) {
        return answer;
    }
    answer.exists = true;
    answer.mode.rate = kRate;
    for (const detail::Listed &listed : detail::kListed) {
        if (listed.horizontal.visible == width && listed.vertical.visible == height) {
            answer.mode.horizontal = listed.horizontal;
            answer.mode.vertical = listed.vertical;
            return answer;
        }
    }
    answer.mode.horizontal = {static_cast<uint16_t>(width), 48, 32, 80, detail::kPlus};
    answer.mode.vertical = detail::reducedVertical(width, height);
    return answer;
}

// macOS knows existing screens by these numbers.
static_assert(modeFor(1920, 1080) ==
              Answer{true, {{1920, 88, 44, 148, true}, {1080, 4, 5, 36, true}, 3932160, 0}});

}  // namespace fixed_mode

#endif
