//
//  AppleNVMeRequest.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Declarations of interfaces of Apple's. Our own text here is under the Apache License 2.0; CREDITS.md says where each declaration comes from.
//
//  A command of Apple's NVMe driver, the same in macOS 26.5 (25F71), 26.7.5 (25G450) and 27.3.1 (26C91), for which Apple publishes no header: only what we call, and the fields that we use, as GetSMARTData(),
//  SetNumQueues() and BuildCommandSetTempThreshold() use them. Tools/NVMe/check-kext.py compares each with the binary of Apple's Kernel Debug Kit (KDK) at every build that has it. An object is larger in 27, but
//  only behind these fields; none is ever made here: GetRequest() gives them, ReturnRequest() takes them back.
//

#ifndef AppleNVMeRequest_hpp
#define AppleNVMeRequest_hpp

#include <IOKit/IODMACommand.h>

class AppleNVMeRequest : public IODMACommand {
public:
    void BuildCommandGetFeatures(unsigned char feature);
    void BuildCommandSetFeaturesCommon(unsigned char feature);
    IOReturn GenerateIOVMSegments(unsigned long long offset, unsigned long long length);

    static constexpr uintptr_t kOwner = 0xa0;           ///< ProcessSyncNVMeRequest() retains it for so long
    static constexpr uintptr_t kResult = 0xa8;          ///< 32 bits, an IOReturn: how it has ended. It is there before ClearPendingRequest(), also when Apple's driver ends it by itself
    static constexpr uintptr_t kAnswer = 0xac;          ///< The first 32 bits of the drive's answer
    static constexpr uintptr_t kQueue = 0xb6;           ///< 16 bits; 0 is the administrator's, as each BuildCommand...() for him says
    static constexpr uintptr_t kMemory = 0xc0;
    static constexpr uintptr_t kWord0 = 0x128;          ///< Of the command: its number in the lowest 8 bits
    static constexpr uintptr_t kWord10 = 0x150, kWord11 = 0x154;                ///< Of the command

    template <class Type> Type &field(uintptr_t at) { return *reinterpret_cast<Type *>(reinterpret_cast<uintptr_t>(this) + at); }
};

#endif /* AppleNVMeRequest_hpp */
