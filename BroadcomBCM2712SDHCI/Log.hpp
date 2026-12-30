// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// How this driver's lines get into the log (PiLog.h). LOG() is for all that it says: few lines, and failures are limited where they are said.

#ifndef Log_hpp
#define Log_hpp

#if __has_include("Kernel.hpp")                         // the tests' stand-in for the kernel, which reads the lines (Tools/SDHCI/test/sd-card/tests/standin)
#include <IOKit/IOLib.h>
#define LOG(format, ...) IOLog("BroadcomBCM2712SDHCI: " format "\n", ##__VA_ARGS__)
#else
#define PI_LOG_NAME "BroadcomBCM2712SDHCI"
#define PI_LOG_SHORT "sdhci"
#include "../PiLog/PiLog.h"

#define LOG(format, ...) PiBasic(format, ##__VA_ARGS__)
#endif

#endif /* Log_hpp */
