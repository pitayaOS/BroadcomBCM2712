//
//  AppleNVMeBuffer.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Declarations of interfaces of Apple's. Our own text here is under the Apache License 2.0; CREDITS.md says where each declaration comes from.
//
//  The object in which IONVMeFamily keeps memory that it shares with the drive: queues, and lists of pages. It is the same in macOS 26.5 (25F71),
//  26.7.5 (25G450) and 27.3.1 (26C91). Names, order and size are the KDK binary's, and the fields are as its Init(), free() and GetPhysicalAddress() use them. The compiler holds each field
//  against its place here, and Tools/NVMe/check-kext.py each place against Apple's code, in every build.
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

    static constexpr uintptr_t kMemory = 0x10, kSize = 0x18, kAlignment = 0x1c;
    static constexpr uintptr_t kCommand = 0x20;
    static constexpr uintptr_t kPhysical = 0x28;        ///< What GetPhysicalAddress() gives, and the drive gets

protected:
    IOBufferMemoryDescriptor *_memory;
    uint32_t _size, _alignment;
    IODMACommand *_command;             ///< Only if there is a mapper
    uint64_t _physical;

private:
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"           // it has a vtable; clang knows the places all the same
    /// Never called: in a method the class is complete
    static constexpr void fieldsAreWhereAppleHasThem()
    {
        static_assert(__builtin_offsetof(AppleNVMeBuffer, _memory) == kMemory);
        static_assert(__builtin_offsetof(AppleNVMeBuffer, _size) == kSize);
        static_assert(__builtin_offsetof(AppleNVMeBuffer, _alignment) == kAlignment);
        static_assert(__builtin_offsetof(AppleNVMeBuffer, _command) == kCommand);
        static_assert(__builtin_offsetof(AppleNVMeBuffer, _physical) == kPhysical);
    }
#pragma clang diagnostic pop
};
static_assert(sizeof(AppleNVMeBuffer) == 0x30, "not the size that Apple's has");

#endif /* AppleNVMeBuffer_hpp */
