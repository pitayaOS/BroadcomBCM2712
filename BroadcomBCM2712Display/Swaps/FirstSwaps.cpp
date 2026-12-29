// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
#include "FirstSwaps.hpp"

namespace swapparts {

namespace {

class Text {
public:
    Text(char *to, uint32_t size) : at_(to), left_(size - 1) { *at_ = 0; }

    void letter(char c) {
        if (left_ == 0) return;
        *at_++ = c;
        *at_ = 0;
        --left_;
    }
    void words(const char *s) {
        while (*s != 0) letter(*s++);
    }
    void number(uint64_t n) {
        char digits[20];
        uint32_t count = 0;
        do digits[count++] = static_cast<char>('0' + n % 10);
        while ((n /= 10) != 0);
        while (count != 0) letter(digits[--count]);
    }
    void hex(uint32_t n) {
        words("0x");
        for (int shift = 28; shift >= 0; shift -= 4) letter("0123456789abcdef"[n >> shift & 15]);
    }
    void size(uint32_t width, uint32_t height) {
        number(width);
        letter('x');
        number(height);
    }

private:
    char *at_;
    uint32_t left_;
};

// CVPixelBuffer.h, lines 40 to 55: the formats that are small numbers.
struct Named {
    uint32_t format;
    const char *name;
};
constexpr Named kSmall[] = {
    {0x01, "1Monochrome"},
    {0x02, "2Indexed"},
    {0x04, "4Indexed"},
    {0x08, "8Indexed"},
    {0x10, "16BE555"},
    {0x18, "24RGB"},
    {0x20, "32ARGB"},
    {0x21, "1IndexedGray_WhiteIsZero"},
    {0x22, "2IndexedGray_WhiteIsZero"},
    {0x24, "4IndexedGray_WhiteIsZero"},
    {0x28, "8IndexedGray_WhiteIsZero"},
};

// Letters in quotes, a name without, and all others as a number: so no two
// formats look the same.
void writeFormat(Text &text, uint32_t format) {
    for (const Named &small : kSmall) {
        if (small.format == format) return text.words(small.name);
    }
    bool letters = true;
    for (int shift = 24; shift >= 0; shift -= 8) {
        const uint32_t c = format >> shift & 0xff;
        if (c < 0x20 || c > 0x7e || c == '\'') letters = false;
    }
    if (!letters) return text.hex(format);
    text.letter('\'');
    for (int shift = 24; shift >= 0; shift -= 8) text.letter(static_cast<char>(format >> shift & 0xff));
    text.letter('\'');
}

void writeLayers(Text &text, uint32_t changes) {
    static constexpr const char *kNames[kLayers] = {"picture", "pointer", "layer2", "layer3"};
    if (changes == 0) return text.words("none");
    bool first = true;
    for (uint32_t i = 0; i < kLayers; ++i) {
        if ((changes >> i & 1) == 0) continue;
        if (!first) text.letter('+');
        text.words(kNames[i]);
        first = false;
    }
    const uint32_t others = changes >> kLayers << kLayers;
    if (others == 0) return;
    if (!first) text.letter('+');
    text.hex(others);
}

// One word whatever it is given, so that a program can take the line apart.
void writeName(Text &text, const char *name) {
    if (name == nullptr || *name == 0) name = "unnamed";
    for (uint32_t i = 0; i < FirstSwaps::kNameSize && name[i] != 0; ++i) {
        text.letter(name[i] > 0x20 && name[i] < 0x7f && name[i] != '=' ? name[i] : '_');
    }
}

} // namespace

bool FirstSwaps::taken(const Swap &swap, bool lit, const PictureFacts &picture, uint32_t modeWidth, uint32_t modeHeight) {
    __atomic_fetch_add(&count_, 1, __ATOMIC_RELAXED);
    if (kept_ < lines_) {
        records_[kept_] = {swap.number, swap.changes, swap.intent, lit, swap.surface[0] != nullptr, picture, modeWidth, modeHeight};
        __atomic_store_n(&kept_, kept_ + 1, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&given_, __ATOMIC_RELAXED) < kept_;
}

bool FirstSwaps::line(char (&out)[kLineSize], const char *display) {
    uint32_t mine = __atomic_load_n(&given_, __ATOMIC_RELAXED);
    do {
        if (mine >= __atomic_load_n(&kept_, __ATOMIC_ACQUIRE)) return false;
    } while (!__atomic_compare_exchange_n(&given_, &mine, mine + 1, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED));

    const Record &r = records_[mine];
    Text text(out, kLineSize);
    text.words("swap-taken display=");
    writeName(text, display);
    text.words(" nth=");
    text.number(mine + 1);
    text.words(" of=");
    text.number(lines_);
    text.words(" number=");
    text.number(r.number);
    text.words(" layers=");
    writeLayers(text, r.changes);
    text.words(" intent=");
    text.number(r.intent);
    text.words(r.lit ? " lit=yes" : " lit=no");
    text.words(" mode=");
    text.size(r.modeWidth, r.modeHeight);
    text.words(" picture=");
    if ((r.changes & kPictureBit) == 0) {
        text.words("unchanged format=none");
    } else if (!r.hasPicture) {
        text.words("taken-away format=none");
    } else {
        text.size(r.picture.width, r.picture.height);
        text.words(" format=");
        writeFormat(text, r.picture.format);
    }
    return true;
}

} // namespace swapparts
