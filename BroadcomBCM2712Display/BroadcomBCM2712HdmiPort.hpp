//
//  BroadcomBCM2712HdmiPort.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  One of the BCM2712's HDMI ports, driven by ourselves: the monitor's modes instead of the one that the firmware has set up. WhichWay.hpp says when. If anything is not as expected at the start there
//  is the firmware's screen (BroadcomBCM2712FirmwareScreen, which makes this one).
//
//  As long as macOS wants the mode that the firmware has set up, nothing is switched: two pictures in turn, the firmware's and one of ours (PictureFlip.hpp). Another mode runs PortProgram.hpp's steps, with
//  the output's settings as the firmware left them in this very port, read before anything is written. The signal's strength, too, is the firmware's for data rates up to 202.5 MHz.
//  Faster modes have RecordedStrength.hpp's; without that file they are not offered.
//
//  bcm2712-display-modes=2 is for the first times on a real port: the same, but only the firmware's mode is offered until somebody asks for another one, by the properties below.
//  Then the monitor goes and comes back with that mode alone. If nobody says in time that the picture is there, the same happens with the firmware's mode. Only an administrator may ask.
//
//  | Property to set | |
//  |---|---|
//  | `Try Mode`, a string: 3840x2160@60 | The mode, if the monitor has it and the port can do it |
//  | `Try Seconds`, a number: 5 to 600, 20 without it | How long to wait for `Keep Mode` |
//  | `Try Strength`, true | With the strength of the firmware's data rate, for a rate whose own is not known |
//  | `Keep Mode`, true | The picture is there |
//
//  Its monitor may go and come, unless bcm2712-display-plug=0: HotPlug.hpp decides, on PlugThread.hpp's thread, and tells this port by unplug() and plug().
//
//  A kernel that does not let the clock of the HDMI blocks be set leaves those modes that it is enough for as it is: BroadcomBCM2712PortPair.hpp.
//
//  At HDMI 1 the firmware shows other memory than the kernel's screen. If nobody is at HDMI 0, that screen comes to HDMI 1, in the firmware's mode, until macOS's first picture: takeAlone().
//
//  A port that has no monitor when the Pi starts can be ours, too, beside one that has: takeEmpty(). It is dark, and goes on as after a pull.
//
//  Sound (not with bcm2712-hdmi-sound=0): BroadcomBCM2712Sound.kext finds this port by two properties (SoundInterface.hpp) and asks it to begin and to end. The steps are run here because they share a word with the
//  picture's packets, and with the pair's lock, as whatever touches a port. Switching off ends all packets first; after a mode's last step the sound's are sent again, if the monitor takes sound. In the dark
//  the sound's own part runs on, silently.
//
//  A monitor may keep over a restart that the signal is scrambled, and the firmware's is not. So its word is taken back when macOS goes down in good order, leave(), and at the start if it is there all the same: takeBackWord()
//  for whoever shows the picture then, mendSignal() for a port of the driver's own.
//
//  Not there yet: 10 bit. Without the monitor's EDID only the firmware's own mode is offered.
//

#ifndef BroadcomBCM2712HdmiPort_hpp
#define BroadcomBCM2712HdmiPort_hpp

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include "BroadcomBCM2712DisplayPort.hpp"
#include "BroadcomBCM2712PortPair.hpp"
#include "EDIDJudge.hpp"
#include "EDIDReader.hpp"
#include "FirmwareScreen.hpp"
#include "HotPlug.hpp"
#include "LeftWord.hpp"
#include "ModeJudge.hpp"
#include "ModeTrial.hpp"
#include "PictureFlip.hpp"
#include "PointerImages.hpp"
#include "PortRunner.hpp"
#include "../BroadcomBCM2712Sound/SoundPort.hpp"

class PlugThread;

class BroadcomBCM2712HdmiPort : public BroadcomBCM2712DisplayPort
{
    OSDeclareDefaultStructors(BroadcomBCM2712HdmiPort)

public:
    /// The firmware's picture. `base`: where the display's blocks begin, 0x107c400000, or a test's stand-in for them. Reads only, but for our own lists. Null if the port is not as expected; the log and `whyNot` say why.
    /// `firmware`: whose picture it is, for the kernel's text; it stays as long as this port. `lit`: the other port, which is ours and has a monitor, if this one has none; then this one is left as it is until switchOff().
    /// `isNobodyAtZero`: HDMI 0 is on, but has no monitor by its EDID, and is not ours: the kernel's text belongs to HDMI 1, whatever HDMI 0 shows. `wasTold`: takeBackWord()'s answer
    static BroadcomBCM2712HdmiPort *make(const Picture &screen, uint64_t address, screen::FirmwareScreen &firmware, uint64_t base, BroadcomBCM2712PortPair *pair, uint32_t number, bool isOneOfTwo, OSData *edid,
                                         const Display::Ways &ways, bool isOnTrial, const BroadcomBCM2712HdmiPort *lit = nullptr, const char **whyNot = nullptr, bool isNobodyAtZero = false, bool wasTold = false);
    void free() override;
    IOReturn setProperties(OSObject *properties) override;

    Kind kind() const override;
    void copyPlug(Display::Plug &plug) override;
    void giveUp(uint32_t count) override;
    Display::Limits limits() const override;
    bool canShow(const Display::Timing &timing) const override;
    IOReturn light(const Display::Timing &timing, Display::Form form, bool isOnly, Picture &picture) override;
    /// At a port with only pictures of its own there is no text
    bool wouldEndText(const Display::Timing &timing) const override { return _isFirmwares && _isLit && hasText() && !_isLeft && !isStill(timing); }
    void tookNothing(const Display::Timing &timing) override;
    bool hasShown(const Display::Timing &timing) const override { return !_isTrial && !_isLeft && _judge.hasShown(timing); }
    bool isMute() override;
    void rests() override;
    void darken() override;
    bool holds() override { return _pair->tryLock(); }
    void lettingGo() override { _pair->unlock(); }
    Text keepsText(const Display::Timing *mode) override;
    bool isWatched() const override { return !_isLeft || _hasLists; }
    Shown watch() override;
    bool setColours(const Display::PictureColours &colours) override;
    void wrote() override;
    bool turn(Picture &picture) override;
    bool mayTurn() override;
    bool hasPointer() const override { return _isLit && !_isLeft && _flip.hasPointer(); }
    bool point(const Pointer &pointer) override { return hasPointer() && _images.point(_flip, pointer); }
    bool isPointerMisplaced() override { return hasPointer() && _flip.isPointerMisplaced(); }
    bool showOther(uint64_t address, uint32_t rowBytes) override { return _flip.ports() != 3 && hasPointer() && _flip.showOther(address, _shown.width, _shown.height, rowBytes); }
    bool isRead(uint64_t address) override { return _hasLists || (_isLit && _flip.isRead(address)); }
    uint32_t row() const override { return _flip.isAdopted() ? _flip.line(_place.number) : ~0u; }
    uint32_t late() const override { return _flip.late(); }
    void endConsole() override;
    bool isTextMode(const Display::Timing &timing) const override;
    bool showsText() const override { return _isFirmwares && _isLit && !_isLeft && hasText() && _firmware->canTextWrite(); }
    IOReturn lightText(const Display::Timing &timing) override;
    bool isLeaving() const override { return __c11_atomic_load(&_isLeaving, __ATOMIC_ACQUIRE); }
    IOReturn callPlatformFunction(const OSSymbol *name, bool mayWait, void *a, void *b, void *c, void *d) override;

    static constexpr uint64_t kBlocks = 0x107c400000;
    static uint32_t measuredClock();

    /// Only for a port of a D0 chip, and as long as nobody else uses the monitors' wires: at the start, and where the port stays the firmware's also later, whenever `search` asks. Nothing of the port is touched. If the monitor was told of a scrambled signal and there is a plain one, it is told so.
    /// `isPlain`: that is certain by the picture's size. `isAtStart`: there is time to wait for its answer. False if there was nothing to take back
    static bool takeBackWord(uint64_t base, uint32_t number, bool isPlain, Display::LeftWord::Search &search, bool isAtStart);
    /// After it, where the port is the firmware's: waits for the monitor, for the log
    static void sayWhatCame(uint64_t base, uint32_t number);

    // For the thread that watches the plugs, which never has the framebuffer's gate
    uint32_t number() const { return _place.number; }
    void staysAlone();
    /// Before anybody can ask: no mode on trial, only the firmware's. Then its EDID may change with the monitor, as only a trial reads it without the lock
    void staysInItsMode() { _isFixed = true; }
    BroadcomBCM2712PortPair &pair() const { return *_pair; }
    /// While it is held nobody switches a port on or off or uses the monitors' wires: BroadcomBCM2712PortPair.hpp. Taken after the gate and before _lock
    void putColours();
    void forgetColours();
    void lockPort() { _pair->lock(); }
    void unlockPort() { _pair->unlock(); }
    /// Says so, once, if this thread does not hold it. A port that is read while it is switched can hang the bus, but only now and then: a test finds this line each time
    void checkLock() const;
    /// How often it was switched on or off. The port is locked
    uint32_t switchings() const { return _switchings; }
    bool isOn() const { return _isLit; }
    /// Nobody was there at the start
    bool wasEmpty() const { return _wasEmpty; }
    /// Such a port, once, right after it was asked for its plug. The pair is locked, and the watchdog armed: nobody has read all this at an empty port before
    void switchOff();
    /// The framebuffer shows nothing at the monitor that is there now, and will not try again
    bool isGivenUp();
    /// The port is locked. It keeps what it has read for plug(). `lines`: the register with the always-on block's lines, or null. A test gives the EDID by `given`
    Display::Judged readEDID(const volatile uint32_t *lines, const volatile uint32_t *given);
    void unplug();
    void plug(bool isAsRead);
    /// It was gone for a moment, too short for macOS to hear of it
    void doubt();
    bool saysMore();
    /// The framebuffer waits with a mode, dark, for a monitor that says nothing: perhaps it is not there any more, or is another one
    bool isMuteNow() const { return __c11_atomic_load(&_isMute, __ATOMIC_ACQUIRE); }
    /// Milliseconds for which its monitor is to be taken for pulled out, once each time that somebody asks for it; else 0
    uint32_t takePull() { return __c11_atomic_exchange(&_pull, 0, __ATOMIC_RELAXED); }

private:
    /// For PortRunner: the blocks, the firmware, the time
    struct World {
        IOMemoryMap *maps[Display::PortStep::kShared + 1];
        IOMemoryMap *functions, *lines;             ///< The monitor's data line: its pins. Not in a test
        uint32_t number;                            ///< The port
        const BroadcomBCM2712HdmiPort *port;        ///< For checkLock()
        volatile uint32_t *standIn;                 ///< A test's in place of the firmware: the clock asked for, how often, and whether it is given; the same for what the monitor is told, but 0 if it takes it
        /// The stand-in's words for this port's monitor: from the third on, and for port 1 0x80 bytes further. The first three are the clock, which both share, and so are 10 and 11: silence()
        volatile uint32_t *theirs() const { return standIn + 32 * number; }
        /// All that the monitor's data line needs. False if a test's stand-in does not map; without the pins there is nothing over 340 MHz, and all else is as before
        bool openWires(uint64_t base);
        void closeWires();
        bool takeBack(Display::LeftWord::Search &search, bool isPlain, bool isAtStart, uint32_t &state) const;
        volatile uint32_t *word(Display::PortStep::Block block, uint32_t offset) const { return reinterpret_cast<volatile uint32_t *>(maps[block]->getVirtualAddress() + offset); }
        uint32_t read(Display::PortStep::Block block, uint32_t offset) const { return *word(block, offset); }
        void write(Display::PortStep::Block block, uint32_t offset, uint32_t value) const
        {
            if (block != Display::PortStep::kUnit) {     // that has the lists, too, which are changed at every picture
                port->checkLock();
            }
            *word(block, offset) = value;
        }
        void wait(uint32_t microseconds) const;
        uint64_t microseconds() const;
        Display::ClockAnswer setClock(uint32_t hertz) const;
        Display::ClockAnswer askClock(uint32_t hertz) const;
        Display::ClockAnswer measureClock(uint32_t &hertz) const;
        IOReturn silence(uint32_t which) const;
        bool tellMonitor(bool isScrambled) const;
        /// Null if it was told, else why not. Only read
        const char *askMonitor(uint32_t &state, uint32_t (&errors)[3]) const;
        bool askState(uint32_t &state) const;
    };
    /// For DataLine: the pins alone
    struct Pins {
        const World &world;
        static volatile uint32_t *word(IOMemoryMap *map, uint32_t offset) { return reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress() + offset); }
        static void barrier() { asm volatile("dsb sy" : : : "memory"); }        // two blocks, whose writes would not wait for each other
        uint32_t function() const { return *word(world.functions, 0); }
        void setFunction(uint32_t value) const { barrier(); *word(world.functions, 0) = value; barrier(); }
        uint32_t line(uint32_t offset) const { return *word(world.lines, offset); }
        void setLine(uint32_t offset, uint32_t value) const { *word(world.lines, offset) = value; barrier(); }
        void wait(uint32_t microseconds) const { world.wait(microseconds); }
    };
    /// For EDIDReader: the pins, and whether a cable is being pulled
    struct Wires : Pins {
        Display::PlugLine plug;
        bool isIn() const { return plug.isIn(); }
    };
    /// For PictureFlip: the picture unit alone
    struct Unit {
        World &world;
        uint32_t read(uint32_t offset) const { return world.read(Display::PortStep::kUnit, offset); }
        void write(uint32_t offset, uint32_t value) const { world.write(Display::PortStep::kUnit, offset, value); }
        void barrier() const { asm volatile("dsb sy" : : : "memory"); }
        uint64_t microseconds() const
        {
            uint64_t now;
            clock_get_uptime(&now);
            absolutetime_to_nanoseconds(now, &now);
            return now / 1000;
        }
    };
    static constexpr uint32_t kMostRate = 594'000'000;

    World _world;
    Unit _unit { _world };
    Display::PictureFlip<Unit> _flip { _unit };
    PointerImages<Unit> _images;
    Display::PortPlace _place;
    Display::PortSettings _settings;
    Display::PortNow _firmwares;                    ///< The mode that it set up; at a port that had no monitor the other one's
    Display::Timing _lit;                           ///< The mode of ours that was set up last
    Picture _screen, _shown;                        ///< The firmware's picture; the size that is lit
    uint64_t _address;                              ///< Of _screen
    screen::FirmwareScreen *_firmware;              ///< Where the kernel's text is
    static constexpr uint32_t kMost = 3;
    IOBufferMemoryDescriptor *_memory[kMost];
    IOMemoryMap *_pictures[kMost];
    uint64_t _addresses[kMost];
    uint32_t _count;                                ///< Pictures in turn: with a queue or the pointer's layer three, if there is memory, and else two
    OSData *_edid;                                  ///< What macOS knows
    bool _isFirmwaresWord;                          ///< The firmware gave it, and not our own reading. For the thread that reads alone, as the next one
    OSData *_ourReading;                            ///< Then: what we have read of the same monitor since, which macOS has not been told
    uint32_t _mostWidth, _mostHeight;               ///< Of a picture, by our memory
    bool _isTrial;                                  ///< bcm2712-display-modes=2
    bool _isFixed;                                  ///< And no trial either: plug=2
    BroadcomBCM2712PortPair *_pair;
    bool _wasEmpty;                                 ///< It had no monitor when the Pi started
    bool _isOneOfTwo;                               ///< The other port is ours, too, or is to be: this one leaves it alone from the start
    mutable volatile bool _saysNoLock;
    uint32_t _switchings;                           ///< With the pair's lock
    uint32_t _givenUp;                              ///< The count of the plugging that the framebuffer has given up, or 0. With _lock
    bool _isOut;                                    ///< Its monitor has gone. With _lock, as _edid once plugs are watched
    uint8_t _read[Display::Plug::kMostBytes];       ///< The EDID that was read last. For the thread alone, as the next one
    uint32_t _readBytes;
    IOLock *_lock;                                  ///< For the next two. Not held while anybody is told
    Display::ModeTrial _trial;
    uint32_t _changes;                              ///< How often another mode was to be shown: a new monitor for the framebuffer
    Display::ModeTrial _allowed;                    ///< _trial as it was when the framebuffer looked last. It and all below: with the framebuffer's gate closed
    IOWorkLoop *_loop;                              ///< For the timer alone
    IOTimerEventSource *_timer;
    bool _isAlone;                                  ///< The firmware showed other memory at this port, or none: since the start it has lists of ours, and the firmware's list is nothing to go back to
    bool _isTextOurs;                               ///< And picture number 0 of the firmware's mode is the kernel's screen all the same, by our list
    bool _isFirmwares;                              ///< The firmware's mode runs yet: its picture is number 0, ours number 1
    bool _isLitAnew;                                ///< And it was lit by lightText(), with lists of ours alone: the firmware's is nothing to go back to
    bool _keepsText;                                ///< keepsText() has said so, and darken() comes next
    bool _isLit, _isScrambled;
    uint32_t _drawn;                                ///< Below _count: the picture that is drawn in
    bool _isWritten;                                ///< Since turn() gave it
    // Somebody else was at our lists or the port (watch())
    Display::PictureColours _colours;               ///< What the colours are to become. This and the next four: see putColours()
    Display::ColoursNow _foundColours;              ///< The port's words before we changed any
    enum class Range : uint8_t { unknown, full, limited, other } _range;    ///< What they are. Not known again after each change of mode
    bool _areColoursDue;                            ///< The port has not been told of _colours yet
    bool _hasOurColours;                            ///< Its words are ours
    bool _isBack;                                   ///< The firmware's picture is shown again and has been painted; turn() has not said so yet
    bool _hasLists;                                 ///< Ours are not shown any more, but have no end yet
    bool _wasOther;                                 ///< Once already, and we have set the firmware's mode after it
    bool _isLeft;                                   ///< For good: nothing is written to the port any more
    bool _isGone;                                   ///< And it is off
    IONotifier *_goingDown;                         ///< The kernel's word that it restarts or switches off
    _Atomic(bool) _isLeaving;                       ///< It has come: no mode is lit any more
    Display::LeftWord::Search _search;              ///< While the signal is a plain one. With the pair's lock
    Display::ModeJudge _judge;                      ///< Not for modes on trial
    Display::MissingChannels _channels;             ///< For the log
    uint64_t _known, _knownFirst;                   ///< Sums of the EDID of the monitor that _judge knows, and of its first block; 0 at first
    uint32_t _plugged, _met;                        ///< How often a monitor was plugged in: with _lock; and as it was when _judge met the present one
    static constexpr uint32_t kNoAnswer = ~0u;
    uint32_t _said;                                 ///< Its last word, for the log
    bool _isUnanswered;                             ///< The last lighting failed as the firmware did not answer for the clock, and the log has it
    bool _saysLeftAlone;                            ///< The log has it that nothing is done about a monitor without a signal
    bool _isDoubted;                                ///< With _lock: it was gone for a moment
    _Atomic(bool) _isMute;                          ///< isMuteNow()
    bool _mayPull;                                  ///< bcm2712-display-pull=1
    _Atomic(uint32_t) _pull;                        ///< takePull()
    uint32_t _asks;                                 ///< watch() during a trial: how often since the port was lit

    // Sound. All of it with the pair's lock, which the sound's thread takes with the gate of IOAudioFamily's work loop: so whoever holds it calls nobody who takes a gate, and the sound's driver has to ask by itself (kReady)
    bool _maySound;                                 ///< Not with bcm2712-hdmi-sound=0. Never changes after the start
    bool _hasSound;                                 ///< The sound's driver has been offered this port, for good
    bool _hasEars;                                  ///< The monitor that is there, or was last, takes sound
    uint32_t _soundRate;                            ///< What is wanted; 0: nothing
    uint32_t _lightings;                            ///< How often it was lit: a sound that nobody hears begins anew then, from its first word (kReady)
    bool _isSounding;                               ///< The port has been told to begin
    bool _isEndOwed;                                ///< The sound has ended, and the port has not been told, as it was dark or off. The next lighting tells it, if no sound has begun anew before
    bool _isUp;                                     ///< A mode was lit, to the last step, and is not dark since: only then a step of the sound's may touch the port. _isLit is true also when a mode has failed on the way
    Sound::PortRate _characters;                    ///< Of the mode that was lit last, for the sound's clock
    void askForSound();
    bool offerSound();
    IOReturn beginSound();
    void endSound();
    void soundAgain();
    Display::PortRunner<World>::End runSound(const Sound::SoundPort &program);
    /// By the picture unit's word, which can be read whatever the port does
    bool isSending() const { return (_unit.read(_place.unit(0x100)) & 1u << 31) != 0; }
    /// The pair's lock where only the sound needs it
    void lockSound() { if (_maySound) { lockPort(); } }
    void unlockSound() { if (_maySound) { unlockPort(); } }

    const char *take(const Picture &screen, uint64_t address, uint64_t base, uint32_t number, bool isNobodyAtZero, bool wasTold);
    const char *takeAlone(bool isTextWanted);
    /// The kernel's text is, or was, in the pictures of this port
    bool hasText() const { return !_isAlone || _isTextOurs; }
    void readAtStart();
    void mendSignal();
    Shown searchWord();
    bool beginAnew(bool tellsAgain);
    IOReturn lightPages(const Display::Timing &timing, Display::Form form, uint64_t first);
    static IOReturn systemSays(void *target, void *, UInt32 message, IOService *, void *, vm_size_t);
    void leave();
    const char *takeEmpty(uint64_t base, uint32_t number, const BroadcomBCM2712HdmiPort &lit);
    bool mapUnit(uint64_t base, uint32_t number);
    const char *mapPort(uint64_t base);
    bool map(Display::PortStep::Block block, uint64_t address, IOByteCount size);
    bool knowsClockOfOther(uint64_t base);
    Display::PortRunner<World>::End endSignal();
    bool isHeld() const { return (_world.read(Display::PortStep::kColours, 0x8) & _place.hold()) != 0; }
    void endLists();
    struct Size { uint32_t width, height; };
    static constexpr Size kSizes[] = { { 3840, 2160 }, { 2560, 1600 }, { 1920, 1200 } };
    bool allocateAll(uint32_t least, uint32_t wanted, uint32_t fewest);
    bool allocate(uint32_t which);
    bool isFree(uint32_t &next);
    bool beginTrial();
    void tick();
    void askMonitor();
    void meetMonitor(const Display::Plug &plug, uint32_t plugged);
    Shown judge();
    void offerAgain(uint64_t now);
    const char *scrambles() const;
    /// Whether the monitor has this mode at all, however fast: another one would only leave the screen dark until the time is over
    bool hasMode(const Display::ModeTrial &trial) const;
    /// The mode runs already, so nothing is written for it. Of a port that is left as it is only this one can be had
    bool isStill(const Display::Timing &timing) const
    {
        const bool isSame = timing.h.active == _lit.h.active && timing.v.active == _lit.v.active && timing.rate == _lit.rate;
        return _isLeft ? !_isGone && (_isFirmwares ? _firmwares.is(timing) : isSame) : isFirmwaresStill(timing) && !_wasOther;
    }
    bool isFirmwaresStill(const Display::Timing &timing) const { return _isFirmwares && _isLit && _firmwares.is(timing) && !_allowed.wasAsked(); }
    uint32_t *pixels(uint32_t which) const { return _isFirmwares && which == 0 ? _screen.pixels : reinterpret_cast<uint32_t *>(_pictures[which]->getVirtualAddress()); }
};

#endif /* BroadcomBCM2712HdmiPort_hpp */
