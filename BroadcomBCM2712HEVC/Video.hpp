//
//  Video.hpp
//  BroadcomBCM2712HEVC
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The way of the programs' films to the decoder. VideoToolbox believes that it runs in a guest, with video decoders in the host, if there is a service of the
//  class AppleVideoToolboxParavirtualizationDriver; it then sends that service each HEVC film that a program plays, frame by frame, and takes the pictures back in
//  surfaces of its own. The messages are those of macOS 26.5 (Messages.h reads and writes them). Apple does not document them, and they can change with any
//  version of macOS. Their order, the time limits and the programs' habits are as we saw them in macOS 26.5.
//
//  Both classes must have the names that Apple's have: VideoToolbox looks for the first, sandbox profiles allow the second. Apple's own kext with these names
//  matches a virtio device, which a Raspberry Pi does not have. It was not in the kernel collections with which this was tried.
//
//  One frame: `dfrm` comes with the coded bytes, which are copied once and given to the decoder's thread (BroadcomBCM2712HEVC.hpp). When the thread knows that the frame
//  gives a picture, it asks the program for a surface (`Dbuf`); when the picture is in it, the program is told (`Demt`). A frame without a picture, or one
//  that failed, is told the same way. Nothing here waits: every call returns at once, and what comes later comes from the thread or from a timer.
//

#ifndef Video_hpp
#define Video_hpp

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODataQueueShared.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOSharedDataQueue.h>
#include <IOKit/IOUserClient.h>
#include <kern/thread_call.h>
#include "Messages.h"
#include "Atoms.hpp"
#include "BroadcomBCM2712HEVC.hpp"

enum Counter : uint32_t {
    kFirstOther = 16,                               ///< before it: one for each type of message, as in kTypes
    kClientsMade, kClientsClosed, kClientsUnused, kRequests, kReplies, kRefused, kWaited, kOverflowed, kNotifiedAgain, kWrongCaller, kTooLate,
    kGivenUp, kHastened, kStartsGivenUp, kCounters
};

class AppleVideoToolboxParavirtualizationDriver : public IOService
{
    OSDeclareDefaultStructors(AppleVideoToolboxParavirtualizationDriver)

public:
    bool start(IOService *provider) override;
    bool serializeProperties(OSSerialize *serialize) const override;

    BroadcomBCM2712HEVCDriver *owner;                       ///< its provider, which stays as long as this
    void count(uint32_t counter) { OSIncrementAtomic(&counters[counter]); }
    /// A fault that may be told: the first 16
    bool mayLog() { return OSIncrementAtomic(&logged) < 16; }

private:
    SInt32 counters[kCounters], logged;
};

/// Apple's queue, with a second notification for what a process has left in it. Memory that a program has as well:
/// aligned pieces of at most eight bytes, and each byte is read once, as the program may change it meanwhile.
class BroadcomBCM2712HEVCQueue : public IOSharedDataQueue
{
    OSDeclareDefaultStructors(BroadcomBCM2712HEVCQueue)

public:
    static BroadcomBCM2712HEVCQueue *make(UInt32 size);
    Boolean enqueue(void *data, UInt32 size) override;
    bool empty() const { return dataQueue->head == dataQueue->tail; }
    UInt32 head() const { return dataQueue->head; }
    void notifyAgain() { sendDataAvailableNotification(); }
};

/// One process
class AppleVideoToolboxParavirtualizationUserClient : public IOUserClient
{
    OSDeclareDefaultStructors(AppleVideoToolboxParavirtualizationUserClient)

public:
    using IOUserClient::initWithTask;
    using IOUserClient::registerNotificationPort;
    bool initWithTask(task_t owner, void *securityToken, UInt32 type, OSDictionary *properties) override;
    bool start(IOService *provider) override;
    void free() override;
    IOReturn clientClose() override;
    IOReturn registerNotificationPort(mach_port_t port, UInt32 type, io_user_reference_t reference) override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *dispatch, OSObject *target,
                            void *reference) override;

    // For the decoder's thread, which holds no lock of the driver's when it calls. `uuid` names the decoder of the program, `ours` the frame.
    enum class Surface { gone, notYet, there };
    /// The answer to a film's start. stream: what it has on the decoder, or nothing if it is not ours. True: the session has the stream now
    bool started(const uint8_t *uuid, uint64_t request, Stream *stream, uint32_t width, uint32_t height, uint32_t format);
    /// Is somebody still waiting for this frame?
    bool working(const uint8_t *uuid, uint64_t ours);
    bool starting(const uint8_t *uuid, uint64_t request);      ///< whether somebody still waits for this start
    /// It gives a picture: the program is asked for a surface. False: the program wants this frame decoded and not shown, or waits for it no more
    bool wantsSurface(const uint8_t *uuid, uint64_t ours);
    /// The picture is decoded. there: `surface` is the caller's, retained, and `picture` the program's name for it. notYet: show() of the driver will tell
    Surface take(const uint8_t *uuid, uint64_t ours, IOSurface *&surface, uint8_t picture[16]);
    /// The frame is over
    void done(const uint8_t *uuid, uint64_t ours, Result result, const uint8_t *picture);

private:
    enum : uint32_t { kFrames = 128, kStartedSessions = 8, kGuests = 1024, kSessions = 16, kWaiting = 64, kQueueSize = 0x8014, kLargestBuffer = 0xa00000,
                      kCopied = 16384, kLongestStart = 0x110000, kBin = 16 };
    static constexpr uint32_t kLongestSample = kWireMostData + 0x10000;       ///< a frame's sample buffer: its coded bytes, and what VideoToolbox puts around them
    static constexpr uint32_t kPieceRoom = 0x200000;

    struct Frame {
        enum State : uint32_t { kFree, kWaiting, kWantsSurface, kEmitted } state;
        bool asynchronous, replied;
        bool hasSurface, decoded;                   ///< while it wants a surface: it has come; the picture is ready and waits for it
        bool quiet;                                 ///< the program wants it decoded and not shown (kVTDecodeFrame_DoNotOutputFrame), as players do after a jump
        uint64_t number, request;                   ///< of the process: the frame, and the identifier of the request
        uint64_t ours;                              ///< identifier of our last message about it; before that, its name for the decoder's thread
        uint64_t began, since;                      ///< ms: when it came, and when `ours` was sent
        uint8_t picture[16];                        ///< the process's name for its buffer
        IOSurface *surface;                         ///< retained, from when it came until the thread takes it
    };
    struct Session {
        bool starting, started, ended, inPieces, invalidating;
        uint32_t width, height;                     ///< as the program's description of the film has them
        uint32_t pieceFlags;
        bool entered;                               ///< a jump came with a frame that was not taken: it counts for the next
        uint32_t lost;                              ///< what was in frames that were not taken (Lost.h): the next one says it
        uint8_t lengthSize;                         ///< of the film's units, from its record
        BroadcomBCM2712HEVC::Atoms::Time last;              ///< when the last frame is to be decoded
        uint64_t pieceNumber, startRequest, startSince, invalidate, invalidateSince;
        uint8_t *gathered;                          ///< the sample buffer of a frame that comes in pieces
        uint32_t gatheredBytes, gatheredRoom;
        Stream *stream;                             ///< the film on the decoder, from its start to the session's end
        Frame frames[kFrames];
    };
    /// Whatever in the process has registered a UUID; a decoder has a session.
    struct Guest {
        Guest *next;
        uint8_t uuid[16];
        Session *session;
    };
    /// What a call has brought and somebody may take over; what is left is given back when the lock is
    struct Brought {
        uint8_t *copy;                              ///< of the message, IOMallocData
        uint32_t size;
        IOSurface *surface;                         ///< retained
        Session *fresh;
    };

    // IOKit's lock is not enough: clientClose() can come without it. Inside this one there is nothing that sleeps for long: no copying from the process's
    // buffer, no surface is looked up or let go, no log.
    IOLock *lock;
    task_t task;                                    ///< not retained: only used while it is current_task()
    bool closed;
    AppleVideoToolboxParavirtualizationDriver *driver;
    BroadcomBCM2712HEVCDriver *owner;
    BroadcomBCM2712HEVCQueue *queue;
    IOMemoryDescriptor *queueMemory;
    IOMemoryMap *queueMap;
    IOBufferMemoryDescriptor *buffer;
    IOMemoryMap *bufferInTask, *bufferInKernel;
    uint32_t bufferSize;
    mach_port_t port;
    Guest *guests;
    uint32_t guestCount;
    OSArray *waiting;                               ///< messages that did not fit into the queue
    uint32_t lastHead, sameHead;
    uint64_t nextIdentifier;
    int pid;
    char name[32];
    uint32_t seen[kFirstOther + 1];
    const char *trouble;                            ///< for the log, once the lock is given back
    IOSurface *bin[kBin];                           ///< surfaces to let go of, once the lock is given back
    uint32_t binCount;
    thread_call_t reminder;                         ///< for replies that cannot wait any longer, and frames for which nothing comes
    bool reminding;                                 ///< it is set, and keeps this client

    IOReturn enter();
    void leave();
    IOReturn setBuffer(IOExternalMethodArguments *arguments);
    IOReturn addGuest(const uint8_t *uuid);
    IOReturn removeGuest(const uint8_t *uuid);
    IOReturn send(IOExternalMethodArguments *arguments);
    IOReturn drained();

    // With the lock held
    Guest *find(const uint8_t *uuid) const;
    void moveWaiting();
    bool put(const MessageOut &message);
    IOReturn reply(const MessageOut &message);
    IOReturn handle(const MessageIn &message, Brought &brought);
    IOReturn handleSession(Guest &guest, const MessageIn &message, Brought &brought, uint64_t now);
    IOReturn startSession(Guest &guest, const MessageIn &message, Brought &brought, uint64_t now);
    IOReturn gather(Session &session, const MessageIn &message, bool first);
    IOReturn addFrame(Guest &guest, const MessageIn &message, Brought &brought, uint64_t now);
    void handleAnswer(Guest &guest, const MessageIn &message, Brought &brought);
    void emit(Guest &guest, Frame &frame, Result result, const uint8_t *picture, uint64_t now);
    void fail(Guest &guest, Frame &frame, uint64_t now);
    void replyToFrame(Guest &guest, Frame &frame, uint64_t now);
    void remindAt(uint64_t when);
    void tooLate();
    void finish(Guest &guest, Frame &frame, uint64_t now);
    void giveUp(uint64_t now);
    void toss(IOSurface *surface);
    static Frame *findFrame(Session *session, uint64_t ours, Frame::State state);
    Frame *frameOf(const uint8_t *uuid, uint64_t ours, Guest *&guest) const;

    // Without the lock
    void drop(Session *session);
    void drop(Guest *guest);
    void remind();

    static const IOExternalMethodDispatch kMethods[];
};

#endif /* Video_hpp */
