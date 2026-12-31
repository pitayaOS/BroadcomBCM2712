// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Tells programs that a swap has been shown.
//
// WindowServer hands a display its pictures as "swaps". A program can ask to be
// told of each one that has ended: its number, when it appeared, how long after
// the one before, for when it was wanted, and its flags. The program sets a mask
// with one bit for each value it wants.
//
// One SwapReport belongs to one display object and lies inside it. It allocates
// nothing and needs no cleaning up. This file needs no kernel header, so the
// tests on a Mac run the very same code. SwapReportMethods.inc connects it to a
// subclass of Apple's IOMobileFramebufferLegacy.
//
// Threads: swapEnded, tell and setMask are called with the display's gate
// closed, which keeps them apart. offer comes from any thread, also from several
// at once. The two counts can be read from any thread.
//
// The facts about Apple's side come from the disassembly of two kexts in the
// Kernel Debug Kit for macOS 26.5 (25F71), IOMobileGraphicsFamily ("Family") and
// AppleParavirtGPUIOGPUFamily ("Paravirt"), and from the sources of XNU. 27.3.1 does
// the same at other addresses.

#pragma once

#include "SwapReportLayout.hpp"

#include <stddef.h>
#include <stdint.h>

namespace swap_report {

// Apple's IOReturn codes, without the sign: the methods return 64 bits, and a
// negative int would fill the upper half with ones.
constexpr uint32_t kDone = 0;
constexpr uint32_t kBadArgument = 0xe00002c2;
constexpr uint32_t kUnsupported = 0xe00002c7;

// The notification type for swap information (Paravirt 0xc8c4).
constexpr uint32_t kSwapInformation = 3;

// The values a program can ask for. The place in the list is the bit in the mask.
// The receiving programs are Apple's, so names and order must stay as they are
// (Paravirt, table at 0x2c188). The unused rest of each name is zeros.
constexpr size_t kNameSize = 64;
constexpr uint32_t kValueCount = 5;
constexpr char kValueNames[kValueCount][kNameSize] = {
    "Presentation_time",
    "Presentation_delta",
    "Requested_presentation",
    "Flags",
    "CA_mode",
};

// With this bit in the mask each value takes two words, low half first
// (Paravirt 0xc9d4 to 0xc9f8).
constexpr uint32_t kSplitValues = 1u << 31;

// Mask, number, and every value in two words.
constexpr uint32_t kMostWords = 2 + 2 * kValueCount;

// What there is to tell about one swap. Copies only: the swap request is released
// right after we hear of it, and a program may leave before it is told.
struct SwapRecord {
    uint64_t refreshTime = 0;
    uint64_t wantedTime = 0;
    uint32_t flags = 0;
    uint32_t number = 0;
};

struct Message {
    uint64_t words[kMostWords] = {};
    uint32_t count = 0;

    void add(uint64_t word) { words[count++] = word; }
};

class SwapReport {
public:
    // How many records wait while the class asks us to tell later. Usually two
    // swaps end with one refresh, a picture and a move of the pointer. A wait from
    // one refresh to the next, both included, therefore needs four. Eight leaves
    // the same again for a refresh or two more. It is not larger because all of
    // them may go out to every program in one call, with the gate closed.
    static constexpr uint32_t kRoom = 8;

    // Whether the refresh times are true ones. Call it before the class starts, or
    // not at all, which means no. Untrue times are not offered to anybody.
    void setTimesAreTrue(bool yes) { timesAreTrue_ = yes; }

    // Records given up because there was no room for them.
    uint64_t recordsGivenUp() const { return __atomic_load_n(&recordsGivenUp_, __ATOMIC_RELAXED); }

    // Messages that the kernel did not take, one for each program that missed one.
    uint64_t messagesLost() const { return __atomic_load_n(&messagesLost_, __ATOMIC_RELAXED); }

    // Answers which value has this index. The first call for this display also calls
    // firstAsked(), once, on the asking thread and before the answer is given.
    template <typename FirstAsked>
    uint32_t offer(uint32_t index, uint32_t *count, char (*name)[kNameSize], uint32_t *way,
                   FirstAsked &&firstAsked)
    {
        if (!__atomic_exchange_n(&asked_, true, __ATOMIC_RELAXED))
            firstAsked();

        if (!timesAreTrue_)
            return kUnsupported;
        if (index >= kValueCount)
            return kBadArgument;

        if (count != nullptr)
            *count = kValueCount;
        if (name != nullptr) {
            for (size_t i = 0; i < kNameSize; ++i)
                (*name)[i] = kValueNames[index][i];
        }
        if (way != nullptr)
            *way = 0;  // Messages to the program's port, not Apple's shared queue.
        return kDone;
    }

    // The class asks this when a program registers, and notes where to send its
    // messages only if the answer is 0 (Family 0x26fbc). With 1, the class's own
    // answer, a program that registers without asking what is offered gets nothing.
    uint32_t sharedQueueAnswer() const { return timesAreTrue_ ? 0 : 1; }

    uint32_t setMask(uint32_t type, void *request, uint32_t mask)
    {
        if (request == nullptr || type != kSwapInformation)
            return kBadArgument;
        store(request, kMask, mask);
        return kDone;
    }

    // The framebuffer's current swap has ended. tellAll(record) must call tell() for
    // every registered program before it returns.
    template <typename TellAll>
    uint32_t swapEnded(const void *framebuffer, uint32_t number, TellAll &&tellAll)
    {
        const void *swap = load(framebuffer, kCurrentSwap);
        if (swap == nullptr || load(swap, kSwapStatus) != 0)
            return kUnsupported;

        // The refresh time is read here and nowhere else. It can change while we
        // are still telling, and all programs must get the same one.
        SwapRecord record;
        record.refreshTime = load(framebuffer, kRefreshTime);
        record.wantedTime = load(swap, kWantedTime);
        record.flags = load(swap, kSwapFlags);
        record.number = number;

        if (load(framebuffer, kTellLater) != 0) {
            keep(record);
            return kDone;
        }

        SwapRecord earlier;
        while (takeOldest(earlier))
            tellAll(earlier);
        tellAll(record);
        return kDone;
    }

    // Tells one program of one swap. send(reference, words, count) hands the message
    // to the kernel and returns its answer.
    template <typename Send>
    uint32_t tell(void *request, const SwapRecord *record, Send &&send)
    {
        if (request == nullptr || record == nullptr)
            return kBadArgument;

        Message message = compose(*record, load(request, kMask), load(request, kTimeToldLast));

        // Remembered whether or not the message arrives, as Apple does.
        store(request, kTimeToldLast, record->refreshTime);

        uint32_t answer = send(place(request, kReplyReference), message.words, message.count);
        if (answer != kDone)
            countOne(messagesLost_);
        return answer;
    }

private:
    static Message compose(const SwapRecord &record, uint32_t mask, uint64_t timeToldLast)
    {
        // The class can set its time back to 0. The time between two pictures is
        // then unknown, and 0 does less harm than a huge number from below zero.
        uint64_t sinceLast = 0;
        if (record.refreshTime > timeToldLast)
            sinceLast = record.refreshTime - timeToldLast;

        const uint64_t values[kValueCount] = {
            record.refreshTime,
            sinceLast,
            record.wantedTime,
            record.flags,
            0,  // CA_mode is always 0 in Apple's driver too (Paravirt 0xcacc).
        };

        Message message;
        message.add(mask);
        message.add(record.number);
        for (uint32_t bit = 0; bit < kValueCount; ++bit) {
            if ((mask & (1u << bit)) == 0)
                continue;
            if ((mask & kSplitValues) != 0) {
                message.add(values[bit] & 0xffffffff);
                message.add(values[bit] >> 32);
            } else {
                message.add(values[bit]);
            }
        }
        return message;
    }

    void keep(const SwapRecord &record)
    {
        if (keptCount_ == kRoom) {
            // The newest times help a program's clock most, so the oldest goes.
            SwapRecord givenUp;
            takeOldest(givenUp);
            countOne(recordsGivenUp_);
        }
        kept_[(oldest_ + keptCount_) % kRoom] = record;
        ++keptCount_;
    }

    bool takeOldest(SwapRecord &record)
    {
        if (keptCount_ == 0)
            return false;
        record = kept_[oldest_];
        oldest_ = (oldest_ + 1) % kRoom;
        --keptCount_;
        return true;
    }

    static void countOne(uint64_t &count) { __atomic_fetch_add(&count, 1, __ATOMIC_RELAXED); }

    SwapRecord kept_[kRoom];
    uint32_t oldest_ = 0;
    uint32_t keptCount_ = 0;

    // These never wrap. One rises by at most 1 for each swap, the other by at most 1
    // for each message, and at a thousand million a second 64 bits last 584 years.
    uint64_t recordsGivenUp_ = 0;
    uint64_t messagesLost_ = 0;
    static_assert(sizeof(recordsGivenUp_) == 8 && sizeof(messagesLost_) == 8);

    bool timesAreTrue_ = false;
    bool asked_ = false;
};

// Nothing calls us when a display goes, so there must be nothing to clean up.
static_assert(__is_trivially_destructible(SwapReport));

}  // namespace swap_report
