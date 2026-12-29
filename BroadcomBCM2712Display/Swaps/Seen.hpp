// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Chapter 3.3: whether a surface has to be read again for a destination. One
// Seen for each destination of pictures, one PointerSeen for each of pointers.
#pragma once

#include "Wanted.hpp"

namespace swapparts {

// What a reading takes from a surface besides its content. Whoever always
// reads the whole of it leaves this out.
struct Shape {
    Rect source;
    uint32_t width = 0; // on the screen
    uint32_t height = 0;
    friend bool operator==(const Shape &, const Shape &) = default;
};

// The question may be asked while another thread says something: what is known
// changes only while `turn_` is odd, and whoever sees it odd or changed answers
// yes. All members are read and written atomically for that.
class Seen {
public:
    void start(SurfaceSide &side) { side_ = &side; }

    // Any thread. `wanted`: null if nothing is wanted, else alive for the call.
    bool needs(const Surface *wanted) const { return ask(wanted, nullptr); }
    bool needs(const Surface *wanted, const Shape &shape) const { return ask(wanted, &shape); }

    // One reading. The surface stays alive until its end has been told; null:
    // the destination is being made empty.
    void begin(Surface *, const Shape & = Shape());
    void succeeded();
    void failed();
    void abandoned();

    void forget(); // the destination has lost its content

    uint32_t references(const Surface *) const;

private:
    enum class Known : uint32_t { Nothing, Failed, Empty, Content };
    static constexpr uint32_t kWords = 6; // of a Shape

    bool ask(const Surface *wanted, const Shape *shape) const;
    void become(Known, Surface *);
    bool isReading() const { return (__atomic_load_n(&turn_, __ATOMIC_RELAXED) & 1) != 0; }

    SurfaceSide *side_ = nullptr;
    uint32_t turn_ = 0;

    Known known_ = Known::Nothing;
    Surface *surface_ = nullptr; // one reference
    ContentMark mark_;
    uint32_t shape_[kWords] = {};

    // The reading that is under way. Nobody but its own thread looks here.
    Surface *reading_ = nullptr;
    ContentMark readingMark_;
    Shape readingShape_;
};

enum class PointerNews : uint8_t { Nothing, Moved, Image };

class PointerSeen {
public:
    void start(SurfaceSide &side) { image_.start(side); }

    PointerNews news(const Pointer &wanted) const;
    bool needsImage(const Pointer &wanted) const { return image_.needs(wanted.surface, shapeOf(wanted)); }

    void begin(const Pointer &pointer) { image_.begin(pointer.surface, shapeOf(pointer)); }
    void succeeded() { image_.succeeded(); }
    void failed() { image_.failed(); }
    void abandoned() { image_.abandoned(); }
    void placed(int32_t x, int32_t y); // the destination shows it there now
    void forget();

    uint32_t references(const Surface *surface) const { return image_.references(surface); }

private:
    static Shape shapeOf(const Pointer &p) { return {p.source, p.place.width, p.place.height}; }
    static uint64_t packed(int32_t x, int32_t y) { return static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32 | static_cast<uint32_t>(y); }

    Seen image_;
    uint64_t place_ = 0;
    uint32_t placeKnown_ = 0;
};

// Which destinations are being kept up at the moment of asking.
struct KeptUp {
    const Seen *const *pictures = nullptr;
    uint32_t pictureCount = 0;
    const PointerSeen *const *pointers = nullptr;
    uint32_t pointerCount = 0;
};

// B10. Gate closed; for a swap that is in the queue.
bool wouldChange(const Swap &, const Wanted &, const KeptUp &);

} // namespace swapparts
