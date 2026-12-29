//
//  OtherPictures.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  WindowServer draws in two or three pictures in turn, and in each only what is new. What has changed meanwhile in the others it copies into the next one, with the GPU. Without a GPU that copy does nothing, in every
//  version that we have read (macOS 26.5), and it does not notice: what was on the screen two pictures ago comes back, a pointer leaves trails, a new screen is drawn over the old one.
//
//  So the driver does that copy on the firmware's screen, as long as WindowServer has no GPU (bcm2712-display-fill=0 leaves it out). It knows with each picture what in it is not as on the screen; just that goes into the others, too, before the swap ends. From then on every picture of
//  WindowServer's is as the screen. That it does not draw in one of them meanwhile: it hands over a picture and only then asks for the next one, in the same thread, and the copy is made while it is handing over.
//
//  The rule holds from picture to picture, so none may be left out, in the dark neither. After anything that is not known the whole picture goes into the others (`isKnown`).
//
//  A picture that comes for the first time is drawn whole by WindowServer. One that has come before and was forgotten here, since there were more than there are places (PicturePlaces.hpp), could be out of date: BroadcomBCM2712Display counts each that it forgets so ("Other Pictures Forgotten").
//
//  One thing is not mended: a picture that cannot be mapped for reading, for want of memory in the kernel. If WindowServer does not hand it over again before the next one, what was new in it is lost until it is drawn anew.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac, against a WindowServer that draws so.
//

#ifndef OtherPictures_hpp
#define OtherPictures_hpp

#include <stdint.h>
#include "Compositor.hpp"
#include "PicturePlaces.hpp"

namespace Display {

/// `Key`: what a picture is known by
template <typename Key>
class OtherPictures
{
public:
    struct Entry {
        Key key {};
        uint32_t *pixels = nullptr;             ///< Null: only known, and nothing is written there
        uint32_t width = 0, height = 0, rowBytes = 0;
    };

    Entry *find(Key key)
    {
        for (size_t place = 0; place < picture_places::kPlaces; place++) {
            if (_places.taken(place) && _entries[place].key == key) {
                return &_entries[place];
            }
        }
        return nullptr;
    }
    /// For a picture that find() does not know. `forgets`: another one is still there, and what is held for it has to be given back first
    struct Room { Entry &entry; bool forgets; };
    Room makeRoom()
    {
        const picture_places::Choice choice = _places.choose();
        return { _entries[choice.place], choice.forgets };
    }
    /// The picture there has come, for the first time or again
    void handedOver(const Entry &entry) { _places.came(placeOf(entry)); }
    /// Nothing is held for it any more
    void gone(Entry &entry)
    {
        _places.freed(placeOf(entry));
        entry = { };
    }
    template <typename Each> void each(Each &&each)
    {
        for (size_t place = 0; place < picture_places::kPlaces; place++) {
            if (_places.taken(place)) {
                each(_entries[place]);
            }
        }
    }

    /// `held` is the picture that has just come, whole. `news`: for each row the cells in which it was not as the one before. Returns how many pixels were written
    uint64_t bringOver(const Entry &from, const Compositor::Held &held, const uint64_t *news)
    {
        uint64_t written = 0;
        for (Entry &entry : _entries) {
            if (entry.pixels == nullptr || &entry == &from || entry.width != from.width || entry.height != from.height) {
                continue;
            }
            const Compositor::Screen other = { entry.pixels, entry.width, entry.height, entry.rowBytes };
            for (uint32_t y = 0; y < held.height; y++) {
                if (const uint64_t cells = isKnown ? news[y] : ~0ull; cells != 0) {
                    written += other.write(y, held, cells);
                }
            }
        }
        isKnown = true;
        return written;
    }

    bool isKnown = false;                       ///< The others were as what was held before this picture

private:
    size_t placeOf(const Entry &entry) const { return static_cast<size_t>(&entry - _entries); }

    Entry _entries[picture_places::kPlaces];
    picture_places::Places _places;
};

} // namespace Display

#endif /* OtherPictures_hpp */
