//
//  Monitor.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What a monitor says about itself: from its EDID to a name, a size and a list of modes, each with the forms of colour that fit through the cable.
//
//  An EDID is up to 256 blocks of 128 bytes, each with a checksum. The first is VESA's; behind it, for HDMI, comes at least one of CTA-861's ("CTA block").
//
//  | Read | From |
//  |---|---|
//  | Name, maker, numbers, size, detailed, standard and established timings | VESA E-EDID, release A |
//  | Numbers of the standard and established timings (kStandards) | VESA DMT |
//  | Numbers of the short codes (kShortCodes), data blocks, 4:2:0 | CTA-861-G |
//  | Largest rate, deep colour, scrambling, the four codes of HDMI 1.4 | HDMI 1.4b and 2.0: their vendor blocks |
//  | Detailed timings of an extension block of the kind 0x70 | VESA DisplayID, 1.x (type I) and 2.x (type VII). The layout is as Apple's IOAVFamily, libdisplay-info and edid-decode (both MIT licence) read it |
//
//  Both tables agree, number by number, with those in Apple's IOAVFamily, and the short codes with the standard's text.
//
//  The preferred mode is the first detailed timing, as VESA has it. CTA-861 lets the first short code go before it if the monitor counts no native timing, and has a block with an order of its own (tag 13).
//  Neither is followed: on a monitor for a desk the detailed timing is the one with a dot for each pixel.
//
//  What is left out, on purpose:
//  - Interlaced timings and those with repeated pixels, wider or higher than 4096, smaller than 640 x 480, slower than 20 Hz.
//  - Of two timings with the same size and the same rate in whole Hz the later one. The order is: detailed, short codes, HDMI 1.4's codes, DisplayID, standard, established. So 59.94 and 60 Hz are one mode.
//  - A block with a wrong checksum: nothing is taken from it, the others count. If it is the first, there is no EDID at all.
//  - Of DisplayID all but the detailed timings: its shorter forms of a timing (types II to VI, VIII to X), CTA's data blocks inside of it, and its mark for a preferred timing, which from
//    revision 2 of a data block on says that 4:2:0 is possible (edid-decode). Its timings in stereo, too, even those that a viewer can switch to stereo.
//  - Any other kind of block: only counted.
//  - Standard timings that VESA's list does not have: they would need a formula. So do the three-byte CVT codes (descriptor 0xF8).
//  - YCbCr 4:4:4: it needs as much as RGB, which every monitor takes.
//
//  Nothing outside of the given bytes is read, whatever they are, and nothing is allocated. A Monitor has more than 1 KB: make it a member, not a local variable.
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef Monitor_hpp
#define Monitor_hpp

#include <stdint.h>

namespace Display {

constexpr uint32_t MHz = 1000000;

/// One direction of a timing, in pixels or lines.
struct Axis {
    uint16_t active, front, sync, back;
    bool isPositive;                    ///< The sync pulse

    constexpr uint32_t total() const { return static_cast<uint32_t>(active) + front + sync + back; }
    constexpr bool operator==(const Axis &) const = default;
    /// The same but for the sign of the pulse
    constexpr bool hasPartsOf(const Axis &other) const { return active == other.active && front == other.front && sync == other.sync && back == other.back; }
};

struct Timing {
    Axis h, v;
    uint32_t clock;                     ///< Pixels a second, those in the blanking included. 0 if only the size is known
    uint32_t rate;                      ///< Pictures a second, 16 bits after the point

    constexpr uint32_t wholeRate() const { return (rate + 0x8000) >> 16; }
    constexpr bool looksLike(const Timing &other) const { return h.active == other.h.active && v.active == other.v.active && wholeRate() == other.wholeRate(); }
    /// The same but for two things. The clock may be that of 59.94 Hz here and of 60 there: a short code means both. And the pulses may have other signs: monitors list a short code's timing with
    /// a sign that is not the standard's, and mean the same
    constexpr bool isSameAs(const Timing &other) const
    {
        const uint32_t apart = clock > other.clock ? clock - other.clock : other.clock - clock;
        return h.hasPartsOf(other.h) && v.hasPartsOf(other.v) && apart <= clock / 400;
    }
};

/// Both directions must have a total that is not 0
constexpr Timing makeTiming(Axis h, Axis v, uint32_t clock)
{
    const uint64_t pixels = static_cast<uint64_t>(h.total()) * v.total();
    return { h, v, clock, static_cast<uint32_t>((static_cast<uint64_t>(clock) * 65536 + pixels / 2) / pixels) };
}

/// The forms in which colour goes over the cable. Bits: a mode has all that it can have.
enum Form : uint8_t {
    kRGB8 = 1, kRGB10 = 2, kRGB12 = 4,
    k422 = 8,                           ///< Two neighbours share their colour. Always sent with 12 bits; a source with 8 or 10 fills up with zeros
    k420x8 = 16, k420x10 = 32, k420x12 = 64,        ///< Four neighbours share theirs
    kFull = kRGB8 | kRGB10 | kRGB12 | k422, k420 = k420x8 | k420x10 | k420x12, kAllForms = kFull | k420,
};

/// What the cable carries for it on each of its three pairs: characters a second. HDMI calls it the TMDS character rate
constexpr uint64_t cableRate(uint32_t clock, Form form)
{
    const uint64_t eighths = form == kRGB10 ? 10 : form == kRGB12 ? 12 : form == k420x8 ? 4 : form == k420x10 ? 5 : form == k420x12 ? 6 : 8;
    return (clock * eighths + 7) / 8;
}

/// Above this, HDMI 2.0 wants the signal scrambled, and the monitor told so over its data line (SCDC)
constexpr uint32_t kScrambleAbove = 340 * MHz;
/// HDMI has no slower signal
constexpr uint32_t kSlowestRate = 25 * MHz;
/// What a monitor takes that says nothing else: DVI over one cable
constexpr uint32_t kLeastRate = 165 * MHz;

/// What the port can do. `forms`: those that it can send.
struct Limits {
    uint32_t pixelClock, cableRate;
    uint8_t forms = kAllForms;
};

struct Mode {
    Timing timing;
    uint8_t code;                       ///< CTA-861's short code, if the monitor lists it with one, or with one of HDMI 1.4's four; else 0
    uint8_t taken;                      ///< Forms in which the monitor takes this timing if the cable can carry it: of kFull, k420 or both
    uint8_t forms;                      ///< Those of them that fit through the cable and that the port can send. Never 0
    bool isPreferred;                   ///< It is the EDID's own first choice
};

struct TimingOfCodes { uint8_t codes[3]; Timing timing; };
struct TimingOfStandard { uint8_t number, rate; Timing timing; };

namespace Tables {

constexpr Axis plus(uint16_t active, uint16_t front, uint16_t sync, uint16_t back) { return { active, front, sync, back, true }; }
constexpr Axis minus(uint16_t active, uint16_t front, uint16_t sync, uint16_t back) { return { active, front, sync, back, false }; }
constexpr Timing kHz(Axis h, Axis v, uint32_t clock) { return makeTiming(h, v, clock * 1000); }
/// With VESA's reduced blanking (CVT, version 1)
constexpr Timing reduced(uint16_t width, Axis v, uint32_t clock) { return kHz(plus(width, 48, 32, 80), v, clock); }

/// CTA-861's short codes, but for those that are left out (see above). Codes with one timing differ in the shape of the picture: 4:3, 16:9, 64:27.
inline constexpr TimingOfCodes kShortCodes[] = {
    { { 1 },           kHz(minus(640, 16, 96, 48),     minus(480, 10, 2, 33),   25175) },
    { { 2, 3 },        kHz(minus(720, 16, 62, 60),     minus(480, 9, 6, 30),    27000) },
    { { 48, 49 },      kHz(minus(720, 16, 62, 60),     minus(480, 9, 6, 30),    54000) },
    { { 56, 57 },      kHz(minus(720, 16, 62, 60),     minus(480, 9, 6, 30),    108000) },
    { { 17, 18 },      kHz(minus(720, 12, 64, 68),     minus(576, 5, 5, 39),    27000) },
    { { 42, 43 },      kHz(minus(720, 12, 64, 68),     minus(576, 5, 5, 39),    54000) },
    { { 52, 53 },      kHz(minus(720, 12, 64, 68),     minus(576, 5, 5, 39),    108000) },
    { { 60, 65 },      kHz(plus(1280, 1760, 40, 220),  plus(720, 5, 5, 20),     59400) },
    { { 61, 66 },      kHz(plus(1280, 2420, 40, 220),  plus(720, 5, 5, 20),     74250) },
    { { 62, 67 },      kHz(plus(1280, 1760, 40, 220),  plus(720, 5, 5, 20),     74250) },
    { { 108, 109 },    kHz(plus(1280, 960, 40, 220),   plus(720, 5, 5, 20),     90000) },
    { { 19, 68 },      kHz(plus(1280, 440, 40, 220),   plus(720, 5, 5, 20),     74250) },
    { { 4, 69 },       kHz(plus(1280, 110, 40, 220),   plus(720, 5, 5, 20),     74250) },
    { { 41, 70 },      kHz(plus(1280, 440, 40, 220),   plus(720, 5, 5, 20),     148500) },
    { { 47, 71 },      kHz(plus(1280, 110, 40, 220),   plus(720, 5, 5, 20),     148500) },
    { { 79 },          kHz(plus(1680, 1360, 40, 220),  plus(720, 5, 5, 20),     59400) },
    { { 80 },          kHz(plus(1680, 1228, 40, 220),  plus(720, 5, 5, 20),     59400) },
    { { 81 },          kHz(plus(1680, 700, 40, 220),   plus(720, 5, 5, 20),     59400) },
    { { 110 },         kHz(plus(1680, 810, 40, 220),   plus(720, 5, 5, 20),     99000) },
    { { 82 },          kHz(plus(1680, 260, 40, 220),   plus(720, 5, 5, 20),     82500) },
    { { 83 },          kHz(plus(1680, 260, 40, 220),   plus(720, 5, 5, 20),     99000) },
    { { 84 },          kHz(plus(1680, 60, 40, 220),    plus(720, 5, 5, 95),     165000) },
    { { 85 },          kHz(plus(1680, 60, 40, 220),    plus(720, 5, 5, 95),     198000) },
    { { 32, 72 },      kHz(plus(1920, 638, 44, 148),   plus(1080, 4, 5, 36),    74250) },
    { { 33, 73 },      kHz(plus(1920, 528, 44, 148),   plus(1080, 4, 5, 36),    74250) },
    { { 34, 74 },      kHz(plus(1920, 88, 44, 148),    plus(1080, 4, 5, 36),    74250) },
    { { 111, 112 },    kHz(plus(1920, 638, 44, 148),   plus(1080, 4, 5, 36),    148500) },
    { { 31, 75 },      kHz(plus(1920, 528, 44, 148),   plus(1080, 4, 5, 36),    148500) },
    { { 16, 76 },      kHz(plus(1920, 88, 44, 148),    plus(1080, 4, 5, 36),    148500) },
    { { 64, 77 },      kHz(plus(1920, 528, 44, 148),   plus(1080, 4, 5, 36),    297000) },
    { { 63, 78 },      kHz(plus(1920, 88, 44, 148),    plus(1080, 4, 5, 36),    297000) },
    { { 86 },          kHz(plus(2560, 998, 44, 148),   plus(1080, 4, 5, 11),    99000) },
    { { 87 },          kHz(plus(2560, 448, 44, 148),   plus(1080, 4, 5, 36),    90000) },
    { { 88 },          kHz(plus(2560, 768, 44, 148),   plus(1080, 4, 5, 36),    118800) },
    { { 113 },         kHz(plus(2560, 998, 44, 148),   plus(1080, 4, 5, 11),    198000) },
    { { 89 },          kHz(plus(2560, 548, 44, 148),   plus(1080, 4, 5, 36),    185625) },
    { { 90 },          kHz(plus(2560, 248, 44, 148),   plus(1080, 4, 5, 11),    198000) },
    { { 91 },          kHz(plus(2560, 218, 44, 148),   plus(1080, 4, 5, 161),   371250) },
    { { 92 },          kHz(plus(2560, 548, 44, 148),   plus(1080, 4, 5, 161),   495000) },
    { { 93, 103 },     kHz(plus(3840, 1276, 88, 296),  plus(2160, 8, 10, 72),   297000) },
    { { 94, 104 },     kHz(plus(3840, 1056, 88, 296),  plus(2160, 8, 10, 72),   297000) },
    { { 95, 105 },     kHz(plus(3840, 176, 88, 296),   plus(2160, 8, 10, 72),   297000) },
    { { 114, 116 },    kHz(plus(3840, 1276, 88, 296),  plus(2160, 8, 10, 72),   594000) },
    { { 96, 106 },     kHz(plus(3840, 1056, 88, 296),  plus(2160, 8, 10, 72),   594000) },
    { { 97, 107 },     kHz(plus(3840, 176, 88, 296),   plus(2160, 8, 10, 72),   594000) },
    { { 117, 119 },    kHz(plus(3840, 1056, 88, 296),  plus(2160, 8, 10, 72),   1188000) },
    { { 118, 120 },    kHz(plus(3840, 176, 88, 296),   plus(2160, 8, 10, 72),   1188000) },
    { { 98 },          kHz(plus(4096, 1020, 88, 296),  plus(2160, 8, 10, 72),   297000) },
    { { 99 },          kHz(plus(4096, 968, 88, 128),   plus(2160, 8, 10, 72),   297000) },
    { { 100 },         kHz(plus(4096, 88, 88, 128),    plus(2160, 8, 10, 72),   297000) },
    { { 115 },         kHz(plus(4096, 1020, 88, 296),  plus(2160, 8, 10, 72),   594000) },
    { { 101 },         kHz(plus(4096, 968, 88, 128),   plus(2160, 8, 10, 72),   594000) },
    { { 102 },         kHz(plus(4096, 88, 88, 128),    plus(2160, 8, 10, 72),   594000) },
    { { 218 },         kHz(plus(4096, 800, 88, 296),   plus(2160, 8, 10, 72),   1188000) },
    { { 219 },         kHz(plus(4096, 88, 88, 128),    plus(2160, 8, 10, 72),   1188000) },
};

/// VESA's DMT, under its own numbers: those that a standard or an established timing can mean. For one size and rate the one with reduced blanking comes last, as only DMT's number means it.
inline constexpr TimingOfStandard kStandards[] = {
    { 0x04, 60,  kHz(minus(640, 16, 96, 48),     minus(480, 10, 2, 33),   25175) },
    { 0x05, 72,  kHz(minus(640, 24, 40, 128),    minus(480, 9, 3, 28),    31500) },
    { 0x06, 75,  kHz(minus(640, 16, 64, 120),    minus(480, 1, 3, 16),    31500) },
    { 0x07, 85,  kHz(minus(640, 56, 56, 80),     minus(480, 1, 3, 25),    36000) },
    { 0x08, 56,  kHz(plus(800, 24, 72, 128),     plus(600, 1, 2, 22),     36000) },
    { 0x09, 60,  kHz(plus(800, 40, 128, 88),     plus(600, 1, 4, 23),     40000) },
    { 0x0a, 72,  kHz(plus(800, 56, 120, 64),     plus(600, 37, 6, 23),    50000) },
    { 0x0b, 75,  kHz(plus(800, 16, 80, 160),     plus(600, 1, 3, 21),     49500) },
    { 0x0c, 85,  kHz(plus(800, 32, 64, 152),     plus(600, 1, 3, 27),     56250) },
    { 0x0d, 120, reduced(800,                    minus(600, 3, 4, 29),    73250) },
    { 0x0e, 60,  kHz(plus(848, 16, 112, 112),    plus(480, 6, 8, 23),     33750) },
    { 0x10, 60,  kHz(minus(1024, 24, 136, 160),  minus(768, 3, 6, 29),    65000) },
    { 0x11, 70,  kHz(minus(1024, 24, 136, 144),  minus(768, 3, 6, 29),    75000) },
    { 0x12, 75,  kHz(plus(1024, 16, 96, 176),    plus(768, 1, 3, 28),     78750) },
    { 0x13, 85,  kHz(plus(1024, 48, 96, 208),    plus(768, 1, 3, 36),     94500) },
    { 0x14, 120, reduced(1024,                   minus(768, 3, 4, 38),    115500) },
    { 0x15, 75,  kHz(plus(1152, 64, 128, 256),   plus(864, 1, 3, 32),     108000) },
    { 0x55, 60,  kHz(plus(1280, 110, 40, 220),   plus(720, 5, 5, 20),     74250) },
    { 0x17, 60,  kHz(minus(1280, 64, 128, 192),  plus(768, 3, 7, 20),     79500) },
    { 0x18, 75,  kHz(minus(1280, 80, 128, 208),  plus(768, 3, 7, 27),     102250) },
    { 0x19, 85,  kHz(minus(1280, 80, 136, 216),  plus(768, 3, 7, 31),     117500) },
    { 0x1a, 120, reduced(1280,                   minus(768, 3, 7, 35),    140250) },
    { 0x16, 60,  reduced(1280,                   minus(768, 3, 7, 12),    68250) },
    { 0x1c, 60,  kHz(minus(1280, 72, 128, 200),  plus(800, 3, 6, 22),     83500) },
    { 0x1d, 75,  kHz(minus(1280, 80, 128, 208),  plus(800, 3, 6, 29),     106500) },
    { 0x1e, 85,  kHz(minus(1280, 80, 136, 216),  plus(800, 3, 6, 34),     122500) },
    { 0x1f, 120, reduced(1280,                   minus(800, 3, 6, 38),    146250) },
    { 0x20, 60,  kHz(plus(1280, 96, 112, 312),   plus(960, 1, 3, 36),     108000) },
    { 0x21, 85,  kHz(plus(1280, 64, 160, 224),   plus(960, 1, 3, 47),     148500) },
    { 0x22, 120, reduced(1280,                   minus(960, 3, 4, 50),    175500) },
    { 0x23, 60,  kHz(plus(1280, 48, 112, 248),   plus(1024, 1, 3, 38),    108000) },
    { 0x24, 75,  kHz(plus(1280, 16, 144, 248),   plus(1024, 1, 3, 38),    135000) },
    { 0x25, 85,  kHz(plus(1280, 64, 160, 224),   plus(1024, 1, 3, 44),    157500) },
    { 0x26, 120, reduced(1280,                   minus(1024, 3, 7, 50),   187250) },
    { 0x27, 60,  kHz(plus(1360, 64, 112, 256),   plus(768, 3, 6, 18),     85500) },
    { 0x2a, 60,  kHz(minus(1400, 88, 144, 232),  plus(1050, 3, 4, 32),    121750) },
    { 0x2b, 75,  kHz(minus(1400, 104, 144, 248), plus(1050, 3, 4, 42),    156000) },
    { 0x2c, 85,  kHz(minus(1400, 104, 152, 256), plus(1050, 3, 4, 48),    179500) },
    { 0x2d, 120, reduced(1400,                   minus(1050, 3, 4, 55),   208000) },
    { 0x29, 60,  reduced(1400,                   minus(1050, 3, 4, 23),   101000) },
    { 0x2f, 60,  kHz(minus(1440, 80, 152, 232),  plus(900, 3, 6, 25),     106500) },
    { 0x30, 75,  kHz(minus(1440, 96, 152, 248),  plus(900, 3, 6, 33),     136750) },
    { 0x31, 85,  kHz(minus(1440, 104, 152, 256), plus(900, 3, 6, 39),     157000) },
    { 0x32, 120, reduced(1440,                   minus(900, 3, 6, 44),    182750) },
    { 0x2e, 60,  reduced(1440,                   minus(900, 3, 6, 17),    88750) },
    { 0x53, 60,  kHz(plus(1600, 24, 80, 96),     plus(900, 1, 3, 96),     108000) },
    { 0x33, 60,  kHz(plus(1600, 64, 192, 304),   plus(1200, 1, 3, 46),    162000) },
    { 0x34, 65,  kHz(plus(1600, 64, 192, 304),   plus(1200, 1, 3, 46),    175500) },
    { 0x35, 70,  kHz(plus(1600, 64, 192, 304),   plus(1200, 1, 3, 46),    189000) },
    { 0x36, 75,  kHz(plus(1600, 64, 192, 304),   plus(1200, 1, 3, 46),    202500) },
    { 0x37, 85,  kHz(plus(1600, 64, 192, 304),   plus(1200, 1, 3, 46),    229500) },
    { 0x38, 120, reduced(1600,                   minus(1200, 3, 4, 64),   268250) },
    { 0x3a, 60,  kHz(minus(1680, 104, 176, 280), plus(1050, 3, 6, 30),    146250) },
    { 0x3b, 75,  kHz(minus(1680, 120, 176, 296), plus(1050, 3, 6, 40),    187000) },
    { 0x3c, 85,  kHz(minus(1680, 128, 176, 304), plus(1050, 3, 6, 46),    214750) },
    { 0x3d, 120, reduced(1680,                   minus(1050, 3, 6, 53),   245500) },
    { 0x39, 60,  reduced(1680,                   minus(1050, 3, 6, 21),   119000) },
    { 0x3e, 60,  kHz(minus(1792, 128, 200, 328), plus(1344, 1, 3, 46),    204750) },
    { 0x3f, 75,  kHz(minus(1792, 96, 216, 352),  plus(1344, 1, 3, 69),    261000) },
    { 0x40, 120, reduced(1792,                   minus(1344, 3, 4, 72),   333250) },
    { 0x41, 60,  kHz(minus(1856, 96, 224, 352),  plus(1392, 1, 3, 43),    218250) },
    { 0x42, 75,  kHz(minus(1856, 128, 224, 352), plus(1392, 1, 3, 104),   288000) },
    { 0x43, 120, reduced(1856,                   minus(1392, 3, 4, 75),   356500) },
    { 0x52, 60,  kHz(plus(1920, 88, 44, 148),    plus(1080, 4, 5, 36),    148500) },
    { 0x45, 60,  kHz(minus(1920, 136, 200, 336), plus(1200, 3, 6, 36),    193250) },
    { 0x46, 75,  kHz(minus(1920, 136, 208, 344), plus(1200, 3, 6, 46),    245250) },
    { 0x47, 85,  kHz(minus(1920, 144, 208, 352), plus(1200, 3, 6, 53),    281250) },
    { 0x48, 120, reduced(1920,                   minus(1200, 3, 6, 62),   317000) },
    { 0x44, 60,  reduced(1920,                   minus(1200, 3, 6, 26),   154000) },
    { 0x49, 60,  kHz(minus(1920, 128, 208, 344), plus(1440, 1, 3, 56),    234000) },
    { 0x4a, 75,  kHz(minus(1920, 144, 224, 352), plus(1440, 1, 3, 56),    297000) },
    { 0x4b, 120, reduced(1920,                   minus(1440, 3, 4, 78),   380500) },
    { 0x54, 60,  kHz(plus(2048, 26, 80, 96),     plus(1152, 1, 3, 44),    162000) },
};

/// Which of them the bits of the established timings mean, the highest bit of each byte first; 0 is one that we leave out. Bytes 35 and 36 of the first block
inline constexpr uint8_t kEstablished[16] = { 0, 0, 0x04, 0, 0x05, 0x06, 0x08, 0x09,  0x0a, 0x0b, 0, 0, 0x10, 0x11, 0x12, 0x24 };
/// Bytes 6 to 11 of the descriptor 0xF7
inline constexpr uint8_t kEstablishedIII[48] = {
    0, 0, 0, 0x07, 0x0e, 0x0c, 0x13, 0x15,             0x16, 0x17, 0x18, 0x19, 0x20, 0x21, 0x23, 0x25,
    0x27, 0x2e, 0x2f, 0x30, 0x31, 0x29, 0x2a, 0x2b,    0x2c, 0x39, 0x3a, 0x3b, 0x3c, 0x33, 0x34, 0x35,
    0x36, 0x37, 0x3e, 0x3f, 0x41, 0x42, 0x44, 0x45,    0x46, 0x47, 0x49, 0x4a, 0, 0, 0, 0,
};
/// The four codes of HDMI 1.4's vendor block, 1 to 4, as CTA-861's
inline constexpr uint8_t kCodesOfHDMI[4] = { 95, 94, 93, 98 };

} // namespace Tables

/// Null if the code is reserved or left out
constexpr const Timing *timingOfCode(uint32_t code)
{
    for (const TimingOfCodes &row : Tables::kShortCodes) {
        for (const uint8_t each : row.codes) {
            if (each == code && code != 0) {
                return &row.timing;
            }
        }
    }
    return nullptr;
}

/// VESA's number to its timing. Null if it is left out
constexpr const Timing *timingOfStandard(uint32_t number)
{
    for (const TimingOfStandard &row : Tables::kStandards) {
        if (row.number == number) {
            return &row.timing;
        }
    }
    return nullptr;
}

struct Monitor {
    static constexpr uint32_t kBlock = 128, kMostModes = 32;

    // Who it is. All 0 and empty without an EDID
    bool hasEDID;
    uint16_t maker;                     ///< As macOS wants it: "APP" is 1552
    char makerLetters[4];
    uint16_t product;
    uint32_t serial;                    ///< 0 if it says none
    char name[14], serialText[14];      ///< Printable ASCII, or empty
    uint8_t week;                       ///< 0 if it says none
    uint16_t year;
    bool isModelYear;                   ///< `year` is the model's, not when it was made
    uint8_t widthCm, heightCm;          ///< Both 0 if it does not say: a projector, or it gives only the shape

    // What it takes. Without a vendor block of HDMI it is a DVI monitor: 165 MHz, RGB with 8 bits, no sound
    bool isHDMI;
    uint8_t forms;                      ///< Those that it takes at all; which of them go with a mode is in the mode
    uint32_t cableRate;                 ///< The largest
    bool hasDataLine;                   ///< SCDC, which is needed above kScrambleAbove
    bool scramblesAlways;               ///< It can take a scrambled signal below that, too
    uint8_t brightnessCurves;           ///< HDR, only noted: bit 1 HDR gamma, bit 2 PQ, bit 3 HLG; bit 0 is SDR
    bool hasSound;                      ///< Only noted

    // Its blocks behind the first
    uint16_t extensions;                ///< How many there are, by its own word. If more than were given, the others are missing here
    uint16_t brokenExtensions;          ///< Of those given: a wrong checksum, or a DisplayID section with one or longer than its block
    uint16_t unreadExtensions;          ///< Of those given: of a kind that is not understood. The others are CTA's, DisplayID's and the list of the blocks' kinds, which says nothing new

    uint16_t ownWidth, ownHeight;       ///< Of the EDID's own first choice, whether it is in the list or not. Both 0 if the list is not the monitor's
    uint32_t modeCount;
    Mode modes[kMostModes];             ///< The preferred one first, then the largest, then the fastest. Without the preferred one, its size comes first at the best rate

    /// How many blocks the whole EDID has. `bytes`: as many as are there already, at least the first block; with two the answer is final, as HDMI 2.1 keeps large numbers in the second
    static uint32_t blocksOf(const uint8_t *bytes, uint32_t size)
    {
        if (!isFirstBlock(bytes, size)) {
            return 0;
        }
        uint32_t extensions = bytes[126];
        if (size >= 2 * kBlock && extensions != 0 && isRight(bytes + kBlock) && bytes[kBlock] == kCTA) {
            eachDataBlock(bytes + kBlock, [&](uint32_t tag, const uint8_t *data, uint32_t length) {
                if (tag == kMoreExtensions && length >= 1 && data[0] != 0) {
                    extensions = data[0];
                }
            });
        }
        return 1 + extensions;
    }

    /// Fills everything anew. `canShow(const Timing &)`: whether the port can do this one, asked after `limits`.
    /// Without an EDID, or if nothing in it can be shown, the modes are 1280 x 720, 1920 x 1080 and 1024 x 768 at 60 Hz, as far as the port can do them.
    template <typename CanShow>
    void read(const uint8_t *bytes, uint32_t size, const Limits &limits, CanShow canShow)
    {
        clear();
        const uint32_t blocks = blocksOf(bytes, size);
        if (blocks != 0) {
            const uint32_t given = size / kBlock < blocks ? size / kBlock : blocks;
            hasEDID = true;
            extensions = static_cast<uint16_t>(blocks - 1);
            readFirst(bytes);
            Map420 map;
            for (uint32_t i = 1; i < given; i++) {
                const uint8_t *const block = bytes + i * kBlock;
                const bool right = isRight(block) && (!isDisplayID(block) || hasRightSection(block));
                brokenExtensions += !right;
                unreadExtensions += right && block[0] != kCTA && block[0] != kKinds && !isDisplayID(block);
                if (isCTA(block)) {
                    readAbilities(block, map);
                }
            }
            settleAbilities();

            // The first detailed timing is the preferred one
            Timing wanted;
            const bool hasWanted = detailed(bytes + kDetailed, wanted);
            const auto add = [&](const Timing *timing, uint8_t code, uint8_t taken) {
                if (timing != nullptr) {
                    offer(*timing, code, taken, hasWanted ? &wanted : nullptr, limits, canShow);
                }
            };
            eachDetailed(bytes + kDetailed, 4, [&](const Timing &timing) { add(&timing, 0, kFull); });
            for (uint32_t i = 1; i < given; i++) {
                if (isCTA(bytes + i * kBlock)) {
                    modesOfCTA(bytes + i * kBlock, map, add);
                }
            }
            // Behind all CTA blocks, so that a short code goes before a timing of the same size and rate: only the code brings 4:2:0
            for (uint32_t i = 1; i < given; i++) {
                const uint8_t *const block = bytes + i * kBlock;
                if (isRight(block) && isDisplayID(block) && hasRightSection(block)) {
                    eachOfDisplayID(block, [&](const Timing &timing) { add(&timing, 0, kFull); });
                }
            }
            modesOfFirst(bytes, add);
            if (hasWanted) {
                ownWidth = wanted.h.active;
                ownHeight = wanted.v.active;
                sizeFirst();
            }
        } else {
            settleAbilities();
        }
        if (modeCount == 0) {
            ownWidth = ownHeight = 0;
            const Timing *const usual[] = { timingOfCode(4), timingOfCode(16), timingOfStandard(0x10) };
            for (const Timing *timing : usual) {
                offer(*timing, 0, kFull, usual[0], limits, canShow);
            }
            for (uint32_t i = 0; i < modeCount; i++) {
                modes[i].isPreferred = false;       // Our choice, not the monitor's
            }
        }
    }

    /// One mode, whatever the monitor could do: the firmware's picture. From an EDID, if there is a right one, only who the monitor is and its size
    void readFixed(const Timing &timing, const uint8_t *bytes = nullptr, uint32_t size = 0)
    {
        clear();
        if (blocksOf(bytes, size) != 0) {
            hasEDID = true;
            readFirst(bytes);
        }
        settleAbilities();
        modes[0] = { timing, 0, kFull, kRGB8, false };
        modeCount = 1;
    }

    struct Size { uint8_t widthCm, heightCm; };         ///< Both 0: none

    /// What macOS is told of the monitor's size. Nothing in a start without a desktop, which is macOS Recovery or the first start behind an installation or an update, with a firmware's picture of at most 1920 x 1080 that the loader has drawn at the normal
    /// size. The window server draws a monitor of known size at twice the size at first, there with 960 x 540 points, and that stays until a program asks for the usual mode: Recovery's start options would be enlarged, and the progress bar behind an
    /// installation would jump away from the loader's. A monitor of unknown size begins with its usual mode. Larger pictures are drawn at twice the size anyway or have room enough, and in every other start programs are to know the true size. `loadersScale`: 1 or 2, or 0 if nobody knows. If the loader draws at twice the size the first page does, too, so
    /// that nothing jumps. Whatever is not 1 counts as that
    Size sizeToTell(bool isWithoutDesktop, bool isFirmwaresPicture, uint32_t loadersScale) const
    {
        const Timing &shown = modes[0].timing;
        const bool isHidden = isWithoutDesktop && isFirmwaresPicture && loadersScale == 1 && shown.h.active <= 1920 && shown.v.active <= 1080;
        return isHidden ? Size { 0, 0 } : Size { widthCm, heightCm };
    }

    /// A mode that the port could not show after all. The others keep their order, but the monitor's own size still comes first
    void remove(uint32_t which)
    {
        for (modeCount--; which < modeCount; which++) {
            modes[which] = modes[which + 1];
        }
        sizeFirst();
    }

private:
    enum : uint32_t { kDetailed = 54, kDescriptor = 18, kLongTiming = 20 };
    enum : uint32_t { kCTA = 0x02, kDisplayID = 0x70, kKinds = 0xf0 };     ///< Kinds of extension blocks
    /// CTA-861's data blocks: the tag, and for tag 7 the extended one behind it
    enum : uint32_t { kSound = 0x100, kVideo = 0x200, kVendor = 0x300, kBrightness = 0x706, kVideo420 = 0x70e, kMap420 = 0x70f, kMoreExtensions = 0x778, kForum = 0x779 };
    enum : uint32_t { kHDMI = 0x000c03, kHDMIForum = 0xc45dd8 };        ///< Vendors

    /// Which short codes can also go in 4:2:0: a bit for each one in the video blocks of all CTA blocks, in their order
    struct Map420 {
        const uint8_t *bits = nullptr;
        uint32_t length = 0, next = 0;

        /// For the next code. None has it without a map; all have it if the map is empty
        bool take()
        {
            const uint32_t i = next++;
            return bits != nullptr && (length == 0 || (i / 8 < length && (bits[i / 8] >> i % 8 & 1) != 0));
        }
    };

    static bool isRight(const uint8_t *block)
    {
        uint8_t sum = 0;
        for (uint32_t i = 0; i < kBlock; i++) {
            sum += block[i];
        }
        return sum == 0;
    }
    static bool isFirstBlock(const uint8_t *bytes, uint32_t size)
    {
        if (bytes == nullptr || size < kBlock || bytes[0] != 0 || bytes[7] != 0) {
            return false;
        }
        for (uint32_t i = 1; i < 7; i++) {
            if (bytes[i] != 0xff) {
                return false;
            }
        }
        return isRight(bytes);
    }
    /// Two bytes, the low one first
    static constexpr uint32_t word(const uint8_t *data) { return static_cast<uint32_t>(data[1]) << 8 | data[0]; }
    static bool isCTA(const uint8_t *block) { return isRight(block) && block[0] == kCTA; }
    /// Of a version that we know, 1 or 2
    static bool isDisplayID(const uint8_t *block) { return block[0] == kDisplayID && (block[1] >> 4 == 1 || block[1] >> 4 == 2); }
    /// Behind the kind: version, length of the data, what the monitor is for, how many sections follow, the data, and a checksum over all of that.
    /// What follows is a section in a block of its own, and as complete
    static bool hasRightSection(const uint8_t *block)
    {
        const uint32_t end = 5 + block[2];
        uint8_t sum = 0;
        for (uint32_t i = 1; i <= end && i < kBlock - 1; i++) {
            sum += block[i];
        }
        return end < kBlock - 1 && sum == 0;
    }
    static uint32_t vendorOf(const uint8_t *data, uint32_t length) { return length < 3 ? 0 : word(data) | static_cast<uint32_t>(data[2]) << 16; }

    void clear() { __builtin_memset(static_cast<void *>(this), 0, sizeof(*this)); }

    /// Calls `visit(tag, data, length)` for each. They lie between byte 4 and the detailed timings, whose place is in byte 2; one that would go beyond ends the list
    template <typename Visit>
    static void eachDataBlock(const uint8_t *block, Visit visit)
    {
        const uint32_t end = block[1] >= 3 && block[2] < kBlock ? block[2] : 0;
        for (uint32_t at = 4, length; at < end; at += 1 + length) {
            uint32_t tag = block[at] / 32u << 8, skip = 0;
            length = block[at] & 31;
            if (at + 1 + length > end) {
                return;
            }
            if (tag == 0x700) {
                if (length == 0) {
                    continue;
                }
                tag |= block[at + 1];
                skip = 1;
            }
            visit(tag, block + at + 1 + skip, length - skip);
        }
    }

    /// How many times 18 bytes there are in a CTA block, from its byte 2 on: detailed timings, descriptors and, at the end, zeros
    static uint32_t descriptorsOf(const uint8_t *block) { return block[2] >= 4 && block[2] < kBlock ? (kBlock - 1 - block[2]) / kDescriptor : 0; }

    /// Its `active` is 0 if the parts do not fit each other, or if it is 65536
    static constexpr Axis axis(int active, int blank, int front, int sync, bool isPositive)
    {
        const bool fits = active != 0 && sync != 0 && front + sync <= blank;
        return { static_cast<uint16_t>(fits ? active : 0), static_cast<uint16_t>(front), static_cast<uint16_t>(sync), static_cast<uint16_t>(blank - front - sync), isPositive };
    }
    /// 18 bytes to a timing. False if they are something else, or one that is left out by its kind
    static bool detailed(const uint8_t *d, Timing &timing)
    {
        const uint32_t clock = word(d) * 10000;
        const bool isSeparate = (d[17] & 0x18) == 0x18;                 // Two sync signals. Else bit 2 means something else, and we send minus
        const Axis h = axis(d[2] | (d[4] & 0xf0) << 4, d[3] | (d[4] & 15) << 8, d[8] | (d[11] & 0xc0) << 2, d[9] | (d[11] & 0x30) << 4, (d[17] & 0x10) != 0 && (d[17] & 2) != 0);
        const Axis v = axis(d[5] | (d[7] & 0xf0) << 4, d[6] | (d[7] & 15) << 8, d[10] >> 4 | (d[11] & 12) << 2, (d[10] & 15) | (d[11] & 3) << 4, isSeparate && (d[17] & 4) != 0);
        if (clock == 0 || h.active == 0 || v.active == 0 || (d[17] & 0x80) != 0) {
            return false;
        }
        timing = makeTiming(h, v, clock);
        return true;
    }
    /// DisplayID's 20 bytes to a timing: all numbers are one less than what they mean, and the clock counts in `unit` Hz.
    /// False if it is interlaced, in stereo or nonsense, or if its clock needs more than 32 bits
    static bool detailedLong(const uint8_t *d, uint32_t unit, Timing &timing)
    {
        const uint64_t clock = static_cast<uint64_t>(word(d) + (static_cast<uint32_t>(d[2]) << 16) + 1) * unit;
        const auto number = [](const uint8_t *data) { return static_cast<int>(word(data)) + 1; };
        const auto direction = [&](const uint8_t *data) { return axis(number(data), number(data + 2), static_cast<int>(word(data + 4) & 0x7fff) + 1, number(data + 6), (data[5] & 0x80) != 0); };
        const Axis h = direction(d + 4), v = direction(d + 12);
        if (clock > UINT32_MAX || h.active == 0 || v.active == 0 || (d[3] & 0x70) != 0) {
            return false;
        }
        timing = makeTiming(h, v, static_cast<uint32_t>(clock));
        return true;
    }
    /// The detailed timings of a section: type I, and type VII, which has its place in version 2. A data block has a kind, a revision, a length and that many bytes. One that would go beyond the
    /// section ends the list, and so do three zeros, with which the rest is filled up. Type VII's timings may be longer than 20 bytes: bits 4 to 6 of the revision say by how many
    template <typename Visit>
    static void eachOfDisplayID(const uint8_t *block, Visit visit)
    {
        const uint32_t end = 5 + block[2];
        Timing timing;
        for (uint32_t at = 5, next; at + 3 <= end; at = next) {
            next = at + 3 + block[at + 2];
            if (next > end || (block[at] | block[at + 1] | block[at + 2]) == 0) {
                return;
            }
            const uint32_t unit = block[at] == 0x03 ? 10000 : block[at] == 0x22 ? 1000 : 0;
            const uint32_t each = kLongTiming + (block[at] == 0x22 ? block[at + 1] >> 4 & 7 : 0);
            for (uint32_t i = at + 3; unit != 0 && i + each <= next; i += each) {
                if (detailedLong(block + i, unit, timing)) {
                    visit(timing);
                }
            }
        }
    }
    /// Those among the first `most`; one that begins with a clock of 0 is a descriptor
    template <typename Visit>
    static void eachDetailed(const uint8_t *d, uint32_t most, Visit visit)
    {
        Timing timing;
        for (uint32_t i = 0; i < most; i++) {
            if (detailed(d + i * kDescriptor, timing)) {
                visit(timing);
            }
        }
    }
    /// Calls `visit(kind, data)` for each descriptor among the first `most`; `data` has 13 bytes
    template <typename Visit>
    static void eachDescriptor(const uint8_t *all, uint32_t most, Visit visit)
    {
        for (uint32_t i = 0; i < most; i++) {
            const uint8_t *const d = all + i * kDescriptor;
            if (d[0] == 0 && d[1] == 0 && d[2] == 0) {
                visit(d[3], d + 5);
            }
        }
    }

    /// Up to 13 characters, ended by a line feed and filled up with spaces
    static void copyText(char (&to)[14], const uint8_t *from)
    {
        uint32_t length = 0;
        for (uint32_t i = 0; i < 13 && from[i] != '\n' && from[i] != 0; i++) {
            to[i] = from[i] >= ' ' && from[i] <= '~' ? static_cast<char>(from[i]) : '?';
            length = to[i] != ' ' ? i + 1 : length;
        }
        for (uint32_t i = length; i < 14; i++) {
            to[i] = 0;
        }
    }

    void readFirst(const uint8_t *bytes)
    {
        maker = static_cast<uint16_t>(bytes[8] << 8 | bytes[9]);
        for (int i = 0; i < 3; i++) {
            const int letter = maker >> (10 - 5 * i) & 31;
            makerLetters[i] = letter >= 1 && letter <= 26 ? static_cast<char>('A' + letter - 1) : '?';
        }
        product = static_cast<uint16_t>(word(bytes + 10));
        serial = word(bytes + 12) | word(bytes + 14) << 16;
        isModelYear = bytes[16] == 255;
        week = isModelYear ? 0 : bytes[16];
        year = static_cast<uint16_t>(1990 + bytes[17]);
        if (bytes[21] != 0 && bytes[22] != 0) {
            widthCm = bytes[21];
            heightCm = bytes[22];
        }
        readTexts(bytes + kDetailed, 4);
    }
    /// The first name and the first serial number count; they may be in a CTA block, too
    void readTexts(const uint8_t *descriptors, uint32_t count)
    {
        eachDescriptor(descriptors, count, [this](uint32_t kind, const uint8_t *data) {
            if (kind == 0xfc && name[0] == 0) {
                copyText(name, data);
            } else if (kind == 0xff && serialText[0] == 0) {
                copyText(serialText, data);
            }
        });
    }

    /// Several CTA blocks add up
    void readAbilities(const uint8_t *block, Map420 &map)
    {
        readTexts(block + block[2], descriptorsOf(block));
        if (block[1] >= 2) {
            hasSound |= (block[3] & 0x40) != 0;
            forms |= (block[3] & 0x10) != 0 ? k422 : 0;
        }
        eachDataBlock(block, [this, &map](uint32_t tag, const uint8_t *data, uint32_t length) {
            if (tag == kSound) {
                hasSound |= length >= 3;
            } else if (tag == kBrightness && length >= 1) {
                brightnessCurves |= data[0];
            } else if (tag == kMap420 && map.bits == nullptr) {
                map.bits = data;
                map.length = length;
            } else if (tag == kVendor && vendorOf(data, length) == kHDMI) {
                isHDMI = true;
                if (length >= 6) {
                    forms |= ((data[5] & 0x10) != 0 ? kRGB10 : 0) | ((data[5] & 0x20) != 0 ? kRGB12 : 0);
                }
                if (length >= 7) {
                    raise(data[6] * 5 * MHz < kScrambleAbove ? data[6] * 5 * MHz : kScrambleAbove);
                }
            } else if (tag == kVendor && vendorOf(data, length) == kHDMIForum) {
                readForum(data + 3, length - 3);
            } else if (tag == kForum && length >= 2) {
                readForum(data + 2, length - 2);        // The same behind two bytes that are 0
            }
        });
    }
    /// HDMI 2.0's: version, largest rate, scrambling, deep colour in 4:2:0
    void readForum(const uint8_t *data, uint32_t length)
    {
        isHDMI = true;
        if (length >= 4) {
            const bool canTalk = (data[2] & 0x80) != 0;
            hasDataLine |= canTalk;
            scramblesAlways |= canTalk && (data[2] & 0x08) != 0;
            forms |= ((data[3] & 1) != 0 ? k420x10 : 0) | ((data[3] & 2) != 0 ? k420x12 : 0);
            raise(canTalk || data[1] * 5 * MHz < kScrambleAbove ? data[1] * 5 * MHz : kScrambleAbove);
        }
    }
    void raise(uint32_t rate) { cableRate = rate > cableRate ? rate : cableRate; }

    void settleAbilities()
    {
        forms = isHDMI ? forms | kRGB8 | k420x8 : kRGB8;
        hasSound = hasSound && isHDMI;
        // HDMI's block has the number only if it is more. One that says less is not believed, as in Apple's IOAVFamily
        cableRate = isHDMI && cableRate > kLeastRate ? cableRate : kLeastRate;
    }

    /// `add(timing or null, code, taken)`
    template <typename Add>
    static void modesOfCTA(const uint8_t *block, Map420 &map, Add add)
    {
        eachDetailed(block + block[2], descriptorsOf(block), [&](const Timing &timing) { add(&timing, 0, kFull); });
        eachDataBlock(block, [&](uint32_t tag, const uint8_t *data, uint32_t length) {
            if (tag == kVideo) {
                for (uint32_t i = 0; i < length; i++) {
                    const uint8_t code = codeOf(data[i]);
                    add(timingOfCode(code), code, map.take() ? kAllForms : kFull);
                }
            } else if (tag == kVideo420) {
                for (uint32_t i = 0; i < length; i++) {
                    const uint8_t code = codeOf(data[i]);
                    add(timingOfCode(code), code, k420);
                }
            } else if (tag == kVendor && vendorOf(data, length) == kHDMI && length >= 8 && (data[7] & 0x20) != 0) {
                // Behind up to two pairs of delays: one byte about 3D, one with the number of codes in its upper three bits, the codes
                const uint32_t at = 8 + ((data[7] & 0x80) != 0 ? 2 : 0) + ((data[7] & 0x40) != 0 ? 2 : 0);
                const uint32_t count = at + 1 < length ? data[at + 1] >> 5 : 0;
                for (uint32_t i = at + 2; i < at + 2 + count && i < length; i++) {
                    const uint8_t code = data[i] >= 1 && data[i] <= 4 ? Tables::kCodesOfHDMI[data[i] - 1] : 0;
                    add(timingOfCode(code), code, kFull);
                }
            }
        });
    }
    /// The highest bit marks a native mode, but only with the codes 1 to 64: the others need it for themselves
    static constexpr uint8_t codeOf(uint8_t byte) { return byte >= 129 && byte <= 192 ? byte & 127 : byte; }

    template <typename Add>
    static void modesOfFirst(const uint8_t *bytes, Add add)
    {
        const auto standards = [&](const uint8_t *codes, uint32_t count) {
            for (uint32_t i = 0; i < count; i++) {
                const uint32_t width = (codes[2 * i] + 31) * 8, shape = codes[2 * i + 1] >> 6, rate = 60 + (codes[2 * i + 1] & 63);
                const uint32_t height = shape == 0 ? (bytes[19] >= 3 ? width * 10 / 16 : width) : shape == 1 ? width * 3 / 4 : shape == 2 ? width * 4 / 5 : width * 9 / 16;
                for (const TimingOfStandard &row : Tables::kStandards) {
                    if (row.timing.h.active == width && row.timing.v.active == height && row.rate == rate) {
                        add(&row.timing, 0, kFull);
                        break;
                    }
                }
            }
        };
        const auto established = [&](const uint8_t *bits, const uint8_t *numbers, uint32_t count) {
            for (uint32_t i = 0; i < count; i++) {
                if ((bits[i / 8] << i % 8 & 0x80) != 0) {
                    add(timingOfStandard(numbers[i]), 0, kFull);
                }
            }
        };
        standards(bytes + 38, 8);
        eachDescriptor(bytes + kDetailed, 4, [&](uint32_t kind, const uint8_t *data) {
            if (kind == 0xfa) {
                standards(data, 6);
            } else if (kind == 0xf7) {
                established(data + 1, Tables::kEstablishedIII, sizeof(Tables::kEstablishedIII));
            }
        });
        established(bytes + 35, Tables::kEstablished, sizeof(Tables::kEstablished));
    }

    uint8_t formsFor(uint32_t clock, uint8_t taken, const Limits &limits) const
    {
        const uint32_t most = limits.cableRate < cableRate ? limits.cableRate : cableRate;
        uint8_t fit = 0;
        for (uint32_t form = 1; form < kAllForms; form <<= 1) {
            const uint64_t rate = Display::cableRate(clock, static_cast<Form>(form));
            fit |= rate >= kSlowestRate && rate <= most ? form : 0;
        }
        return fit & taken & forms & limits.forms;
    }

    /// Puts it into the list, or adds what is new about it to the mode that is there
    template <typename CanShow>
    void offer(const Timing &timing, uint8_t code, uint8_t taken, const Timing *wanted, const Limits &limits, CanShow &canShow)
    {
        for (uint32_t i = 0; i < modeCount; i++) {
            Mode &mode = modes[i];
            if (mode.timing.looksLike(timing)) {
                if (mode.timing.isSameAs(timing)) {
                    if (code != 0 && mode.code == 0) {
                        // The InfoFrame will name the code, and that means the standard's signs
                        Timing named = mode.timing;
                        named.h.isPositive = timing.h.isPositive;
                        named.v.isPositive = timing.v.isPositive;
                        if (!canShow(named)) {
                            return;
                        }
                        mode.timing = named;
                        mode.code = code;
                    }
                    mode.taken |= taken;
                    mode.forms = formsFor(mode.timing.clock, mode.taken, limits);
                }
                return;
            }
        }
        const uint8_t fit = formsFor(timing.clock, taken, limits);
        if (timing.h.active < 640 || timing.v.active < 480 || timing.h.active > 4096 || timing.v.active > 4096 || timing.rate < 20 << 16 || timing.clock > limits.pixelClock || fit == 0
            || !canShow(timing)) {
            return;
        }
        const bool isPreferred = wanted != nullptr && timing.looksLike(*wanted);
        uint32_t place = isPreferred ? 0 : modeCount;
        for (; !isPreferred && place > 0 && !modes[place - 1].isPreferred && isBefore(timing, modes[place - 1].timing); place--) { }
        if (place == kMostModes) {
            return;
        }
        for (uint32_t i = modeCount < kMostModes ? modeCount++ : kMostModes - 1; i > place; i--) {
            modes[i] = modes[i - 1];
        }
        modes[place] = { timing, code, taken, fit, isPreferred };
    }
    static constexpr bool isBefore(const Timing &a, const Timing &b)
    {
        const uint32_t areaA = static_cast<uint32_t>(a.h.active) * a.v.active, areaB = static_cast<uint32_t>(b.h.active) * b.v.active;
        return areaA != areaB ? areaA > areaB : a.rate > b.rate;
    }

    /// If the preferred timing cannot be shown: its size at another rate is still better than a larger one that the monitor has to scale
    void sizeFirst()
    {
        if (modeCount == 0 || modes[0].isPreferred) {
            return;
        }
        for (uint32_t i = 0; i < modeCount; i++) {
            if (modes[i].timing.h.active == ownWidth && modes[i].timing.v.active == ownHeight) {
                const Mode mode = modes[i];
                for (; i > 0; i--) {
                    modes[i] = modes[i - 1];
                }
                modes[0] = mode;
                return;
            }
        }
    }
};

} // namespace Display

#endif /* Monitor_hpp */
