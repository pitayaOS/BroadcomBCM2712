//
//  ChoiceTests.mm
//  IOMMUTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Every way in which a kext of the video decoder can be told, or not told, to work (Choice.hpp).
//

#import <XCTest/XCTest.h>
#include <cstring>
#include <initializer_list>
#include "../../BroadcomBCM2712IOMMU/Choice.hpp"

using namespace BCM2712Choice;

namespace {

using Words = std::initializer_list<const char *>;

/// `word` as it stands behind `hevc=`, cut as the kernel cuts it
Choice chosen(const char *word, const char *layout, uint32_t length, bool noHardware = false)
{
    char text[kWord] = "";
    strncpy(text, word, kWord - 1);
    return choose(text, layout, length, noHardware);
}

}

@interface ChoiceTests : XCTestCase
@end

@implementation ChoiceTests

/// Every day: no word at all; and what is the same
- (void)testWithoutAWordTheChipDecides
{
    for (const char *word : Words { "", "on", "1" }) {
        XCTAssertTrue(chosen(word, "d0", 3) == Choice::work, @"'%s'", word);
        XCTAssertTrue(chosen(word, "c0", 3) == Choice::work, @"'%s'", word);
        XCTAssertTrue(chosen(word, nullptr, 0) == Choice::noChip, @"'%s'", word);
        // A tree that nobody has filled in, and texts that are only nearly right
        for (const char *layout : Words { "?", "", "d", "D0", "d1", "d00", "C0", "c1", "c00", "c", "loader/pin-layout/0x3" })
            XCTAssertTrue(chosen(word, layout, uint32_t(strlen(layout)) + 1) == Choice::noChip, @"'%s', layout '%s'", word, layout);
        // Not ended
        XCTAssertTrue(chosen(word, "d0", 2) == Choice::noChip, @"'%s'", word);
        XCTAssertTrue(chosen(word, "d0", 0) == Choice::noChip, @"'%s'", word);
        XCTAssertTrue(chosen(word, "c0", 2) == Choice::noChip, @"'%s'", word);
    }
}

- (void)testSwitchedOffOnEveryChip
{
    for (const char *word : Words { "off", "0" })
        for (const char *layout : Words { "d0", "c0", "?" }) XCTAssertTrue(chosen(word, layout, uint32_t(strlen(layout)) + 1) == Choice::off, @"'%s', layout '%s'", word, layout);
}

- (void)testTheWordsForTestsWorkOnEveryChip
{
    for (const char *layout : Words { "d0", "c0", "?" }) {
        const uint32_t length = uint32_t(strlen(layout)) + 1;
        XCTAssertTrue(chosen("decoder", layout, length) == Choice::work, @"layout '%s'", layout);
        XCTAssertTrue(chosen("look", layout, length) == Choice::look, @"layout '%s'", layout);
        XCTAssertTrue(chosen("map", layout, length) == Choice::map, @"layout '%s'", layout);
    }
    XCTAssertTrue(chosen("decoder", nullptr, 0) == Choice::work);
}

/// Then nothing is done
- (void)testWordsThatAreNone
{
    for (const char *word : Words { "offf", "of", "OFF", "2", "-1", "00", "0x0", "256", "onn", "decode", "decoders", "decoder,look", "mark", "invented", "aVeryLongWordThatIsCut" })
        XCTAssertTrue(chosen(word, "d0", 3) == Choice::noSuchWord, @"'%s'", word);
}

/// A machine whose tree says that it has no such hardware: only `map` is there for it, as that touches nothing
- (void)testWithoutTheHardware
{
    for (const char *word : Words { "", "on", "decoder", "look", "off", "0", "nonsense" }) XCTAssertTrue(chosen(word, "d0", 3, true) == Choice::off, @"'%s'", word);
    XCTAssertTrue(chosen("map", "d0", 3, true) == Choice::map);
}

/// One line for the log for each that does not work by itself, and none for the others
- (void)testWhatIsSaid
{
    for (Choice choice : { Choice::off, Choice::work, Choice::look, Choice::map }) XCTAssertTrue(line(choice) == nullptr, @"%u", uint32_t(choice));
    for (Choice choice : { Choice::noChip, Choice::noSuchWord }) XCTAssertTrue(line(choice) != nullptr, @"%u", uint32_t(choice));
}

@end
