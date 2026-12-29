//
//  TalkTests.mm
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The rules of Talk.hpp, held against a plain account of them: a long run of everything that a kext, a helper and a stranger can do, in any order, and after each step what must be true
//  whatever came before.
//

#import <XCTest/XCTest.h>
#include <cstring>
#include <initializer_list>
#include "../../BroadcomBCM2712HEVC/Talk.hpp"
#include "../../BroadcomBCM2712HEVC/Wire.h"

using namespace BroadcomBCM2712HEVC;

@interface TalkTests : XCTestCase
@end

@implementation TalkTests

/// Who is a helper, and of which version, by the type of its connection
- (void)testAHelpersVersion
{
    XCTAssertEqual(wireVersion(0), 1u, @"a helper from before the versions");
    XCTAssertEqual(wireVersion(kWireHelper + 1), 1u);
    XCTAssertEqual(wireVersion(kWireHelper + kWireVersion), uint32_t(kWireVersion));
    XCTAssertEqual(wireVersion(kWireHelper + 0xffff), 0xffffu);
    for (uint32_t type : { 1u, uint32_t(kWireVersion), uint32_t(kWireHelper), uint32_t(kWireHelper + 0x10000), 0x74657374u }) {
        XCTAssertEqual(wireVersion(type), 0u, @"no helper's type has a version: %x", type);
    }
    XCTAssertGreaterThanOrEqual(int(kWireOldest), 3, @"helpers that do not ask the kext to begin are taken: the decoder would never work");
    XCTAssertLessThanOrEqual(int(kWireOldest), int(kWireVersion), @"this source's helper is not taken");
}

/// The sum by which the kext knows the decoder's first picture, against the published examples of FNV-1a
- (void)testTheSumOfAPicture
{
    auto sum = ^(const char *text) { return wireSum(kWireSumBegins, reinterpret_cast<const uint8_t *>(text), strlen(text)); };
    XCTAssertEqual(sum(""), 0xcbf29ce484222325ull);
    XCTAssertEqual(sum("a"), 0xaf63dc4c8601ec8cull);
    XCTAssertEqual(sum("foobar"), 0x85944171f73967e8ull);
    XCTAssertEqual(sizeof(WireTrial), 16ul);
}

- (void)testEverythingInAnyOrder
{
    for (uint64_t seed : { 1, 2, 3 }) [self run:1000000 seed:seed];
}

- (void)run:(long)steps seed:(uint64_t)seed
{
    __block long wrong = 0;
    __block uint64_t state = seed * 2 + 1;
    auto below = ^(uint32_t n) { state = state * 6364136223846793005ull + 1442695040888963407ull; return uint32_t(state >> 33) % n; };
    auto say = ^(long step, const char *what) { if (wrong++ < 10) XCTFail(@"seed %llu, step %ld: %s", seed, step, what); };

    Talk talk;
    const int helpers[2] = { 1, 2 }, stranger = 3;
    const void *helper = nullptr;                       // the account: who the helper is
    bool holds = false;                                 // it has a message's memory
    uint64_t open = 0, last = 0;                        // the message that is open (0: none), the newest number
    bool taken = false;                                 // the open one was taken
    long came = 0, went = 0, sent = 0, good = 0, bad = 0, late = 0, givenUp = 0;
    for (long step = 0; step < steps; step++) {
        const void *who = below(8) ? &helpers[below(2)] : &stranger;
        switch (below(7)) {
        case 0: {                                       // somebody wants to be the helper
            const bool took = talk.attach(who);
            if (took != (helper == nullptr)) say(step, "attach");
            if (took) helper = who;
            came += took;
            break;
        }
        case 1:                                         // somebody goes
            if (below(6)) break;
            talk.detach(who);
            if (who == helper) {
                if (open && talk.end() != Talk::End::gone) say(step, "an open message did not end as gone");
                helper = nullptr;
                holds = taken = false;
                open = 0;
                went++;
            }
            break;
        case 2: {                                       // the kext sends
            const bool can = talk.canSend();
            if (can != (helper && !holds && !open)) say(step, "canSend");
            const uint64_t number = talk.send(below(1000));
            if ((number != 0) != can) say(step, "send");
            if (number) {
                if (number <= last) say(step, "a number twice");
                last = open = number;
                taken = false;
                sent++;
            }
            break;
        }
        case 3: {                                       // somebody takes
            const bool took = talk.take(who);
            if (took != (who == helper && open && !taken)) say(step, "take");
            if (took) taken = holds = true;
            break;
        }
        case 4: {                                       // somebody calls with an answer, or with none
            const uint64_t answered = below(3) ? open ? open : last : below(2) ? 0 : last + below(3);
            const Talk::Call call = talk.called(who, answered);
            if (who != helper) {
                if (call != Talk::Call::notAsked) say(step, "a stranger's call was heard");
                break;
            }
            holds = false;
            if (open && taken) {
                if (answered == open) {
                    if (call != Talk::Call::check) say(step, "the right answer was not looked at");
                    const bool isGood = below(4) != 0;
                    talk.ended(isGood ? Talk::End::good : Talk::End::bad);
                    (isGood ? good : bad)++;
                } else {
                    if (call == Talk::Call::check) say(step, "a wrong answer was looked at");
                    if (talk.end() != Talk::End::bad) say(step, "a message whose helper answered another did not end as bad");
                    bad++;
                }
                open = 0;
                taken = false;
            } else {
                if (call == Talk::Call::check) say(step, "an answer counted for a message that is not open, or was never taken");
                if (!answered && call != Talk::Call::waits) say(step, "a call without an answer");
                if (answered && answered < last && call != Talk::Call::late) say(step, "an old answer");
                if (answered > last && call != Talk::Call::notAsked) say(step, "an answer to a message that never was");
                late += call == Talk::Call::late;
            }
            break;
        }
        case 5:                                         // time is over
            if (below(4)) break;
            talk.giveUp();
            if (open) {
                if (talk.end() != Talk::End::late) say(step, "giveUp");
                open = 0;
                taken = false;
                givenUp++;
            }
            break;
        default: break;
        }
        // Whatever came before
        if (talk.isOpen() != (open != 0)) say(step, "open");
        if (talk.hasHelper() != (helper != nullptr)) say(step, "helper");
        if (talk.canSend() && (holds || open || !helper)) say(step, "the kext may write where the helper reads");
        if (talk.isWaitingToBeTaken() != (open && !taken)) say(step, "waiting");
        if (talk.number() != last) say(step, "number");
    }
    XCTAssertEqual(wrong, 0);
    // Else all of this could be right because nothing happened
    for (long count : { came, went, sent, good, bad, late, givenUp }) XCTAssertGreaterThan(count, steps / 1000);
}

@end
