//
//  PictureUnit.cpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include "PictureUnit.hpp"
#include "MemoryType.hpp"

uint64_t OwnPicture::allocate(IOByteCount bytes)
{
    memory = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous) | static_cast<IOOptionBits>(kIOMapWriteCombineCache), bytes, 0xfffffff000ull);
    map = memory != nullptr ? memory->map(kIOMapWriteCombineCache) : nullptr;
    IOByteCount piece = 0;
    const uint64_t address = memory != nullptr ? memory->getPhysicalSegment(0, &piece, kIOMemoryMapperNone) : 0;
    if (map == nullptr || piece < bytes) {
        return 0;
    }
    const uint32_t type = memoryType(pixels());         // ordinary memory gives 0x44, the firmware's 0x0c. The compositor writes as the stricter wants it
    if (type != 0x44 && type > 0x0c) {
        IOLog("BroadcomBCM2712Display: the memory type of a picture of ours is 0x%02x: it would go through the caches\n", type);
        return 0;
    }
    return address;
}

void OwnPicture::release()
{
    OSSafeReleaseNULL(map);
    OSSafeReleaseNULL(memory);
}
