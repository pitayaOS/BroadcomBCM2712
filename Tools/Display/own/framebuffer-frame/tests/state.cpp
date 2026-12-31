// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Power, size and dots per inch in Apple's object. This test and AppleState.hpp
// itself were put together when the part was built in: see SOURCES.md.
#include "Check.hpp"
#if __has_include("AppleState.hpp")  // else AppleStateTests.mm has it already
#include "AppleState.hpp"
#endif

using namespace frame;
namespace field = apple::display;

void testState()
{
    alignas(16) unsigned char object[field::kBytes] = {};
    AppleState state(object);

    scenario = "before start_hardware()";
    uint32_t dots = 7;
    CHECK(!state.wantsDark());                          // the words are 0 and say nothing yet
    CHECK(state.dotPitch(&dots) == kNoDots && dots == 7);

    scenario = "start_hardware()";
    state.startHardware();
    CHECK(field::PowerFromSystem::read(object) && field::PowerFromPrograms::read(object));
    CHECK(field::ControllerPower::read(object) && field::PanelPower::read(object));
    CHECK(field::PowerRequestsTaken::read(object) == 1 && !state.wantsDark());

    scenario = "dark and awake";
    for (uint32_t system : {0u, 1u, 0x80000000u}) {
        for (uint32_t programs : {0u, 1u, 0x80000000u}) {
            field::PowerFromSystem::write(object, system);
            field::PowerFromPrograms::write(object, programs);
            CHECK(state.wantsDark() == !(system && programs));
            CHECK(field::ControllerPower::read(object) == 1 && field::PanelPower::read(object) == 1);
        }
    }

    scenario = "size and dots per inch";
    state.setSize(1920, 1080, 52);
    CHECK(field::Width::read(object) == 1920 && field::Height::read(object) == 1080);
    CHECK(state.dotPitch(&dots) == kSuccess && dots == 94);
    CHECK(state.dotPitch(nullptr) == kBadArgument);
    dots = 7;
    for (uint32_t centimetres : {0u, 255u}) {           // nobody knows it, or less than half a dot
        state.setSize(40, 30, centimetres);
        CHECK(field::Width::read(object) == 40 && field::Height::read(object) == 30);
        CHECK(state.dotPitch(&dots) == kNoDots && dots == 7);
    }
    state.setSize(1920, 1080, 52);
    state.setSize(0, 0, 0);
    CHECK(field::Size::read(object) == 0 && state.dotPitch(&dots) == kNoDots && dots == 7);
}
