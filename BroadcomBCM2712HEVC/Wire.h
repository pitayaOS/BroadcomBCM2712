//
//  Wire.h
//  What the kext BroadcomBCM2712HEVC and its helper process (HEVCHelper/) say to each other. C, so that the kext in C++ and the helper in Swift can both use it.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The helper reads HEVC's headers, which may come from anywhere, so that the kernel does not have to. It keeps nothing that the kext depends on: the kext sends a film's
//  state with every frame and gets the new one back. So if a helper dies, the next one can go on where it was. A helper may remember what it made of a state the last time,
//  to save the work of reading it again, but it must give the same answers without.
//
//  One message at a time. A message lies in memory that the helper can only read, its answer in memory that it writes. All numbers have 32 bits, lower byte first.
//  Memory that a program has as well: aligned pieces of at most eight bytes, and each byte is read once, as the program may change it meanwhile.
//
//      message     WireRequest, then stateWords numbers of the film's state, then dataBytes bytes: the film's record (hvcC), or one frame as
//                  VideoToolbox hands it over, that is units (NAL units), each behind its length
//      answer      WireAnswer, then pictureWords numbers, then stateWords numbers of the state from now on
//
//  What the answers hold:
//      kWireStart  outcome kWireStarted, 6 numbers (kWireStartWords), and the state. Or kWireNotOurs + the parser's fault (Layout.h): the film is left to macOS's own decoder
//      kWireFrame  outcome kWireDecode with the picture's numbers (Layout.h), kWireSkip with none, or kWireRefused + the fault with none; the state
//                  in every case. A message or a state that cannot be read gives kWireBad, and no state
//
#ifndef Wire_h
#define Wire_h

#include <stdint.h>
#include "Lost.h"

#define kWireService "BroadcomBCM2712HEVCDriver"                                  // the class of the kext's IOService

enum { kWireMagic = 0x51564548 };                                           // "HEVQ" in memory
enum { kWireStart = 1, kWireFrame = 2 };
enum { kWireEntered = 1, kWireWentBack = 2 };                               // the program says that the film is entered here, after a jump; or it does not say so, but this frame's time to be decoded lies before the last one's
enum { kWireDecode = 0, kWireSkip = 1, kWireStarted = 2, kWireRefused = 0x100, kWireNotOurs = 0x200, kWireBad = 0x300 };
enum { kWireCodedWidth, kWireCodedHeight, kWireDeep, kWireShownWidth, kWireShownHeight, kWireFull, kWireStartWords };       // deep: 1 above 8 bits; full: 1 if the samples use the whole range (video_full_range_flag)

typedef struct {
    uint32_t magic, kind;
    uint32_t film;                      // the kext's number for the film. Only for what the helper remembers
    uint32_t id;                        // the kext's number for the frame. It comes back wherever a later picture refers to this one
    uint32_t entered;                   // kWireEntered, kWireWentBack or 0
    uint32_t stateWords, dataBytes;
    uint32_t lost;                      // what was in the frames that got no answer since the last one that did (Lost.h). 0: there were none
} WireRequest;

typedef struct {
    int32_t outcome;
    uint32_t pictureWords, stateWords, zero;
} WireAnswer;

// The most of each, in numbers: kMostWords and kMostStateWords of Layout.h. And in bytes the largest frame, 10 MiB, as VideoToolbox has no larger buffer for a message
enum { kWireMostPicture = 208701, kWireMostState = 99581, kWireMostData = 0xa00000 };
enum {
    kWireMessageBytes = (32 + 4 * kWireMostState + kWireMostData + 16383) & ~16383,
    kWireAnswerBytes = (16 + 4 * (kWireMostPicture + kWireMostState) + 16383) & ~16383
};

// The helper says which version it is with the type of IOServiceOpen, kWireHelper + kWireVersion, so before it can be asked anything. The first helpers opened with 0, and count as
// version 1. The kext takes none before kWireOldest. A helper has to work with older kexts too, as a new one may be installed before the restart into the new kext: a kext of
// version 1 refuses every type but 0 as a bad argument, and only then does the helper ask with 0 (Kernel.swift).
enum {
    kWireVersion = 4,                       // the kext and the helper of the same source: the n of the kext's version 1.0.0d<n>. Raise it together with MODULE_VERSION in the Xcode project
    kWireOldest = 3,                        // raise it to kWireVersion if older helpers would make wrong pictures, or none. It is 3, as older ones do not ask the kext to begin (kWireBegin)
    kWireHelper = 0x48450000                // "HE"; the version is in the lower 16 bits
};
/// The version of the helper that opens with this type. 0: no helper does
static inline uint32_t wireVersion(uint32_t type) { return !type ? 1 : (type & 0xffff0000) == kWireHelper ? type & 0xffff : 0; }

// The helper's connection to the kext, which only root may open. Its calls:
//
// kWireNext, which waits for the next message:
//      in      the number of the message that is answered (0: none), and the answer's length in bytes
//      out     the number of the next message, and its length in bytes
// The memory of a message is the helper's from the return of this call until its next one. kIOReturnAborted: the wait was interrupted; call again with 0.
//
// kWireBegin. BEFORE IT THE KEXT TOUCHES NO REGISTER, and refuses films. The kext starts the memory unit and the decoder, has the decoder make one picture, and compares. It does so once in a
// start of macOS: what went wrong is not tried again.
//      in      the length in bytes of what lies in the answer's memory, a WireTrial and what belongs to it; and what its picture has to come to (wireSum). A length of 0 only asks
//      out     the state after it (kWireNotBegun ...), and how often helpers had asked before in this start of macOS
//
// kWireLeave: the helper does not ask the kext to begin.
//      in      why (kWireEnded ...), for the log and the registry. A later helper may begin all the same
enum { kWireNext = 0, kWireBegin = 1, kWireLeave = 2 };
enum { kWireNotBegun = 0, kWireBegins = 1, kWireWorks = 2, kWireFailed = 3 };
enum { kWireEnded = 1, kWireOff = 2, kWireNoNote = 3, kWireNoTrial = 4, kWireReasons = 4 };
// Behind it: the parser's numbers, then the picture's coded bytes, each unit behind its length
typedef struct { uint32_t magic, pictureWords, dataBytes, zero; } WireTrial;
enum { kWireMostTrial = 0x10000, kWireTrialSide = 1024 };       // the most of a trial's coded bytes; the most of its picture's width and height
/// Over the picture's rows, luma first and then the two colours side by side (NV12): FNV-1a of 64 bits
static inline uint64_t wireSum(uint64_t sum, const uint8_t *bytes, uint64_t count)
{
    for (uint64_t i = 0; i < count; i++) sum = (sum ^ bytes[i]) * 0x100000001b3ull;
    return sum;
}
#define kWireSumBegins 0xcbf29ce484222325ull
// The types for IOConnectMapMemory64
enum { kWireMessageMemory = 0, kWireAnswerMemory = 1 };

#endif
