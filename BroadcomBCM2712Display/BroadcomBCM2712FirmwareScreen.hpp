//
//  BroadcomBCM2712FirmwareScreen.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The screen that the firmware sets up at power-on and hands over in boot_args' Video. One size, always there, nothing to switch: what is
//  written to its memory is on the screen. It draws nothing itself.
//
//  When macOS switches the display off, the signal stays on. The screen then shows either its last picture or black, which on an OLED is off.
//  It is black; BLACK_IN_THE_DARK=0 builds a driver that keeps the picture, for tests. The boot argument
//  bcm2712-display-dark goes before that: 0 keeps the picture, 1 makes it black.
//  While the whole machine sleeps it is the same, also if the kernel's text is on the screen. That is put aside then and comes back with the light.
//
//  It takes the node, so it decides whether the ports behind this picture become the driver's own: WhichWay.hpp. Then it makes a BroadcomBCM2712HdmiPort for each, which take its place, and macOS never sees this one. If one
//  has no monitor at the start it is dark and waits for its own. If the ports are not as expected all stays as the firmware has made it, and the log says why.
//
//  For tests, and only with this screen:
//  - bcm2712-display-two=1: pictures in turn, the firmware's and two of ours, so that nothing tears: PictureFlip.hpp. Three, as with two each is drawn only when the one before is on the screen; with memory for one only, two.
//    The mode stays the firmware's. If the picture unit does not have what is expected, or does not take a picture in time, all goes on with the firmware's picture alone, and the log says why.
//  - bcm2712-display-both=1 as well: the port that shows other memory, a black picture, shows ours, too: the same desktop at both monitors, as long as both have the firmware's mode. macOS knows of one. Such a port joins only if
//    its unit is seen to run, and if it ever stops it gets the firmware's list back, and the first one goes on.
//  - bcm2712-display-screens=2: a desktop for each port (BroadcomBCM2712SecondScreen).
//
//  The device tree's node `screen`:
//    plug-memory         optional: see PlugThread.hpp. For tests
//    compatible          "simple-framebuffer"
//    device_type         "display-subsystem". Like the one above it has to be there: macOS looks for as many displays as there are nodes of this type
//    picture-unit        optional, 64 bits: where the picture unit's registers are, if not at the BCM2712's place. For tests
//    display-edid-1      optional: the EDID of the monitor at port 1, in place of the firmware's answer. For tests
//    display-blocks      optional, 64 bits: the same for all of the display's blocks, in place of 0x107c400000; and display-edid: the monitor's, in place of the firmware's answer. For tests
//

#ifndef BroadcomBCM2712FirmwareScreen_hpp
#define BroadcomBCM2712FirmwareScreen_hpp

#include <IOKit/IOMemoryDescriptor.h>
#include "BroadcomBCM2712DisplayPort.hpp"
#include "FirmwareScreen.hpp"
#include "PictureFlip.hpp"
#include "PictureUnit.hpp"
#include "PlugThread.hpp"
#include "PointerImages.hpp"

class BroadcomBCM2712SecondScreen;

class BroadcomBCM2712FirmwareScreen : public BroadcomBCM2712DisplayPort
{
    OSDeclareDefaultStructors(BroadcomBCM2712FirmwareScreen)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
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
    bool showOther(uint64_t address, uint32_t rowBytes) override { return _flip.ports() != 3 && _flip.showOther(address, _screen.width, _screen.height, rowBytes); }
    bool isRead(uint64_t address) override { return _hasLists || _flip.isRead(address); }
    uint32_t row() const override { return _flip.isAdopted() ? _flip.line((_flip.ports() & 1) != 0 ? 0 : 1) : ~0u; }
    uint32_t late() const override { return _flip.late(); }
    bool isWatched() const override { return _flip.isAdopted() || _hasLists || _searches[0].isOpen() || _searches[1].isOpen(); }
    Shown watch() override;
    Text keepsText(const Display::Timing *mode) override;
    void endConsole() override;

private:
    Picture _screen;                            ///< The firmware's
    bool _keepsPicture;                         ///< When the display is off. Decided once, at the start
    IORegistryEntry *_counted;                  ///< Port 1's node in the device tree, for user space, or null
    bool _isOneOfTwo;                           ///< Port 1 has a screen of its own (bcm2712-display-screens=2)
    screen::FirmwareScreen _firmware;           ///< Its memory, and the kernel's text in it
    uint32_t *_textRoom;                        ///< For that text while the machine sleeps: of the size of the screen, from the start on, as a sleep is no time to ask for memory, until WindowServer's first picture. Null: none
    bool _keepsText, _isTextAside;              ///< keepsText() has said so, and darken() comes next; it is in there, and light() brings it back
    IOByteCount textBytes() const { return static_cast<IOByteCount>(_screen.rowBytes) * _screen.height; }
    void forgetTextRoom();
    OSData *_edid;                      ///< Of the monitor at HDMI 0, or null. It can hold a serial number: never into a log

    uint64_t _address;                          ///< The firmware's picture, for the picture unit
    static constexpr uint32_t kOwn = 2;         ///< Pictures of ours beside it
    OwnPicture _own[kOwn];
    PictureUnit _registers;
    Display::PictureFlip<PictureUnit> _flip { _registers };
    PointerImages<PictureUnit> _images;
    uint32_t _drawn;                            ///< The picture that is drawn in: 0 is the firmware's, the others are ours
    bool _isWritten;                            ///< Since turn() gave it
    bool _hasLists;                             ///< watch() has gone back, and our lists are still there: the ports may read them until they begin a picture
    bool _isBack;                               ///< watch() has gone back to the firmware's picture, and turn() has not said so yet
    uint32_t _apart;                                    ///< PictureFlip's apart(), as the registry has it
    BroadcomBCM2712PortPair *_pair;             ///< For the ports of ours, or null
    bool _isAtOne;                              ///< The only monitor is at HDMI 1, by its EDID
    PlugThread _plugs;                          ///< Unless bcm2712-display-plug=0, with ports of ours
    uint32_t _waits;                            ///< How often turn() had to wait, how long in all and the longest one, in microseconds: in the registry
    uint64_t _waited, _longest;

    bool _areListsSaid;                         ///< The log has the firmware's lists since a port was refused

    uint32_t _told;                             ///< A bit for each port whose monitor had a word from before the restart: takeBackWords()
    Display::LeftWord::Search _searches[2];     ///< By the port's number: those that have not said yet what they were told
    uint64_t _blocks;                           ///< And where the display's blocks begin, for them
    bool _arePlain[2];                          ///< The firmware's signals, by the pictures' size

    char _why[128];                             ///< Why no port is ours, for the registry

    bool takeScreen();
    void takeBackWords(IOService *provider);
    void noteWhy(const char *why, int number = -1);
    static bool isPlayed(IOService *provider);
    bool areOurs(IOService *provider, const Display::Arguments &given);
    bool isUnitOfC1(IOService *provider) const;
    static bool hasClock(IOService *provider);
    static IOMemoryMap *mapUnit(IOService *provider);
    bool takePort(IOService *provider, uint32_t number, uint32_t modes);
    bool takeBoth(IOService *provider, uint32_t modes);
    void takeEDID(IOService *provider, uint32_t number);
    BroadcomBCM2712HdmiPort *makePort(IOService *provider, uint32_t number, bool isOneOfTwo, bool isOnTrial, const BroadcomBCM2712HdmiPort *lit = nullptr);
    uint32_t portsWithoutMonitor(IOService *provider);
    static uint64_t blocks(IOService *provider);
    bool plugsAsked(uint32_t modes, bool &mayGoAndCome) const;
    void watchPlugs(IOService *provider, BroadcomBCM2712HdmiPort *const (&ports)[2], uint32_t modes);
    OSData *copyEDID(uint32_t number, IOReturn &why);
    void copyLitEDID();
    static bool isEDID(const OSData *edid);
    void takeSecond(IOService *provider, bool portZeroAlone);
    BroadcomBCM2712SecondScreen *makeOther(IOService *provider);
    void countOther(IOService *provider);
    uint64_t allocate(uint32_t which);
    void joinPorts();
    void showLists();
    void showListsOfRefused(IOService *provider);
    void giveUpSecond(const char *why);
    void noteOne(const char *why);
};

#endif /* BroadcomBCM2712FirmwareScreen_hpp */
