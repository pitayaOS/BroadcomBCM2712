//
//  BroadcomBCM2712NVMe.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Apple's driver for any NVMe drive, IONVMeController, for a machine where PCI Express devices do not see the processors' caches. All that a drive
//  needs is Apple's. What is added is the care for the memory; Care.hpp says what that is.
//    - Memory that both sides use all the time, queues and lists of pages, is not cached.
//    - A command's data is cleaned before the drive gets the command, and flushed when it is done, however it ends.
//  On a Mac neither is needed, and Apple's driver does not do it.
//  Also, if it is asked for, the link sleeps while the drive has nothing to do; Sleep.hpp says when.
//  The drive is told when to rest and how deeply, so that the next read does not come late; Rest.hpp says how that is decided.
//  And before Apple's driver gives the disk up because of a command that is too old, the answers that nobody has taken are taken; Rescue.hpp says how.
//  If the disk that macOS runs from is lost around a sleep of the computer, the computer restarts; PowerChange.hpp says when.
//
//  It matches the same drives as Apple's GenericNVMeSSD, with a higher score.
//

#ifndef BroadcomBCM2712NVMe_hpp
#define BroadcomBCM2712NVMe_hpp

#include "Ages.hpp"
#include "Slow.hpp"
#include "AppleNVMeBuffer.hpp"
#include "Care.hpp"
#include "IONVMeController.hpp"
#include "PowerChange.hpp"
#include "Rescue.hpp"
#include "Rest.hpp"
#include "Sleep.hpp"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"      // Apple wants PCIDriverKit; here and in the .cpp
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winconsistent-missing-override"
#pragma clang diagnostic ignored "-Woverloaded-virtual"
#pragma clang diagnostic ignored "-Wdocumentation"
#include <IOKit/pci/IOPCIDevice.h>
#pragma clang diagnostic pop
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>

/// An AppleNVMeBuffer whose memory is not cached
class BroadcomBCM2712NVMeBuffer : public AppleNVMeBuffer {
    OSDeclareDefaultStructors(BroadcomBCM2712NVMeBuffer)

public:
    static BroadcomBCM2712NVMeBuffer *create(unsigned int size, unsigned int alignment);
};

class BroadcomBCM2712NVMe : public IONVMeController {
    OSDeclareDefaultStructors(BroadcomBCM2712NVMe)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    /// Apple's says here that the drive is external, as every PCI Express drive without `built-in` is
    uint64_t SetNVMeProperties() override;
    /// Gets how the drive describes itself, at the start and when its power comes back
    uint64_t ProcessIdentifyData(NVMeIdentifyControllerStruct *data) override;
    /// Makes the drive ready, at the start and when its power comes back, which brings the drive's own settings back
    uint64_t InitializeNVMe(bool polled) override;
    /// Of our own only "Drive Rest", a number: how many microseconds the way into a state of rest or back may take; 0 is as the drive's maker wants it. Only for the administrator
    IOReturn setProperties(OSObject *properties) override;
    /// Makes the requests, and the queues
    uint64_t AllocateResources() override;
    AppleNVMeBuffer *AllocateNVMeBuffer(unsigned int size, unsigned int alignment) override;
    AppleNVMeBuffer *AllocateNVMeQueue(unsigned int size, unsigned short, unsigned char) override;
    /// Before every command, also one that is tried again, and before SubmitCommand()
    uint64_t SetPendingRequest(unsigned int command, AppleNVMeRequest *request) override;
    /// After every command, done, failed or given up, and before the caller hears of it
    uint64_t ClearPendingRequest(unsigned int command, AppleNVMeRequest *request, NVMeResetPersistentMappingsFlags_t flags) override;
    /// When a command's time is over, with the gate of Apple's work loop, as its interrupts. Apple's own ends in the loss of the disk
    uint64_t CommandTimeout(AppleNVMeRequest *request) override;
    /// Apple's driver gives the disk up. Its handler does that, too, and so it can happen in the middle of our CommandTimeout()
    uint64_t SetFatalState(bool fatal) override;
    /// The thread with which Apple's driver goes to sleep and comes back. Not setPowerState(), which only starts it: a release kernel ends a driver that hangs there only if that method is Apple's
    uint64_t ThreadEntry() override;
    void keepOut();
    static IOPCIDevice *portAbove(IOService *drive);

private:
    static constexpr uint32_t kCommands = 4096;

    /// The data of one command
    struct Work {
        IOMemoryDescriptor *memory;             ///< Retained. The caller's, or the copy that IODMACommand has made
        uint64_t offset, length;
        uint64_t since;                         ///< When it began, in absolute time; 0 when it is not under way
        AppleNVMeRequest *request;              ///< Only to be compared
        uint64_t tooOld;                        ///< When Apple's driver first found it too old, in nanoseconds; 0 if it has not
        NVMe::Kind kind;
        NVMe::Around around;                    ///< What else was under way when it began
    };

    static AppleNVMeBuffer *allocateList(OSObject *owner, unsigned int size, unsigned int alignment, IOMapper *mapper);
    struct Counts {
        uint64_t cleaned, flushed, done, wrong, copies, shared;
        uint32_t open;
    };
    Counts counts() const;                      ///< With the lock
    void say(const Counts &counts);
    void publishCounts();
    void publishAges();
    void publishSlow(const NVMe::Slow &slow);
    void lookAtOld(uint32_t command, uint64_t since);
    void checkAgain(uint64_t nanoseconds);      ///< So long until Apple's driver looks for old commands again; only in CommandTimeout()
    void beat(IOTimerEventSource *timer);
    void nextBeat(IOTimerEventSource *timer);

    /// What Sleep.hpp asks for
    struct Link {
        IOPCIDevice *drive, *port;              ///< Retained. The port is the PCI Express host's end of the link
        IOService *client;
        IOByteCount express, portExpress;       ///< Where each one's PCI Express capability is
        IOReturn result;                        ///< Of the last set()

        bool set(uint32_t states)
        {
            result = drive->setASPMState(client, states);
            return result == kIOReturnSuccess;
        }
        uint32_t control(NVMe::End end)
        {
            const uint16_t control = end == NVMe::End::drive ? drive->extendedConfigRead16(express + 0x10) : port->extendedConfigRead16(portExpress + 0x10);
            return control == 0xffff ? NVMe::kSilent : control;
        }
        void restore(uint32_t control) { drive->extendedConfigWrite16(express + 0x10, static_cast<uint16_t>(control)); }
    };
    bool runsMacOS();                           ///< The root file system was mounted from this drive
    void letLinkSleep(IOService *provider);
    IOReturn restFeature(bool sets, bool waits, uint32_t select, uint64_t *table, uint32_t *word);
    bool changeRest(uint32_t limit);
    bool setRest(bool isReset);
    void publishRest(const uint64_t *table, bool isOn, uint32_t limit, bool ours);
    void endBeats();
    void publishSleep();
    /// BroadcomBCM2712PCIe says so when there are too many and no lower speed is left
    bool linkHasErrors() const { return getProperty("Too Many Link Errors", gIOServicePlane) == kOSBooleanTrue; }

    NVMe::Ledger<kCommands> *_ledger;
    Work *_work;
    IOSimpleLock *_lock;                        ///< For the ledger
    uint32_t _lists;                            ///< Lists of pages that we have made
    uint64_t _copies;                           ///< Commands whose data IODMACommand has copied
    Counts _quiet;                              ///< The counts when no command was under way last. Only with _logsBeats
    uint64_t _saidDone;                         ///< Of these, what the log had last
    bool _saidWrong, _saidShared, _saidLate;    ///< What it has heard of already: the first two, which must be 0, once; old commands until there is none
    uint64_t _lateBeats;                        ///< How often a command was under way for over a second
    enum { kNumbers = 15 + static_cast<int>(NVMe::Held::count) };
    OSNumber *_numbers[kNumbers];               ///< The property "Counts", in the order of kNumberNames
    NVMe::Ages _ages;                           ///< With the lock
    NVMe::Slow _slow;                           ///< With the lock
    uint64_t _slowTold;                         ///< Of these, so many are in the registry; only beat() writes it
    OSNumber *_ageNumbers[NVMe::Ages::kKinds][NVMe::Ages::kBins + 1];   ///< The property "Ages": each kind's bins, and its longest
    uint64_t _held[static_cast<int>(NVMe::Held::count)];                ///< So often a beat found the oldest command old, and why
    IOPCIDevice *_drive;                        ///< Retained; what beat() asks then
    bool _logsAll, _logsBeats;                  ///< The boot argument bcm2712-log: any number but 0, and its bit 1
    IOWorkLoop *_beatLoop;                      ///< Its own, so that nothing of Apple's driver holds it up
    IOTimerEventSource *_beat;
    uint64_t _beats;
    NVMe::Pulse _pulse;                         ///< Of the beat; with the lock
    bool _takes;                                ///< CommandTimeout() takes the answers that are there; with the lock, as the next two
    uint32_t _taken, _takenOld;                 ///< So many it has found, and of these so many from commands over a second old
    uint64_t _rescues, _answersTaken, _moreTimes;                       ///< Commands that would have cost the disk; all answers found then; how often the drive got more time
    bool _gaveUp;                               ///< Apple's CommandTimeout() or SetFatalState() has been called: there is no way back
    NVMe::Sleep<Link> _sleep;                   ///< Of the link; after the start only beat() uses it
    uint32_t _sleepAsked;
    NVMe::PowerStates _powerStates;             ///< The drive's; written only in ProcessIdentifyData()
    uint64_t _makersTable[NVMe::kPowerStates];  ///< With the lock, as the next three
    bool _makersRests, _knowsMakers;            ///< Whether the drive had it on; whether it has told
    uint32_t _restLimit;
    bool _hasRestLimit;                         ///< Somebody has said one: the boot argument, or setProperties()
    bool _restOurs;                             ///< The table in the drive is ours
    NVMe::RestDoubt _restDoubt;                 ///< Only for beat()
    bool _restGivenUp;
    NVMe::PowerChange _change;                  ///< With the lock
};

/// Looks once at each FAT partition and stays nowhere. The one with the Pi's firmware, on the drive of our own driver, gets a mark by which macOS does not mount it by itself: since the
/// drive is internal it would be mounted at every start, and lie on the desktop. Whoever wants it can still mount it. `bcm2712-firmware-mounts=1` leaves it alone
class BroadcomBCM2712NVMeFirmware : public IOService {
    OSDeclareDefaultStructors(BroadcomBCM2712NVMeFirmware)

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
};

/// Looks once at each namespace of a drive and stays nowhere. One on the drive of our own driver is marked as the Mac's own storage, `EmbeddedDeviceTypeRoot`, as Apple's drivers mark theirs. macOS's installer looks for
/// it above the partition with the recovery system, and without it gives up: "Failed to find SFR recovery volume" (MobileSoftwareUpdateErrorDomain 1256). The kernel's sandbox looks for it, too, to protect the volumes
/// of that partition and of iBoot's as on a Mac. `bcm2712-nvme-external=1` leaves it out.
/// NEVER START macOS FROM THE RECOVERY PARTITION ITSELF with it: the sandbox then has its volumes twice, with other entitlements, and the kernel panics. A recovery system runs from a disk in memory
/// (rd=md0, and no boot-uuid that names that partition), as the sandbox expects it
class BroadcomBCM2712NVMeInternal : public IOService {
    OSDeclareDefaultStructors(BroadcomBCM2712NVMeInternal)

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
};

/// Takes a drive that the driver above has refused, and does nothing with it. Else IOKit would offer it to the next one that matches, Apple's GenericNVMeSSD (probe score 100; this one has 1000, the driver 2000), which
/// does not care for this computer's caches: it would run, and damage data without a word. If this kext is missing altogether, nobody is there to do it
class BroadcomBCM2712NVMeRefused : public IOService {
    OSDeclareDefaultStructors(BroadcomBCM2712NVMeRefused)

public:
    bool start(IOService *provider) override;
};

#endif /* BroadcomBCM2712NVMe_hpp */
