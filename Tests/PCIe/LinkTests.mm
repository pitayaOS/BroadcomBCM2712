//
//  LinkTests.mm
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Runs Link.hpp against a model of a link with its two ends, as the PCI Express specification describes them. The model shares no constant with the
//  driver; keep it so. It cannot show how the link of a real Pi behaves.
//

#import <XCTest/XCTest.h>
#include <map>
#include <string>
#include <vector>
#include "../../BroadcomBCM2712PCIe/Link.hpp"

namespace {

struct Model {
    std::map<uint32_t, uint32_t> space[2];
    uint32_t express[2] = { 0xac, 0x70 }, errors[2] = { 0x100, 0x148 };     ///< The root port's as on the Pi
    uint32_t now = 0, trainedAt = 0, trainingTakes = 20, fastest = 3;       ///< Milliseconds; fastest: what both ends and the cable can do
    uint32_t speed = 3;
    bool training = false, driveThere = true, driveLostByTraining = false, errorsByTraining = true;
    std::vector<std::string> done;
    unsigned faults = 0;

    Model()
    {
        for (int e = 0; e < 2; e++) {
            space[e][0x00] = e == 0 ? 0x271214e4 : 0xa80c144d;
            space[e][0x04] = 0x00100006;
            space[e][0x10] = 0x80001004;                                                // its address: nobody here may write to it
            space[e][0x34] = 0x40;
            space[e][0x40] = 0x00000001u | (e == 0 ? 0x48u : 0x50u) << 8;                // power management, then something else, then Express
            space[e][e == 0 ? 0x48 : 0x50] = 0x00000005u | express[e] << 8;
            space[e][express[e]] = 0x00420010;
            space[e][express[e] + 0x10] = 0x0042;                                       // power saving on: must stay
            space[e][express[e] + 0x30] = 0x401f0043;                                   // with a bit beside the speed that must stay
            space[e][0x100] = e == 0 ? 0x00010001u | 0x160u << 20 : 0x00010003u | 0x148u << 20;
            space[e][errors[e]] = 0x00010001u | 0x160u << 20;
            space[e][0x160] = 0x0001000bu;                                              // the last one
        }
    }
    void settle()
    {
        if (training && now >= trainedAt) {
            training = false;
            speed = std::min({ fastest, space[0][express[0] + 0x30] & 0xf, 3u });
            driveThere = driveThere && !driveLostByTraining;
            if (errorsByTraining) {
                space[0][errors[0] + 0x10] |= 1;
                space[1][errors[1] + 0x10] |= 0x1001;
            }
        }
    }
    uint32_t read(int e, uint32_t offset)
    {
        settle();
        faults += offset % 4 != 0 || offset >= 0x1000;
        if (e == 1 && !driveThere) {
            return 0xffffffff;
        }
        const auto found = space[e].find(offset);
        const uint32_t value = found == space[e].end() ? 0 : found->second;
        return e == 0 && offset == express[0] + 0x10 ? (value & 0xffff) | 0x9000'0000 | (training ? 0x0800'0000 : 0) | 1 << 20 | speed << 16 : value;
    }
    void write(int e, uint32_t offset, uint32_t value, int bytes)
    {
        settle();
        if (offset == errors[e] + 0x10 && bytes == 4) {
            done.push_back("clear");
            space[e][offset] &= ~value;
        } else if (e == 0 && offset == express[0] + 0x30 && bytes == 2) {
            done.push_back("target " + std::to_string(value & 0xf));
            space[0][offset] = (space[0][offset] & 0xffff0000) | value;
        } else if (e == 0 && offset == express[0] + 0x10 && bytes == 2) {
            faults += (value & 0xffdf) != 0x0042;
            if (value & 0x20) {                                                         // reads as 0 afterwards
                faults += training;
                done.push_back("train");
                training = true;
                trainedAt = now + trainingTakes;
            }
        } else {
            faults++;
        }
    }
};

struct Ports {
    Model *model = nullptr;
    uint32_t read(PCIe::End end, uint32_t offset) { return model->read(end == PCIe::End::drive, offset); }
    void write16(PCIe::End end, uint32_t offset, uint16_t value) { model->write(end == PCIe::End::drive, offset, value, 2); }
    void write32(PCIe::End end, uint32_t offset, uint32_t value) { model->write(end == PCIe::End::drive, offset, value, 4); }
    void sleep(uint32_t milliseconds) { model->now += milliseconds; }
};

using Link = PCIe::Link<Ports>;
using Found = Link::Found;

} // namespace

@interface LinkTests : XCTestCase
@end

@implementation LinkTests

- (void)testFindsBothEnds
{
    Model model;
    Link link(Ports { &model });
    XCTAssertFalse(link.isKnown());
    XCTAssertEqual(link.speed(), 0u);
    model.space[0][0x110] = 0x3001;                                     // errors from the start: gone, and not counted
    XCTAssertTrue(link.begin());
    XCTAssertTrue(link.isKnown());
    XCTAssertEqual(link.speed(), 3u);
    XCTAssertEqual(link.width(), 1u);
    XCTAssertEqual(link.look(), Found::nothing);
    XCTAssertEqual(link.counts.withErrors, 0u);
    XCTAssertEqual(model.space[0][0x110], 0x2000u);                     // what is not ours stays
    XCTAssertEqual(model.faults, 0u);
}

- (void)testWhetherTheLinkMaySleep
{
    Model model;
    Link link(Ports { &model });
    XCTAssertEqual(link.sleepStates(PCIe::End::port), 0u);              // not known yet
    XCTAssertTrue(link.begin());
    model.space[0][0xbc] = 0x0042;
    model.space[1][0x80] = 0x0041;
    XCTAssertEqual(link.sleepStates(PCIe::End::port), 2u);
    XCTAssertEqual(link.sleepStates(PCIe::End::drive), 1u);
    model.space[0][0xbc] = 0x0040;
    model.space[1][0x80] = 0x0163;                                      // with others beside them
    XCTAssertEqual(link.sleepStates(PCIe::End::port), 0u);
    XCTAssertEqual(link.sleepStates(PCIe::End::drive), 3u);
    model.driveThere = false;
    XCTAssertEqual(link.sleepStates(PCIe::End::drive), 0u);
    XCTAssertTrue(model.done == std::vector<std::string>({ "clear", "clear" }) || model.done.empty());     // reading changes nothing
    Model without;                                                      // a drive without the capability
    without.space[1][0x50] = 0x00000005;
    without.space[1][0x10] = 0x80001003;                                // whoever reads there finds something
    Link other(Ports { &without });
    XCTAssertTrue(other.begin());
    XCTAssertEqual(other.sleepStates(PCIe::End::drive), 0u);
    XCTAssertEqual(other.sleepStates(PCIe::End::port), 2u);
    XCTAssertEqual(model.faults + without.faults, 0u);
}

- (void)testAnEndWithoutTheRegisters
{
    for (int what = 0; what < 7; what++) {
        Model model;
        switch (what) {
        case 0: model.driveThere = false; break;
        case 1: model.space[0][0x04] = 0x00000006; break;               // no list
        case 2: model.space[0][0x48] = 0x00000005; break;               // a list without Express
        case 3: model.space[0][0x48] = 0x00004005; break;               // a list that goes in a circle
        case 4: model.space[0][0x100] = 0; break;                       // no extended list
        case 5: model.space[0][0x100] = 0x0001000b | 0x100u << 20; break;       // one that goes in a circle, without errors
        case 6: model.space[0][0x100] = 0xffffffff; break;
        }
        Link link(Ports { &model });
        XCTAssertFalse(link.begin(), @"%d", what);
        XCTAssertFalse(link.isKnown(), @"%d", what);
        XCTAssertFalse(link.setSpeed(2), @"%d", what);
        XCTAssertTrue(model.done.empty(), @"%d", what);
    }
}

/// The registers for errors are an option: without the drive's, the root port's count.
- (void)testADriveWithoutErrorRegisters
{
    for (uint32_t head : { 0u, 0xffffffffu, 0x0001000bu }) {
        Model model;
        model.space[1][0x100] = head;
        Link link(Ports { &model });
        XCTAssertTrue(link.begin());
        XCTAssertFalse(link.countsDrive());
        const auto before = model.space[1];
        for (int i = 0; i < 6; i++) {
            model.space[0][0x110] |= 0x40;
            XCTAssertEqual(link.look(), i < 5 ? Found::errors : Found::tooMany);
        }
        XCTAssertTrue(link.setSpeed(2));
        XCTAssertEqual(link.speed(), 2u);
        model.space[1][0x148 + 0x10] = 0;                               // what the model's training left there
        auto after = before;
        after[0x148 + 0x10] = 0;
        XCTAssertTrue(model.space[1] == after);                         // nothing was written to the drive
        XCTAssertEqual(model.faults, 0u);
    }
    Model model;
    Link link(Ports { &model });
    XCTAssertTrue(link.begin());
    XCTAssertTrue(link.countsDrive());
}

- (void)testCountsEachErrorAtEachEnd
{
    const uint32_t bits[] = { 0x0001, 0x0040, 0x0080, 0x0100, 0x1000 };
    for (int e = 0; e < 2; e++) {
        for (int i = 0; i < 5; i++) {
            Model model;
            Link link(Ports { &model });
            XCTAssertTrue(link.begin());
            model.space[e][model.errors[e] + 0x10] = bits[i] | 0x2000;  // with one about a request that nobody took
            XCTAssertEqual(link.look(), Found::errors);
            XCTAssertEqual(model.space[e][model.errors[e] + 0x10], 0x2000u);
            XCTAssertEqual(link.look(), Found::nothing);
            for (int f = 0; f < 2; f++) {
                for (int j = 0; j < 5; j++) {
                    XCTAssertEqual(link.counts.errors[f][j], e == f && i == j ? 1u : 0u);
                }
            }
            XCTAssertEqual(link.counts.looks, 2u);
            XCTAssertEqual(link.counts.withErrors, 1u);
        }
    }
    Model model;
    Link link(Ports { &model });
    XCTAssertTrue(link.begin());
    model.driveThere = false;                                           // all ones are no errors
    XCTAssertEqual(link.look(), Found::nothing);
}

/// Six of sixty are too many, five are not.
- (void)testHowManyAreTooMany
{
    for (int every : { 1, 2, 10, 12, 60 }) {
        Model model;
        Link link(Ports { &model });
        XCTAssertTrue(link.begin());
        int first = 0;
        for (int second = 1; second <= 600 && first == 0; second++) {
            if (second % every == 0) {
                model.space[second % 2][model.errors[second % 2] + 0x10] |= 0x40;
            }
            if (link.look() == Found::tooMany) {
                first = second;
            }
        }
        XCTAssertEqual(first, every <= 10 ? 6 * every : 0, @"every %d", every);
    }
}

- (void)testLowersTheSpeed
{
    Model model;
    Link link(Ports { &model });
    XCTAssertTrue(link.begin());
    for (int i = 0; i < 6; i++) {
        model.space[1][model.errors[1] + 0x10] |= 1;
        XCTAssertEqual(link.look(), i < 5 ? Found::errors : Found::tooMany);
    }
    model.done.clear();
    XCTAssertTrue(link.setSpeed(2));
    XCTAssertEqual(model.done.size(), 4u);
    XCTAssertTrue(model.done[0] == "target 2" && model.done[1] == "train");     // in this order, then its errors are cleared
    XCTAssertEqual(link.speed(), 2u);
    XCTAssertEqual(model.space[0][0xdc], 0x401f0042u);
    XCTAssertEqual(link.recent(), 0u);
    XCTAssertEqual(link.look(), Found::nothing);
    XCTAssertEqual(link.counts.withErrors, 6u);
    XCTAssertTrue(link.setSpeed(3));                                            // and back, for a measurement
    XCTAssertEqual(link.speed(), 3u);
    model.fastest = 1;
    XCTAssertTrue(link.setSpeed(3));                                            // the link may choose a lower one
    XCTAssertEqual(link.speed(), 1u);
    for (uint32_t wrong : { 0u, 4u, 16u, 0xffffffffu }) {
        model.done.clear();
        XCTAssertFalse(link.setSpeed(wrong));
        XCTAssertTrue(model.done.empty());
    }
    XCTAssertEqual(model.faults, 0u);
}

- (void)testATrainingThatGoesWrong
{
    {
        Model model;                                                            // it never ends
        Link link(Ports { &model });
        XCTAssertTrue(link.begin());
        model.trainingTakes = 1'000'000;
        XCTAssertFalse(link.setSpeed(2));
        XCTAssertLessThan(model.now, 1500u);
        model.done.clear();
        XCTAssertFalse(link.setSpeed(3));                                       // nothing is asked of a link that is still busy
        XCTAssertTrue(model.done.empty());
        XCTAssertEqual(model.faults, 0u);
    }
    {
        Model model;                                                            // the drive does not come back
        Link link(Ports { &model });
        XCTAssertTrue(link.begin());
        model.driveLostByTraining = true;
        XCTAssertFalse(link.setSpeed(2));
    }
    {
        Model model;                                                            // it is busy with one already
        Link link(Ports { &model });
        XCTAssertTrue(link.begin());
        model.training = true;
        model.trainedAt = 300;
        XCTAssertTrue(link.setSpeed(2));
        XCTAssertEqual(link.speed(), 2u);
        XCTAssertEqual(model.faults, 0u);
    }
}

- (void)testWhatTheNodeAsksFor
{
    XCTAssertEqual(PCIe::speedAsked(nullptr), 2u);
    for (uint32_t value : { 0u, 1u, 2u, 3u, 4u, 0x03000000u, 0xffffffffu }) {
        XCTAssertEqual(PCIe::speedAsked(&value), value >= 1 && value <= 3 ? value : 2u);
    }
}

@end
