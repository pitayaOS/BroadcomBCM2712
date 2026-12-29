// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The numbers of modes and of the colour, the identities, and the dots per inch.
//
// The longest lists that are tried: the driver's 32 modes, 128, and 262145. An
// EDID has at most 256 blocks of 128 bytes, 262144 bits; it cannot name more
// modes than it has bits. every.cpp tries all numbers of 32 bits.
#include "Check.hpp"
#if __has_include("DisplayNumbers.hpp")  // else AppleStateTests.mm has it already
#include "DisplayNumbers.hpp"
#endif

namespace {

using namespace frame;

static_assert(kColourNumber != 0 && kColourNumber != UINT32_MAX);

// Numbers near every edge that a search could have: the ends of the list, 0, the
// greatest, the colour's, and each given number with one more bit set, which is
// what a number cut to fewer bits would mix up.
std::vector<uint32_t> edges(uint32_t count)
{
    std::vector<uint32_t> out = {0, 1, 2, count - 1, count, count + 1, count + 2, 2 * count,
                                 UINT32_MAX, UINT32_MAX - 1, INT32_MAX, 0x80000000, 0x80000001,
                                 kColourNumber - 1, kColourNumber, kColourNumber + 1};
    for (uint32_t bit = 0; bit < 32; bit++)
        for (uint32_t near : {0u, 1u, count})
            out.push_back((1u << bit) + near);
    return out;
}

void lists()
{
    for (uint32_t count : {0u, 1u, 2u, 3u, 31u, 32u, 127u, 128u, 262144u, 262145u}) {
        scenario = "a list of " + std::to_string(count);
        for (uint32_t number : edges(count)) {
            uint32_t place = UINT32_MAX;
            const bool found = findMode(number, count, &place);
            CHECK(found == (number >= 1 && number <= count));
            CHECK(place == (found ? number - 1 : UINT32_MAX));  // else it is left alone
        }
        for (uint32_t i = 0; i < count; i++) {
            uint32_t place = UINT32_MAX;
            CHECK(findMode(numberOfMode(i), count, &place) && place == i);
            CHECK(numberOfMode(i) != 0 && numberOfMode(i) != kColourNumber);
        }
    }
}

void identities()
{
    scenario = "identities";
    CHECK(strcmp(kDisplayUUID[0], kDisplayUUID[1]) != 0);
    for (const char *uuid : kDisplayUUID) {
        CHECK(strlen(uuid) == 36);
        for (unsigned i = 0; i < 36; i++) {
            const bool isDash = i == 8 || i == 13 || i == 18 || i == 23;
            CHECK(isDash ? uuid[i] == '-' : strchr("0123456789ABCDEF", uuid[i]) != nullptr);
        }
    }
}

void dots()
{
    scenario = "dots per inch";
    for (uint64_t cm = 1; cm <= 255; cm++) {
        for (uint64_t width = 0; width <= 65535; width++) {
            // The answer d is right if d - width * 254 / (cm * 100) lies in (-1/2, 1/2].
            const int64_t d = dotsPerInch(uint32_t(width), uint32_t(cm));
            const int64_t twice = 2 * (d * int64_t(cm) * 100 - int64_t(width) * 254);
            if (twice > int64_t(cm) * 100 || twice <= -int64_t(cm) * 100) {
                CHECK(!"wrong dots per inch");
                return;
            }
        }
    }
    CHECK(dotsPerInch(1920, 52) == 94 && dotsPerInch(3840, 60) == 163);
    CHECK(dotsPerInch(1920, 0) == 0 && dotsPerInch(0, 52) == 0 && dotsPerInch(1, 255) == 0);
    CHECK(dotsPerInch(UINT32_MAX, 1) == 0);             // no 32-bit number for it
    CHECK(dotsPerInch(UINT32_MAX, 2) == 0 && dotsPerInch(UINT32_MAX, 3) == 3636405643u);
    CHECK(dotsPerInch(UINT32_MAX, UINT32_MAX) == 3);    // 2.54
    CHECK(dotsPerInch(1, UINT32_MAX) == 0);
}

}

void testNumbers()
{
    lists();
    identities();
    dots();
}
