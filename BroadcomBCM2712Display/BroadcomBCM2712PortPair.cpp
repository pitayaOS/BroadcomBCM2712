//
//  BroadcomBCM2712PortPair.cpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include "BroadcomBCM2712PortPair.hpp"

#define super OSObject
OSDefineMetaClassAndStructors(BroadcomBCM2712PortPair, OSObject)

BroadcomBCM2712PortPair *BroadcomBCM2712PortPair::make()
{
    auto *pair = OSTypeAlloc(BroadcomBCM2712PortPair);
    if (pair == nullptr || !pair->init()) {
        OSSafeReleaseNULL(pair);
        return nullptr;
    }
    pair->_lock = IOLockAlloc();
    if (pair->_lock == nullptr) {
        OSSafeReleaseNULL(pair);
    }
    return pair;
}

void BroadcomBCM2712PortPair::free()
{
    if (_lock != nullptr) {
        IOLockFree(_lock);
        _lock = nullptr;
    }
    super::free();
}

bool BroadcomBCM2712PortPair::tryLock()
{
    if (!IOLockTryLock(_lock)) {
        return false;
    }
    _holder = current_thread();
    return true;
}
