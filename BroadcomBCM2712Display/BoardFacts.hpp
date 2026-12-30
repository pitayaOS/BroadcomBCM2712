//
//  BoardFacts.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Asks the kernel for what WhichWay.hpp decides by: the device tree and the catalogue of drivers. Nothing of the chip is touched. The graphics driver is asked by the registry alone.
//

#ifndef BoardFacts_hpp
#define BoardFacts_hpp

#include <IOKit/IOService.h>
#include "WhichWay.hpp"

namespace Display {

/// `provider`: the node `screen`. Its parent has the nodes of the chip's other parts
Board boardFacts(IOService *provider);
/// Whether macOS runs as Recovery, by the loader's word
bool isRecovery();
/// Waits for the driver of the graphics chip, as GraphicsWait says
Graphics graphicsSays(IOService *provider);

} // namespace Display

#endif /* BoardFacts_hpp */
