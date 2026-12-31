// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Reading and writing the fields of Apple's objects: the right bytes and no
// others, and nothing read through a pointer that is not aligned (the undefined
// behaviour sanitizer watches that).
#include "Check.hpp"
#if __has_include("ApplePlaces.hpp")  // else AppleStateTests.mm has it already
#include "ApplePlaces.hpp"
#endif

namespace {

using namespace frame::apple;

template <class F>
void one(unsigned index = 0)
{
    using T = typename F::Type;
    alignas(16) unsigned char object[(display::kBytes > swap::kBytes ? display::kBytes : swap::kBytes) + 64];
    for (unsigned i = 0; i < sizeof object; i++)
        object[i] = (unsigned char)(i * 7);
    const unsigned at = F::offset + index * F::step;
    T expected;
    memcpy(&expected, object + at, sizeof expected);
    const T found = F::read(object, index);
    CHECK(memcmp(&found, &expected, sizeof expected) == 0);
    if constexpr (requires { F::write(object, found); }) {
        T value;
        memset(&value, 0xa5, sizeof value);
        F::write(object, value, index);
        for (unsigned i = 0; i < sizeof object; i++)
            CHECK(object[i] == (i >= at && i < at + sizeof value ? 0xa5 : (unsigned char)(i * 7)));
    }
}

template <class... F>
void all() { (one<F>(), ...); }

}

void testFields()
{
    scenario = "fields";
    all<display::PowerRequestsTaken, display::LastBlankTime, display::CurrentSwap, display::FirstWaitingSwap,
        display::QueueEnd, display::CommandGate, display::DefaultPicture, display::IdlePicture, display::Width,
        display::Height, display::Size, display::PowerFromSystem, display::PowerFromPrograms,
        display::ControllerPower, display::PanelPower, display::PlugState, display::ReportsKept, swap::WantedTime,
        swap::SenderTime, swap::Flags, swap::Number, swap::ChangedLayers, swap::Status, swap::Aborted, swap::Next,
        swap::Link, listener::Mask, listener::LastTime, surface::MakerProcess>();
    for (unsigned layer = 0; layer < swap::kLayers; layer++) {
        one<swap::LayerPlace>(layer);
        one<swap::Surface>(layer);
    }
    for (unsigned word = 0; word < 8; word++)
        one<listener::AsyncReference>(word);

    // That the numbers are those of the macOS that was asked for
    CHECK(display::kBytes == (MACOS_KIT == 27 ? 0x23a0 : 0x1af8));

    alignas(16) unsigned char object[display::kBytes] = {};
    display::Size::write(object, 1080ull << 32 | 1920);
    CHECK(display::Width::read(object) == 1920 && display::Height::read(object) == 1080);
}
