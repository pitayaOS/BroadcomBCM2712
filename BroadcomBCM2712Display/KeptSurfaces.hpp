//
//  KeptSurfaces.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What the driver finds out once about each of WindowServer's pictures and pointers, and keeps as long as SurfaceHolder.hpp holds that surface and its mapping.
//

#ifndef KeptSurfaces_hpp
#define KeptSurfaces_hpp

#include <IOKit/IOLib.h>
#include "AppleSurface.hpp"
#include "Compositor.hpp"
#include "SurfaceHolder.hpp"

/// A picture's pages in the kernel's view of all memory: see BroadcomBCM2712Display::viewCached()
struct CachedView {
    IOMemoryDescriptor *wired = nullptr;        ///< Prepared and held as long as `pages` are in use: they must stay where they are
    uint64_t *pages = nullptr;                  ///< Null: there is no such view
    uint32_t count = 0, start = 0;              ///< How many; and where in the first one the picture begins
    uint64_t offset = 0, size = 0;              ///< The bytes of the surface's memory that it was made for; it is used for no others

    void letGo()
    {
        if (pages != nullptr) {
            IODeleteData(pages, uint64_t, count);
        }
        if (wired != nullptr) {
            wired->complete();
            wired->release();
        }
        *this = { };
    }
};

struct SurfaceNotes {
    bool isFilledIn = false;                    ///< `type` and `place` are
    bool wasViewed = false;                     ///< viewCached() has been here, whether it worked or not
    uint32_t type = 0;                          ///< memoryType() of the surface as it is mapped
    uint64_t place = 0;                         ///< Where the picture begins, if it is one piece of memory; looked at only with bcm2712-display-straight
    CachedView view;
    Compositor::Trust trust;                    ///< In `view`
};

/// The display itself is told when one goes: BroadcomBCM2712Display::surfaceGoes()
class BroadcomBCM2712Display;
using KeptSurfaces = SurfaceHolder<SurfaceNotes, BroadcomBCM2712Display>;

#endif /* KeptSurfaces_hpp */
