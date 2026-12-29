//
//  Compositor.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  From a picture in memory to the pages that a port reads, the firmware's or the driver's own: the last picture is kept in ordinary memory, what is new in the next one is found by it, and each page is brought up to date from there. The pointer comes last.
//
//  How the memory of the screen and of WindowServer's pictures is touched is in PixelAccess.hpp, what a pixel becomes in PixelForms.hpp, how the rows of a picture are read in SourceRows.hpp, and how the pointer comes over it in PointerOverPicture.hpp.
//
//  A swap does not say what has changed in the picture. So the picture given last is also held in ordinary memory, which is quick to read (Held): each new one is compared
//  with that once, and what differs is noted for each page of the port's memory (Screen), as a bit for each cell of a row. A page gets what it lacks out of what is held when it is its turn.
//  For each page there is one rule: where it lacks nothing, it is as what is held. Whoever draws anything else there, the pointer, notes that as lacking.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac. They are told of each access (SCREEN_WATCH_ACCESS) and check it.
//

#ifndef Compositor_hpp
#define Compositor_hpp

#include <stdint.h>
#include "PointerOverPicture.hpp"
#include "SourceRows.hpp"

namespace Compositor {

/// One word, as one load of four bytes
inline uint32_t load(const uint32_t *from) { return *static_cast<const volatile uint32_t *>(from); }

/// A picture or pointer of WindowServer's that can be read, as it lies in memory
struct Image {
    const uint8_t *bytes;
    uint32_t width, height, rowBytes, format;
    /// The same memory once more, page by page, through a view that the caches hold; or null. Its first byte is `start` bytes into the first page. Only the comparing reads
    /// there, and only a picture of 'BGRA'. Who gives it throws the lines out of the caches before (eachRun), since what the GPU writes does not come into them
    const uint64_t *pages = nullptr;
    uint32_t pageSize = 0, start = 0;
    /// It is mapped as device memory: IOSurface's cache mode "inhibit". There each access has to lie at a multiple of its size, or it is a fault
    bool isStrict = false;

    /// Whether that view can be used: each pixel must lie in one page, at a multiple of its size
    constexpr bool hasPages() const { return pages != nullptr && format == screen::kFormatBGRA && pageSize >= 4 && pageSize % 4 == 0 && start % 4 == 0 && start < pageSize && rowBytes % 4 == 0; }

    /// Where a byte of the picture is in that view, and how many follow it in the same page
    const uint8_t *cached(uint64_t byte, uint64_t &follow) const
    {
        byte += start;
        follow = pageSize - byte % pageSize;
        return reinterpret_cast<const uint8_t *>(pages[byte / pageSize]) + byte % pageSize;
    }

    /// Calls `visit(address, bytes)` for each piece of the picture's rows from `first` to before `last` in that view
    template <typename Visit>
    void eachRun(uint32_t first, uint32_t last, Visit visit) const
    {
        const uint64_t size = static_cast<uint64_t>(rowBytes) * (last < height ? last : height);
        for (uint64_t at = static_cast<uint64_t>(rowBytes) * first, run; at < size; at += run) {
            const uint8_t *const address = cached(at, run);
            run = run < size - at ? run : size - at;
            visit(address, run);
        }
    }
};

/// Rows, half-open. The safeguards go over a picture in strips, of which there are screen::kMendingTurns: the last one is followed by the first
struct Strip {
    uint32_t first = 0, last = 0;

    static constexpr Strip of(uint32_t number, uint32_t height)
    {
        const uint32_t turn = number % screen::kMendingTurns;
        return { screen::mendingBegin(turn, height), screen::mendingBegin(turn + 1, height) };
    }
    constexpr bool has(uint32_t y) const { return y >= first && y < last; }
};

/// How far one picture's cached view is believed. All of it is checked at its first use, so nothing is compared through a view that nobody has looked at, and a strip at each other. One that differed is not
/// used before a check of all of it finds it right, which comes at the eighth use after it. Each picture has its own: with one count for all, those that take turns could keep a wrong one from ever being found out.
struct Trust {
    static constexpr uint32_t kUsesAfterDifference = 8, kDifferences = 3;
    uint32_t uses = 0, differed = 0;                    ///< Since the last difference; checks in a row that found one
    bool isChecked = false;

    constexpr bool isDue() const { return !isChecked || (differed != 0 && uses + 1 >= kUsesAfterDifference); }
    constexpr bool mayCompare() const { return isChecked && differed == 0; }
    /// The picture came, and not all of it was checked
    constexpr void wasUsed() { uses++; }
    /// All of it was, or a strip. Returns whether the view may still turn out right
    constexpr bool wasChecked(uint64_t differing, bool isAll)
    {
        isChecked = isChecked || isAll;
        if (differing != 0) {
            uses = 0;
            differed++;
        } else if (isAll) {
            differed = 0;
        }
        return differed < kDifferences;
    }
};

/// The rows of a picture as the screen has them, for a page of this width. Without a picture, or if it cannot be drawn, there are none
class Rows {
public:
    Rows(const Image *picture, uint32_t width) : _picture(picture)
    {
        if (picture != nullptr && picture->bytes != nullptr && screen::SourceRows::pixelBytes(picture->format) != 0) {
            _count = picture->height;
            _reader = { reinterpret_cast<uintptr_t>(picture->bytes), picture->rowBytes, picture->width < width ? picture->width : width, !picture->isStrict };
        }
    }

    /// `take(x, pixels, count)` gets a row from the left in as many runs as it takes, `width` pixels in all; those without one of the picture's are black. Pixels of 'BGRA' are what the screen has, so in memory that takes any
    /// access they are handed on where they lie; `cached`: through the cached view, if there is one. Everything else is read first
    template <typename Take>
    void each(uint32_t y, uint32_t width, bool cached, Take take) const
    {
        static constexpr uint64_t kBlack[] = { screen::kTwoBlack, screen::kTwoBlack, screen::kTwoBlack, screen::kTwoBlack, screen::kTwoBlack, screen::kTwoBlack, screen::kTwoBlack, screen::kTwoBlack };
        static_assert(sizeof(kBlack) == 4 * screen::kCellPixels);
        const uint32_t end = y < _count ? _reader.pixels : 0;
        const auto takeCell = [&](uint32_t cell, const uint64_t *words) {
            const uint32_t x = cell * screen::kCellPixels;
            take(x, reinterpret_cast<const uint32_t *>(words), end - x < screen::kCellPixels ? end - x : screen::kCellPixels);
        };
        if (end != 0 && _picture->format != screen::kFormatBGRA) {
            screen::SourceRows::readRow<screen::kFormatRGhA>(_reader, y, takeCell);
        } else if (cached && end != 0 && _picture->hasPages()) {
            uint64_t follow;
            for (uint32_t x = 0, count; x < end; x += count) {
                const uint8_t *const from = _picture->cached(static_cast<uint64_t>(y) * _reader.rowBytes + 4 * static_cast<uint64_t>(x), follow);
                count = follow / 4 < end - x ? static_cast<uint32_t>(follow / 4) : end - x;
                take(x, reinterpret_cast<const uint32_t *>(from), count);
            }
        } else if (end != 0 && _reader.anyAddress) {
            take(0, reinterpret_cast<const uint32_t *>(_reader.address + y * _reader.rowBytes), end);
        } else if (end != 0) {
            screen::SourceRows::readRow<screen::kFormatBGRA>(_reader, y, takeCell);
        }
        for (uint32_t x = end; x < width; x += screen::kCellPixels) {
            take(x, reinterpret_cast<const uint32_t *>(kBlack), width - x < screen::kCellPixels ? width - x : screen::kCellPixels);
        }
    }

private:
    const Image *_picture;
    uint32_t _count = 0;                ///< Rows
    screen::SourceRows::Reader _reader = { };
};

/// The cells of a row: at most 64, so that a word has a bit for each. A cell is a multiple of 64 bytes wide, so what is written of a page begins and ends as its memory wants it
struct Cells {
    uint32_t width = 0, wide = 16;

    static constexpr Cells of(uint32_t width) { return { width, width <= 1024 ? 16 : (width + 1023) / 1024 * 16 }; }
    /// Those with a pixel from x to before `end`, which are in the row
    constexpr uint64_t having(uint32_t x, uint32_t end) const { return x >= end ? 0 : ~0ull << x / wide & ~0ull >> (63 - (end - 1) / wide); }
};

/// The picture given last, in ordinary memory: width x height, without the pointer
struct Held {
    uint32_t *pixels = nullptr;
    uint32_t width = 0, height = 0;

    uint32_t *row(uint32_t y) const { return pixels + static_cast<uint64_t>(y) * width; }

    /// Row `y` is held as it is in this picture from now on. Both begin at the same upper left corner, and a pixel for which the picture has none that can be drawn is held as black. `cached`: read by the cached
    /// view, where there is one. Returns the cells in which something is new, and adds to `news` how many pixels lie between the first new one and the last, in each piece of the row that is looked at
    uint64_t take(uint32_t y, const Rows &picture, bool cached, uint64_t &news) const
    {
        const Cells cells = Cells::of(width);
        uint32_t *const kept = row(y);
        uint64_t isNew = 0;
        picture.each(y, width, cached, [&](uint32_t x, const uint32_t *from, uint32_t count) { isNew |= copyChanged(cells, kept, from, x, x + count, news); });
        return isNew;
    }

    /// All of it is black
    void blacken() const
    {
        uint64_t left = pixels != nullptr ? static_cast<uint64_t>(width) * height : 0;
        uint32_t *to = pixels;
        for (; left >= 2; left -= 2, to += 2) {
            __builtin_memcpy(to, &screen::kTwoBlack, sizeof(screen::kTwoBlack));
        }
        if (left != 0) {
            *to = screen::kBlack;
        }
    }

    /// How many pixels in these rows are otherwise in the picture's cached view than here. Writes nothing. After take() of the same rows, which reads them uncached, it must be none,
    /// unless somebody draws in the picture meanwhile
    uint64_t differing(const Image &picture, Strip rows) const
    {
        if (pixels == nullptr || !picture.hasPages()) {
            return 0;
        }
        uint64_t count = 0;
        const uint32_t last = rows.last < picture.height ? rows.last : picture.height, end = picture.width < width ? picture.width : width;
        for (uint32_t y = rows.first; y < last && y < height; y++) {
            const uint32_t *const kept = row(y);
            uint64_t follow;
            for (uint32_t x = 0; x < end; x += static_cast<uint32_t>(follow)) {
                const uint32_t *const from = reinterpret_cast<const uint32_t *>(picture.cached(static_cast<uint64_t>(y) * picture.rowBytes + 4 * static_cast<uint64_t>(x), follow));
                follow = follow / 4 < end - x ? follow / 4 : end - x;
                for (uint64_t i = 0; i < follow; ) {
                    if (i + 8 <= follow && !differ(from + i, kept + x + i)) {
                        i += 8;                                 // as fast as take() looks, so that the time of a check says what the comparing costs
                    } else {
                        count += from[i] != kept[x + i];
                        i++;
                    }
                }
            }
        }
        return count;
    }

private:
    /// Eight pixels
    static bool differ(const uint32_t *a, const uint32_t *b)
    {
        uint64_t p[4], q[4];
        __builtin_memcpy(p, a, sizeof(p));
        __builtin_memcpy(q, b, sizeof(q));
        return ((p[0] ^ q[0]) | (p[1] ^ q[1]) | (p[2] ^ q[2]) | (p[3] ^ q[3])) != 0;
    }

    /// The pixels from x to `end` of one row; `from` is the picture's pixel x. A page gets them from what is held, never from the picture: somebody may be drawing in that meanwhile
    static uint64_t copyChanged(const Cells &cells, uint32_t *kept, const uint32_t *from, uint32_t x, uint32_t end, uint64_t &news)
    {
        uint32_t *const to = kept + x;
        uint32_t first = 0, last = end - x;
        for (; first + 8 <= last && !differ(from + first, to + first); first += 8) { }
        for (; first < last && from[first] == to[first]; first++) { }
        for (; last >= first + 8 && !differ(from + last - 8, to + last - 8); last -= 8) { }
        for (; last > first && from[last - 1] == to[last - 1]; last--) { }
        if (first == last) {
            return 0;
        }
        __builtin_memcpy(to + first, from + first, 4 * static_cast<uint64_t>(last - first));
        news += last - first;
        return cells.having(x + first, x + last);
    }
};

/// One page of the port's memory
class Screen {
public:
    uint32_t *pixels = nullptr;
    uint32_t width = 0, height = 0, rowBytes = 0;
    uint64_t *lacks = nullptr;      ///< For each row the cells in which it is not as what is held. Null: nothing is held, and every picture is painted whole

    /// Nothing is known of what is in it
    void lacksAll(Strip rows) const
    {
        for (uint32_t y = rows.first; lacks != nullptr && y < rows.last; y++) {
            lacks[y] = ~0ull;
        }
    }

    /// What it lacks of one row. Returns how many pixels it wrote
    uint32_t bringUp(uint32_t y, const Held &held) const
    {
        const uint32_t written = write(y, held, lacks[y]);
        lacks[y] = 0;
        return written;
    }

    /// These cells of one row, as they are held. Returns how many pixels that were
    uint32_t write(uint32_t y, const Held &held, uint64_t cells) const
    {
        const uint32_t wide = Cells::of(width).wide;
        const uint32_t *const from = held.row(y);
        uint32_t written = 0;
        for (uint64_t left = cells; left != 0; ) {
            const uint32_t first = static_cast<uint32_t>(__builtin_ctzll(left));
            const uint64_t behind = ~(left >> first);
            const uint32_t count = behind == 0 ? 64 : static_cast<uint32_t>(__builtin_ctzll(behind)), x = first * wide;
            if (x >= width) {
                break;                                          // a word of ones has more of them than the row has cells
            }
            const uint32_t end = (first + count) * wide < width ? (first + count) * wide : width;
            screen::writePixels(place(x, y), from + x, end - x);
            written += end - x;
            left = first + count >= 64 ? 0 : left & ~0ull << (first + count);
        }
        return written;
    }

    /// For want of memory to hold a picture in: each pixel of the page is written, from the picture's upper left corner on, and black wherever that has no pixel to draw
    void paint(const Image *picture) const
    {
        const Rows rows(picture, width);
        for (uint32_t y = 0; y < height; y++) {
            rows.each(y, width, false, [this, y](uint32_t x, const uint32_t *from, uint32_t count) { screen::writePixels(place(x, y), from, count); });
        }
    }

    /// Black, whatever was there: also what each row has beyond the picture's width, which nobody else touches, in case a monitor shows it. But not behind the last pixel of all: there the memory may end
    void black() const
    {
        uint32_t row[screen::kCellPixels];
        for (uint32_t &pixel : row) {
            pixel = screen::kBlack;
        }
        for (uint32_t y = 0; y < height; y++) {
            const uint32_t end = y + 1 < height ? rowBytes / 4 : width;
            for (uint32_t x = 0; x < end; x += screen::kCellPixels) {
                screen::writePixels(place(x, y), row, end - x < screen::kCellPixels ? end - x : screen::kCellPixels);
            }
            if (lacks != nullptr) {
                lacks[y] = 0;
            }
        }
    }

    /// What another page of the same size shows, as it is there: when the port goes back to this one. Slow, as reading there is
    void copyFrom(const uint32_t *other) const
    {
        uint32_t row[screen::kCellPixels];
        for (uint32_t y = 0; y < height; y++) {
            for (uint32_t x = 0; x < width; x += screen::kCellPixels) {
                const uint32_t count = width - x < screen::kCellPixels ? width - x : screen::kCellPixels;
                screen::readBytes(reinterpret_cast<uintptr_t>(other) + static_cast<uint64_t>(y) * rowBytes + 4 * static_cast<uint64_t>(x), row, 4 * count);
                screen::writePixels(place(x, y), row, count);
            }
        }
    }

    /// Something else was drawn at this place: it is no longer as what is held
    void lacksAt(const screen::PointerPlace &there) const
    {
        const uint64_t cells = Cells::of(width).having(there.left, there.left + there.width);
        for (uint32_t row = 0; lacks != nullptr && row < there.height; row++) {
            lacks[there.top + row] |= cells;
        }
    }

private:
    uintptr_t place(uint32_t x, uint32_t y) const { return reinterpret_cast<uintptr_t>(pixels) + static_cast<uint64_t>(y) * rowBytes + 4 * static_cast<uint64_t>(x); }
};

/// What one drawing reads of the picture
struct Reading {
    bool isNew = false;             ///< There is something to read
    bool isWhole = false;           ///< All of it as it is mapped; else through the cached view, if there is one, but for `strip`
    Strip strip;
};

struct Drawn {
    uint64_t news = 0;              ///< Pixels that were not as held
    uint32_t firstRow = 0;          ///< The first with one, counted from 1; 0: none
};

/// The picture is held from now on, and pages[0] shows it, without the pointer. All in one pass, so that a row is still in the caches when it is written. The others get what they lack when it is their turn
template <unsigned kPages>
Drawn draw(const Held &held, const Image *picture, const Reading &reading, const Screen *const (&pages)[kPages])
{
    Drawn drawn;
    const Rows rows(picture, held.width);
    for (uint32_t y = 0; y < held.height; y++) {
        if (reading.isNew) {
            if (const uint64_t isNew = held.take(y, rows, !reading.isWhole && !reading.strip.has(y), drawn.news); isNew != 0) {
                for (const Screen *page : pages) {
                    page->lacks[y] |= isNew;
                }
                drawn.firstRow = drawn.firstRow != 0 ? drawn.firstRow : y + 1;
            }
        }
        if (pages[0]->lacks[y] != 0) {
            pages[0]->bringUp(y, held);
        }
    }
    return drawn;
}

/// The pointer's image, or none if null, on a page that has just been brought up to date: PointerOverPicture.hpp draws it, and the page notes where. Under it is what is held, or `picture` if nothing is
inline void addPointer(const Screen &page, const Held &held, const Image *image, int32_t x, int32_t y, const Image *picture)
{
    const auto memory = [](const Image *of) { return of == nullptr ? screen::PointerPixels { } : screen::PointerPixels { reinterpret_cast<uintptr_t>(of->bytes), of->width, of->height, of->rowBytes, of->format }; };
    const screen::PointerScreen shown = { reinterpret_cast<uintptr_t>(page.pixels), page.width, page.height, page.rowBytes };
    page.lacksAt(screen::drawPointer(shown, memory(image), x, y, page.lacks != nullptr ? held.pixels : nullptr, memory(picture)));
}

}  // namespace Compositor

#endif /* Compositor_hpp */
