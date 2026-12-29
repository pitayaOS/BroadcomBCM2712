//
//  BroadcomBCM2712HEVC.hpp
//  BroadcomBCM2712HEVC
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  HEVC for macOS on the Raspberry Pi 5, with the chip's own decoder. Three parts:
//
//      BroadcomBCM2712HEVCDriver   the decoder: one thread that takes each film's frames in turn, asks the helper process what a frame's headers say
//                                  (Wire.h), and gives the numbers to the core (Decoder.hpp). A second thread copies the picture out of the decoder's
//                                  strips (Strips.hpp) into the surface that the program has given for it.
//      BroadcomBCM2712HEVCHelper   the connection of the helper process (HEVCHelper/), which only root can open. The helper reads the films' headers, so
//                                  that the kernel does not.
//      AppleVideoToolbox...        what VideoToolbox takes for the host of a guest's video decoders (Video.hpp): through it the programs' films come.
//
//  Nothing but the first thread touches the core or the decoder itself: one picture at a time, whoever it is for. The second one, copies(), reads the picture
//  that was decoded last, and nothing else of a film's memory on the decoder.
//
//  The machine below the core is in Hardware.hpp: the chip's registers, and memory that the kext BroadcomBCM2712IOMMU maps for the decoder. Before a register is
//  touched the decoder's clock has to be known to be on, and the watchdog's guard to be set (BroadcomBCM2712IOMMU/Power.hpp, BroadcomBCM2712Watchdog/GuardCalls.h).
//  Without all of these no program and no helper can open the driver, and macOS decodes HEVC with the processor, as it does without this kext.
//
//  No boot argument is needed. With its node in the device tree the driver works on every step of the chip that the tree names (BroadcomBCM2712IOMMU/Choice.hpp).
//  While macOS starts it touches no register. It begins when the helper asks for it, with one small picture (begin()), and until then every film is macOS's own.
//
//  Boot arguments:
//      hevc=off        the driver does not start, and nothing is touched
//      hevc=decoder    for tests: drive the decoder, whatever the chip. BroadcomBCM2712IOMMU has a boot argument of its own for that
//      hevc=look       for tests: switch the decoder's clock on, read two registers, show what they hold in the registry ("b+0x0" and "a+0x3c"), write none, and leave the decoder alone
//      hevc=map        for tests: all that comes before the first access to a register, and no access; also in a simulator, where the node has `no-hardware`
//      hevcsay=<n>     what the decoder answered to each of the first n pictures goes into the log, and not only what is not as known
//      hevchelp=<ms>   how long the helper usually has for an answer: 10 to 60000, 250 if absent
//      hevcwait=<ms>   how long a frame may wait for the helper in all, shared by the films that are open: up to 60000, 600 if absent
//  With another value of `hevc` the driver leaves the decoder alone and says so in the log.
//

#ifndef BroadcomBCM2712HEVC_hpp
#define BroadcomBCM2712HEVC_hpp

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include "Decoder.hpp"
#include "Wire.h"
#include "../BroadcomBCM2712IOMMU/Choice.hpp"
#include "Order.hpp"
#include "Talk.hpp"
#include "Test.h"

class IOSurface;
class AppleVideoToolboxParavirtualizationDriver;
class AppleVideoToolboxParavirtualizationUserClient;
class BroadcomBCM2712HEVCHelper;

/// How long the decoder took: [0] the first steps, every try counted, [1] the second steps. In ticks of mach_absolute_time()
struct StepTimes { uint64_t count[2], ticks[2], longest[2]; };

/// What the core runs on, with what a kext needs to know of it besides
class KernelMachine : public BroadcomBCM2712HEVC::Machine
{
public:
    virtual ~KernelMachine() = default;
    virtual bool begin() = 0;
    virtual const char *name() const = 0;
    virtual const char *fault() const { return nullptr; }                  ///< what the machine itself found wrong, if it looks
    virtual bool silent() const { return false; }                           ///< what gives the decoder its memory does not answer any more, and never will
    virtual void times(StepTimes &) const {}
    // For Test.h. The machine that this kext has refuses all
    virtual IOMemoryDescriptor *log() { return nullptr; }
    virtual IOReturn test(uint32_t, const uint64_t *, uint64_t *) { return kIOReturnUnsupported; }

    void *operator new(size_t size) { return IOMallocZero(size); }
    void operator delete(void *p, size_t size) { IOFree(p, size); }
};

/// A surface of the program's that is kept ready from one picture to the next: retained, its memory wired and mapped. Making it ready costs 5 to 6 ms for 3840 x 2160 on a
/// Raspberry Pi 5, and a program has a film's pictures in the same few surfaces in turn
struct Ready {
    IOSurface *surface;                             ///< nullptr: none here
    IOMemoryDescriptor *memory;
    IOMemoryMap *map;
    uint64_t last;                                  ///< when it was last used
};
// Our own choice: so many for a film, and so many bytes for all films together. One that was not used for so many ms is let go: the program has given it up, or the film stands still,
// and wired memory is missing elsewhere
enum : uint32_t { kReady = 16, kMostReady = 512 << 20, kReadyFor = 1000 };

/// What the decoder's thread has of one film. Made and ended by the thread; the session that has it only names it.
struct Stream {
    Stream *next;                                   ///< with the driver's lock: all that there are
    AppleVideoToolboxParavirtualizationUserClient *client;      ///< whose film; retained as long as this is there
    uint8_t uuid[16];                               ///< the program's name for its decoder
    BroadcomBCM2712HEVC::Film film;                         ///< its memory on the decoder
    int32_t *state;                                 ///< what the helper needs to go on with it
    uint32_t stateWords;
    uint32_t number;                                ///< for the helper: what it remembers of a film goes by this
    uint32_t width, height;                         ///< as shown: the size of the program's surfaces
    bool deep;                                      ///< above 8 bits
    bool full;                                      ///< its samples use the whole range. They are handed on as they are; only the surface's format says it, as Apple's decoder does
    uint32_t format() const { return deep ? full ? 'xf20' : 'x420' : full ? '420f' : '420v'; }
    uint32_t frames;                                ///< that were given to the helper: each one's number, by which later ones name it
    uint32_t entered;                               ///< a jump that the helper has not been told yet
    uint32_t lost;                                  ///< what was in the frames that no helper gave an answer for (Lost.h), as the next one has not been told yet
    bool waited;                                    ///< the last frame that was asked for took longer than a helper should
    uint32_t guilty;                                ///< frames in a row over which a helper died, or that it held until its time was over (kGuilty)
    uint64_t failed;                                ///< when that was the last time

    // With the driver's lock
    bool awaiting;                                  ///< a decoded picture waits for its surface: no further frame of this film is decoded
    bool arrived;                                   ///< that surface has come
    bool closing;                                   ///< the session has gone: the thread ends the film when it comes to it
    uint64_t awaited;                               ///< that frame
    BroadcomBCM2712HEVC::Decoded picture;                   ///< where it lies until then
    uint32_t left, top;                             ///< what the film shows of it begins here

    // The copies' thread's as long as the film is among the driver's (with the lock where one is taken out between the copies). After that end()'s
    Ready ready[kReady];

    void *operator new(size_t size) { return IOMallocZero(size); }
    void operator delete(void *p, size_t size) { IOFree(p, size); }
};

/// The core, in memory of the kernel's
struct Core : BroadcomBCM2712HEVC::Decoder {
    explicit Core(BroadcomBCM2712HEVC::Machine &machine) : Decoder(machine) {}
    void *operator new(size_t size) { return IOMallocZero(size); }
    void operator delete(void *p, size_t size) { IOFree(p, size); }
};

/// What became of a frame.
/// damaged: this frame cannot be decoded, by its own bytes or as a picture that it is made from is not there, whoever's fault that was; failed: the driver, the helper or the decoder
enum class Result : uint32_t { picture, none, failed, damaged };

enum Number : uint32_t {
    kStarts, kStartsRefused, kFramesTaken, kPictures, kNoPicture, kFramesFailed, kFramesGone, kAsked, kHelperLate, kHelperBad, kNoHelper, kHelpersEnded,
    kHelpers, kRefusedByParser, kSkipped, kRefusedByCore, kChanged, kLost, kNoMemory, kNever, kStuck, kNotShown, kWaitedForSurface, kStreams, kFilmsEnded,
    kJobsRefused, kNoClock, kNoGuard, kMadeReady, kFoundReady, kJumps, kWentBack, kStrange, kOdd, kAskedAgain, kUnread, kLossTold, kHelpersTooOld, kNumbers
};

class BroadcomBCM2712HEVCDriver : public IOService
{
    OSDeclareDefaultStructors(BroadcomBCM2712HEVCDriver)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;
    IOReturn newUserClient(task_t owner, void *securityToken, UInt32 type, OSDictionary *properties, IOUserClient **handler) override;
    bool serializeProperties(OSSerialize *serialize) const override;

    // For the programs' connections (Video.cpp). None of these waits for the decoder. `bytes` is memory of IOMallocData that the driver has from then on, also if it refuses.
    /// A film's start: `record`, its hvcC. The answer comes as started() of the client. False: not taken
    bool begin(AppleVideoToolboxParavirtualizationUserClient *client, const uint8_t *uuid, uint64_t request, uint8_t *bytes, uint32_t size, uint32_t at, uint32_t length);
    /// A frame: its coded bytes, each unit behind its length. `entered`: kWireEntered, kWireWentBack or 0. What becomes of it comes as wantsSurface(), take() and done() of the client. False: not taken
    bool decode(AppleVideoToolboxParavirtualizationUserClient *client, const uint8_t *uuid, uint64_t ours, Stream *stream, uint8_t *bytes, uint32_t size, uint32_t at,
                uint32_t length, uint32_t entered, uint32_t lost);
    /// The surface for a picture that waits for it has come
    void show(Stream *stream);
    /// A picture that waits for its surface is not wanted any more
    void resume(Stream *stream, uint64_t ours);
    /// A film's end. The stream is not to be named again
    void close(Stream *stream);
    bool stuck() const { return fStuck; }

    void add(uint32_t number, uint32_t value = 1) { OSAddAtomic(SInt32(value), &fNumbers[number]); }
    uint32_t held() const { return uint32_t(fHeldBytes); }
    /// Memory in which frames that come in pieces are gathered, of all programs together: asked for before it is taken, and said when it is given back
    bool takes(uint32_t bytes)
    {
        if (uint64_t(OSAddAtomic64(SInt64(bytes), &fGathered)) + bytes <= kMostGathered) return true;
        gave(bytes);
        return false;
    }
    void gave(uint32_t bytes) { OSAddAtomic64(-SInt64(bytes), &fGathered); }

private:
    friend class BroadcomBCM2712HEVCHelper;
    friend class BroadcomBCM2712HEVCTest;

    enum : uint32_t { kJobs = 512, kLongestRecord = 1 << 20 };
    static constexpr uint64_t kMostGathered = 64ull << 20;      ///< the longest frame needs 12 MiB, and 10 more for a moment while its memory grows
    static constexpr uint64_t kMostHeld = 192ull << 20;         ///< bytes of frames that wait, of all programs together

    /// What waits for the thread: a film's start, or a frame. A picture whose surface has come and a film's end need no place here: its stream says it
    struct Job {
        enum Kind : uint32_t { kStart, kFrame, kShow, kClose } kind;
        AppleVideoToolboxParavirtualizationUserClient *client;  ///< of a start: retained. A frame's stream has it
        uint8_t uuid[16];
        uint64_t ours;                              ///< the client's number for the frame; for a start, the identifier of its request
        Stream *stream;
        uint8_t *bytes;                             ///< the job's own
        uint32_t size, at, length;                  ///< of that memory; where in it the record or the coded bytes lie
        uint32_t entered;                           ///< of a frame: kWireEntered, kWireWentBack or 0
        uint32_t lost;                              ///< of a frame: what was in those before it that never became a job (Lost.h)
    };
    /// A decoded picture on its way into its surface, on a thread of its own, while the decoder works on the next one. There is one at a time: whoever has the next
    /// waits (settle()). So a film's answers keep their order, and what the core promises is enough: a picture stays while the next is decoded
    struct Copy {
        Stream *stream;                             ///< of it only what never changes: size, depth, the client, the program's name for it
        uint64_t ours;
        IOSurface *surface;                         ///< retained; nullptr: no copy is under way
        uint8_t name[16];                           ///< the program's for the surface
        BroadcomBCM2712HEVC::Decoded picture;
        uint32_t left, top;
    };
    struct Asked {
        bool good, held, gone;                            ///< gone: there was no helper, or it went before it had taken the question. The next one can be asked the same. held: it had taken it, and died, or never answered
        int32_t outcome;
        const int32_t *numbers, *state;             ///< in the copy of the answer, until the next question
        uint32_t numberCount, stateWords;
    };

    IONotifier *fNotifier, *fGuardNotifier;         ///< for the IOMMU block's service, and for the guard's before it
    volatile UInt32 fFound, fGuarded;               ///< 1 once it has come
    struct Supply;
    BCM2712Choice::Choice fChoice;                  ///< whether it works, by the chip or by the boot argument
    Supply *fSupply;                                ///< the clock and the guard (Power.hpp)
    volatile bool fReady;                           ///< programs and the helper may come. Films are refused until the decoder has begun
    IOService *fIOMMU;                              ///< the memory unit's service, once it has come
    volatile UInt32 fBegun;                         ///< kWireNotBegun ... kWireFailed (Wire.h). The machine and the core are used only after kWireWorks
    volatile bool fEnds;                            ///< the watchdog could not be taken back
    volatile SInt32 fAsked;                         ///< how often helpers have asked for that
    KernelMachine *fMachine;
    uint64_t fCopies, fCopyTicks, fCopyLongest;     ///< the thread's; read by whoever looks into the registry
    uint64_t fSamples, fSampleTicks, fSampleLongest;    ///< of these the samples alone, without making the surface's memory ready
    uint64_t fSettles, fSettleTicks, fSettleLongest;    ///< how long the decoder's thread had to wait for a copy
    Core *fCore;
    Stream *fLate;                                  ///< the thread's: films that have ended while the guard was not to be had. Their memory on the decoder waits for it (closeLate())
    AppleVideoToolboxParavirtualizationDriver *fVideo;
    BroadcomBCM2712HEVC::Buffer fData;                      ///< where the decoder reads a frame's coded bytes
    uint32_t fNextFilm;
    bool fStuck;
    uint32_t fToldOdd, fSay;                        ///< lines about answers not as known that are in the log, and pictures whose answers go there in any case (hevcsay)

    IOLock *fLock;                                  ///< for the jobs, and what streams say is "with the driver's lock"
    Job *fJobs;
    uint32_t fJobCount;
    Stream *fStreams;
    SInt64 fHeldBytes, fGathered;
    bool fStopping, fRunning;
    thread_t fThread;
    Copy fCopy;                                     ///< with the lock, but for the copy's thread, which has it to itself while there is a surface
    bool fCopyStopping, fCopyRunning;
    thread_t fCopyThread;
    uint32_t fCopySlow;                             ///< ms that each copy takes longer: only for our tests, always 0 here

    IOLock *fTalkLock;                              ///< for the talk with the helper. Never taken inside the other, nor the other inside it
    BroadcomBCM2712HEVC::Talk fTalk;
    BroadcomBCM2712HEVCHelper *fHelper;                     ///< not retained: it takes itself out before it goes
    int32_t *fAnswer;                               ///< the copy of the helper's answer, where no process can change it
    uint32_t fAnswerBytes;
    uint32_t fToldVersion;                          ///< the helper's that is in the log; 0: none yet
    uint64_t fHelperLimit, fPatience;               ///< in the clock's units: a helper's time for an answer, and what all films together may wait for one frame each

    mutable SInt32 fNumbers[kNumbers];
    SInt64 fReadyBytes;                             ///< of the surfaces that are kept ready, wired
    SInt32 fReadyCount;

    void guarded(IOService *guard);
    void found(IOService *iommu);
    void clockSaid();
    bool clock();
    void mapped();                                  // hevc=map
    bool wait(const char *service, IONotifier *&notifier, void (*come)(BroadcomBCM2712HEVCDriver *, IOService *));
    bool enter();
    void leave();
    bool go();
    bool works() const { return __atomic_load_n(&fBegun, __ATOMIC_ACQUIRE) == kWireWorks; }
    void begin(uint64_t length, uint64_t sum);
    const char *begins(uint64_t length, uint64_t sum);
    const char *machine();
    const char *trial(uint64_t length, uint64_t sum);
    void leaveAlone(uint64_t reason);
    bool put(const Job &job);
    bool pick(Job &job);
    void work();
    void copies();
    void settle();
    void answered(const BroadcomBCM2712HEVC::Answers &answers, BroadcomBCM2712HEVC::Outcome outcome, const Stream &stream);
    void runStart(Job &job);
    void runFrame(Job &job);
    void present(Stream &stream);
    void end(Stream *stream);
    void forget(Job &job);
    bool room(uint32_t bytes);
    Asked ask(WireRequest request, const int32_t *state, const uint8_t *data, uint64_t limit);
    enum : uint32_t { kGuilty = 3 };
    BroadcomBCM2712HEVC::Order fOrder;              ///< with the driver's lock: whose turn it is
    void closeLate();
    IOReturn refuse(bool refuses);
    Asked askFrame(Stream &stream, const Job &job);
    bool keep(Stream &stream, const Asked &asked);
    bool copyOut(const Copy &copy);
    Ready *readyFor(Stream &stream, IOSurface *surface, IOMemoryDescriptor *memory, uint64_t needed, Ready &once);
    void letGo(Ready &ready);
    void tidy();
    void endHelper();
};

/// The helper's connection (Wire.h, HEVCHelper/Kernel.swift)
class BroadcomBCM2712HEVCHelper : public IOUserClient
{
    OSDeclareDefaultStructors(BroadcomBCM2712HEVCHelper)

public:
    using IOUserClient::initWithTask;
    bool initWithTask(task_t owner, void *securityToken, UInt32 type, OSDictionary *properties) override;
    bool start(IOService *provider) override;
    bool willTerminate(IOService *provider, IOOptionBits options) override;
    void free() override;
    IOReturn clientClose() override;
    using IOUserClient::clientMemoryForType;
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *dispatch, OSObject *target,
                            void *reference) override;

private:
    friend class BroadcomBCM2712HEVCDriver;

    BroadcomBCM2712HEVCDriver *fDriver;
    task_t fTask;                                   ///< not retained: only compared
    int fProcess;
    uint32_t fVersion;                              ///< as it says itself (wireVersion())
    uint64_t fSince;                                ///< when it came
    volatile UInt32 fAskedBefore, fEarlier;         ///< it has asked whether the decoder has begun; how often others had asked before it
    bool fCame;                                     ///< it has made its first call for a message; fSince is that moment from then on
    bool fClosed, fWaits;                           ///< with the driver's lock for the talk. fWaits: a thread is in next()
    IOBufferMemoryDescriptor *fMessages, *fAnswers;

    void leave();
    IOReturn next(IOExternalMethodArguments *arguments);
    IOReturn begin(IOExternalMethodArguments *arguments);
};

/// For a build of our tests with a pretended decoder (Test.h), which is not in this repository. This kext refuses the connection: its machine is no test.
/// The class stays, as the kext that ran on a Raspberry Pi 5 has it too.
class BroadcomBCM2712HEVCTest : public IOUserClient
{
    OSDeclareDefaultStructors(BroadcomBCM2712HEVCTest)

public:
    using IOUserClient::initWithTask;
    bool initWithTask(task_t owner, void *securityToken, UInt32 type, OSDictionary *properties) override;
    bool start(IOService *provider) override;
    IOReturn clientClose() override;
    using IOUserClient::clientMemoryForType;
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *dispatch, OSObject *target,
                            void *reference) override;

private:
    BroadcomBCM2712HEVCDriver *fDriver;
    task_t fTask;
};

#endif /* BroadcomBCM2712HEVC_hpp */
