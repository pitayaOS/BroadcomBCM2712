// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// For which macOS the driver is built, and the only place that chooses. The build
// setting MACOS_KIT is 26 for macOS 26.5 (25F71) and 26.7.5 (25G450), and 27 for
// macOS 27.3.1 (26C91). What Apple has in other places in the two, and nothing
// else, lies in a folder for each: the declarations of Apple's classes and the
// places of fields in Apple's objects.
#pragma once

#if MACOS_KIT == 26
#define APPLE_CLASSES "macOS26/IOMobileFramebuffer.hpp"
#define APPLE_PLACES "macOS26/Places.hpp"
#define APPLE_REPORT_PLACES "macOS26/ReportPlaces.hpp"
#define APPLE_SWAP_PLACES "../macOS26/SwapPlaces.hpp"       // for a file in Swaps
#elif MACOS_KIT == 27
#define APPLE_CLASSES "macOS27/IOMobileFramebuffer.hpp"
#define APPLE_PLACES "macOS27/Places.hpp"
#define APPLE_REPORT_PLACES "macOS27/ReportPlaces.hpp"
#define APPLE_SWAP_PLACES "../macOS27/SwapPlaces.hpp"
#else
#error "MACOS_KIT has to be 26 (macOS 26.5 and 26.7.5) or 27 (macOS 27.3.1)"
#endif
