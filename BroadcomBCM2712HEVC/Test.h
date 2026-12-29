//
//  Test.h
//  BroadcomBCM2712HEVC
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What a test can ask of this kext when it is built for our tests, with a pretended decoder in place of the chip's. Neither that build nor the pretended decoder
//  is in this repository. The kext that is built here refuses this connection (BroadcomBCM2712HEVCTest). The header stays, as the kext that ran on a
//  Raspberry Pi 5 has it too. C, for the kext and for the tests' programs.
//
#ifndef Test_h
#define Test_h

#include <stdint.h>

enum { kTestConnection = 0x74657374 };              // the type of IOServiceOpen, 'test'; for root

// The calls, all with numbers of 64 bits
enum {
    kTestState = 0,                                 // out: kTestStateCount numbers, below
    kTestAnswer = 1,                                // in: enough (0 or 1), stopped, bits: what the next try of a first step gets that has no answer yet
    kTestClear = 2,                                 // the log begins anew, and answers that no try has had yet are forgotten
    kTestFault = 3,                                 // out, as a structure: what the pretended decoder found wrong first, a text of kTestFaultBytes; empty if nothing
    kTestHang = 4,                                  // in: n. The nth step from now, counted from 1 over both kinds, never ends; 0: none. kTestClear ends it too
    kTestForgive = 5,                               // in: 1 if what is not as in the recordings is only counted from now on, for damaged films; 0: a fault again
    kTestRefuse = 6                                 // in: 1 if the guard is refused from now on, as if somebody else kept it; 0: it is to be had again
};
enum { kTestEntries, kTestLost, kTestStepsOne, kTestStepsTwo, kTestFaulted, kTestBuffers, kTestBytes, kTestStateCount };
enum { kTestFaultBytes = 160 };

// The log: memory of type kTestLogMemory, read only. The first kTestEntries entries count; what did not fit is counted as lost.
enum { kTestLogMemory = 0 };
// A write to the decoder, a read, a pair of the list as it lay when the first step was started; and when the second step is started: how many bytes of the
// film the first step's list led to (place), and their sum (value)
enum { kTestWrite = 0, kTestRead = 1, kTestPair = 2, kTestSum = 3 };
typedef struct {
    uint8_t what, range, zero[2];                   // range: 0 the decoder's first, 1 its second
    uint32_t place, value;                          // for a pair: its two numbers
} TestEntry;

#endif
