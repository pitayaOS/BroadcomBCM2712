// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The hooks for surfaces: what is let through, and that every count of preparing
// is the same before and after.
#include "Check.hpp"
#if __has_include("LayerHooks.hpp")  // else AppleStateTests.mm has it already
#include "LayerHooks.hpp"
#endif

namespace {

struct Memory {
    int prepared = 0;
    bool refuses = false;
    uint32_t prepare() { return refuses ? frame::kGeneralError : (prepared++, frame::kSuccess); }
};

struct Surface {
    Memory *memory;
    int prepared = 0;
    Memory *getMemoryDescriptor() const { return memory; }
    uint32_t prepare() { return memory ? (prepared++, frame::kSuccess) : frame::kGeneralError; }
};

template <class T>
void put(void *object, unsigned offset, T value) { memcpy(static_cast<char *>(object) + offset, &value, sizeof value); }

}

void testHooks()
{
    scenario = "hooks for surfaces";
    alignas(8) unsigned char request[frame::apple::swap::kBytes] = {}, display[frame::apple::display::kBytes] = {};
    Memory memory;
    Surface good{&memory}, empty{nullptr}, standard{&memory};
    const auto map = [&](unsigned layer) { return frame::mapLayer<Surface>(display, request, layer); };
    for (unsigned layer = 0; layer < 4; layer++) {
        frame::apple::swap::Surface::write(request, &good, layer);
        CHECK(map(layer) == 0);
        frame::apple::swap::Surface::write(request, &empty, layer);
        CHECK(map(layer) == frame::kGeneralError);
        frame::apple::swap::Surface::write(request, nullptr, layer);
        CHECK(map(layer) == frame::kGeneralError);
    }
    CHECK(map(4) == frame::kBadArgument);
    CHECK(map(0xffffffff) == frame::kBadArgument);
    CHECK(good.prepared == 0 && memory.prepared == 0);
    for (unsigned char byte : display)
        CHECK(byte == 0);

    // The class's default picture is let through, even one without memory.
    put(display, frame::apple::display::DefaultPicture::offset, static_cast<void *>(&empty));
    frame::apple::swap::Surface::write(request, &empty, 0);
    CHECK(map(0) == 0);

    CHECK(frame::mapDefaultPicture(&standard) == 0);
    CHECK(standard.prepared == 1 && memory.prepared == 1);
    memory.refuses = true;      // the surface stays prepared: the class completes it once
    CHECK(frame::mapDefaultPicture(&standard) == frame::kGeneralError);
    CHECK(standard.prepared == 2 && memory.prepared == 1);
    CHECK(frame::mapDefaultPicture(&empty) == frame::kGeneralError && empty.prepared == 0);
    CHECK(frame::mapDefaultPicture<Surface>(nullptr) == frame::kGeneralError);
}
