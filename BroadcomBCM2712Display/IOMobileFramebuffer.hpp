// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The classes of IOMobileGraphicsFamily, as the macOS has them for which the
// driver is built: macOS 26.5 and 26.7.5, or macOS 27.3.1.
#pragma once

#include "AppleSystem.hpp"
#include APPLE_CLASSES
#include "ApplePlaces.hpp"

// The places are those of the same class as the declarations
static_assert(sizeof(IOMobileFramebufferLegacy) == frame::apple::display::kBytes);
