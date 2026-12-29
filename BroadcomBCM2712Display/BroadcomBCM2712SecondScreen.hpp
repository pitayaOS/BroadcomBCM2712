//
//  BroadcomBCM2712SecondScreen.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The monitor at port 1 as a screen of its own, for macOS to put another desktop there (bcm2712-display-screens=2). The mode is the firmware's, which has both ports on: nothing is written but lists of
//  ours and where port 1's list begins, so no clock and no signal changes. The pictures, three in turn, are in our own memory; what the firmware shows there stays untouched and is back when we end.
//
//  BroadcomBCM2712FirmwareScreen makes it, at port 0, whose registers it shares: each of the two writes only its own port's words.
//

#ifndef BroadcomBCM2712SecondScreen_hpp
#define BroadcomBCM2712SecondScreen_hpp

#include "BroadcomBCM2712DisplayPort.hpp"
#include "PictureFlip.hpp"
#include "PictureUnit.hpp"
#include "PointerImages.hpp"

class BroadcomBCM2712SecondScreen : public BroadcomBCM2712DisplayPort
{
    OSDeclareDefaultStructors(BroadcomBCM2712SecondScreen)

public:
    /// Null if port 1 is not on, does not run or is otherwise not as expected, or if there is no memory. The log says why
    static BroadcomBCM2712SecondScreen *make(const PictureUnit &unit, OSData *edid, bool keepsPicture);
    void free() override;

    Kind kind() const override;
    void copyPlug(Display::Plug &plug) override;
    Display::Limits limits() const override;
    bool canShow(const Display::Timing &timing) const override;
    IOReturn light(const Display::Timing &timing, Display::Form form, bool isOnly, Picture &picture) override;
    void darken() override;
    void wrote() override;
    bool turn(Picture &picture) override;
    bool mayTurn() override;
    bool hasPointer() const override { return _flip.hasPointer(); }
    bool point(const Pointer &pointer) override { return _images.point(_flip, pointer); }
    uint32_t row() const override { return _flip.isAdopted() ? _flip.line((_flip.ports() & 1) != 0 ? 0 : 1) : ~0u; }
    uint32_t late() const override { return _flip.late(); }
    bool isWatched() const override { return _flip.isAdopted() || _hasLists; }
    Shown watch() override;
    void endConsole() override;

private:
    using Flip = Display::PictureFlip<PictureUnit>;
    static constexpr uint32_t kPort = 1;

    PictureUnit _registers;
    Flip _flip { _registers };
    PointerImages<PictureUnit> _images;
    OwnPicture _own[Flip::kPictures];
    OSData *_edid;                              ///< Or null. It can hold a serial number: never into a log
    uint32_t _width, _height, _rowBytes;
    uint32_t _drawn;                            ///< The picture that is drawn in
    bool _isWritten;                            ///< Since turn() gave it
    uint32_t _apart;                                    ///< PictureFlip's apart(), as the registry has it
    bool _stands;                               ///< The port did not begin a picture in 200 ms: nobody waits for it until it does
    bool _keepsPicture;
    bool _hasLists;                             ///< watch() has let go, and our lists are still there: the port may read them until it begins a picture
    bool _isLost;                               ///< Somebody else has the port now: what is drawn, nobody sees

    const char *take();
    bool runs();
    Picture picture(uint32_t which) const { return { _own[which].pixels(), _width, _height, _rowBytes }; }
};

#endif /* BroadcomBCM2712SecondScreen_hpp */
