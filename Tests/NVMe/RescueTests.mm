//
//  RescueTests.mm
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#import <XCTest/XCTest.h>
#include <string>
#include "../../BroadcomBCM2712NVMe/Rescue.hpp"

namespace {

using NVMe::Pulse;
using NVMe::Verdict;
constexpr uint64_t kSecond = 1'000'000'000;

struct Drive {
    uint64_t time = 100 * kSecond, over = 0, since = 0;
    uint64_t slow = 0;                                          ///< So long the drive's registers take
    uint64_t answersAt = ~0ull;                                 ///< When this command's answer lies there
    bool hasFailed = false, hasEnded = false, isGone = false;
    bool failsMeanwhile = false;                                ///< Apple's handler finds an error, and CSTS.CFS: it ends every command
    std::string calls = "";

    bool failed() { calls += 'f'; time += slow; return hasFailed; }
    void takeAnswers()
    {
        calls += 't';
        isGone = isGone || failsMeanwhile;
        hasEnded = failsMeanwhile || time >= answersAt;
    }
    bool gone() { calls += 'g'; return isGone; }
    bool ended() { calls += 'e'; return hasEnded; }
    uint64_t now() { return time; }
    uint64_t standstillOver(uint64_t) { return over; }
    uint64_t waitingSince() { return since; }
};

} // namespace

@interface RescueTests : XCTestCase
@end

@implementation RescueTests

- (void)testABeatThatComesInTime
{
    Pulse p;
    XCTAssertEqual(p.begin(50 * kSecond), 0u);                  // the first one: nobody has waited for it
    for (uint64_t t = 60; t < 90; t += 4) {
        p.ask(t * kSecond);
        XCTAssertEqual(p.standstill((t + 4) * kSecond), 0u);    // 4 s exactly are not late
        XCTAssertEqual(p.begin((t + 4) * kSecond), 0u);
    }
    p.ask(100 * kSecond);
    XCTAssertEqual(p.begin(99 * kSecond), 0u);                  // the clock of another processor
    XCTAssertEqual(p.late, 0u);
    XCTAssertEqual(p.longest, 0u);
    XCTAssertEqual(p.over, 0u);
    XCTAssertEqual(p.length, 0u);
}

- (void)testABeatThatComesLate
{
    Pulse p;
    p.ask(60 * kSecond);
    XCTAssertEqual(p.standstill(64 * kSecond + 1), 4 * kSecond + 1);
    XCTAssertEqual(p.over, 0u);                                 // asking changes nothing
    XCTAssertEqual(p.look(100 * kSecond), 40 * kSecond);        // CommandTimeout comes before the beat
    XCTAssertEqual(p.over, 100 * kSecond);
    XCTAssertEqual(p.late, 0u);
    XCTAssertEqual(p.begin(101 * kSecond), 41 * kSecond);
    XCTAssertEqual(p.over, 101 * kSecond);
    XCTAssertEqual(p.length, 41 * kSecond);
    XCTAssertEqual(p.late, 1u);
    XCTAssertEqual(p.standstill(200 * kSecond), 0u);            // a beat that is under way for long, as a silent drive makes it, is no standstill
    XCTAssertEqual(p.look(200 * kSecond), 0u);
    XCTAssertEqual(p.over, 101 * kSecond);
    p.ask(200 * kSecond);
    XCTAssertEqual(p.look(202 * kSecond), 0u);
    XCTAssertEqual(p.over, 101 * kSecond);
    XCTAssertEqual(p.begin(210 * kSecond), 10 * kSecond);
    XCTAssertEqual(p.late, 2u);
    XCTAssertEqual(p.longest, 41 * kSecond);
    XCTAssertEqual(p.length, 10 * kSecond);
}

- (void)testMoreTimeOnlyAfterAStandstill
{
    XCTAssertEqual(NVMe::moreTime(100 * kSecond, 0, 0), 0u);
    XCTAssertEqual(NVMe::moreTime(5 * kSecond, 0, 0), 0u);      // also just after the start of the machine
    XCTAssertEqual(NVMe::moreTime(5 * kSecond, 0, 4 * kSecond), 0u);
    XCTAssertEqual(NVMe::moreTime(100 * kSecond, 100 * kSecond, 0), 10 * kSecond);
    XCTAssertEqual(NVMe::moreTime(107 * kSecond, 100 * kSecond, 0), 3 * kSecond);
    XCTAssertEqual(NVMe::moreTime(110 * kSecond - 1, 100 * kSecond, 0), 1u);
    XCTAssertEqual(NVMe::moreTime(110 * kSecond, 100 * kSecond, 0), 0u);
    XCTAssertEqual(NVMe::moreTime(500 * kSecond, 100 * kSecond, 0), 0u);
}

/// A second standstill during that time does not make it longer, nor does the same one, which the beat sees once more a little later
- (void)testMoreTimeOnlyOnce
{
    XCTAssertEqual(NVMe::moreTime(104 * kSecond, 100 * kSecond, 100 * kSecond), 6 * kSecond);
    XCTAssertEqual(NVMe::moreTime(104 * kSecond, 104 * kSecond, 100 * kSecond), 6 * kSecond);
    XCTAssertEqual(NVMe::moreTime(110 * kSecond, 101 * kSecond, 100 * kSecond), 0u);
    XCTAssertEqual(NVMe::moreTime(150 * kSecond, 150 * kSecond, 100 * kSecond), 0u);
    XCTAssertEqual(NVMe::moreTime(105 * kSecond, 100 * kSecond, 103 * kSecond), 5 * kSecond);       // another command, later: the standstill's time counts
}

/// However many standstills follow one another, a drive that never answers is given up, at the latest 10 s after its command was first found too old, or at the first look after that
- (void)testADriveThatNeverAnswersIsGivenUp
{
    for (uint64_t pause = 1; pause < 12; pause++) {
        Drive d;
        uint64_t first = 0;
        for (int i = 0; i < 100; i++) {
            d.over = d.time;                                    // each look finds a new standstill
            d.since = first;
            const NVMe::Look look = NVMe::lastLook(d);
            first = first != 0 ? first : d.time;
            if (look.verdict == Verdict::giveUp) {
                break;
            }
            XCTAssertEqual(look.verdict, Verdict::wait);
            XCTAssertLessThanOrEqual(d.time + look.more, first + 10 * kSecond);
            d.time += look.more < pause * kSecond ? look.more : pause * kSecond;
        }
        XCTAssertEqual(d.time, first + 10 * kSecond);
    }
}

- (void)testTheAnswersAreTakenFirst
{
    Drive there;
    there.answersAt = 40 * kSecond;
    XCTAssertEqual(NVMe::lastLook(there).verdict, Verdict::answered);
    XCTAssertTrue(there.calls == "ftge");
    there.hasFailed = true;                                     // the answer counts all the same
    XCTAssertEqual(NVMe::lastLook(there).verdict, Verdict::answered);
    there.over = there.time;
    const NVMe::Look look = NVMe::lastLook(there);
    XCTAssertEqual(look.verdict, Verdict::answered);
    XCTAssertEqual(look.more, 0u);

    Drive during;                                               // it comes while the registers are read
    during.slow = kSecond / 4;
    during.answersAt = during.time + 1;
    XCTAssertEqual(NVMe::lastLook(during).verdict, Verdict::answered);
}

- (void)testADriveThatHasNotAnswered
{
    Drive d;
    NVMe::Look look = NVMe::lastLook(d);
    XCTAssertEqual(look.verdict, Verdict::giveUp);              // no standstill: as Apple's, at once
    XCTAssertEqual(look.more, 0u);
    XCTAssertTrue(d.calls == "ftge");
    d.over = d.time - 2 * kSecond;
    look = NVMe::lastLook(d);
    XCTAssertEqual(look.verdict, Verdict::wait);
    XCTAssertEqual(look.more, 8 * kSecond);
    d.slow = 3 * kSecond;                                       // the time is asked for after the slow registers
    look = NVMe::lastLook(d);
    XCTAssertEqual(look.more, 5 * kSecond);
    d.slow = 0;
    d.hasFailed = true;                                         // it says that it will not come back
    look = NVMe::lastLook(d);
    XCTAssertEqual(look.verdict, Verdict::giveUp);
    XCTAssertEqual(look.more, 0u);
}

/// Then this command has ended, but not because of an answer, and the disk does not stay
- (void)testTheDiskIsGivenUpDuringTheLook
{
    Drive d;
    d.failsMeanwhile = true;
    d.over = d.time;                                            // a standstill does not change it
    NVMe::Look look = NVMe::lastLook(d);
    XCTAssertEqual(look.verdict, Verdict::gone);
    XCTAssertEqual(look.more, 0u);

    Drive open;                                                 // given up by somebody else, and this command is still there: Apple's CommandTimeout() has to see to it
    open.isGone = true;
    open.over = open.time;
    look = NVMe::lastLook(open);
    XCTAssertEqual(look.verdict, Verdict::giveUp);
    XCTAssertEqual(look.more, 0u);
}

@end
