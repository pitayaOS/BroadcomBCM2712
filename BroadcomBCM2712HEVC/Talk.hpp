//
//  Talk.hpp
//  What the kext believes of its helper process (Wire.h): which message is on its way, whose its memory is, and which answer counts. No IOKit, no lock and no
//  clock, so that it can be tried in an ordinary process; the caller holds its lock.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  One message at a time. The memory of a message is the helper's from the moment it takes it until it calls again, also if the message was given up in between:
//  so the kext never writes where the helper reads. An answer counts once, for the newest message, while that is open. A helper that does not call again gets
//  nothing more, and the kext ends it.
//
#pragma once
#include <stdint.h>

namespace BroadcomBCM2712HEVC {

class Talk {
public:
    enum class Call {
        waits,                                          // no answer was given, or none was needed
        check,                                          // the number of the open message: the caller copies the answer, looks at the copy, and says ended()
        notAsked,                                       // an answer to a message that was not sent or not taken, or from somebody who is not the helper
        late                                            // a second answer, or one to a message that was given up
    };
    enum class End : uint32_t { none, good, bad, late, gone };

    /// A process becomes the helper. False if there is one
    bool attach(const void *who) {
        if (fHelper || !who) return false;
        fHelper = who;
        fDismissed = false;
        return true;
    }
    /// It has gone, however. An open message ends as `gone`
    void detach(const void *who) {
        if (!isHelper(who)) return;
        fHelper = nullptr;
        fHeld = fDismissed = false;
        fDiedOfIt = fState == kTaken;
        if (isOpen()) ended(End::gone);
    }
    /// It was told to die, and has not gone yet: nothing more is sent to it, and nobody else can take its place before it has
    void dismiss() { fDismissed = fHelper != nullptr; }

    bool isHelper(const void *who) const { return who && who == fHelper; }
    bool hasHelper() const { return fHelper && !fDismissed; }
    /// If the newest message ended as `gone`: whether the helper had taken it. Then it may have died of it, and so may the next one
    bool diedOfIt() const { return fDiedOfIt; }
    bool isOpen() const { return fState == kSent || fState == kTaken; }
    bool isWaitingToBeTaken() const { return fState == kSent; }
    /// The caller may write into the message's memory, and then send()
    bool canSend() const { return hasHelper() && !fHeld && !isOpen(); }
    End end() const { return fEnd; }                    // of the newest message
    uint64_t number() const { return fNumber; }
    uint32_t length() const { return fLength; }

    /// The number of the new message, never 0 and never one that was; 0 if none can be sent
    uint64_t send(uint32_t length) {
        if (!canSend()) return 0;
        fState = kSent;
        fEnd = End::none;
        fDiedOfIt = false;
        fLength = length;
        return ++fNumber;
    }
    /// The helper takes the message, once
    bool take(const void *who) {
        if (!isHelper(who) || fState != kSent) return false;
        fState = kTaken;
        fHeld = true;
        return true;
    }
    /// The helper calls: it has let go of the memory, and may answer message `answered` (0: none). After `check` the caller says ended(good) or ended(bad)
    Call called(const void *who, uint64_t answered) {
        if (!isHelper(who)) return Call::notAsked;
        fHeld = false;
        if (fState == kTaken) {
            if (answered == fNumber) return Call::check;
            ended(End::bad);                            // it had the message and answers another, or none
            return answered ? Call::notAsked : Call::waits;
        }
        if (!answered) return Call::waits;
        return answered < fNumber || (answered == fNumber && fState == kEnded) ? Call::late : Call::notAsked;
    }
    void ended(End how) {
        fState = kEnded;
        fEnd = how;
    }
    /// Time is over. If the helper has the message, it keeps the memory
    void giveUp() { if (isOpen()) ended(End::late); }

private:
    enum State : uint32_t { kFree, kSent, kTaken, kEnded };
    const void *fHelper = nullptr;
    State fState = kFree;
    End fEnd = End::none;
    bool fDismissed = false, fDiedOfIt = false;
    bool fHeld = false;                                 // the memory of a message is the helper's
    uint64_t fNumber = 0;
    uint32_t fLength = 0;
};

}  // namespace BroadcomBCM2712HEVC
