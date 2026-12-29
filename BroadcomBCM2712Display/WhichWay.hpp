//
//  WhichWay.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Who drives the HDMI ports, the firmware or this driver, and how. Nobody has to say it: it is decided once, at the start, by what is known of the board then. A boot argument that is given goes before that.
//
//  **The driver's own ports,** all of them with everything that is ready, if
//  - the device tree says that the chip is a D0: the property `pin-layout` that BroadcomBCM2712GPIO's node has, "d0", and "c0" for a C0 and a C1. The loader fills it in, from the Pi's own tree;
//  - the kernel can ask the firmware for the clock of the HDMI blocks;
//  - the chip itself does not contradict. Its picture unit has a port's words in other places on a C1, and a list of a C1's firmware looks other than a D0's: looksLikeC1();
//  - and macOS is going to draw with the graphics chip, so far as the kernel can know. It has a driver for it, by the kernel's catalogue of drivers. That driver has started, and does not say that the window server is to do
//    without it: GraphicsWait. And macOS runs neither as Recovery nor from memory, as Apple's installer does and the start that ends an installation. Those may not have the part of a graphics driver that programs load,
//    whatever the kernel has: there the firmware's picture is right with it and without.
//
//  **The firmware's picture** in all other cases, with one line in the log that says why, and also if a port turns out not to be as expected. There the size stays small enough for the processor to draw, and the driver brings
//  WindowServer's pictures up to date if no GPU does (OtherPictures.hpp). The arguments for the driver's own ports count for nothing then, and none of the places is touched that are known of a D0 only: Ways.
//
//  Nothing of the chip is read before the device tree has said D0: a simulator, or another board, has nothing at these addresses, and such a read stops the kernel. The places that are read then
//  answer on both chips.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef WhichWay_hpp
#define WhichWay_hpp

#include <stdint.h>

namespace Display {

/// A boot argument that is not there
constexpr uint32_t kNotGiven = ~0u;

/// The boot arguments bcm2712-display-..., by their names
struct Arguments {
    uint32_t modes = kNotGiven, port = kNotGiven, plug = kNotGiven, queue = kNotGiven, pointer = kNotGiven, straight = kNotGiven, fill = kNotGiven, two = kNotGiven, screens = kNotGiven;

    /// The driver's own ports, whatever else is known but that the chip is another one: 1, or 2 for modes on trial
    constexpr bool wantOwnPorts() const { return modes == 1 || modes == 2; }
    /// The tests with the firmware's mode and pictures of the driver's own
    constexpr bool wantFirmwaresMode() const { return two == 1 || screens == 2; }
    /// With the firmware's picture: something that is only for a D0, or for ports of the driver's own
    constexpr bool asksForPlaces() const { return isOn(plug) || isOn(queue) || isOn(pointer) || wantFirmwaresMode(); }
    static constexpr bool isOn(uint32_t value) { return value != kNotGiven && value != 0; }
};

/// `old`: C0 or C1
enum class Chip : uint8_t { unknown, old, d0 };

/// What the kernel knows before anything of the display is touched
struct Board {
    Chip chip = Chip::unknown;                  ///< By the device tree
    bool hasGraphics = false;                   ///< There is a driver for the graphics chip that is in the tree
    bool isRecovery = false;                    ///< macOS runs as Recovery
    bool isInMemory = false;                    ///< It runs from a disk in memory
    bool isAfterInstalling = false;             ///< It is the start that ends an installation or an update: isAfterInstallation()
    bool hasRegion = false;                     ///< The node /vram: memory for WindowServer's pictures, each in one piece

    /// `text`: the property pin-layout with its zero, or null
    static constexpr Chip chipOf(const char *text, uint32_t bytes)
    {
        if (text == nullptr || bytes != 3 || text[1] != '0' || text[2] != 0) {
            return Chip::unknown;
        }
        return text[0] == 'd' ? Chip::d0 : text[0] == 'c' ? Chip::old : Chip::unknown;
    }
    /// Whether a line of boot arguments has this word, whole
    static constexpr bool hasWord(const char *line, const char *word)
    {
        while (line != nullptr && *line != 0) {
            uint32_t n = 0;
            for (; word[n] != 0 && line[n] == word[n]; n++) { }
            if (word[n] == 0 && n != 0 && (line[n] == 0 || line[n] == ' ')) {
                return true;
            }
            for (; *line != 0 && *line != ' '; line++) { }
            for (; *line == ' '; line++) { }
        }
        return false;
    }
    /// Apple's small system then runs from memory, puts the last things in their places and restarts. Apple's loader says so with these two words, and planckBoot does as well
    static constexpr bool isAfterInstallation(const char *line) { return hasWord(line, "-bsdmgroot-ramdisk") || hasWord(line, "-post-upgrade"); }
    /// Whether one of the names in a property like `compatible`, each with a zero behind it, is this one
    static constexpr bool hasName(const char *names, uint32_t bytes, const char *name)
    {
        for (uint32_t begin = 0; names != nullptr && begin < bytes; ) {
            uint32_t n = 0;
            for (; begin + n < bytes && names[begin + n] != 0 && names[begin + n] == name[n]; n++) { }
            if (name[n] == 0 && n != 0 && (begin + n == bytes || names[begin + n] == 0)) {
                return true;
            }
            for (; begin < bytes && names[begin] != 0; begin++) { }
            begin++;
        }
        return false;
    }
};

/// Whether the picture unit has the firmware's picture, of this size, where a C1 has it, and in a C1's form. `read` takes a place in the unit.
///   | | C1, port 0 and 1 | D0, port 0 and 1 |
///   |---|---|---|
///   | on, and the size less one | +0x30, +0x50 | +0x100, +0x140 |
///   | where its list begins, in words | +0x3c, +0x5c | +0x110, +0x150 |
///   | the list's first word for the firmware's picture | 6000c007 | 600cc007 |
/// The lists begin at +0x4000 on both. That a D0 is one is seen by whoever takes its ports: there a port has to be on, with a list as a D0's firmware makes it
template <typename Read>
constexpr bool looksLikeC1(uint32_t width, uint32_t height, Read &&read)
{
    constexpr uint32_t kOn = 1u << 31, kSize = 0x1fff1fff, kLists = 0x4000, kLastWord = 0x2c0;       // the last word of the lists that is there for certain
    const uint32_t across = width - 1, down = height - 1;
    for (uint32_t port = 0; port < 2; port++) {
        if ((read(0x30 + 0x20 * port) & (kOn | kSize)) != (kOn | across << 16 | down)) {
            continue;
        }
        const uint32_t begin = read(0x3c + 0x20 * port);
        if (begin <= kLastWord - 3 && (read(kLists + 4 * begin) & 0xc0ffffff) == 0x4000c007 && read(kLists + 4 * (begin + 3)) == (down << 16 | across)) {
            return true;
        }
    }
    return false;
}

/// Whether the window server is to draw with the graphics chip, by that chip's driver
enum class Graphics : uint8_t {
    draws,
    unknown,                                    ///< It does not say, as a driver that is not ours, or has not in time
    doesNot,                                    ///< It works and is not for the window server, or its test has failed
    notStarted,                                 ///< No driver has stayed at the chip's node: it does not start
};

/// The graphics driver starts at the same time as this one, and says `GPUDrawsWindowServer` in the registry when it has tested the chip: BroadcomV3D71. This waits for it, not for ever. The driver sets the property to false first
/// and may set it to true right after that: so all but a yes has to stay for a while
class GraphicsWait {
public:
    static constexpr uint32_t kMilliseconds = 10, kMost = 500, kStays = 20;           ///< Between two looks; so many looks, 5 s; so many alike

    /// `isQuiet`: the kernel has offered the node to the drivers, and none is starting. `hasDriver`: one is there. `says`: its property, or -1. Returns whether answer() counts
    constexpr bool sees(bool isQuiet, bool hasDriver, int says)
    {
        const Graphics now = says == 1 ? Graphics::draws : says == 0 ? Graphics::doesNot : hasDriver || !isQuiet ? Graphics::unknown : Graphics::notStarted;
        _same = !isQuiet ? 0 : now == _answer ? _same + 1 : 1;
        _answer = now;
        return now == Graphics::draws || _same >= kStays || ++_looks >= kMost;
    }
    constexpr Graphics answer() const { return _answer; }

private:
    Graphics _answer = Graphics::unknown;
    uint32_t _same = 0, _looks = 0;
};

/// Null: the ports are to be the driver's own. Else why the firmware's picture stays. `isC1` asks the chip, and is only called if the tree says D0; `hasClock`, whether the firmware answers for the clock of the HDMI blocks,
/// without which no mode can be set; `askGraphics` may wait for the graphics driver. None is asked if something else is enough of a reason
template <typename AskChip, typename AskClock, typename AskGraphics>
constexpr const char *whyFirmwares(const Arguments &given, const Board &board, AskChip &&isC1, AskClock &&hasClock, AskGraphics &&askGraphics)
{
    if (given.modes != kNotGiven && !given.wantOwnPorts()) {
        return "as bcm2712-display-modes says";
    }
    if (board.chip == Chip::old) {
        return "this is a C0 or C1 chip by the device tree, and the driver knows the ports of a D0 only";
    }
    if (!given.wantOwnPorts()) {
        if (given.wantFirmwaresMode()) {
            return "bcm2712-display-two and -screens are for its mode";
        }
        if (board.chip == Chip::unknown) {
            return "the device tree does not say which chip this is: no node has a pin-layout of c0 or d0";
        }
        if (given.fill == 1) {
            return "bcm2712-display-fill=1 is for a macOS that draws without the graphics chip";
        }
        if (board.isRecovery) {
            return "this is macOS Recovery, which may not have the graphics driver's part for programs";
        }
        if (board.isInMemory) {
            return "macOS runs from a disk in memory, as its installer does, and may not have the graphics driver's part for programs";
        }
        if (board.isAfterInstalling) {
            return "this start ends an installation, and may not have the graphics driver's part for programs";
        }
        if (!board.hasGraphics) {
            return "macOS has no driver for the graphics chip";
        }
    }
    if (board.chip == Chip::d0 && isC1()) {
        return "this is a D0 chip by the device tree, and a C1 by its picture unit";
    }
    if (!hasClock()) {
        return "the kernel or the firmware does not answer for the clock of the HDMI ports";
    }
    if (!given.wantOwnPorts()) {
        switch (askGraphics()) {
        case Graphics::doesNot:
            return "by the graphics driver the window server does not draw with the graphics chip";
        case Graphics::notStarted:
            return "the driver for the graphics chip has not started";
        default:
            break;
        }
    }
    return nullptr;
}

/// Whether the places of the display's registers that we know, a D0's, are there
enum class Places : uint8_t {
    known,                                      ///< It is a D0; or a test plays them, and the node says where
    unknown,                                    ///< Nobody knows which chip it is
    others,                                     ///< A C0 or C1, by the tree or by its picture unit
};

/// What is done, with the numbers of the arguments of these names. 0: not
struct Ways {
    uint32_t port = 0, plug = 0, queue = 0, straight = 0;
    bool pointer = false;
    bool fills = false;                         ///< WindowServer's other pictures are brought up to date as long as it draws without a GPU
    bool hasFirmwaresMode = false;              ///< bcm2712-display-two and -screens count
    bool leavesOut = false;                     ///< Something was asked for that is only for ports of the driver's own, or for a D0

    /// `areOwn`: the ports are the driver's. With modes on trial (bcm2712-display-modes=2), for tests, only what is asked for.
    /// With the firmware's picture what is asked for counts only if it was not asked for together with the driver's own ports: that line is for those. And only a D0's plugs are looked at, and its picture unit written to
    static constexpr Ways of(const Arguments &given, bool areOwn, bool hasRegion, Places places)
    {
        const bool isUsual = areOwn && given.modes != 2, isForPorts = !areOwn && given.wantOwnPorts(), isD0 = areOwn || places == Places::known;
        const auto or_ = [](uint32_t value, uint32_t usual) { return value != kNotGiven ? value : usual; };
        Ways ways;
        ways.port = or_(given.port, isUsual ? 2 : 0);
        ways.plug = isD0 ? or_(given.plug, isUsual ? 1 : 0) : 0;
        ways.queue = isForPorts || (!areOwn && places == Places::others) ? 0 : or_(given.queue, isUsual ? 2 : 0);
        ways.queue = ways.queue <= 3 ? ways.queue : 0;
        ways.pointer = isD0 && !isForPorts && or_(given.pointer, isUsual ? 1 : 0) == 1;
        ways.straight = isD0 && !isForPorts ? or_(given.straight, isUsual && hasRegion && ways.queue != 0 && ways.pointer ? 1 : 0) : 0;
        ways.hasFirmwaresMode = !areOwn && isD0 && given.wantFirmwaresMode();
        ways.fills = !areOwn && given.fill != 0 && ways.queue == 0 && !ways.hasFirmwaresMode;       // only where the copy to the screen is made while WindowServer hands its picture over, and is the only one
        ways.leavesOut = !areOwn && ((Arguments::isOn(given.plug) && ways.plug == 0) || (Arguments::isOn(given.queue) && ways.queue == 0) || (Arguments::isOn(given.pointer) && !ways.pointer) || (given.wantFirmwaresMode() && !ways.hasFirmwaresMode));
        return ways;
    }
};

} // namespace Display

#endif /* WhichWay_hpp */
