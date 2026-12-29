//
//  BroadcomBCM2712SecondScreen.cpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include <IOKit/IOLib.h>
#include "BroadcomBCM2712SecondScreen.hpp"
#include "Compositor.hpp"

#define super BroadcomBCM2712DisplayPort
OSDefineMetaClassAndStructors(BroadcomBCM2712SecondScreen, BroadcomBCM2712DisplayPort)

#define Log(format, ...) IOLog("BroadcomBCM2712Display: port 1: " format "\n", ##__VA_ARGS__)

BroadcomBCM2712SecondScreen *BroadcomBCM2712SecondScreen::make(const PictureUnit &unit, OSData *edid, bool keepsPicture)
{
    auto *that = new BroadcomBCM2712SecondScreen;
    if (that == nullptr || !that->init()) {
        OSSafeReleaseNULL(that);
        return nullptr;
    }
    that->_registers = unit;
    that->_registers.map->retain();
    that->_edid = edid;
    if (edid != nullptr) {
        edid->retain();
    }
    that->_keepsPicture = keepsPicture;
    if (const char *why = that->take(); why != nullptr) {
        Log("no screen of its own: %s", why);
        OSSafeReleaseNULL(that);
        return nullptr;
    }
    Log("a screen of its own, %u x %u, three pictures in turn", that->_width, that->_height);
    return that;
}

/// Null, or why not
const char *BroadcomBCM2712SecondScreen::take()
{
    if (!_flip.isOn(kPort)) {
        return Flip::text(Flip::Refusal::noPort);
    }
    _width = _flip.width(kPort);
    _height = _flip.height(kPort);
    _rowBytes = (4 * _width + 63) & ~63u;
    if (!runs()) {
        return "it does not run";
    }
    uint64_t addresses[Flip::kPictures];
    for (uint32_t n = 0; n < Flip::kPictures; n++) {
        addresses[n] = _own[n].allocate(round_page(static_cast<IOByteCount>(_rowBytes) * _height));
        if (addresses[n] == 0) {
            return "no memory for its pictures";
        }
        Compositor::Screen { _own[n].pixels(), _width, _height, _rowBytes }.black();
    }
    _images.prepare(_flip, _ways.pointer);
    Flip::Refusal why = _flip.adoptAlone(kPort, addresses, _rowBytes);
    if (why == Flip::Refusal::none) {
        bool isNoted = false;
        why = _flip.prove(isNoted, [] { IOSleep(1); });
        Log("its list goes to word 0x%x; %s", _flip.end(kPort), why != Flip::Refusal::none ? "somebody reads ours" : isNoted ? "nobody reads ours" : "the unit notes nothing, so whether somebody reads ours is not known");
    }
    setProperty("Pictures in Turn", Flip::kPictures, 32);
    return why == Flip::Refusal::none ? nullptr : Flip::text(why);
}

/// At least two pictures begun in 120 ms, enough at 24 Hz, seen by the line that goes back
bool BroadcomBCM2712SecondScreen::runs()
{
    uint32_t begun = 0;
    for (uint32_t milliseconds = 0, before = _flip.line(kPort); milliseconds < 120 && begun < 2; milliseconds++) {
        IOSleep(1);
        const uint32_t line = _flip.line(kPort);
        begun += line < before ? 1 : 0;
        before = line;
    }
    return begun >= 2;
}

void BroadcomBCM2712SecondScreen::free()
{
    if (_flip.isAdopted()) {
        _flip.release();
        IOSleep(50);                                    // the unit reads our picture to its end, at 24 Hz up to 42 ms
    }
    OSSafeReleaseNULL(_registers.map);
    _images.release();
    for (OwnPicture &own : _own) {
        own.release();
    }
    OSSafeReleaseNULL(_edid);
    super::free();
}

BroadcomBCM2712DisplayPort::Kind BroadcomBCM2712SecondScreen::kind() const { return { kPort, _keepsPicture, false, false, false, true }; }

/// The one mode there is, as at the firmware's screen
void BroadcomBCM2712SecondScreen::copyPlug(Display::Plug &plug)
{
    plug.isIn = plug.isFixed = true;
    plug.count = 1;
    plug.bytes = 0;
    if (_edid != nullptr) {
        plug.bytes = _edid->getLength() < Display::Plug::kMostBytes ? _edid->getLength() : Display::Plug::kMostBytes;
        memcpy(plug.edid, _edid->getBytesNoCopy(), plug.bytes);
    }
    plug.fixed = Display::keptTiming(_width, _height);
}

Display::Limits BroadcomBCM2712SecondScreen::limits() const { return { 0, 0, Display::kRGB8 }; }

bool BroadcomBCM2712SecondScreen::canShow(const Display::Timing &timing) const { return timing.h.active == _width && timing.v.active == _height; }

IOReturn BroadcomBCM2712SecondScreen::light(const Display::Timing &timing, Display::Form form, bool, Picture &picture)
{
    if (!canShow(timing) || form != Display::kRGB8) {
        return kIOReturnUnsupported;
    }
    picture = this->picture(_drawn);
    return kIOReturnSuccess;
}

/// The signal stays, and the framebuffer has drawn black
void BroadcomBCM2712SecondScreen::darken() { }

void BroadcomBCM2712SecondScreen::wrote()
{
    if (_isLost) {
        return;
    }
    _flip.show(_drawn);
    if (_flip.apart() != _apart) {                  // for somebody who wants to know, without a recording, whether the port alone reads our lists
        _apart = _flip.apart();
        setProperty("Row and Line Apart, Most", _apart, 32);
    }
    _isWritten = true;
}

/// Of three there is a free one as a rule. If the port stands, the picture that it was given last is drawn over, and nobody waits; once it runs again, there are three as before
bool BroadcomBCM2712SecondScreen::turn(Picture &picture)
{
    if (_isLost) {
        return false;
    }
    if (!_isWritten) {                              // the framebuffer has thrown away what it drew
        _flip.waitForList([] { IOSleep(1); });
        return false;
    }
    for (uint32_t milliseconds = 0;; milliseconds++) {
        for (uint32_t back = 1; back < Flip::kPictures; back++) {       // the one that was shown before the last lacks least, so it comes first
            const uint32_t next = (_drawn + Flip::kPictures - back) % Flip::kPictures;
            if (_flip.isFree(next)) {
                if (_stands) {
                    _stands = false;
                    Log("it runs again");
                }
                _drawn = next;
                _isWritten = false;
                picture = this->picture(next);
                return true;
            }
        }
        if (_stands || milliseconds == 200) {           // some pictures even at 24 Hz
            if (!_stands) {
                _stands = true;
                Log("it did not begin a picture in 200 ms: nobody waits for it any more");
            }
            return false;
        }
        IOSleep(1);
    }
}

bool BroadcomBCM2712SecondScreen::mayTurn()
{
    bool isFree = _isLost || (!_isWritten && (!_flip.hasPointer() || _flip.hasFreeList()));
    for (uint32_t back = 1; back < Flip::kPictures && _isWritten && !isFree; back++) {
        isFree = _flip.isFree((_drawn + back) % Flip::kPictures);
    }
    return isFree;
}

void BroadcomBCM2712SecondScreen::endConsole() { }

/// Somebody else at our lists or at the port: it gets the firmware's list back, unless it has been given another one. macOS keeps its display, which nobody sees until the next start: whether macOS
/// bears it if this one is taken away while it runs is not known
BroadcomBCM2712DisplayPort::Shown BroadcomBCM2712SecondScreen::watch()
{
    if (_hasLists) {                                    // a quarter of a second later
        _flip.clear();
        _hasLists = false;
        return Shown::right;
    }
    const Flip::Change change = _isWritten ? _flip.watch() : Flip::Change::none;
    if (change == Flip::Change::none) {
        return Shown::right;
    }
    _flip.letGo();
    _isLost = _hasLists = true;
    setProperty("Why Not Shown", _flip.text(change));
    Log("not shown any more: %s", _flip.text(change));
    return Shown::right;
}
