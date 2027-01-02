//
//  Pause.hpp
//  BroadcomBCM2712PCIe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Nobody looks at the link while the computer sleeps. No kernel dependencies, for the unit tests.
//
//  For the sleep the drive is put into PCI Express's state D3, and taken out of it after. For 10 ms after each of the two it must not be asked anything, by the standard, and the link has errors of its own then. The look that comes
//  each second would fall into that now and then; six looks with an error among 60 and the link is slowed down for nothing. So there is none from before the first driver goes to sleep until the last one is awake.
//
//  Two threads meet here: the one that looks, and the kernel's, which brings the news. Neither holds a lock of the other's.
//

#ifndef Pause_hpp
#define Pause_hpp

#include <stdint.h>

namespace PCIe {

enum class News : uint8_t { none, sleeps, isAwake };

/// What the kernel tells of a change of what the computer can do. `will`: it is going to change, so this comes before any driver sleeps; `did`: it has changed, so this comes when all are awake. `from` and `to`: whether the
/// processors run. That is so for a wake with a dark screen, too, of which the older messages do not always tell
constexpr News newsOf(bool will, bool did, bool from, bool to) { return will && from && !to ? News::sleeps : did && !from && to ? News::isAwake : News::none; }

class Pause {
public:
    /// By who wants to look, always the same thread. False: not now. After true comes leave()
    bool enter()
    {
        __atomic_store_n(&_isIn, true, __ATOMIC_SEQ_CST);               // first this, then the question: begin() does it the other way round, so one of the two sees the other
        if (__atomic_load_n(&_isOn, __ATOMIC_SEQ_CST)) {
            leave();
            return false;
        }
        return true;
    }
    void leave() { __atomic_store_n(&_isIn, false, __ATOMIC_SEQ_CST); }
    /// Once after each pause, between enter() and leave(): what was counted before it does not count any more
    bool isOver() { return __atomic_exchange_n(&_wasOn, false, __ATOMIC_SEQ_CST); }

    /// By who brings the news. After this nobody begins to look; who had begun before is there until isBusy() is false
    void begin()
    {
        __atomic_store_n(&_wasOn, true, __ATOMIC_SEQ_CST);
        __atomic_store_n(&_isOn, true, __ATOMIC_SEQ_CST);
    }
    bool isBusy() const { return __atomic_load_n(&_isIn, __ATOMIC_SEQ_CST); }
    void end() { __atomic_store_n(&_isOn, false, __ATOMIC_SEQ_CST); }

private:
    bool _isOn = false, _wasOn = false, _isIn = false;
};

} // namespace PCIe

#endif /* Pause_hpp */
