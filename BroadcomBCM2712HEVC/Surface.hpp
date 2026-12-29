//
//  Surface.hpp
//  Apple's IOSurface in the kernel, as far as this driver calls it. Apple publishes no header for it; these are names of functions that IOSurface.kext exports in
//  macOS 26.5. Nothing is said here of its size or its virtual functions, and nothing may depend on them.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
#ifndef Surface_hpp
#define Surface_hpp

#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>

class IOSurface : public OSObject
{
public:
    uint32_t getPixelFormat() const;
    uint32_t getPlaneCount() const;
    uint64_t getPlaneHeight(unsigned int plane) const;
    uint64_t getPlaneBytesPerRow(unsigned int plane) const;
    uint32_t getCompressionTypeOfPlane(unsigned int plane) const;
    uint64_t getPlaneOffset(unsigned int plane) const;
    uint64_t getAllocOffset() const;
    uint64_t getAllocSize() const;
    IOMemoryDescriptor *getMemoryDescriptor() const;
    IOReturn lockSurface(unsigned int options, unsigned int *seed);
    IOReturn unlockSurface(unsigned int options, unsigned int *seed);
};

class IOSurfaceRoot : public IOService
{
public:
    static IOSurfaceRoot *root();
    IOSurface *lookupSurface(unsigned int identifier, task *owner);         ///< retained
};

#endif /* Surface_hpp */
