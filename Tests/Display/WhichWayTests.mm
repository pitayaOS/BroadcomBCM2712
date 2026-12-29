//
//  WhichWayTests.mm
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs WhichWay.hpp on the Mac: every combination of what can be known and what can be asked for, against the rules in plain words, and a picture unit as the firmware of either chip leaves it.
//

#import <XCTest/XCTest.h>
#include <map>
#include <string>
#include "../../BroadcomBCM2712Display/WhichWay.hpp"

using namespace Display;

namespace {

constexpr uint32_t kValues[] = { kNotGiven, 0, 1, 2, 3 };

/// Every board, and whether its picture unit looks like a C1's
template <typename Each>
void eachBoard(Each &&each)
{
    for (Chip chip : { Chip::unknown, Chip::old, Chip::d0 }) {
        for (uint32_t bits = 0; bits < 64; bits++) {
            each(Board { chip, (bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0, (bits & 8) != 0, (bits & 32) != 0 }, (bits & 16) != 0);
        }
    }
}

struct Said { std::string why; bool isOwn; unsigned asked, waited; };
Said decide(const Arguments &given, const Board &board, bool isC1, bool hasClock = true, Graphics graphics = Graphics::draws)
{
    unsigned asked = 0, waited = 0;
    const char *why = whyFirmwares(given, board, [&] { asked++; return isC1; }, [&] { return hasClock; }, [&] { waited++; return graphics; });
    return { why != nullptr ? why : "", why == nullptr, asked, waited };
}

/// A picture unit after the firmware: a port's words at the places of one chip, and a list
struct Unit {
    std::map<uint32_t, uint32_t> words;
    uint32_t reads = 0;
    void port(uint32_t control, uint32_t begin, uint32_t width, uint32_t height, uint32_t list, uint32_t form)
    {
        words[control] = 0x80000000 | (width - 1) << 16 | (height - 1);
        words[begin] = list;
        words[0x4000 + 4 * list] = form;
        words[0x4000 + 4 * (list + 3)] = (height - 1) << 16 | (width - 1);
    }
    uint32_t operator()(uint32_t at) { reads++; const auto found = words.find(at); return found != words.end() ? found->second : 0; }
};

} // namespace

@interface WhichWayTests : XCTestCase
@end

@implementation WhichWayTests

- (void)testWithoutArgumentsOnlyAD0WithAGraphicsDriverHasItsOwnPorts
{
    unsigned own = 0;
    eachBoard([&](const Board &board, bool isC1) {
        const Said said = decide({}, board, isC1);
        const bool isRight = board.chip == Chip::d0 && !isC1 && board.hasGraphics && !board.isRecovery && !board.isInMemory && !board.isAfterInstalling;
        XCTAssertEqual(said.isOwn, isRight, "%s", said.why.c_str());
        XCTAssertTrue(said.isOwn || said.why.size() > 10, "a person has to know why");
        own += said.isOwn;
    });
    XCTAssertEqual(own, 2u);                            // with and without a region
}

- (void)testWithoutTheClockNobodyHasHisOwnPorts
{
    for (uint32_t modes : kValues) {
        Arguments given;
        given.modes = modes;
        eachBoard([&](const Board &board, bool isC1) { XCTAssertFalse(decide(given, board, isC1, false).isOwn); });
    }
    XCTAssertNotEqual(decide({}, { Chip::d0, true }, false, false).why.find("does not answer for the clock"), std::string::npos);
}

- (void)testTheChipIsAskedOnlyAfterTheTreeHasSaidD0
{
    for (uint32_t modes : kValues) {
        for (uint32_t two : { kNotGiven, 1u }) {
            Arguments given;
            given.modes = modes;
            given.two = two;
            eachBoard([&](const Board &board, bool isC1) {
                const Said said = decide(given, board, isC1);
                XCTAssertTrue(said.asked == 0 || board.chip == Chip::d0);
                XCTAssertTrue(!said.isOwn || board.chip != Chip::d0 || said.asked == 1, "the ports of a D0 are taken without a look");
            });
        }
    }
}

- (void)testArguments
{
    eachBoard([&](const Board &board, bool isC1) {
        for (uint32_t modes : kValues) {
            for (uint32_t two : { kNotGiven, 0u, 1u }) {
                for (uint32_t screens : { kNotGiven, 1u, 2u }) {
                    Arguments given;
                    given.modes = modes;
                    given.two = two;
                    given.screens = screens;
                    const Said said = decide(given, board, isC1);
                    const bool isOrder = modes == 1 || modes == 2;
                    if (modes == 0 || modes == 3) {
                        XCTAssertFalse(said.isOwn);
                    } else if (isOrder) {               // whatever macOS draws with, and also where the tree says nothing; but never on another chip
                        XCTAssertEqual(said.isOwn, board.chip == Chip::unknown || (board.chip == Chip::d0 && !isC1));
                    } else if (two == 1 || screens == 2) {
                        XCTAssertFalse(said.isOwn);
                    } else {
                        XCTAssertEqual(said.isOwn, decide({}, board, isC1).isOwn);
                    }
                }
            }
        }
    });
}

- (void)testEachReasonIsTheOneThatCounts
{
    const auto why = [](Chip chip, bool hasGraphics, bool isRecovery, bool isInMemory, bool isC1) { return decide({}, { chip, hasGraphics, isRecovery, isInMemory, false, false }, isC1).why; };
    XCTAssertNotEqual(why(Chip::unknown, true, false, false, false).find("does not say which chip"), std::string::npos);
    XCTAssertNotEqual(why(Chip::old, true, false, false, false).find("C0 or C1 chip"), std::string::npos);
    XCTAssertNotEqual(why(Chip::d0, true, false, false, true).find("a C1 by its picture unit"), std::string::npos);
    XCTAssertNotEqual(why(Chip::d0, false, false, false, false).find("no driver for the graphics chip"), std::string::npos);
    XCTAssertNotEqual(why(Chip::d0, true, true, false, false).find("Recovery"), std::string::npos);
    XCTAssertNotEqual(why(Chip::d0, true, false, true, false).find("disk in memory"), std::string::npos);
    XCTAssertNotEqual(decide({}, { Chip::d0, true, false, false, true }, false).why.find("ends an installation"), std::string::npos);
}

/// The graphics driver is only waited for if all else speaks for the driver's own ports and nobody has asked for them; and its no counts
- (void)testTheGraphicsDriversWord
{
    for (uint32_t modes : kValues) {
        for (Graphics graphics : { Graphics::draws, Graphics::unknown, Graphics::doesNot, Graphics::notStarted }) {
            Arguments given;
            given.modes = modes;
            eachBoard([&](const Board &board, bool isC1) {
                const Said with = decide(given, board, isC1), said = decide(given, board, isC1, true, graphics);
                const bool isNo = graphics == Graphics::doesNot || graphics == Graphics::notStarted;
                XCTAssertEqual(said.waited, with.isOwn && !given.wantOwnPorts() ? 1u : 0u);
                XCTAssertEqual(said.isOwn, with.isOwn && (given.wantOwnPorts() || !isNo));
                XCTAssertTrue(said.isOwn || said.why.size() > 10);
            });
        }
    }
}

/// Whoever says that macOS draws without the graphics chip gets the picture that is mended, as long as he does not ask for the ports
- (void)testFillKeepsTheFirmwaresPicture
{
    for (uint32_t modes : { kNotGiven, 1u, 2u }) {
        Arguments given;
        given.fill = 1;
        given.modes = modes;
        const Said said = decide(given, { Chip::d0, true }, false);
        XCTAssertEqual(said.isOwn, modes != kNotGiven);
        XCTAssertTrue(said.isOwn || (said.why.find("fill=1") != std::string::npos && Ways::of(given, false, true, Places::known).fills));
        given.fill = 0;
        XCTAssertTrue(decide(given, { Chip::d0, true }, false).isOwn);
    }
}

- (void)testTheStartThatEndsAnInstallation
{
    XCTAssertTrue(Board::isAfterInstallation("serial=3 cpus=4 bcm2712-display-fill=1 -bsdmgroot-ramdisk -post-upgrade dyld_flags=0x9") && Board::isAfterInstallation("-post-upgrade") && Board::isAfterInstallation("a  -bsdmgroot-ramdisk"));
    XCTAssertFalse(Board::isAfterInstallation(nullptr) || Board::isAfterInstallation("") || Board::isAfterInstallation(" ") || Board::isAfterInstallation("trust_caches=1 -bsdmgroot root_seal=1") || Board::isAfterInstallation("-bsdmgroot-ramdisks -post-upgrade=0 x-post-upgrade"));
    XCTAssertFalse(Board::hasWord("a b", ""));
}

/// Looks at the graphics driver, 10 ms apart: what comes out, and after how many
- (void)testTheWaitForTheGraphicsDriver
{
    struct Look { bool isQuiet, hasDriver; int says; };
    const auto wait = [](auto &&at, unsigned &looks) {
        GraphicsWait wait;
        for (looks = 1; ; looks++) {
            const Look look = at(looks);
            if (wait.sees(look.isQuiet, look.hasDriver, look.says)) {
                return wait.answer();
            }
        }
    };
    unsigned looks;
    XCTAssertTrue(wait([](unsigned n) { return Look { false, n > 5, n < 50 ? -1 : 1 }; }, looks) == Graphics::draws && looks == 50);                      // it says yes while others start behind it
    XCTAssertTrue(wait([](unsigned n) { return Look { true, true, n < 4 ? 0 : 1 }; }, looks) == Graphics::draws && looks == 4);                          // no first, and yes right after that
    XCTAssertTrue(wait([](unsigned n) { return Look { n > 30, n > 5, n < 30 ? -1 : 0 }; }, looks) == Graphics::doesNot && looks == 30 + GraphicsWait::kStays);
    XCTAssertTrue(wait([](unsigned n) { return Look { n > 100, n > 5 && n <= 100, -1 }; }, looks) == Graphics::notStarted && looks == 100 + GraphicsWait::kStays);       // it has tried, and has gone
    XCTAssertTrue(wait([](unsigned) { return Look { true, true, -1 }; }, looks) == Graphics::unknown && looks == GraphicsWait::kStays);                    // somebody else's, which says nothing
    XCTAssertTrue(wait([](unsigned) { return Look { false, false, -1 }; }, looks) == Graphics::unknown && looks == GraphicsWait::kMost);                  // nobody has been asked yet: not for ever
    XCTAssertTrue(wait([](unsigned) { return Look { false, true, 0 }; }, looks) == Graphics::doesNot && looks == GraphicsWait::kMost);
    XCTAssertTrue(wait([](unsigned n) { return Look { true, n % 10 != 5, -1 }; }, looks) == Graphics::unknown && looks == GraphicsWait::kMost);           // it comes and goes
}

- (void)testWhatIsOnByItself
{
    const Ways own = Ways::of({}, true, true, Places::known);
    XCTAssertTrue(own.port == 2 && own.plug == 1 && own.queue == 2 && own.pointer && own.straight == 1 && !own.fills);
    const Ways copied = Ways::of({}, true, false, Places::known);
    XCTAssertTrue(copied.port == 2 && copied.plug == 1 && copied.queue == 2 && copied.pointer && copied.straight == 0 && !copied.fills);
    for (bool hasRegion : { false, true }) {
        for (Places places : { Places::known, Places::unknown, Places::others }) {
            const Ways firmwares = Ways::of({}, false, hasRegion, places);
            XCTAssertTrue(firmwares.port == 0 && firmwares.plug == 0 && firmwares.queue == 0 && !firmwares.pointer && firmwares.straight == 0 && firmwares.fills && !firmwares.leavesOut);
        }
    }
}

/// `modes=1 port=2 plug=1 queue=2 pointer=1`, with `straight=1` where there is a region, means the same as no argument
- (void)testTheOldLineIsTheSameAsNone
{
    Arguments line;
    line.modes = line.plug = line.pointer = 1;
    line.port = line.queue = 2;
    for (bool hasRegion : { false, true }) {
        line.straight = hasRegion ? 1 : kNotGiven;
        const Ways asked = Ways::of(line, true, hasRegion, Places::known), none = Ways::of({}, true, hasRegion, Places::known);
        XCTAssertTrue(asked.port == none.port && asked.plug == none.plug && asked.queue == none.queue && asked.pointer == none.pointer && asked.straight == none.straight && asked.fills == none.fills);
    }
}

/// The line for the driver's own ports, on a chip that cannot have them or if they are not to be had: nothing of it is left, WindowServer's pictures are mended, and it is said. Each word of it alone, too
- (void)testTheOldLineOnAnotherChip
{
    for (Places places : { Places::known, Places::unknown, Places::others }) {
        for (uint32_t bits = 0; bits < 64; bits++) {
            Arguments line;
            line.modes = (bits & 1) != 0 ? 1 : kNotGiven;
            line.port = (bits & 2) != 0 ? 2 : kNotGiven;
            line.plug = (bits & 4) != 0 ? 1 : kNotGiven;
            line.queue = (bits & 8) != 0 ? 2 : kNotGiven;
            line.pointer = (bits & 16) != 0 ? 1 : kNotGiven;
            line.straight = (bits & 32) != 0 ? 1 : kNotGiven;
            const Ways ways = Ways::of(line, false, true, places);
            if (places == Places::others || (bits & 1) != 0) {
                XCTAssertTrue(ways.fills && ways.queue == 0 && !ways.pointer && ways.straight == 0);
                XCTAssertEqual(ways.leavesOut, (bits & (places == Places::known ? 24 : 28)) != 0);
            }
            XCTAssertTrue(ways.plug == 0 || places == Places::known, "a D0's places are looked at");
        }
        Arguments two;
        two.two = 1;
        XCTAssertTrue(Ways::of(two, false, false, places).hasFirmwaresMode == (places == Places::known) && Ways::of(two, false, false, places).fills != (places == Places::known));
    }
}

/// Each argument with each value, alone and with each other one: 0 is off, a value that is given counts, and nothing else changes but what cannot be without it
- (void)testEachArgumentAlone
{
    for (bool areOwn : { false, true }) {
        for (bool hasRegion : { false, true }) {
            for (uint32_t modes : { kNotGiven, 1u, 2u }) {
                for (uint32_t port : kValues) for (uint32_t plug : kValues) for (uint32_t queue : kValues) for (uint32_t pointer : kValues) for (uint32_t straight : kValues) for (uint32_t fill : { kNotGiven, 0u, 1u }) for (uint32_t two : { kNotGiven, 1u }) {
                    const Arguments given { modes, port, plug, queue, pointer, straight, fill, two, kNotGiven };
                    const Ways ways = Ways::of(given, areOwn, hasRegion, Places::known);
                    const bool isUsual = areOwn && modes != 2, isLeft = !areOwn && modes != kNotGiven;          // the second: it was all for ports that are not to be had
                    XCTAssertEqual(ways.port, port != kNotGiven ? port : isUsual ? 2 : 0);
                    XCTAssertEqual(ways.plug, plug != kNotGiven ? plug : isUsual ? 1 : 0);
                    XCTAssertEqual(ways.queue, isLeft ? 0 : queue != kNotGiven ? queue : isUsual ? 2 : 0);
                    XCTAssertEqual(ways.pointer, isLeft ? false : pointer != kNotGiven ? pointer == 1 : isUsual);
                    XCTAssertEqual(ways.straight, isLeft ? 0 : straight != kNotGiven ? straight : isUsual && hasRegion && ways.queue != 0 && ways.pointer ? 1 : 0);
                    XCTAssertEqual(ways.fills, !areOwn && fill != 0 && ways.queue == 0 && two != 1);
                }
            }
        }
    }
    Arguments odd;
    odd.queue = 4;
    XCTAssertEqual(Ways::of(odd, true, true, Places::known).queue, 0u);
}

- (void)testPinLayout
{
    XCTAssertTrue(Board::chipOf("d0", 3) == Chip::d0 && Board::chipOf("c0", 3) == Chip::old);
    XCTAssertTrue(Board::chipOf("?", 2) == Chip::unknown && Board::chipOf(nullptr, 0) == Chip::unknown && Board::chipOf("\0\0", 3) == Chip::unknown);
    XCTAssertTrue(Board::chipOf("d0", 2) == Chip::unknown && Board::chipOf("d00", 4) == Chip::unknown && Board::chipOf("d1", 3) == Chip::unknown && Board::chipOf("e0", 3) == Chip::unknown);
}

- (void)testNames
{
    const char two[] = "brcm,2712-v3d\0brcm,v3d";
    XCTAssertTrue(Board::hasName(two, sizeof(two), "brcm,2712-v3d") && Board::hasName(two, sizeof(two), "brcm,v3d"));
    XCTAssertTrue(Board::hasName(two, sizeof(two) - 1, "brcm,v3d"));                 // without its last zero
    XCTAssertFalse(Board::hasName(two, sizeof(two), "brcm,2712") || Board::hasName(two, sizeof(two), "brcm,2712-v3d-more") || Board::hasName(two, sizeof(two), "2712-v3d") || Board::hasName(two, sizeof(two), ""));
    XCTAssertFalse(Board::hasName(nullptr, 5, "a") || Board::hasName("", 0, "a") || Board::hasName("\0\0\0", 4, "a"));
    const char empty[32] = "", recovery[32] = "recoveryos";
    XCTAssertTrue(Board::hasName(recovery, 32, "recoveryos") && Board::hasName(recovery, 11, "recoveryos") && !Board::hasName(empty, 32, "recoveryos"));
}

- (void)testThePictureUnitOfAC1
{
    for (uint32_t port = 0; port < 2; port++) {
        Unit c1, d0, scaled;
        c1.port(0x30 + 0x20 * port, 0x3c + 0x20 * port, 1920, 1080, 0x2a0, 0x6000c007);
        c1.words[0x100] = 0x00002203;                   // what is there on a C1
        c1.words[0x104] = 0x0041dc0a;
        XCTAssertTrue(looksLikeC1(1920, 1080, c1));
        XCTAssertFalse(looksLikeC1(1280, 720, c1), "another picture than the loader's");
        d0.port(0x100 + 0x40 * port, 0x110 + 0x40 * port, 1920, 1080, 0x2a0, 0x600cc007);
        XCTAssertFalse(looksLikeC1(1920, 1080, d0));
        d0.words[0x30 + 0x20 * port] = 0x877f0437;      // even with a word of a C1's there: the list is a D0's
        d0.words[0x3c + 0x20 * port] = 0x2a0;
        XCTAssertFalse(looksLikeC1(1920, 1080, d0));
        c1.words[0x30 + 0x20 * port] &= 0x7fffffff;     // off
        XCTAssertFalse(looksLikeC1(1920, 1080, c1));
    }
    Unit wild;
    wild.words[0x30] = 0x877f0437;
    wild.words[0x3c] = 0xffffffff;                      // no place of the lists
    bool isOutside = false;
    XCTAssertFalse(looksLikeC1(1920, 1080, [&](uint32_t at) { isOutside = isOutside || at > 0x4000 + 4 * 0x2c0; return wild(at); }));
    XCTAssertFalse(isOutside);
    Unit none;
    XCTAssertFalse(looksLikeC1(1920, 1080, none));
}

@end
