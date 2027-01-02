//
//  BroadcomBCM2712PortPair.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What both HDMI ports share, for the ports that we drive ourselves: one lock and one clock.
//
//  **The lock.** Each port has a framebuffer with a work loop of its own, and the thread that watches the plugs is a third. All three change or read what belongs to both: the word with the hold bits (dvp +0x8), the
//  pins of the monitors' wires, the clock, and the row buffer, where a port chooses its place by looking at the other one's. A port that is read while it is held can hang the bus. So whoever switches a port, uses
//  the wires or reads a port that is not surely on holds this lock; pictures in turn do not need it. It is taken after a framebuffer's gate and before a port's own _lock.
//
//  **The clock** (13, the HDMI blocks' own) has to suit the faster of the two. It is asked for what the greater need is, as in the recordings with both ports on.
//

#ifndef BroadcomBCM2712PortPair_hpp
#define BroadcomBCM2712PortPair_hpp

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <kern/thread.h>
#include <libkern/c++/OSObject.h>

class BroadcomBCM2712PortPair : public OSObject
{
    OSDeclareDefaultStructors(BroadcomBCM2712PortPair)

public:
    static BroadcomBCM2712PortPair *make();
    void free() override;

    void lock() { IOLockLock(_lock); holds(current_thread()); }
    /// Not taken if somebody has it: for a look that can wait until next time
    bool tryLock();
    void unlock() { holds(nullptr); IOLockUnlock(_lock); }
    /// Whether this thread has it. Asked without the lock, too: nobody but this thread itself writes its own number there
    bool isMine() const { return __atomic_load_n(&_holder, __ATOMIC_RELAXED) == current_thread(); }

    // With the lock
    /// Hertz of clock 13 without which this port does not run; 0 if it is off
    void needs(uint32_t port, uint32_t hertz) { _needs[port] = hertz; }
    /// What to ask for, if this port wants so much
    uint32_t clockFor(uint32_t port, uint32_t hertz) const { return hertz > _needs[1 - port] ? hertz : _needs[1 - port]; }

    // A kernel may not let the clock be set. Then it is as it is measured, and modes that it is enough for go on: no port stays dark for that
    void clockWasSet() { _isRefused = false; }
    /// `least`: what the firmware's mode needs. If not even that is there, or nobody says, the refusal may pass, and no mode is ruled out for it
    void clockWasRefused(uint32_t runsAt, uint32_t least) { _runsAt = runsAt; _isRefused = isEnough(runsAt, least); }
    /// Another monitor has come: it is asked for once more
    void clockIsAskedAgain() { _isRefused = false; }
    /// Whether a mode that needs so much can be lit, as far as is known
    bool canHave(uint32_t hertz) const { return !_isRefused || isEnough(_runsAt, hertz); }
    /// blockClock() asks for a hundredth more than the mode has, and what is measured is never quite even
    static constexpr bool isEnough(uint32_t runsAt, uint32_t hertz) { return runsAt / 100 * 102 >= hertz; }

private:
    void holds(const void *thread) { __atomic_store_n(&_holder, thread, __ATOMIC_RELAXED); }

    IOLock *_lock;
    const void *_holder;                            ///< The thread that holds it: see isMine()
    uint32_t _needs[2];
    volatile uint32_t _runsAt;                      ///< Hertz of the clock when it was refused last
    volatile bool _isRefused;                       ///< And modes that need more are ruled out
};

#endif /* BroadcomBCM2712PortPair_hpp */
