//
//  PointerImages.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The pointer's image where the picture unit can read it, for PictureFlip's point(). Four of them, as three lists can each name another one: a new shape goes into one that nobody reads. Moves write nothing here.
//

#ifndef PointerImages_hpp
#define PointerImages_hpp

#include "BroadcomBCM2712DisplayPort.hpp"
#include "PictureFlip.hpp"
#include "PictureUnit.hpp"

template <typename Registers>
class PointerImages
{
public:
    using Flip = Display::PictureFlip<Registers>;

    /// Before the flip has any list. Without memory all is as if they were not wanted
    void prepare(Flip &flip, bool areWanted)
    {
        _address = areWanted ? _own.allocate(round_page(static_cast<IOByteCount>(kImages) * kBytes)) : 0;
        if (_address != 0) {
            flip.wantPointer();
        }
    }
    void release() { _own.release(); }

    bool point(Flip &flip, const BroadcomBCM2712DisplayPort::Pointer &pointer)
    {
        if (!flip.hasPointer() || pointer.width == 0) {
            return flip.point({});
        }
        if (pointer.shape == 0 || pointer.width > kMost || pointer.height > kMost) {
            flip.point({});
            return false;
        }
        if (_shapes[_latest] != pointer.shape) {
            uint32_t n = 0;
            for (; n < kImages && flip.isPointed(address(n)); n++) { }
            if (n == kImages) {                                             // three lists name three at most
                flip.point({});
                return false;
            }
            copy(reinterpret_cast<uint32_t *>(reinterpret_cast<uint8_t *>(_own.pixels()) + static_cast<size_t>(n) * kBytes), pointer);
            _shapes[n] = pointer.shape;
            _latest = n;
        }
        return flip.point({ address(_latest), pointer.width, pointer.height, 4 * kMost, pointer.x, pointer.y });
    }

private:
    static constexpr uint32_t kImages = 4, kMost = Display::PointerList::kMost, kBytes = 4 * kMost * kMost;

    OwnPicture _own;
    uint64_t _address;
    uint32_t _shapes[kImages], _latest;

    uint64_t address(uint32_t n) const { return _address + static_cast<uint64_t>(n) * kBytes; }
    /// The unit adds what a dot has to the picture, whatever its alpha; the compositor leaves one with alpha 0 out, and so do we
    static void copy(uint32_t *to, const BroadcomBCM2712DisplayPort::Pointer &pointer)
    {
        for (uint32_t y = 0; y < pointer.height; y++) {
            const uint32_t *const from = pointer.pixels + static_cast<size_t>(y) * (pointer.rowBytes / 4);
            for (uint32_t x = 0; x < pointer.width; x++) {
                static_cast<volatile uint32_t *>(to)[y * kMost + x] = from[x] >> 24 != 0 ? from[x] : 0;
            }
        }
    }
};

#endif /* PointerImages_hpp */
