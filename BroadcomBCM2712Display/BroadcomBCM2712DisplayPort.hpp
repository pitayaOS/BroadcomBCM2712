//
//  BroadcomBCM2712DisplayPort.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  One output that can show a picture: the screen that the firmware set up, or one of the BCM2712's HDMI ports, and in tests ports
//  that exist only in software. BroadcomBCM2712Display matches this class and never learns which one it has.
//
//  Who may call whom. The framebuffer calls the port with its gate closed. The port never calls the framebuffer: it only tells, from any
//  context, a primary interrupt included, and the framebuffer looks when its work loop comes to it. So there is no order of locks to get wrong.
//

#ifndef BroadcomBCM2712DisplayPort_hpp
#define BroadcomBCM2712DisplayPort_hpp

#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include "PictureColours.hpp"
#include "Plug.hpp"
#include "WhichWay.hpp"

class BroadcomBCM2712DisplayPort : public IOService
{
    OSDeclareAbstractStructors(BroadcomBCM2712DisplayPort)

public:
    /// Those that decide who drives the ports, and how: WhichWay.hpp
    static Display::Arguments arguments();
    /// What was decided for this port, before its display starts
    const Display::Ways &ways() const { return _ways; }

    enum Event : uint32_t { kPlugChanged = 1, kBlank = 2, kAwake = 4 };

    struct Kind {
        uint32_t number;                        ///< 0 or 1: also in the display's IOMFBUUID
        bool keepsPicture;                      ///< Going dark changes nothing on the screen
        bool tellsBlanks;                       ///< kBlank comes at each vertical blank. Nobody heeds it yet: the framebuffer paces itself with a timer
        bool hasConsole;                        ///< The kernel's text is on it until endConsole()
        bool isAsBefore = false;                ///< The firmware's screen: its registry says nothing of plugs, modes and the dark, and a picture that macOS takes away stays on it
        bool isSecond = false;                  ///< There is another screen, which macOS takes for the main one
        uint8_t loadersScale = 0;               ///< Of the firmware's screen: how many pixels a point has in the loader's picture. 0: not known
    };

    /// Where to draw: 32 bits a pixel, 0xAARRGGBB. Black also fills what lies between two rows, everything else keeps to the width. Behind the last row's last pixel nobody writes: the memory may end there
    struct Picture {
        uint32_t *pixels;
        uint32_t width, height, rowBytes;
        bool isOther = false;                   ///< From turn(): what is in it is not what was drawn there last, so it must be painted whole
    };

    /// The pointer for point(): BGRA, multiplied by its alpha, in ordinary memory. Width 0: none
    struct Pointer {
        const uint32_t *pixels;
        uint32_t width, height, rowBytes;
        int32_t x, y;                           ///< Of its top left corner, which may be outside of the picture
        uint32_t shape;                         ///< Another number, never 0, whenever the pixels or the size are others
    };

    bool init(OSDictionary *properties = nullptr) override;
    void free() override;

    virtual Kind kind() const = 0;
    /// The same count and the same EDID as the last time: nothing has happened. Anything else is another monitor
    virtual void copyPlug(Display::Plug &plug) = 0;
    /// Of the plugging with this count nothing can be shown, and it will not be tried again: only another one can help
    virtual void giveUp(uint32_t) { }
    /// Asked before a mode is offered to macOS. What these two let through, light() can do
    virtual Display::Limits limits() const = 0;
    virtual bool canShow(const Display::Timing &timing) const = 0;
    /// Mode and signal on, `form` being one of limits().forms. A second call without darken() changes the mode, so there is no call for that alone.
    /// `isOnly`: the monitor has no other mode in the list. kIOReturnNotReady: the monitor was not ready to be told of it, and may be in a second.
    /// kIOReturnTimeout: the board gave no answer, which says nothing of the mode or the monitor: to be tried again for as long as it takes.
    /// If it fails, darken() follows at once, so it may leave anything behind. A plugging must not be counted for what light() itself does to the hot plug line
    virtual IOReturn light(const Display::Timing &timing, Display::Form form, bool isOnly, Picture &picture) = 0;
    /// Whether the kernel's text is to be seen at the port now, in the firmware's mode, and light() with this mode would take it away
    virtual bool wouldEndText(const Display::Timing &) const { return false; }
    /// The monitor was not ready to be told of this mode, several times: canShow() does not let it through for now
    virtual void tookNothing(const Display::Timing &) { }
    /// Then: whether the monitor has shown this mode before, so that it is waited for longer; and whether it says nothing at all just now, as one that is off
    virtual bool hasShown(const Display::Timing &) const { return false; }
    virtual bool isMute() { return false; }
    /// macOS has switched the display off. The port may have been dark already, for want of a monitor that is ready
    virtual void rests() { }
    /// Signal off. After a light() that failed it may be off already
    virtual void darken() = 0;
    /// The machine falls asleep, and darken() is to come now, on a thread that may not wait for long. False: somebody is at the port, ask again. After a true one lettingGo() has to follow
    virtual bool holds() { return true; }
    virtual void lettingGo() { }
    /// Then, before darken(): whether the kernel's text is to be seen, and goes dark with that and comes back as it was. stays: it could not come back, so darken() is not to be called. `mode`: the one for lightText(), or null
    enum class Text : uint8_t { none, kept, stays };
    virtual Text keepsText(const Display::Timing *) { return Text::none; }
    /// For the display, from any thread: it hears of it on its own
    void machineWakes() { tell(kAwake); }
    /// And it falls asleep again: what is left of the last time does not count
    void forgetWake();
    /// What becomes of every colour on the way out, the pointer's too, from now on and in each mode, until the next call. It may come a little later, if the port is busy. False: this port cannot, and the colours are
    /// the picture's own. With the gate closed, as the calls around it
    virtual bool setColours(const Display::PictureColours &colours) { return colours.changesNothing(); }
    /// The picture is complete: show it at the next blank
    virtual void wrote() = 0;
    /// Asked before something is drawn. A port with two pictures in turn gives the one that is not shown, and true, if wrote() has been called since it gave the last one; that may take some
    /// pictures' time. Its size is that of light(). False: as before
    virtual bool turn(Picture &) { return false; }
    /// Whether turn() would come back at once now, with a picture or without
    virtual bool mayTurn() { return true; }
    /// Whether the port shows the pointer over the picture by itself. Then wrote() may come again for the same picture, when mayTurn() has said yes: only the pointer has moved
    virtual bool hasPointer() const { return false; }
    /// The pointer that goes with each wrote() from now on. False: not this one, and none is shown until the next call; it has to be drawn into the picture
    virtual bool point(const Pointer &) { return false; }
    /// Whether the pointer that is shown has to be given anew, after point(), as somebody else's picture has its rows there: PictureFlip
    virtual bool isPointerMisplaced() { return false; }
    /// Only with hasPointer(): somebody else's picture, of the size that is lit, from where it lies: from the next one on, with the pointer of point(), and until wrote() or another of these. It has to stay as it is
    /// until isRead() says no. False: not this one, and nothing has happened. Not while two ports show our picture (bcm2712-display-both=1): the swap would have to wait for the slower one
    virtual bool showOther(uint64_t, uint32_t) { return false; }
    /// Whether the port reads it, or is about to
    virtual bool isRead(uint64_t) { return false; }
    /// Where the port is in its picture just now: up to its height, and there in the blank. Display::SwapPace::kNoRow if nobody can say
    virtual uint32_t row() const { return ~0u; }
    /// How many pictures were given to it when its own had ended (PictureFlip)
    virtual uint32_t late() const { return 0; }
    /// Whether watch() wants to be asked, four times a second: whether somebody else has taken hold of what we use. With the gate closed, and never between turn() and wrote().
    virtual bool isWatched() const { return false; }
    /// refused: the monitor does not show the mode that light() has set. It is as if that had failed, and canShow() does not let it through any more. lost: it does not have the signal, or has forgotten what light() had told it: once more, please
    enum class Shown : uint8_t { right, refused, lost };
    virtual Shown watch() { return Shown::right; }
    /// The first picture is about to be drawn
    virtual void endConsole() = 0;
    /// The way back, once WindowServer has gone. Whether this is the firmware's mode, and the port can show the kernel's text in it
    virtual bool isTextMode(const Display::Timing &) const { return false; }
    /// Whether the kernel's text is on, and to be seen at the port
    virtual bool showsText() const { return false; }
    /// Such a mode, and the kernel's text on, in its own memory and not in a page that somebody draws in. Until endConsole(). It fails as light() does, and darken() has to follow then, too
    virtual IOReturn lightText(const Display::Timing &) { return kIOReturnUnsupported; }
    /// macOS goes down, and nothing is lit any more: what is dark now stays so
    virtual bool isLeaving() const { return false; }

    /// Who is woken by tell(). Null: nobody any more, and none is being woken once this returns
    void listen(IOInterruptEventSource *listener);
    /// What has been told since the last call
    uint32_t takeEvents();

    /// Before registerService(): this port is registered, too, but only once the display at ours has started. WindowServer has the region of the node /vram for one display, the first in its list
    /// (-[CAWindowServer _detectDisplays]), and that is the one that was registered LAST: IOKit gives a program the services that it has found from the end (IOServiceUserNotification::copyNextObject). Two that
    /// are registered together are started at the same time, and which one comes last is chance
    void registerAfterUs(BroadcomBCM2712DisplayPort *next);
    /// From the display at this port, at the end of its start, also if that has failed
    void displayHasStarted();

protected:
    Display::Ways _ways;                        ///< From init() on those of the firmware's picture

    void tell(uint32_t events);

private:
    IOSimpleLock *_lock;                        ///< For the two below. Held with interrupts off
    IOInterruptEventSource *_listener;
    uint32_t _events;
    BroadcomBCM2712DisplayPort *_next;          ///< Held until it is registered
};

#endif /* BroadcomBCM2712DisplayPort_hpp */
