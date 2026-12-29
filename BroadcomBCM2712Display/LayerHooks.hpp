// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The three hooks by which Apple's class has the surface of a layer prepared
// and given back. They hold nothing: whoever reads a picture prepares and
// completes it himself.
//
// Rests on:
// - swap_queue() calls the first for each surface of a new swap, without the
//   gate, and refuses the swap if the answer is not 0;
// - surface_unmap() follows the memory descriptor of a discarded surface
//   without looking whether there is one, so a surface without it must not pass;
// - default_fb_surface_gated() completes the surface of the class's own default
//   picture once if the second hook fails, and stop() completes surface and
//   memory if it did not.
#pragma once

#include "ApplePlaces.hpp"
#include "DisplayNumbers.hpp"

namespace frame {

// `Surface` is IOSurface, in the tests an imitation.
template <class Surface>
uint32_t mapLayer(const void *display, const void *request, uint32_t layer)
{
    if (layer >= apple::swap::kLayers)
        return kBadArgument;
    const auto *surface = static_cast<const Surface *>(apple::swap::Surface::read(request, layer));
    if (!surface)
        return kGeneralError;
    if (surface == apple::display::DefaultPicture::read(display))
        return kSuccess;
    return surface->getMemoryDescriptor() ? kSuccess : kGeneralError;
}

// Only for the default picture. If the memory cannot be prepared the surface
// stays prepared, as the class completes it once after a failure.
template <class Surface>
uint32_t mapDefaultPicture(Surface *surface)
{
    if (!surface)
        return kGeneralError;
    if (const uint32_t failed = uint32_t(surface->prepare()))
        return failed;
    auto *memory = static_cast<const Surface *>(surface)->getMemoryDescriptor();
    return memory ? uint32_t(memory->prepare()) : kGeneralError;
}

} // namespace frame
