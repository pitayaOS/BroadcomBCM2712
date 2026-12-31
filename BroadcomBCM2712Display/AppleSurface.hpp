// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The methods of Apple's class IOSurface that the driver calls. Apple publishes
// no header for it.
//
// Rests on the symbols of the kext IOSurface (macOS 26.5, 26.7.5 and
// 27.3.1) for names and parameters, and on the last instructions of each method for the result.
// None of them is virtual. The size of the class is not known here: nobody but
// Apple's kext makes one.
#pragma once

#include <IOKit/IOReturn.h>
#include <libkern/c++/OSObject.h>

class IOMemoryDescriptor;

class IOSurface : public OSObject {
public:
    unsigned long long getWidth() const;
    unsigned long long getHeight() const;
    unsigned long long getBytesPerRow() const;
    unsigned int getPixelFormat() const;
    unsigned int getLockSeed() const;       // rises when somebody locks the surface to write to it
    unsigned int getUnlockSeed() const;     // and when he unlocks it
    unsigned long long getLastWriteFenceTime() const;   // changes when a device has finished writing
    unsigned long long getBaseOffset() const;
    unsigned int getPlaneCount() const;
    unsigned long long getPlaneOffset(unsigned int plane) const;
    unsigned long long getPlaneBytesPerRow(unsigned int plane) const;
    unsigned long long getPlaneHeight(unsigned int plane) const;

    // Null only for a surface of no size. Apple has another method of this name
    // that is not const and takes an IOService; it is left out on purpose.
    IOMemoryDescriptor *getMemoryDescriptor() const;

    bool prohibitsUseCount() const;
    OSObject *copyValue(char const *key, unsigned int *seed) const;

    IOReturn prepare();
    IOReturn complete();    // always 0
    void increment_use_count();
    void decrement_use_count();
};
