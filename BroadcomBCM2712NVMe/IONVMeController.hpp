//
//  IONVMeController.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Apple's driver for any NVMe drive, as macOS 26 has it or as macOS 27 has it. The build setting MACOS_KIT says for which of the two this kext is built, and
//  this is the only place in the sources that asks. A kext for the one cannot be linked into a collection of the other: names are missing there.
//

#ifndef IONVMeController_hpp
#define IONVMeController_hpp

#if MACOS_KIT == 26
#include "IONVMeController-26.hpp"
#elif MACOS_KIT == 27
#include "IONVMeController-27.hpp"
#else
#error "MACOS_KIT has to be 26 or 27"
#endif

#endif /* IONVMeController_hpp */
