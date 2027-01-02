//
//  BroadcomBCM2712Display.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  One display of the Pi, as macOS sees it. The class is a subclass of Apple's IOMobileFramebufferLegacy, with which WindowServer talks, and its provider is a BroadcomBCM2712DisplayPort. Whatever touches the
//  hardware is the port's business, so this class is the same for the firmware's screen and for either HDMI output, and there is one object of it for each.
//
//  It has four things to do:
//
//  - The monitor. When the port tells of a plug, or a timer looks, the display lists the modes that monitor and port have in common, writes them into the registry (DisplayProperties.h) and tells macOS. What has to be
//    done when a monitor comes or goes, when macOS sets a mode or wants the display dark or lit, is decided by PortState.hpp; run() does the steps.
//  - The swaps. A swap is what WindowServer sends for one change on the screen: a picture, a pointer, or both. Swaps/ takes the next one out of Apple's queue and remembers what is wanted. At the
//    firmware's screen each swap is shown and ended in WindowServer's own call, a picture's time after the one before. At the driver's own ports nobody waits in such a call: a timer ends the swaps, once the port has begun
//    the picture, and what comes meanwhile waits or is shown together with them.
//  - The pixels. show() picks the cheapest way that is right: only the pointer moves, and the port lays it over the picture by itself; the port reads WindowServer's surface from where it lies (StraightPicture.hpp); or
//    compose() copies. For that a copy of the last picture is kept in ordinary memory: a new one is compared with it, and each of the port's pages gets only the cells that it lacks (Compositor.hpp).
//  - The answers. Who asked to hear of finished swaps is told, colour matrices are taken only if they change nothing, and questions about things that this display does not have get a fixed answer.
//
//  WindowServer's surfaces are only read, with one exception at the firmware's screen, OtherPictures.hpp, where what is new in a picture is also written into its others. KeptSurfaces.hpp has what is known of each while it is mapped.
//
//  Pictures, swaps and the port are touched only with the work loop's gate closed. The exception is bcm2712-display-queue=3, which opens it during a long copy: waitForCopy() says who has to wait for that.
//

#ifndef BroadcomBCM2712Display_hpp
#define BroadcomBCM2712Display_hpp

#include <IOKit/IOCommandGate.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOTimerEventSource.h>
#include <kern/thread_call.h>
#include "DisplayProperties.h"
#include "ApplePlaces.hpp"
#include "AppleState.hpp"
#include "AppleSurface.hpp"
#include "BroadcomBCM2712DisplayPort.hpp"
#include "LightColours.hpp"
#include "ColorMatrix.hpp"
#include "Compositor.hpp"
#include "IOMobileFramebuffer.hpp"
#include "KeptSurfaces.hpp"
#include "OtherPictures.hpp"
#include "PhysicalMemory.hpp"
#include "Refresh.hpp"
#include "StraightPicture.hpp"
#include "SurfaceRows.hpp"
#include "SwapPace.hpp"
#include "SwapReportSend.hpp"
#include "PortState.hpp"
#include "Swaps/KernelSide.hpp"
#include "Swaps/Painting.hpp"
#include "Swaps/Seen.hpp"
#include "Swaps/SimpleCourse.hpp"

class BroadcomBCM2712Display : public IOMobileFramebufferLegacy
{
    OSDeclareDefaultStructors(BroadcomBCM2712Display)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    // What macOS asks of a display, and has it do
    uint64_t start_hardware() override;
    uint64_t do_power_state_change_gated() override;
    uint64_t set_display_device(unsigned int device) override;
    uint64_t set_digital_out_mode(unsigned int colour, unsigned int timing) override;
    uint64_t get_dot_pitch(unsigned int *dots) override;
    uint64_t get_protection_options(unsigned long long *options) override;
    uint64_t verify_swap(IOMFBSwapIORequest *swap) override;
    uint64_t swap_layer_map(IOMFBSwapIORequest *swap, unsigned int layer) override;
    uint64_t surface_layer_map(IOMFB::AP::DisplayedData *data, unsigned int layer, IOSurface *surface) override;
    uint64_t surface_layer_unmap(IOMFB::AP::DisplayedData *data, unsigned int layer) override;
    uint64_t are_timings_enabled() const override;
    uint64_t factory_portal(void *argument, task_t task) override;
    uint64_t executeFactoryConfigurations_gated() override;
    uint64_t notify_crc_ready_gated(unsigned int crc) override;

    // The way of a swap, from Apple's queue to its end
    uint64_t swap_begin_gated() override;
    uint64_t swap_complete_gated() override;
    uint64_t dropSwap_gated(IOMFBSwapIORequest *swap, bool isShown) override;
    uint64_t clear_up_swap_queue_gated() override;
    uint64_t swapWillChangeDisplayedData(IOMFBSwapIORequest *swap) const override;

    // A program that has registered for it gets a message about each swap that has ended. The file declares swapReport, which writes them, and five methods of Apple's class that lead to it
#include "SwapReportMethods.inc"
    uint64_t notify_swap_done_gated(unsigned int swap, ::SwapInfoBlob *, unsigned int *, unsigned int) override;
    void swapReportAsked();
    void publishLostReports();

    // Colour filters, Night Shift and the system's gamma: applied by the port. One that cannot takes only those that change nothing
    uint64_t set_matrix(unsigned int place, unsigned long long const (*matrix)[3][3]) override;
    uint64_t set_block(task_t task, unsigned int type, unsigned int second, unsigned long long const *numbers, unsigned int count, unsigned char const *bytes, unsigned long size) override;
    uint64_t swap_set_color_matrix(IOMFBColorFixedMatrix *matrix, IOMFBColorMatrixFunction function, unsigned int) override;
    uint64_t set_color_filter_scale_gated(int scale) override;

    /// "Show Straight" and "Pointer Layer", for root: which way the next picture goes. "Text Console": the kernel's text again, see askForText()
    IOReturn setProperties(OSObject *properties) override;

    /// The kernel's word that the machine falls asleep or wakes: see machineSleeps()
    IOReturn callPlatformFunction(const OSSymbol *name, bool mayWait, void *a, void *b, void *c, void *d) override;

private:
    IOCommandGate *gate() const { return static_cast<IOCommandGate *>(frame::apple::display::CommandGate::read(this)); }

    /// Runs `work` with the gate closed; this thread may have closed it already
    template <class Work> void withGate(Work work)
    {
        gate()->runAction([](OSObject *, void *context, void *, void *, void *) -> IOReturn {
            (*static_cast<Work *>(context))();
            return kIOReturnSuccess;
        }, &work);
    }

    bool readArguments();
    frame::AppleState _apple{this};             ///< Power, size and dots per inch, as Apple's class and macOS see them

    /// One of WindowServer's surfaces that the port shows as it lies, from showStraight() until the port does not read it any more
    struct Straight {
        IOSurface *surface;
        IOMemoryDescriptor *memory;             ///< Prepared, so that its pages stay where they are
        bool isCounted;                         ///< Its use count is raised
        IOMemoryMap *map;                       ///< For the sums, else null
        Display::StraightPicture picture;
        uint32_t turn;                          ///< Which rows the sums take
        uint32_t swap;                          ///< The one that brought it, or 0: it had ended by then
        uint64_t sum;                           ///< When it was given to the port, and since its swap has ended as it was then
        bool isSettled;                         ///< Its swap has ended
    };

    BroadcomBCM2712DisplayPort *_port;          ///< Our provider
    BroadcomBCM2712DisplayPort::Kind _kind;
    Display::PortState _state;
    Display::Plug _plug, _newPlug;              ///< As looked at last, and room for the next look. Here and not on a stack: they are large
    Display::Monitor _monitor;                  ///< Its modes: what the monitor and the port can both do, the preferred one first
    DisplayMode _described[Display::Monitor::kMostModes];       ///< The same list for DisplayProperties.h: too large for the stack
    const char *_withoutDesktop;                ///< What kind of start without a desktop this is, for the log: macOS Recovery, or the first one behind an installation. Null in every other: Monitor::sizeToTell()
    uint32_t _widthCm;                          ///< Of the monitor, as macOS was told: 0 if nobody knows
    uint32_t _pluggings;                        ///< How many monitors have been noticed so far: PortState's number for this one
    unsigned _retries;                          ///< How often all its modes have been listed again since light() last worked
    unsigned _waits;                            ///< How often a mode was put off since then, as the monitor was not ready, though it answers
    uint64_t _anewAt;                           ///< With PortState's isPutOff: when again() is to come, in microseconds
    bool _isStopped;                            ///< Whoever still calls finds no monitor, and the port is left alone
    bool _isLive;                               ///< Apple's start() has returned true, and the end has not begun: only then a monitor is looked for
    bool _offersText;                           ///< "Text Console Supported" is in the registry
    bool _isAnnounced;                          ///< macOS has been told of a monitor, and not yet that it has gone
    IOInterruptEventSource *_events;            ///< The port has something to tell
    IOTimerEventSource *_rest, *_watch;
    IOTimerEventSource *_afterSleep;            ///< Runs only between the machine's sleep and the moment in which its picture comes back, if macOS has not had the display off

    /// One picture's memory at the port, a page, and what we know of it
    struct Side {
        Compositor::Screen screen;
        uint32_t drawings;                      ///< How often it was drawn in: which strip of it is written whether it lacks it or not
    };
    static constexpr unsigned kOthers = 2;
    Display::SwapPace _pace;                    ///< Used only with bcm2712-display-pace=1. Its memory is the property's
    OSData *_paceData;
    Side _side, _others[kOthers];               ///< Drawn in now; and with a port that has more than one those that may be shown meanwhile: see turn()
    Compositor::Held _held;                     ///< The picture given last, in ordinary memory: each new one is compared with it once, and the pages get from it what they lack
    uint64_t *_heldMemory;                      ///< First what each page lacks, then _held's pixels, then the pointer's image. Null: no memory, and each picture is painted whole
    size_t _heldWords;
    bool _holdsPicture;                         ///< What is held comes from a picture of WindowServer's since the last forgetPictures()
    uint32_t _readings;                         ///< How often a picture was read: which strip of it is read as it is mapped
    struct { Compositor::Image picture; Compositor::Strip rows; Compositor::Trust *trust; } _toCheck;     ///< What show() has to check in a cached view once the port has its page, or no trust
    KeptSurfaces _surfaces;                     ///< Pictures and pointers that WindowServer has handed over, to be read
    uint32_t _surfacesTold;                     ///< bcm2712-log: how many of them are in the log
    struct Other {
        IOSurface *surface;
        IOMemoryMap *map;                       ///< To write there, with the same type as WindowServer's own
        bool operator==(const Other &other) const { return surface == other.surface; }
    };
    Display::OtherPictures<Other> _otherPictures;       ///< Held, so that nobody else gets their memory
    bool _fills, _mayFill;                      ///< The port is one where that is done; and as long as WindowServer draws without a GPU
    bool _looksForGPU;                          ///< It has none, or that is not certain: so it is looked for again after _fillLooks pictures
    uint32_t _fillLooks;
    uint32_t _server;                           ///< Process that handed over the last swap
    uint32_t _strangers;                        ///< Pictures that were not made by it for the screen
    OSNumber *_filled, *_fillMost, *_fillForgotten;     ///< In the registry
    Display::PhysicalMemory _physical;              ///< What viewCached() may ask the kernel for

    swapparts::KernelSide _kernel;              ///< How what is in Swaps/ asks Apple's class and surfaces
    swapparts::NextSwap _next;
    swapparts::Pace _beat;                      ///< How far apart swaps end where nobody can say when the port begins a picture
    swapparts::Wanted _wanted;                  ///< What the swaps have left to be shown: the picture and the pointer
    swapparts::Seen _onScreen, _inOthers;       ///< The picture that the screen has, copied or straight; and the one that is in WindowServer's others, asked only in the dark
    swapparts::PointerSeen _pointerRead;        ///< The one whose image is in _pointerPixels
    swapparts::Painting _painting;
    swapparts::SimpleCourse _course;            ///< Without a queue
    struct Painter final : swapparts::Painter {
        BroadcomBCM2712Display *display = nullptr;
        swapparts::Drawing draw(const swapparts::Swap &swap) override { return display->drawNow(swap); }
        swapparts::Refresh awaitRefresh(swapparts::Ticks longest) override { return display->awaitRefresh(longest); }
    } _painter;
    swapparts::FirstSwaps _firstSwaps;          ///< For the log. It counts all of them
    thread_call_t _teller;                      ///< Writes those lines. Holds the display while it is pending
    static constexpr uint32_t kGPULooks = 40;   ///< So many looks at the port after the first picture, 10 s, WindowServer has had time to open the GPU
    uint32_t _gpuLooks;                         ///< Up to that
    _Atomic(bool) _asksForGPU;                  ///< For _teller: whether WindowServer has one is to be said
    uint32_t _cursorSwap;                       ///< The number of the swap that brought the pointer; 0: none yet
    bool _ordersPointers;                       ///< Where the pointer is a layer: an older swap's pointer does not take the place of a newer one's
    static constexpr uint32_t kMostOfPointer = 256;
    Compositor::Image _pointer;                 ///< Its image as it was read last, in _pointerPixels
    uint32_t _pointerWidth, _pointerHeight;
    uint32_t _pointerUses, _pointerShape;         ///< The last: another number whenever _pointerPixels has another image
    bool _isPainted;                            ///< The page that was drawn last has a pointer in it, or is no whole picture: with the pointer's next move it is drawn anew
    static constexpr unsigned kMostStraight = 4;       ///< As many as the unit has lists, and a new one
    Straight _straight[kMostStraight];
    uint32_t _straightWay;                      ///< bcm2712-display-straight: 0 not, 1 shown straight, 2 only once somebody switches it on
    bool _hasSwitches;                          ///< Set at the start
    bool _showsStraight, _usesLayer;            ///< The switches, for setProperties()
    uint32_t _filmWay, _films;                  ///< bcm2712-display-films; how many pictures of one have come since the switch
    bool _takesFilms;
    bool _isStraight;                           ///< The port shows WindowServer's picture, the one below, not a page of ours
    Display::StraightPicture _straightPicture;
    uint64_t _straightAt;                       ///< What the port was given last: WindowServer's picture at this address, or 0: a page of ours. While the next page is drawn _isStraight is false already
    bool _isLoose;                              ///< The swap that brought the picture was given up, so that WindowServer may draw in it at any time: it is copied, never shown from where it lies
    bool _hasBegun;                             ///< The port has begun a picture since the swap that is under way
    bool _sums;                                 ///< bcm2712-display-sums=1
    uint32_t _straights;                        ///< How many were shown so
    OSNumber *_ways[static_cast<uint32_t>(Display::Way::kWays)], *_unfinished, *_drawnIn, *_stillRead;
    bool _isLayered;                                    ///< The port shows a pointer over the picture by itself
    uint32_t *_pointerPixels;                   ///< In _heldMemory

    unsigned _copies;
    uint64_t _changes, _nothing, _pixels, _wholeTime, _changesTime;  ///< Copies of what changed, those of them in which nothing had, and their pixels; the time in both kinds of copies, as clock_get_uptime counts
    enum Shown : unsigned { kSwaps, kCopies, kChanges, kNothing, kPixels, kWholeTime, kChangesTime, kChecks, kDiffering, kMemoryType, kCheckTime, kWholeMost, kChangesMost, kCheckMost, kViews, kNoViews, kLowPages,
        kDarkChanges, kPlugs, kModeChanges, kModesRefused, kSwapsWhileDark, kEmptySwapsWhileLit, kSwapsOfAnotherSize, kDroppedSwaps, kOtherLayers, kNotDrawable, kPointerMoves, kLate, kNumbers };
    OSNumber *_numbers[kNumbers];               ///< The same, in the registry. From kDarkChanges to before kDroppedSwaps null if the port is as before, and kPointerMoves without a layer for the pointer
    uint32_t _refusedMatrices;                  ///< One bit for each function whose matrix was refused: said once in the log
    static constexpr uint32_t kFilterFunction = 2;      ///< Of swap_set_color_matrix(): the accessibility settings' filter
    Compositor::ColorMatrix _filter;            ///< Only with _hasFilter. This and the next with the gate closed, but for the look at _hasFilter in swap_set_color_matrix()
    bool _hasFilter;
    int _coloursOf;                             ///< Whose colours these are: the number of the WindowServer that set them, or 0
    Display::PictureColours _night;             ///< Night Shift, and below the system's gamma: both with the gate closed
    Display::SystemGamma _gamma;
    bool _saysNoGamma;                          ///< The log has it that a curve was refused
    uint64_t _filterMark;                       ///< Of the filter that is on, 0 without one: read without the gate, as the same one comes with each picture
    bool _logsAll;                              ///< The boot argument bcm2712-log: swaps and the time that copies take
    uint64_t _litAt;                            ///< When the port was lit, in microseconds, until macOS's first picture after it; else 0
    uint64_t _lastEnd;                          ///< When swaps ended last, in microseconds. Only with a queue
    swapparts::Waited _waited;                  ///< What the end of the swaps under way has waited for so far, if the port is not followed
    bool _tellsTimes;                           ///< bcm2712-display-refresh=1: WindowServer is offered the true time of each swap
    OSNumber *_reportsGivenUp, *_reportsLost;   ///< Only with it: what nobody was told, in the registry
    bool _followsPort;                          ///< A swap ends with the port's own refresh: see Refresh.hpp. With either of these two arguments
    bool _queues;                               ///< bcm2712-display-queue=1: a swap ends from _end, and nobody waits for that with the gate closed
    bool _copiesItself;                         ///< bcm2712-display-queue=2: as with 1, and the pictures are copied by the work loop's thread and not by the one that brings them
    IOInterruptEventSource *_begin;             ///< Wakes it. Only with _copiesItself
    bool _opens;                                ///< bcm2712-display-queue=3: as with 2, and with the gate open while a picture is copied. Swaps are begun by the work loop's thread alone
    bool _isCopying;                            ///< Set and cleared with the gate closed: what show() touches is the copying thread's alone. See waitForCopy()
    unsigned _waiting, _powerWaits;             ///< How many wait for the end of that; and those of them that were asked for the dark or for light
    uint32_t _pictureSwap;                      ///< The swap that brought the picture, until it has ended
    const Compositor::Image *_takenPointer;     ///< During a copy with the gate open: what pointer() has given before it, perhaps null
    bool _hasTakenPointer;
    uint32_t _current;                          ///< The swap that we have made Apple's current one
    bool _hasRead;                              ///< The last compose() has read the picture, and not only what is held of it
    bool _isOwed;                               ///< A picture was thrown away, see isPictureLost(), and is drawn once more if nothing comes
    uint64_t _owedSince;
    static constexpr uint64_t kOwed = 50'000;   ///< Microseconds
    unsigned _given;                            ///< During a copy: how many of the swaps under way the port was given before it, and have not ended
    struct Coming { uint32_t swap; uint64_t at; const void *thread; };
    static constexpr unsigned kComings = 16;
    Coming _coming[kComings];                   ///< For the record alone: swaps that have come and were not taken yet. at: 0 for none
    unsigned _comings;
    IOTimerEventSource *_end;                   ///< Runs only while a swap is under way or queued; without a queue only while one is too early
    bool _givesUp;                              ///< Apple's class ends swaps that were not shown: see prepareForGivingUp()
    bool _isUnderWay, _isEnding, _hasPicture;   ///< A swap has been given to the port and not ended; the ones under way are being ended, or the class drops one: nothing is begun then; one of them brought a picture
    /// The swaps that were given to the port in the same refresh as Apple's current one, after it. They stay in Apple's queue, where whoever waits for them finds them, until they end, in this order. Others may come before them there
    static constexpr unsigned kMostStale = 16;
    uint32_t _stale[kMostStale];                ///< The swaps that waited in Apple's queue when the pictures were forgotten last: theirs belong to what was before, and are not shown
    unsigned _stales;
    static constexpr unsigned kMostJoined = 7;
    static constexpr uint32_t kLastTimer = 2'200;  ///< Microseconds. The kernel lets a timer come up to an eighth of its time late: a short one at the end is late by little
    uint32_t _joined[kMostJoined];
    unsigned _joinedCount;
    Display::Refresh _before;                   ///< _refresh as it was before join() drew
    bool _hadBegun;                             ///< And _hasBegun
    bool _isNext;                               ///< Since then the port has begun a picture, and what join() drew was only given after that
    static constexpr unsigned kMostMissed = 50;
    unsigned _missed;                           ///< How often in a row, a millisecond apart, the port had no picture free for the next swap
    Display::Refresh _refresh;                  ///< Where the port was when it was given the picture of this swap, or when the swap came if it has none
    swapparts::Ticks _lastBegan;                ///< What refreshBegan() has said last
    uint32_t _pictureTime;                      ///< Nanoseconds from one picture to the next, from the mode's rate
    swapparts::Ticks _period;                   ///< The same as the kernel counts, never too short

    bool _readsCached;                          ///< Pictures are compared through the kernel's cached view of all memory: see viewCached()
    uint32_t _checks, _differences;             ///< Checks of a cached view, and those that found a difference
    uint32_t _unknowns;                         ///< Pictures of a format that is not known
    uint64_t _views, _noViews;                  ///< Pictures that got a cached view, and those that did not
    bool _saidOutside = false;                   ///< That pictures in a region of their own have no cached view
    uint64_t _lowPages;                         ///< Of those views, the pages in the piece that the kernel has only with lowmem=1
    uint64_t _differing, _checkTime, _wholeMost, _changesMost, _checkMost;      ///< The times as clock_get_uptime counts

    bool addEventSources();
    void ignorePort();
    static IOReturn letGo(OSObject *owner, void *, void *, void *, void *);
    static void portHasTold(OSObject *owner, IOInterruptEventSource *, int);
    static void restIsOver(OSObject *owner, IOTimerEventSource *);
    void hasRested();
    static void watchPort(OSObject *owner, IOTimerEventSource *timer);
    static constexpr uint32_t kWatchMilliseconds = 250;
    static constexpr uint32_t kSleepPatience = 400, kAwakeMilliseconds = 250;       ///< So long somebody else may be at the port before it is left lit in a sleep, in milliseconds; and from one look at the machine to the next
    static constexpr uint64_t kAlarmWake = 120'000'000;         ///< Microseconds: longer than a wake by the alarm lasts as a rule. mayShow()
    uint64_t _wokeAt;                           ///< In microseconds
    void machineSleeps();
    bool goesOff();
    void goesDark(const Display::Steps &steps);
    void machineRuns();
    void looksAwake();
    bool mayShow() const;
    static void sleepIsOver(OSObject *owner, IOTimerEventSource *);
    static IOReturn setMode(OSObject *owner, void *color, void *timing, void *, void *);

    bool publishLimits();
    DisplayPlace place() const;
    DisplayMode describe(unsigned mode) const;
    void publishHasFailed();
    bool publishMonitor();
    bool writeSetMode();
    void setRate(uint32_t rate);
    void unpublish();

    void count(Shown which);
    void look();
    void listModes();
    uint32_t textMode() const;
    void offerText();
    bool isServed() const;
    IOReturn askForText();
    IOReturn bringText(bool isFree, uint64_t &swaps);
    void leaveBlack();
    uint32_t currentMode() const;
    void run(const Display::Steps &steps);
    void lightHasFailed(bool mayPass, bool isUnanswered = false);
    IOReturn light();
    void noteFirstPicture();
    void black();
    void forgetPictures();
    void forgetPicture(swapparts::PictureKind why);
    void leaveTheirs();
    void forgetScreen();
    void noteStale();
    bool isStale(uint32_t swap) const;
    void empty();

    friend KeptSurfaces;
    void surfaceGoes(IOSurface *surface, SurfaceNotes &notes);
    KeptSurfaces::Reading readable(IOSurface *surface);
    void prepareForGivingUp(IOMFBSwapIORequest *request);
    void viewCached(IOSurface *surface, uint64_t offset, uint64_t size, SurfaceNotes &notes);
    void prepareFill();
    void fillOthers(const Display::OtherPictures<Other>::Entry &entry, const uint64_t *news);
    void followInTheDark();
    void forgetOthers();
    static bool findGPU(bool &is);
    void missGPU();
    void sayWithoutGPU();
    bool isScreenPicture(IOSurface *surface);
    bool mapOther(Display::OtherPictures<Other>::Entry &entry);
    Display::OtherPictures<Other>::Entry *noteOther(const Compositor::Image *picture);
    void tellRefusal(surface_rows::Reason reason, const surface_rows::Numbers &its);
    const Compositor::Image *imageOf(IOSurface *surface, Compositor::Image &image, bool wantsPages = false, SurfaceNotes **itsNotes = nullptr);
    void check(const Compositor::Image &picture, Compositor::Strip rows, Compositor::Trust &trust, bool opens = false);
    bool hold(Side &side, const BroadcomBCM2712DisplayPort::Picture &picture);
    void holdAll(uint32_t width, uint32_t height);
    void holdNothing();
    void isNew(const Side &side) const;
    void turn();
    void prepareStraight();
    void publishWay(OSNumber *&number, const char *name);
    bool showStraight(const Compositor::Image *cursor, bool opens);
    bool keepStraight(Straight &straight, IOSurface *surface, const Display::StraightPicture &picture);
    static uint64_t sumOf(const Straight &straight);
    void lookAt(const Straight &straight);
    void letGoStraight(Straight &straight);
    bool sweepStraight();
    void settleStraight(unsigned keeps);
    void leaveStraight(unsigned most);
    void endStraight(unsigned most, bool isLast);
    IOReturn switchTo(OSDictionary *given);
    void takeFilms(bool isWanted);
    void describeFilm(IOSurface *surface);
    static IOReturn switchWays(OSObject *owner, void *properties, void *, void *, void *);
    static IOReturn takeFilter(OSObject *owner, void *given, void *, void *, void *);
    static uint64_t markOf(const Compositor::ColorMatrix &matrix, int sender);
    static IOReturn takeNight(OSObject *owner, void *colours, void *, void *, void *);
    static IOReturn takeGamma(OSObject *owner, void *swap, void *mask, void *words, void *);
    void forgetColours();
    void forgetOldColours();
    bool putColours(const Compositor::ColorMatrix *filter, const Display::PictureColours &night, const Display::PictureColours &gamma);
    static IOReturn saveShown(OSObject *owner, void *properties, void *, void *, void *);
    void blacken();
    bool screenIsBehind() const;
    IOSurface *wantedPicture() const;
    IOSurface *wantedPointer() const;
    uint32_t compose(bool hasCursor);
    bool movePointer(const Compositor::Image *cursor, bool opens);
    bool point(const Compositor::Image *cursor);
    void noteReading(bool isWhole, bool hasPicture, uint64_t time, uint64_t news);
    const Compositor::Image *pointer();
    void show(bool cursorIsNew, bool opens = false);
    void waitForCopy();
    void openGate();
    void closeGate();
    void copyIsOver();
    void wake();
    void endGiven();
    void noteGiving(bool opens);
    void give();
    uint32_t idOfCurrent();
    bool isPictureLost();
    bool showOwed();
    void lookAgain();
    bool keepsUnknown() const;
    bool makeCurrent(swapparts::Request *request);
    [[noreturn]] static void stopForQueue();
    void showWaiting();
    swapparts::Drawing drawNow(const swapparts::Swap &swap);
    swapparts::Refresh awaitRefresh(swapparts::Ticks longest);
    uint32_t microsecondsUntil(swapparts::Ticks time) const;
    void beginSwaps();
    bool isOver();
    void waitForEnd();
    void join(unsigned news, bool isFirst);
    bool isJoined(const swapparts::Request *request) const;
    swapparts::Request *queued(uint32_t swap);
    void endSwaps(unsigned keeps = 0);
    static void refreshIsDue(OSObject *owner, IOTimerEventSource *);
    static void swapHasCome(OSObject *owner, IOInterruptEventSource *, int);
    void noteComing();
    enum News : unsigned { kNewPicture = 1, kNewPointer = 2 };
    unsigned receive(const swapparts::Swap &swap);
    static void tellOfFirstSwaps(thread_call_param_t display, thread_call_param_t);
    void writeFirstSwaps();
    void draw(unsigned news, bool opens = false);
    void noteRefresh();
    swapparts::Ticks refreshBegan();
    void tellBlank();
    int64_t microsecondsTo(uint64_t time) const;
    void beginPace(uint32_t swap, uint32_t updates);
    static uint64_t now();

#ifdef COUNT_REFUSALS                           // For a test, never in a kext for use
#include "../build/display-refusals/Refusals.inc"
#endif
};

#endif /* BroadcomBCM2712Display_hpp */
