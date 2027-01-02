//
//  BroadcomBCM2712FirmwareScreen.cpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include "BoardFacts.hpp"
#include "BroadcomBCM2712FirmwareScreen.hpp"
#include "BroadcomBCM2712HdmiPort.hpp"
#include "BroadcomBCM2712SecondScreen.hpp"
#include "Compositor.hpp"

#define super BroadcomBCM2712DisplayPort
OSDefineMetaClassAndStructors(BroadcomBCM2712FirmwareScreen, BroadcomBCM2712DisplayPort)

#define Log(format, ...) IOLog("BroadcomBCM2712Display: " format "\n", ##__VA_ARGS__)

#ifndef BLACK_IN_THE_DARK
#define BLACK_IN_THE_DARK 1
#endif

bool BroadcomBCM2712FirmwareScreen::start(IOService *provider)
{
    if (!super::start(provider) || !takeScreen()) {
        return false;
    }
    takeBackWords(provider);                            // first of all, as areOurs() may wait for the graphics driver
    const Display::Arguments given = arguments();
    const bool isOurs = areOurs(provider, given);
    const uint32_t modes = isOurs ? given.modes == 2 ? 2 : 1 : 0, number = _ways.port;
    if (isOurs && number == 2 && takeBoth(provider, modes)) {
        return true;
    }
    if (isOurs && number == 1 && takePort(provider, 1, modes)) {
        return true;                                    // not registered: the framebuffer is to find the port and not this
    }
    takeEDID(provider, 0);                              // of the first of two monitors, as both show the same picture
    if (isOurs && _isAtOne && number == 0) {
        noteWhy("the only monitor is at HDMI 1, and bcm2712-display-port=0 is for HDMI 0 alone");
        Log("the firmware's mode stays: %s", _why);
    } else if (isOurs && number == 0 && takePort(provider, 0, modes)) {
        return true;
    }
    if (isOurs) {                                       // the log has said why
        setProperty("Why the Firmware's Picture", _why[0] != 0 ? _why : "the ports were not as expected");
        _ways = Display::Ways::of(given, false, false, Display::Places::known);
    }
    for (uint32_t port = 0; port < 2; port++) {
        if ((_told >> port & 1) != 0) {
            BroadcomBCM2712HdmiPort::sayWhatCame(blocks(provider), port);
        }
    }
    BroadcomBCM2712HdmiPort *const none[2] = {};
    watchPlugs(provider, none, 0);
    uint32_t black = BLACK_IN_THE_DARK;
    PE_parse_boot_argn("bcm2712-display-dark", &black, sizeof(black));
    _keepsPicture = black == 0;
    if (!_keepsPicture) {
        _textRoom = static_cast<uint32_t *>(IOMallocData(textBytes()));
        Log("the screen is black when macOS switches it off; bcm2712-display-dark=0 keeps the picture");
    }
    const bool areTwoScreens = _ways.hasFirmwaresMode && given.screens == 2;
    if (_ways.hasFirmwaresMode) {
        takeSecond(provider, areTwoScreens);
    }
    BroadcomBCM2712SecondScreen *other = areTwoScreens ? makeOther(provider) : nullptr;
    _isOneOfTwo = other != nullptr;                     // before anybody asks for kind()
    if (other != nullptr) {                             // ours last, for the same reason as in takeBoth()
        other->registerAfterUs(this);
        other->registerService();
        other->release();                               // the registry holds it
    } else {
        registerService();
    }
    return true;
}

void BroadcomBCM2712FirmwareScreen::stop(IOService *provider)
{
    _plugs.stop();
    super::stop(provider);
}

void BroadcomBCM2712FirmwareScreen::free()
{
    _plugs.free();                                      // the thread held us, so it has ended
    if (_counted != nullptr) {
        _counted->detachAll(gIODTPlane);
        OSSafeReleaseNULL(_counted);
    }
    _flip.release();
    OSSafeReleaseNULL(_registers.map);
    _images.release();
    for (OwnPicture &own : _own) {
        own.release();
    }
    forgetTextRoom();
    _firmware.giveBack();
    OSSafeReleaseNULL(_edid);
    OSSafeReleaseNULL(_pair);
    super::free();
}

/// Whether the ports are to be the driver's own (WhichWay.hpp), and `_ways` for that. Nothing is written
bool BroadcomBCM2712FirmwareScreen::areOurs(IOService *provider, const Display::Arguments &given)
{
    using Display::Chip, Display::Graphics, Display::Places;
    const Display::Board board = Display::boardFacts(provider);
    const auto isC1 = [&] { return isUnitOfC1(provider); };
    const char *const why = Display::whyFirmwares(given, board, isC1, [&] { return hasClock(provider); }, [&] {
        const Graphics says = Display::graphicsSays(provider);
        if (says == Graphics::unknown) {
            Log("the graphics driver does not say whether the window server draws with it: taken for a yes");
        }
        return says;
    });
    // The chip is asked again only if something is asked for that goes by its places
    const Places places = board.chip == Chip::old || (board.chip == Chip::d0 && why != nullptr && given.asksForPlaces() && isC1()) ? Places::others : board.chip == Chip::d0 || isPlayed(provider) ? Places::known : Places::unknown;
    _ways = Display::Ways::of(given, why == nullptr, board.hasRegion, places);
    if (why != nullptr) {
        Log("the firmware's picture stays: %s%s", why, _ways.leavesOut ? ". Other arguments bcm2712-display-... are for the ports of a D0 chip, and are left out" : "");
        setProperty("Why the Firmware's Picture", why);
    } else {
        Log("%s: the HDMI ports are to be the driver's own", board.chip == Chip::d0 ? "a D0 chip" : "bcm2712-display-modes says so");
    }
    if (why == nullptr && !board.hasRegion && given.straight == Display::kNotGiven) {
        Log("every picture is copied: the device tree has no node vram with memory for them");
    }
    return why == nullptr;
}

/// Whoever shows the picture then, the firmware or this driver: LeftWord.hpp. The wires are known of a D0 only, and nothing is read before the firmware has answered for a clock, as a simulator with a D0's tree has neither.
/// Of the port itself nothing is touched
void BroadcomBCM2712FirmwareScreen::takeBackWords(IOService *provider)
{
    if (Display::boardFacts(provider).chip != Display::Chip::d0 || !hasClock(provider) || isUnitOfC1(provider)) {
        return;
    }
    _blocks = blocks(provider);
    _registers.map = mapUnit(provider);
    for (uint32_t port = 0; port < 2 && _registers.map != nullptr; port++) {
        const bool isLit = _flip.isOn(port) && !_flip.isEmpty(port);
        if (!isLit) {
            continue;
        }
        _arePlain[port] = Display::LeftWord::isPlain(_flip.width(port), _flip.height(port));
        _searches[port].begins(_registers.microseconds());
        _told |= BroadcomBCM2712HdmiPort::takeBackWord(_blocks, port, _arePlain[port], _searches[port], true) ? 1u << port : 0;
    }
    OSSafeReleaseNULL(_registers.map);
}

/// Only read, and only once the device tree has said that this is a D0. If the unit does not map, whoever takes the ports says so
bool BroadcomBCM2712FirmwareScreen::isUnitOfC1(IOService *provider) const
{
    IOMemoryMap *const map = mapUnit(provider);
    const bool is = map != nullptr && Display::looksLikeC1(_screen.width, _screen.height, [map](uint32_t at) { return *reinterpret_cast<const volatile uint32_t *>(map->getVirtualAddress() + at); });
    if (map != nullptr) {
        map->release();
    }
    return is;
}

/// Whether a test says where the display's registers are, in place of the chip's
bool BroadcomBCM2712FirmwareScreen::isPlayed(IOService *provider)
{
    return provider->getProperty("display-blocks") != nullptr || provider->getProperty("picture-unit") != nullptr || provider->getProperty("plug-memory") != nullptr;
}

/// For the registry, if nothing is ours in the end. The last one counts
void BroadcomBCM2712FirmwareScreen::noteWhy(const char *why, int number)
{
    char port[] = "HDMI 0: ";
    port[5] = static_cast<char>('0' + (number & 1));
    snprintf(_why, sizeof(_why), "%s%s", number < 0 ? "" : port, why);
}

/// A test has a stand-in for it
bool BroadcomBCM2712FirmwareScreen::hasClock(IOService *provider)
{
    uint32_t hertz = blocks(provider) != BroadcomBCM2712HdmiPort::kBlocks ? 1 : 0;
    for (uint32_t n = 0; n < 3 && hertz == 0; n++) {    // the firmware may be busy with somebody else's question
        IOSleep(n != 0 ? 20 : 0);
        hertz = BroadcomBCM2712HdmiPort::measuredClock();
    }
    return hertz != 0;
}

/// The picture unit, for looks at the start. Null, or the caller releases it
IOMemoryMap *BroadcomBCM2712FirmwareScreen::mapUnit(IOService *provider)
{
    IOMemoryDescriptor *unit = IOMemoryDescriptor::withAddressRange(blocks(provider) + 0x180000, Display::PictureFlip<PictureUnit>::kBytes, kIODirectionOutIn, nullptr);
    IOMemoryMap *const map = unit != nullptr ? unit->map(kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(unit);
    return map;
}

/// The firmware's picture is ours to draw in from now on, and nothing is written there yet. False: there is none that we can use, and the log says why
bool BroadcomBCM2712FirmwareScreen::takeScreen()
{
    const screen::TakeOver taken = _firmware.takeOver(true);
    if (taken.reason != screen::TakeOverReason::kNone) {
        static constexpr const char *kReasons[] = { "", "nobody to ask for it", "its record", "no descriptor", "it does not map", "its mapping is not in effect" };
        static constexpr const char *kRecords[] = { "", ": no address", ": not 32 bits a pixel", ": its size", ": rows shorter than its width", ": rows of no whole pixels", ": an offset of no whole pixels", ": too far", ": memory shorter than the picture" };
        if (taken.reason == screen::TakeOverReason::kWrongMemory) {
            Log("the firmware has left no screen for us: its memory is mapped with type 0x%02x, which goes through the caches", taken.memoryType);
        } else {
            Log("the firmware has left no screen for us: %s%s", kReasons[static_cast<uint32_t>(taken.reason)], kRecords[static_cast<uint32_t>(taken.record)]);
        }
        return false;
    }
    const screen::FirmwarePicture &picture = _firmware.picture();
    if (picture.rowBytes > UINT32_MAX) {                // more than the picture unit and all else here can say
        Log("the firmware has left no screen for us: rows of %llu bytes", picture.rowBytes);
        _firmware.giveBack();
        return false;
    }
    _screen = { reinterpret_cast<uint32_t *>(_firmware.address()), picture.width, picture.height, static_cast<uint32_t>(picture.rowBytes) };
    _address = picture.physical;
    Log("screen at 0x%llx, %u x %u, memory type 0x%02x", _address, _screen.width, _screen.height, _firmware.memoryType());
    return true;
}

/// Unless bcm2712-display-plug=0; a monitor may go and come if the port's modes are macOS's to choose (modes=1). With plug=2 beside modes=2 it may, too, but only ever in the firmware's mode: nothing but the plug is new
/// then. Without the thread all goes on, and it has said why. `ports`: those of ours, or null
void BroadcomBCM2712FirmwareScreen::watchPlugs(IOService *provider, BroadcomBCM2712HdmiPort *const (&ports)[2], uint32_t modes)
{
    bool mayGoAndCome = false;
    const bool isAsked = plugsAsked(modes, mayGoAndCome);
    for (BroadcomBCM2712HdmiPort *port : ports) {
        if (port != nullptr && mayGoAndCome && modes == 2) {
            port->staysInItsMode();
        }
    }
    if (isAsked) {
        _plugs.start(this, provider, ports, mayGoAndCome);
    }
}

/// Whether the plugs are to be watched, and whether monitors at ports of ours go and come then
bool BroadcomBCM2712FirmwareScreen::plugsAsked(uint32_t modes, bool &mayGoAndCome) const
{
    const uint32_t plug = _ways.plug;
    mayGoAndCome = (plug == 1 && modes == 1) || (plug == 2 && modes == 2);
    return plug == 1 || mayGoAndCome;
}

/// The port behind the firmware's picture, driven by ourselves. It is a child of this service. The caller releases it
/// A port of ours in place of this screen, which macOS then never sees. With port 1 the monitor at HDMI 0 keeps the firmware's mode and what the kernel has written there
bool BroadcomBCM2712FirmwareScreen::takePort(IOService *provider, uint32_t number, uint32_t modes)
{
    if (number == 1) {
        takeEDID(provider, 1);
    }
    BroadcomBCM2712HdmiPort *port = makePort(provider, number, false, modes == 2);
    if (port == nullptr) {
        if (number == 1) {
            OSSafeReleaseNULL(_edid);
        }
        return false;
    }
    port->registerService();
    BroadcomBCM2712HdmiPort *const ports[2] = { port, nullptr };
    watchPlugs(provider, ports, modes);
    port->release();                                    // the registry holds it
    return true;
}

/// Both ports are ours, each with a desktop of its own. HDMI 0 comes first, or HDMI 1 if that alone has a monitor: if it cannot be ours all stays as the firmware has made it, and if only the other one cannot, it is
/// ours alone. Without a monitor at either port nobody knows the settings for a signal, so all stays, too
bool BroadcomBCM2712FirmwareScreen::takeBoth(IOService *provider, uint32_t modes)
{
    const uint32_t without = portsWithoutMonitor(provider), first = without == 1 ? 1 : 0;
    if (without == 3) {
        noteWhy("no monitor was at either port at the start");
        Log("no monitor at either port: the screen stays as the firmware has set it up until the next start");
        return false;
    }
    takeEDID(provider, first);
    if (_isAtOne) {                                     // what was read is HDMI 1's. Whether HDMI 0 has a monitor its port says: one that shows a picture has one, which does not say who it is, and gets the firmware's mode
        OSSafeReleaseNULL(_edid);
    }
    BroadcomBCM2712HdmiPort *lit = makePort(provider, first, true, modes == 2), *other = nullptr;
    OSSafeReleaseNULL(_edid);
    if (lit == nullptr) {
        return without == 0 && _isAtOne && takePort(provider, 1, modes);
    }
    bool mayCome = false;
    (void)plugsAsked(modes, mayCome);
    if (without == 0) {
        takeEDID(provider, 1);
        other = makePort(provider, 1, true, modes == 2);
    } else if (mayCome) {
        other = makePort(provider, 1 - first, true, modes == 2, lit);
    } else {
        Log("port %u has no monitor, and with these arguments none can come: it stays as the firmware has set it up", 1 - first);
    }
    if (other == nullptr) {
        lit->staysAlone();
    } else {
        countOther(provider);                           // before macOS counts them
    }
    BroadcomBCM2712HdmiPort *const ports[2] = { first == 0 ? lit : other, first == 0 ? other : lit };
    // The one with a monitor is registered last, and so is the first in WindowServer's list: its pictures are the ones that can be shown from where they lie. See registerAfterUs()
#ifdef PLANT_OTHER_LAST                                 // for a test, never in a kext for use: then the other port has the region
    BroadcomBCM2712HdmiPort *const before = other != nullptr ? lit : nullptr, *const last = other != nullptr ? other : lit;
#else
    BroadcomBCM2712HdmiPort *const before = other, *const last = lit;
#endif
    if (before != nullptr) {
        before->registerAfterUs(last);
        before->registerService();
    } else {
        last->registerService();
    }
    watchPlugs(provider, ports, modes);
    OSSafeReleaseNULL(lit);                             // the registry holds them
    OSSafeReleaseNULL(other);
    return true;
}

/// A bit for each port that shows nothing, by the picture unit alone: it is off, or on with a list without a picture. None if the unit does not map: then makePort() says so
uint32_t BroadcomBCM2712FirmwareScreen::portsWithoutMonitor(IOService *provider)
{
    _registers.map = mapUnit(provider);
    uint32_t without = 0;
    for (uint32_t port = 0; port < 2 && _registers.map != nullptr; port++) {
        without |= !_flip.isOn(port) || _flip.isEmpty(port) ? 1u << port : 0;
    }
    OSSafeReleaseNULL(_registers.map);
    return without;
}

/// Where the display's blocks begin; a test has its own
uint64_t BroadcomBCM2712FirmwareScreen::blocks(IOService *provider)
{
    uint64_t base = BroadcomBCM2712HdmiPort::kBlocks;
    if (OSData *where = OSDynamicCast(OSData, provider->getProperty("display-blocks")); where != nullptr && where->getLength() == sizeof(base)) {
        memcpy(&base, where->getBytesNoCopy(), sizeof(base));
    }
    return base;
}

/// Null if it is not to be had. For HDMI 0 without a monitor it is HDMI 1's: _isAtOne. The two properties are for tests
void BroadcomBCM2712FirmwareScreen::takeEDID(IOService *provider, uint32_t number)
{
    _edid = OSDynamicCast(OSData, provider->getProperty(number == 1 ? "display-edid-1" : "display-edid"));
    if (_edid != nullptr) {
        _edid->retain();
        return;
    }
    if (number == 0) {
        copyLitEDID();
        return;
    }
    IOReturn why = kIOReturnSuccess;
    _edid = copyEDID(7, why);                           // the firmware's number of the port at HDMI 1
    if (_edid == nullptr) {
        Log("the EDID of the monitor at HDMI 1 is not to be had: 0x%x", why);
    }
}

/// `lit`: as for BroadcomBCM2712HdmiPort::make()
BroadcomBCM2712HdmiPort *BroadcomBCM2712FirmwareScreen::makePort(IOService *provider, uint32_t number, bool isOneOfTwo, bool isOnTrial, const BroadcomBCM2712HdmiPort *lit)
{
    _pair = _pair != nullptr ? _pair : BroadcomBCM2712PortPair::make();
    if (_pair == nullptr) {
        return nullptr;
    }
    const char *why = nullptr;
    BroadcomBCM2712HdmiPort *port = BroadcomBCM2712HdmiPort::make(_screen, _address, _firmware, blocks(provider), _pair, number, isOneOfTwo, _edid, _ways, isOnTrial, lit, &why, number == 1 && !isOneOfTwo && _isAtOne, (_told >> number & 1) != 0);
    if (port == nullptr && why != nullptr) {
        noteWhy(why, static_cast<int>(number));
        if (number == 0) {
            showListsOfRefused(provider);
        }
    }
    if (port == nullptr || !port->attach(this)) {
        OSSafeReleaseNULL(port);
        return nullptr;
    }
    if (!port->start(this)) {
        port->detach(this);
        OSSafeReleaseNULL(port);
        return nullptr;
    }
    return port;
}

/// Of the monitor at HDMI 0, or if there is none, of the one at HDMI 1. No register is read for it: the clocks may be off
void BroadcomBCM2712FirmwareScreen::copyLitEDID()
{
    IOReturn why = kIOReturnSuccess, whyNot = kIOReturnSuccess;
    for (uint32_t n = 0; n < 3; n++) {                  // a monitor that has just been switched on may not answer the first time
        OSSafeReleaseNULL(_edid);
        _edid = copyEDID(2, why);
        if (isEDID(_edid)) {
            return;
        }
        if (why == kIOReturnNotPermitted) {             // the kernel does not pass such questions on
            break;
        }
    }
    OSData *other = copyEDID(7, whyNot);
    if (isEDID(other)) {
        OSSafeReleaseNULL(_edid);
        _edid = other;
        _isAtOne = true;
        Log("the EDID of a monitor at HDMI 0 is not to be had: the one at HDMI 1 says which modes there are");
    } else {
        OSSafeReleaseNULL(other);
        if (_edid == nullptr) {
            Log("the monitor's EDID is not to be had: 0x%x", why);
        }
    }
}

/// Whether it begins as every EDID does: the firmware may also answer with nothing in it
bool BroadcomBCM2712FirmwareScreen::isEDID(const OSData *edid)
{
    static constexpr uint8_t kBegin[8] = { 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0 };
    return edid != nullptr && edid->getLength() >= 128 && memcmp(edid->getBytesNoCopy(), kBegin, sizeof(kBegin)) == 0;
}

/// What the monitor says of itself, by the firmware: blocks of 128 bytes, the first one says how many follow. Its number: 2 is the port at HDMI 0. Null if the kernel or the firmware does not tell, and then `why`. It can hold
/// the monitor's serial number, so nothing of it goes to the log
OSData *BroadcomBCM2712FirmwareScreen::copyEDID(uint32_t number, IOReturn &why)
{
    constexpr uint32_t kWords = 34, kBlock = 128, kMostBlocks = Display::Plug::kMostBytes / kBlock;
    const OSSymbol *name = OSSymbol::withCString("bcm2712-firmware");
    OSData *edid = OSData::withCapacity(kMostBlocks * kBlock);
    uint32_t blocks = name != nullptr && edid != nullptr ? 1 : 0;
    why = kIOReturnNoMemory;
    for (uint32_t i = 0; i < blocks; i++) {
        uint32_t words[kWords] = { i, number };
        why = getPlatform()->callPlatformFunction(name, false, reinterpret_cast<void *>(0x00030023ul), words, reinterpret_cast<void *>(static_cast<uintptr_t>(kWords)), nullptr);
        if (why != kIOReturnSuccess || words[1] != 0 || !edid->appendBytes(words + 2, kBlock)) {
            break;
        }
        if (i < 2) {
            blocks = Display::blocksToRead(static_cast<const uint8_t *>(edid->getBytesNoCopy()), edid->getLength(), kMostBlocks);
        }
    }
    OSSafeReleaseNULL(name);
    if (edid != nullptr && edid->getLength() == 0) {
        OSSafeReleaseNULL(edid);
    }
    return edid;
}

/// The screen at port 1, for a picture of its own. Null if there is none, and then all is as with one screen; the log says why
BroadcomBCM2712SecondScreen *BroadcomBCM2712FirmwareScreen::makeOther(IOService *provider)
{
    if (!_flip.isAdopted()) {
        Log("one screen only: port 0 does not have pictures in turn");
        return nullptr;
    }
    showLists();
    OSData *edid = OSDynamicCast(OSData, provider->getProperty("display-edid-1"));         // for tests
    if (edid != nullptr) {
        edid->retain();
    } else {
        IOReturn why = kIOReturnSuccess;
        edid = copyEDID(7, why);                        // the firmware's number of the port at HDMI 1
        if (edid == nullptr) {
            Log("the monitor's EDID is not to be had: 0x%x", why);
        }
    }
    BroadcomBCM2712SecondScreen *other = BroadcomBCM2712SecondScreen::make(_registers, edid, _keepsPicture);
    OSSafeReleaseNULL(edid);
    if (other != nullptr && (!other->attach(this) || !other->start(this))) {
        other->detach(this);
        OSSafeReleaseNULL(other);
    }
    if (other != nullptr) {
        countOther(provider);
    }
    return other;
}

/// User space counts the children of /arm-io in the device tree whose device_type is "display-subsystem", once, when WindowServer starts, and looks at so many framebuffers and no more. The tree has one, for
/// this screen. A second one that is always there would let macOS wait for a screen that is not, so it comes from here
void BroadcomBCM2712FirmwareScreen::countOther(IOService *provider)
{
    static const char kType[] = "display-subsystem";
    IORegistryEntry *armIO = provider->getParentEntry(gIODTPlane);
    _counted = new IORegistryEntry;
    OSData *type = OSData::withBytes(kType, sizeof(kType));
    bool isCounted = armIO != nullptr && type != nullptr && _counted != nullptr && _counted->init(static_cast<OSDictionary *>(nullptr));
    if (isCounted) {
        _counted->setName("screen1");
        _counted->setProperty("device_type", type);
        isCounted = _counted->attachToParent(armIO, gIODTPlane);
    }
    OSSafeReleaseNULL(type);
    if (!isCounted) {
        OSSafeReleaseNULL(_counted);
        Log("port 1: the device tree does not take a node for it: macOS will not look at this screen");
    }
}

/// Our own pictures beside the firmware's, and the picture unit's lists for all. Without them one is enough
void BroadcomBCM2712FirmwareScreen::takeSecond(IOService *provider, bool portZeroAlone)
{
    uint64_t place = 0x107c580000;
    if (OSData *where = OSDynamicCast(OSData, provider->getProperty("picture-unit")); where != nullptr && where->getLength() == sizeof(place)) {
        memcpy(&place, where->getBytesNoCopy(), sizeof(place));
    }
    IOMemoryDescriptor *unit = IOMemoryDescriptor::withAddressRange(place, Display::PictureFlip<PictureUnit>::kBytes, kIODirectionOutIn, nullptr);
    _registers.map = unit != nullptr ? unit->map(kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(unit);
    const uint64_t second = _registers.map != nullptr ? allocate(0) : 0;
    if (second == 0) {
        giveUpSecond("no memory for it");
        return;
    }
    _images.prepare(_flip, _ways.pointer);
    auto why = _flip.adopt(_address, second, _screen.width, _screen.height, _screen.rowBytes, allocate(1), portZeroAlone ? 1 : 3);
    bool isNoted = false;
    if (why == Display::PictureFlip<PictureUnit>::Refusal::none) {
        why = _flip.prove(isNoted, [] { IOSleep(1); });
    }
    if (why != Display::PictureFlip<PictureUnit>::Refusal::none) {
        if (!_areListsSaid) {
            showLists();
        }
        giveUpSecond(_flip.text(why));
        IOSleep(50);
        _flip.clear();                                  // if somebody comes by them, that is the end of it
        return;
    }
    for (uint32_t port = 0; port < 2; port++) {
        if (_flip.isOn(port)) {
            Log("port %u: its list goes to word 0x%x; ours are from 0x%x on", port, _flip.end(port), _flip.place(0, 0));
        } else {
            Log("port %u: off, so its list is not looked at", port);
        }
    }
    Log("nobody reads our lists%s", isNoted ? "" : ", as far as can be told: the unit notes nothing in the firmware's either");
    _isWritten = true;                                  // the firmware's picture is shown: draw in ours first
    setProperty("Pictures in Turn", _flip.pictures(), 32);
    setProperty("Waits for a Free Picture", 0ull, 32);
    static const char *const kWhere[] = { "?", "port 0", "port 1", "both ports" };
    Log("%s pictures in turn, %s", _flip.pictures() == 3 ? "three" : "two", kWhere[_flip.ports()]);
    if (_flip.elsewhere() != 0) {
        Log("%s shows other memory and has the firmware's list", kWhere[_flip.elsewhere()]);
        showLists();
        joinPorts();
    }
}

uint64_t BroadcomBCM2712FirmwareScreen::allocate(uint32_t which) { return _own[which].allocate(round_page(static_cast<IOByteCount>(_screen.rowBytes) * _screen.height)); }

/// The other port gets our picture, too, if we are told so and its unit runs: at least two pictures begun in 120 ms, enough at 24 Hz, seen by the line that goes back
void BroadcomBCM2712FirmwareScreen::joinPorts()
{
    uint32_t both = 0;
    PE_parse_boot_argn("bcm2712-display-both", &both, sizeof(both));
    if (both != 1) {
        return;
    }
    const uint32_t port = _flip.elsewhere() >> 1;       // 1 or 2: the first one has ours
    uint32_t begun = 0;
    for (uint32_t milliseconds = 0, before = _flip.line(port); milliseconds < 120 && begun < 2; milliseconds++) {
        IOSleep(1);
        const uint32_t line = _flip.line(port);
        begun += line < before ? 1 : 0;
        before = line;
    }
    const char *why = begun < 2 ? "it does not run" : _flip.join() == 0 ? "its picture is another one than ours, or there is no memory for a third" : nullptr;
    setProperty("Same Picture at Both Ports", why == nullptr ? kOSBooleanTrue : kOSBooleanFalse);
    if (why == nullptr) {
        Log("port %u shows our picture, too", port);
    } else {
        Log("port %u keeps the firmware's picture: %s", port, why);
    }
}

/// HDMI 0 is on, shows something, and could not be ours: what is in its list, which is why as a rule
void BroadcomBCM2712FirmwareScreen::showListsOfRefused(IOService *provider)
{
    _registers.map = mapUnit(provider);
    if (_registers.map != nullptr && _flip.isOn(0) && !_flip.isEmpty(0)) {
        showLists();
        _areListsSaid = true;
    }
    OSSafeReleaseNULL(_registers.map);
}

/// The firmware's lists as they are, for the log, to their end: of each picture the words that say something, of empty places only how many. Only read, and nothing behind the last word that is there for certain
void BroadcomBCM2712FirmwareScreen::showLists()
{
    using Flip = Display::PictureFlip<PictureUnit>;
    for (uint32_t port = 0; port < Flip::kPorts; port++) {
        if (!_flip.isOn(port)) {                        // nobody reads that list, so nobody knows whether it is one
            Log("port %u: off, so its list is not looked at", port);
            continue;
        }
        uint32_t at = _registers.read(0x110 + 0x40 * port), empty = 0;
        Log("port %u: control 0x%08x, its list begins at word 0x%x; our picture is at 0x%llx", port, _registers.read(0x100 + 0x40 * port), at, _address);
        while (at <= Flip::kMemoryWords - Flip::kFewest) {
            const uint32_t first = _registers.read(Flip::kMemory + 4 * at), length = first >> 24 & 0x3f;
            const bool isPicture = first >> 30 == 1;
            if (isPicture && length >= Flip::kFewest) {
                uint32_t words[Flip::kFewest];
                for (uint32_t k = 0; k < Flip::kFewest; k++) {
                    words[k] = _registers.read(Flip::kMemory + 4 * (at + k));
                }
                Log("port %u, word 0x%x: %08x %08x %08x %08x %08x %08x %08x %08x", port, at, words[0], words[1], words[2], words[3], words[4], words[5], words[6], words[7]);
            } else if (isPicture && length != 0) {
                Log("port %u, word 0x%x: %08x, a picture of only %u words", port, at, first, length);
            } else if (first >> 30 == 0 && length != 0) {
                empty++;
            } else {
                Log("port %u, word 0x%x: %08x, the end after %u empty places", port, at, first, empty);
                break;
            }
            at += length;
            if (at > Flip::kLast) {
                Log("port %u goes on at word 0x%x after %u empty places: not read", port, at, empty);
                break;
            }
        }
    }
}

void BroadcomBCM2712FirmwareScreen::giveUpSecond(const char *why)
{
    _flip.release();
    noteOne(why);
}

void BroadcomBCM2712FirmwareScreen::noteOne(const char *why)
{
    setProperty("Pictures in Turn", 1, 32);
    setProperty("Why Not Two Pictures", why);
    Log("one picture only: %s", why);
}

BroadcomBCM2712DisplayPort::Kind BroadcomBCM2712FirmwareScreen::kind() const { return { 0, _keepsPicture, false, true, !_isOneOfTwo, false, _firmware.scale() }; }

/// A single mode, of the size that the firmware chose: keptTiming(). Of the monitor's EDID only its name and its measures count
void BroadcomBCM2712FirmwareScreen::copyPlug(Display::Plug &plug)
{
    plug.isIn = plug.isFixed = true;
    plug.count = 1;
    plug.bytes = 0;
    if (_edid != nullptr) {
        plug.bytes = _edid->getLength() < Display::Plug::kMostBytes ? _edid->getLength() : Display::Plug::kMostBytes;
        memcpy(plug.edid, _edid->getBytesNoCopy(), plug.bytes);
    }
    plug.fixed = Display::keptTiming(_screen.width, _screen.height);
}

/// Nobody has told us the clock
Display::Limits BroadcomBCM2712FirmwareScreen::limits() const { return { 0, 0, Display::kRGB8 }; }

bool BroadcomBCM2712FirmwareScreen::canShow(const Display::Timing &timing) const { return timing.h.active == _screen.width && timing.v.active == _screen.height; }

IOReturn BroadcomBCM2712FirmwareScreen::light(const Display::Timing &timing, Display::Form form, bool, Picture &picture)
{
    if (!canShow(timing) || form != Display::kRGB8) {
        return kIOReturnUnsupported;
    }
    picture = _screen;                                  // of two, turn() gives the other one before anything is drawn
    if (_drawn != 0 && !_isWritten) {                   // but not if it has given one already, whose picture was thrown away: that one it is
        picture.pixels = _own[_drawn - 1].pixels();
    }
    if (_isTextAside) {
        _isTextAside = false;
        Compositor::Screen { _screen.pixels, _screen.width, _screen.height, _screen.rowBytes }.copyFrom(_textRoom);
        _firmware.textGoesOn();
    }
    return kIOReturnSuccess;
}

/// Nothing is switched off here. The framebuffer has made the picture black, but never the kernel's text
void BroadcomBCM2712FirmwareScreen::darken()
{
    if (!_keepsText) {
        return;
    }
    _keepsText = false;
    _isTextAside = true;
    _firmware.beforePicture();                          // from here on the kernel writes nothing there
    Compositor::Screen { _textRoom, _screen.width, _screen.height, _screen.rowBytes }.copyFrom(_screen.pixels);
    Compositor::Screen { _screen.pixels, _screen.width, _screen.height, _screen.rowBytes }.black();
}

/// Its mode is the only one, so none is needed
BroadcomBCM2712DisplayPort::Text BroadcomBCM2712FirmwareScreen::keepsText(const Display::Timing *)
{
    if (_keepsPicture || !_firmware.canTextWrite()) {
        return Text::none;
    }
    _keepsText = _textRoom != nullptr;
    return _keepsText ? Text::kept : Text::stays;
}

void BroadcomBCM2712FirmwareScreen::endConsole()
{
    _firmware.beforePicture();
    forgetTextRoom();
}

void BroadcomBCM2712FirmwareScreen::forgetTextRoom()
{
    if (_textRoom != nullptr) {
        IOFreeData(_textRoom, textBytes());
        _textRoom = nullptr;
    }
    _keepsText = _isTextAside = false;
}

/// At the next picture's begin the unit takes it
void BroadcomBCM2712FirmwareScreen::wrote()
{
    if (_flip.isAdopted()) {
        _flip.show(_drawn);
        if (_flip.apart() != _apart) {                  // for somebody who wants to know, without a recording, whether the port alone reads our lists
            _apart = _flip.apart();
            setProperty("Row and Line Apart, Most", _apart, 32);
        }
        _isWritten = true;
    }
}

/// A picture that nobody reads: of two the other one, for which it may have to wait at 60 Hz up to two times 17 ms; of three there is one as a rule. The one that was shown before the last lacks least,
/// so it comes first
bool BroadcomBCM2712FirmwareScreen::turn(Picture &picture)
{
    if (_isBack) {
        _isBack = false;
        _drawn = 0;
        picture = _screen;
        picture.isOther = true;                         // watch() has painted it
        return true;
    }
    if (!_flip.isAdopted()) {
        return false;
    }
    if (!_isWritten) {                                  // the framebuffer has thrown away what it drew
        _flip.waitForList([] { IOSleep(1); });
        return false;
    }
    const uint32_t all = _flip.pictures();
    const uint64_t begin = _registers.microseconds();
    uint32_t next = 0;
    for (unsigned milliseconds = 0;; milliseconds++) {
        bool isFree = false;
        for (uint32_t back = 1; back < all && !isFree; back++) {
            next = (_drawn + all - back) % all;
            isFree = _flip.isFree(next);
        }
        if (isFree) {
            break;
        }
        if (milliseconds == 200) {                      // some pictures even at 24 Hz
            if (_flip.leave()) {
                setProperty("Same Picture at Both Ports", kOSBooleanFalse);
                Log("the second port stands: it has the firmware's picture again");
                milliseconds = 0;
                continue;
            }
            giveUpSecond("the picture unit did not begin a picture in 200 ms");
            _drawn = 0;
            picture = _screen;
            return true;
        }
        IOSleep(1);
    }
    if (const uint64_t waited = _registers.microseconds() - begin; waited >= 500) {         // at least one sleep: for somebody who wants to know whether the pictures are enough
        _waits++;
        _waited += waited;
        _longest = waited > _longest ? waited : _longest;
        setProperty("Waits for a Free Picture", _waits, 32);
        setProperty("Waited for a Free Picture (us)", _waited, 64);
        setProperty("Longest Wait for a Free Picture (us)", _longest, 64);
    }
    _drawn = next;
    _isWritten = false;
    picture = _screen;
    if (_drawn != 0) {
        picture.pixels = _own[_drawn - 1].pixels();
    }
    return true;
}

bool BroadcomBCM2712FirmwareScreen::mayTurn()
{
    if (_isBack || !_flip.isAdopted()) {                // one picture
        return true;
    }
    if (!_isWritten) {                                  // this one is not given yet
        return !_flip.hasPointer() || _flip.hasFreeList();
    }
    bool isFree = false;
    for (uint32_t back = 1; back < _flip.pictures() && !isFree; back++) {
        isFree = _flip.isFree((_drawn + back) % _flip.pictures());
    }
    return isFree;
}

/// Somebody else at our lists or at the ports: back to the firmware's picture, as at the start, and that has what is shown now, or it would be the one from before, also in the dark. No way forward again before
/// the next start: whoever it was may do it once more
BroadcomBCM2712DisplayPort::Shown BroadcomBCM2712FirmwareScreen::watch()
{
    using Change = Display::PictureFlip<PictureUnit>::Change;
    for (uint32_t port = 0; port < 2; port++) {         // a monitor that slept at the start, where the firmware's picture stays
        if (_searches[port].asks(_registers.microseconds())) {
            (void)BroadcomBCM2712HdmiPort::takeBackWord(_blocks, port, _arePlain[port], _searches[port], false);
        }
    }
    if (!_flip.isAdopted() && !_hasLists) {
        return Shown::right;
    }
    if (_hasLists) {                                    // a quarter of a second later
        _flip.clear();
        _hasLists = false;
        return Shown::right;
    }
    const Change change = _isWritten || _flip.hasPointer() ? _flip.watch() : Change::none;        // a page that was thrown away may wait for long while others are shown
    if (change == Change::none) {
        return Shown::right;
    }
    if (_drawn != 0) {
        Compositor::Screen { _screen.pixels, _screen.width, _screen.height, _screen.rowBytes }.copyFrom(_own[_drawn - 1].pixels());
    }
    showLists();
    _flip.letGo();
    _isBack = _hasLists = true;
    noteOne(_flip.text(change));
    return Shown::right;
}
