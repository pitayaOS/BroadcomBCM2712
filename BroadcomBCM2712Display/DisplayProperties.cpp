// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// Where the keys and the numbers come from: Documents/BroadcomBCM2712Display.md, "Sources".

#include "DisplayProperties.h"

#include <IOKit/IORegistryEntry.h>
#include <libkern/c++/OSContainers.h>

namespace {

constexpr uint32_t kMostModes = 32;

// The one form of colour: RGB with 8 bits, full range, SDR, sRGB
constexpr uint32_t kDepth       = 8;
constexpr uint32_t kRGB         = 0;
constexpr uint32_t kFullRange   = 0;
constexpr uint32_t kSDR         = 0;
constexpr uint32_t kSRGB        = 16;
constexpr uint32_t kColorScore  = 108;

constexpr uint32_t kBestScore   = 1000;     // of the first mode; one less for each that follows
constexpr uint32_t kFrequencies = 3;        // ContinuousFrequencySupport, as Apple's class says it

// A display that does not say who it is
constexpr uint32_t kUnknownMaker   = 0x756e6b6e;    // 'unkn', kDisplayVendorIDUnknown
constexpr uint32_t kUnknownProduct = 0x717;         // kDisplayProductIDGeneric
constexpr char kUnknownLetters[]   = "@@@";
constexpr char kUnknownName[]      = "HDMI Display";

/// 16 bits after the point, rounded
constexpr uint32_t fixed(uint64_t value, uint64_t divisor)
{
    return static_cast<uint32_t>(((value << 16) + divisor / 2) / divisor);
}

/// Owns one reference.
template <typename T> class Held {
public:
    explicit Held(T *object = nullptr) : _object(object) {}
    ~Held() { if (_object != nullptr) { _object->release(); } }
    Held(const Held &) = delete;
    Held &operator=(const Held &) = delete;
    void take(T *object) { if (_object != nullptr) { _object->release(); } _object = object; }
    T *get() const { return _object; }
private:
    T *_object;
};

/// A dictionary that remembers whether everything went in. If not, `get` gives null, and so a gap spreads to whatever was to contain it.
class Dictionary {
public:
    explicit Dictionary(unsigned int capacity) : _dictionary(OSDictionary::withCapacity(capacity)), _isWhole(_dictionary.get() != nullptr) {}

    void object(const char *key, const OSObject *value)
    {
        _isWhole = _isWhole && value != nullptr && _dictionary.get()->setObject(key, value);
    }
    void number(const char *key, uint64_t value, unsigned int bits = 32)
    {
        const Held<OSNumber> number(_isWhole ? OSNumber::withNumber(value, bits) : nullptr);
        object(key, number.get());
    }
    void string(const char *key, const char *value)
    {
        const Held<OSString> string(_isWhole ? OSString::withCString(value) : nullptr);
        object(key, string.get());
    }
    void boolean(const char *key, bool value) { object(key, value ? kOSBooleanTrue : kOSBooleanFalse); }

    OSDictionary *get() const { return _isWhole ? _dictionary.get() : nullptr; }

private:
    const Held<OSDictionary> _dictionary;
    bool _isWhole;
};

struct Property {
    const char *key;
    OSObject *value;    // null: it could not be made
};

/// Sets all of them or none. The keys become symbols here because the registry's functions that take text do not look whether there was memory for one.
template <unsigned int most> bool publish(IORegistryEntry *display, const Property (&properties)[most], unsigned int count = most)
{
    Held<const OSSymbol> keys[most];
    Held<OSObject> old[most];
    for (unsigned int i = 0; i < count; i++) {
        if (properties[i].value == nullptr) {
            return false;
        }
        keys[i].take(OSSymbol::withCString(properties[i].key));
        if (keys[i].get() == nullptr) {
            return false;
        }
        old[i].take(display->copyProperty(keys[i].get()));
    }

    unsigned int done = 0;
    while (done < count && display->setProperty(keys[done].get(), properties[done].value)) {
        done++;
    }
    if (done == count) {
        return true;
    }
    // Neither can fail: a key that is there gets its other value without new memory.
    while (done-- > 0) {
        if (old[done].get() != nullptr) {
            display->setProperty(keys[done].get(), old[done].get());
        } else {
            display->removeProperty(keys[done].get());
        }
    }
    return false;
}

uint64_t total(const DisplayAxis &axis)
{
    return uint64_t(axis.active) + axis.front + axis.sync + axis.back;
}

bool isSound(const DisplayMode &mode)
{
    return mode.id != 0 && mode.rate != 0 && mode.h.active != 0 && mode.v.active != 0;
}

bool isSound(const DisplayMonitor &monitor)
{
    if (monitor.colorID == 0 || monitor.modes == nullptr || monitor.modeCount == 0 || monitor.modeCount > kMostModes) {
        return false;
    }
    for (uint32_t i = 0; i < monitor.modeCount; i++) {
        if (!isSound(monitor.modes[i])) {
            return false;
        }
    }
    return true;
}

/// `rate`: 16 bits after the point, in Hz for the lines and in kHz for the pixels of a line
void addAxis(Dictionary &timing, const char *key, const DisplayAxis &axis, uint32_t rate)
{
    Dictionary d(9);
    d.number("Active", axis.active);
    d.number("FrontPorch", axis.front);
    d.number("SyncWidth", axis.sync);
    d.number("BackPorch", axis.back);
    d.number("Total", total(axis));
    d.number("SyncPolarity", axis.isPositive ? 1 : 0);
    d.number("SyncRate", (rate + 0x8000) & 0xffff0000);
    d.number("PreciseSyncRate", rate);
    d.number("PixelRepetition", 0);
    timing.object(key, d.get());
}

/// Thousands of lines a second, 16 bits after the point
uint32_t lineRate(const DisplayMode &mode)
{
    if (mode.clock != 0) {
        return fixed(mode.clock, total(mode.h) * 1000);
    }
    return static_cast<uint32_t>((mode.rate * total(mode.v) + 500) / 1000);
}

bool addTiming(OSArray *timings, const DisplayMode &mode, uint32_t score, OSArray *colors)
{
    Dictionary d(6);
    d.number("ID", mode.id, 64);
    d.number("Score", score);
    d.boolean("IsPreferred", mode.isPreferred);
    d.object("ColorModes", colors);
    addAxis(d, "HorizontalAttributes", mode.h, lineRate(mode));
    addAxis(d, "VerticalAttributes", mode.v, mode.rate);
    return d.get() != nullptr && timings->setObject(d.get());
}

/// An array with the one form of colour
OSArray *createColors(uint32_t id)
{
    Dictionary d(7);
    d.number("ID", id, 64);
    d.number("Score", kColorScore);
    d.number("Depth", kDepth);
    d.number("PixelEncoding", kRGB);
    d.number("DynamicRange", kFullRange);
    d.number("EOTF", kSDR);
    d.number("Colorimetry", kSRGB);
    const OSObject *color = d.get();
    return color != nullptr ? OSArray::withObjects(&color, 1) : nullptr;
}

/// The point in ten-thousandths, as the standard writes it
void addPoint(Dictionary &parent, const char *key, uint32_t x, uint32_t y)
{
    Dictionary d(3);
    d.number("X", fixed(x, 10000));
    d.number("Y", fixed(y, 10000));
    d.number("Gamma", fixed(1, 1));
    parent.object(key, d.get());
}

void addProduct(Dictionary &attributes, const DisplayPlace &place, const DisplayMonitor &monitor)
{
    Dictionary d(8);
    if (monitor.hasEDID) {
        d.number("LegacyManufacturerID", monitor.maker);
        d.string("ManufacturerID", monitor.makerLetters);
        d.number("ProductID", monitor.product);
        d.number("SerialNumber", monitor.serial, 64);
        if (monitor.name[0] != 0) {
            d.string("ProductName", monitor.name);
        }
        if (monitor.serialText[0] != 0) {
            d.string("AlphanumericSerialNumber", monitor.serialText);
        }
        if (monitor.isModelYear) {
            d.number("ModelYear", monitor.year);
        } else {
            d.number("WeekOfManufacture", monitor.week);
            d.number("YearOfManufacture", monitor.year);
        }
    } else {
        if (!place.isFirmwareScreen) {
            d.number("LegacyManufacturerID", kUnknownMaker);
        }
        d.string("ManufacturerID", kUnknownLetters);
        d.number("ProductID", kUnknownProduct);
        d.number("SerialNumber", 0, 64);
        d.string("ProductName", kUnknownName);
        d.number("WeekOfManufacture", 0);
        d.number("YearOfManufacture", 0);
    }
    attributes.object("ProductAttributes", d.get());
}

} // namespace

bool displayPropertiesPrepare(IORegistryEntry *display, const DisplayPlace &place, const DisplayLimits &limits)
{
    Dictionary source(6);
    source.number("MaxSrcBufferWidth", limits.maxWidth);
    source.number("MaxSrcBufferHeight", limits.maxHeight);
    source.number("MaxSrcRectWidth", limits.maxWidth);
    source.number("MaxSrcRectTotal", limits.maxPixels);
    source.number("IOMFBMaxCompressedSizeInBytes", 0);
    source.number("IOMFBCompressionSupport", 0);

    Dictionary scaling(2);
    scaling.number("RGBLayer_MinScaleFraction", 1);
    scaling.number("RGBLayer_MaxScale", 1);

    const Held<OSNumber> one(OSNumber::withNumber(1, 32));
    const Held<OSNumber> zero(OSNumber::withNumber(0ull, 32));
    const Property properties[] = {
        { "external", kOSBooleanTrue },
        { "CursorPlane", one.get() },
        { "IOMFBYUVSupportKey", limits.takesFilms ? kOSBooleanTrue : kOSBooleanFalse },
        { "IOMFBMaxSrcPixels", source.get() },
        { "IOMFBScalingLimits", scaling.get() },
        { "primary", zero.get() },      // the last one: only the main display has it
    };
    return publish(display, properties, place.isMain ? 6 : 5);
}

bool displayPropertiesSetMonitor(IORegistryEntry *display, const DisplayPlace &place, const DisplayMonitor &monitor, uint32_t *widthCm)
{
    *widthCm = 0;
    if (!isSound(monitor)) {
        return false;
    }

    // With one of the two at 0 an EDID gives a shape, not a size.
    const bool hasSize = monitor.hasEDID && monitor.widthCm != 0 && monitor.heightCm != 0;
    const uint32_t width = hasSize ? monitor.widthCm : 0;
    const DisplayMode &native = monitor.modes[0];

    Dictionary attributes(13);
    addProduct(attributes, place, monitor);
    if (!place.isFirmwareScreen) {
        attributes.number("PortID", place.number + 1);
    }
    attributes.number("MaxHorizontalImageSize", width);
    attributes.number("MaxVerticalImageSize", hasSize ? monitor.heightCm : 0);
    attributes.number("NativeFormatHorizontalPixels", native.h.active);
    attributes.number("NativeFormatVerticalPixels", native.v.active);
    attributes.number("PreciseAspectRatio", fixed(native.h.active, native.v.active));
    Dictionary primaries(3);
    addPoint(primaries, "Red", 6400, 3300);
    addPoint(primaries, "Green", 3000, 6000);
    addPoint(primaries, "Blue", 1500, 600);
    attributes.object("Chromaticity", primaries.get());
    addPoint(attributes, "DefaultWhitePoint", 3127, 3290);
    attributes.boolean("DefaultColorSpaceIsSRGB", true);
    attributes.boolean("SupportsStandby", true);
    attributes.boolean("SupportsPQEOTF", false);
    attributes.number("ContinuousFrequencySupport", kFrequencies);

    Dictionary transport(2);
    transport.string("Upstream", "Other");
    transport.string("Downstream", monitor.hasEDID ? "HDMI" : "Other");

    const Held<OSArray> colors(createColors(monitor.colorID));
    const Held<OSArray> timings(OSArray::withCapacity(monitor.modeCount));
    if (colors.get() == nullptr || timings.get() == nullptr) {
        return false;
    }
    for (uint32_t i = 0; i < monitor.modeCount; i++) {
        if (!addTiming(timings.get(), monitor.modes[i], kBestScore - i, colors.get())) {
            return false;
        }
    }

    const Held<OSString> uuid(OSString::withCString(place.uuid));
    const Property properties[] = {
        { "IOMFBUUID", uuid.get() },
        { "DisplayAttributes", attributes.get() },
        { "Transport", transport.get() },
        { "ColorElements", colors.get() },
        { "TimingElements", timings.get() },
    };
    if (!publish(display, properties)) {
        return false;
    }
    *widthCm = width;
    return true;
}

bool displayPropertiesSetMode(IORegistryEntry *display, const DisplayMode &mode)
{
    if (!isSound(mode)) {
        return false;
    }
    const Held<OSNumber> width(OSNumber::withNumber(mode.h.active, 32));
    const Held<OSNumber> height(OSNumber::withNumber(mode.v.active, 32));
    const Held<OSNumber> id(OSNumber::withNumber(mode.id, 64));
    const Property properties[] = {
        { "DisplayWidth", width.get() },
        { "DisplayHeight", height.get() },
        { "DPTimingModeId", id.get() },
    };
    return publish(display, properties);
}

void displayPropertiesClearMonitor(IORegistryEntry *display)
{
    static constexpr const char *const keys[] = {
        "DisplayWidth", "DisplayHeight", "DPTimingModeId",
        "IOMFBUUID", "DisplayAttributes", "Transport", "ColorElements", "TimingElements",
    };
    for (const char *key : keys) {
        // A key that is in use exists as a symbol. Only looking for it needs no memory; the registry's functions that take text would make it.
        const Held<const OSSymbol> symbol(OSSymbol::existingSymbolForCString(key));
        if (symbol.get() != nullptr) {
            display->removeProperty(symbol.get());
        }
    }
}
