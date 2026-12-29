//
//  PlugThread.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Watches both ports' plugs (PlugRounds.hpp) on a thread of its own, as the firmware takes some 10 ms for each clock that it is asked for, and nobody should wait for that with the framebuffer's gate closed.
//  It says what it sees, in the log and in the registry. If the port is one of ours, HotPlug.hpp decides what becomes of it. bcm2712-display-plug=0 leaves the thread out.
//
//  | Property of the framebuffer's provider | |
//  |---|---|
//  | `Monitor at HDMI 0`, `Monitor at HDMI 1` | Whether one is there, as macOS would be told |
//  | `Gone at HDMI n`, `Come at HDMI n`, `Gaps at HDMI n` | How often, since the start |
//
//  The device tree's node can have `plug-memory`, two 64 bit numbers: address and length of a piece of memory in place of the registers and the firmware's answers, laid out as in struct Invented. For tests in QEMU.
//  With `display-blocks`, too, which is BroadcomBCM2712HdmiPort's, only the lines, the clocks and the EDID are there, and the rest is in those blocks. With a port of ours there must be both or neither.
//

#ifndef PlugThread_hpp
#define PlugThread_hpp

#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <kern/thread.h>
#include "BroadcomBCM2712HdmiPort.hpp"
#include "PlugPull.hpp"
#include "PlugRounds.hpp"

class PlugThread
{
public:
    /// `service` shows the properties, and is held as long as the thread runs. `ports`: those of ours, in any order, or null; none is read while it is switched. `mayGoAndCome`: and what becomes of their monitors is decided here
    bool start(IOService *service, IOService *provider, BroadcomBCM2712HdmiPort *const (&ports)[2], bool mayGoAndCome);
    /// Once, before `service` goes: the thread ends at its next round
    void stop() { __c11_atomic_store(&_isOver, true, __ATOMIC_RELEASE); }
    /// After a start that failed, or from the last release: nothing is under way
    void free();

    // For PlugRounds
    bool clock(uint32_t number, uint32_t &hertz);
    uint32_t read(Display::PlugPlace place);
    void acknowledge(uint32_t lines);
    /// The Pi's watchdog for the stretch in between: if a read never comes back the Pi starts anew after 15 s. At once: false if somebody else has it
    bool enter();
    void leave();
    void wait(uint32_t milliseconds) { IOSleep(milliseconds); }
    void tell(uint32_t port, Display::PlugWatch::Event event, uint32_t lasted);
    void atOff(uint32_t port, bool hasCome, bool isGone);

private:
    struct Window { uint64_t address; uint32_t size; };
    static constexpr Window kWindows[] = { { 0x107d510600, 0x10 }, { 0x107c700000, 0x10 }, { 0x107c580100, 0x44 }, { 0x107c7015c8, 0x4 }, { 0x107c7065c8, 0x4 } };
    struct Place { uint32_t window, offset; };
    static constexpr Place kPlaces[] = { { 0, 0x0 }, { 0, 0xc }, { 1, 0x8 }, { 2, 0x0 }, { 2, 0x40 }, { 3, 0x0 }, { 4, 0x0 } };     ///< In the order of Display::PlugPlace
    static constexpr Place kAcknowledge = { 0, 0x8 };
    static constexpr uint32_t kFirst = 5'000, kLeast = 1;                   ///< Milliseconds: before the first round; the kernel sleeps at least so long
    static constexpr bool isAt(Place place, uint64_t address) { return kWindows[place.window].address + place.offset == address && place.offset + 4 <= kWindows[place.window].size; }
    static constexpr bool areAll()
    {
        for (uint32_t i = 0; i < 7; i++) {
            if (!isAt(kPlaces[i], Display::kPlugAddresses[i])) {
                return false;
            }
        }
        return isAt(kAcknowledge, Display::kPlugAcknowledge);
    }

    /// Offsets in the invented board's memory: the clocks 13, 14 and 16; 0 if no clock is answered for; the seven places; the lines acknowledged last, and how often; what the thread says, for the test; for each port how many bytes the EDID of its monitor has, 0 if nobody answers, and it
    struct Invented { static constexpr uint32_t kClocks = 0x0, kAnswers = 0xc, kPlaces = 0x10, kAcknowledged = 0x30, kAcknowledges = 0x34, kRounds = 0xc8, kEDID = 0x100, kEach = 0x204, kSize = 0x600; };

    enum Count : uint32_t { kGone, kCome, kGaps, kCounts };
    IOService *_service;
    /// A port of ours, for HotPlug
    struct Side {
        PlugThread *thread;
        BroadcomBCM2712HdmiPort *port;                                      ///< Or null
        uint32_t switchings;
        Display::Judged readEDID() { return thread->readEDID(*port); }
        void unplug() { port->unplug(); }
        void plug(bool isAsRead) { port->plug(isAsRead); }
        bool saysMore() { return port->saysMore(); }
    } _sides[2];                                                            ///< By the port's number
    BroadcomBCM2712PortPair *_pair;                                         ///< Theirs, or null: its lock is held while anything is read
    bool _mayGoAndCome, _hasRead;                                           ///< _hot decides; an EDID was read in this round, and one is enough, as the lock is held meanwhile
    uint64_t _now;                                                          ///< When this round began, in milliseconds
    IOMemoryMap *_windows[5], *_invented;                                   ///< In a test the first is null, and the others are if they are invented, too
    thread_t _thread;
    _Atomic(bool) _isOver;
    IOService *_watchdog;                                                   ///< whatever watchdog there is (GuardCalls.h). Without its guard nothing is read, but in a test
    const OSSymbol *_guard;
    bool _isArmed, _saysUnarmed;
    uint32_t _seen[2];                                                      ///< The port's switchings when it was said last that its bit is read
    static constexpr uint32_t kLimit = 15'000, kGuardComes = 60;            ///< Milliseconds; seconds: until the watchdog's driver is there
    uint32_t _counts[2][kCounts], _rounds;
    Display::PlugPull _pull;                                                ///< bcm2712-display-pull=1: monitors that are pulled out without a hand
    Display::PlugRounds<PlugThread> _plugs { *this };
    Display::HotPlug<Side> _hot[2] = { Display::HotPlug<Side>(_sides[0], true), Display::HotPlug<Side>(_sides[1], true) };         ///< Only asked if _mayGoAndCome and there is that port. In, but for watch()'s first look

    static void run(void *self, wait_result_t);
    void letGo();
    void watch();
    bool findWatchdog();
    IOReturn arm(uint32_t milliseconds);
    void announces();
    Display::PlugWatch::Seen switchOff(uint32_t port);
    bool isHot(uint32_t port) const { return _mayGoAndCome && _sides[port].port != nullptr; }
    Display::Judged readEDID(BroadcomBCM2712HdmiPort &port);
    void show(uint32_t port);
    static IOMemoryMap *map(uint64_t address, uint64_t size);
    static volatile uint32_t &word(IOMemoryMap *map, uint32_t offset) { return *reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress() + offset); }
    static uint64_t now();
};

#endif /* PlugThread_hpp */
