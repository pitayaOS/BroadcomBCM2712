//
//  AppleNVMeBuffer.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Declarations of interfaces of Apple's. Our own text here is under the Apache License 2.0; CREDITS.md says where each declaration comes from.
//
//  The object in which IONVMeFamily of macOS 26.5 (25F71) keeps memory that it shares with the drive: queues, and lists of pages. Names, order and
//  size are the KDK binary's, and the fields are as its Init(), free() and GetPhysicalAddress() use them; Tools/NVMe/check-kext.py compares what can be
//  compared.
//

#ifndef AppleNVMeBuffer_hpp
#define AppleNVMeBuffer_hpp

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODMACommand.h>
#include <IOKit/IOMapper.h>

class AppleNVMeBuffer : public OSObject {
    OSDeclareDefaultStructors(AppleNVMeBuffer)

public:
    void free() override;
    virtual bool Init(unsigned int size, unsigned int alignment, IOMapper *mapper, unsigned short mapperOptions);
    virtual uint64_t GetPhysicalAddress() const;
    virtual void *GetVirtualAddress() const;

protected:
    IOBufferMemoryDescriptor *_memory;
    uint32_t _size, _alignment;
    IODMACommand *_command;             ///< Only if there is a mapper
    uint64_t _physical;
};
static_assert(sizeof(AppleNVMeBuffer) == 0x30, "not the size that Apple's has");

#endif /* AppleNVMeBuffer_hpp */
