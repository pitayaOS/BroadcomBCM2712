//
//  IONVMeController-27.hpp
//  BroadcomBCM2712NVMe
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Declarations of interfaces of Apple's. Our own text here is under the Apache License 2.0; CREDITS.md says where each declaration comes from.
//
//  Apple's driver for any NVMe drive, in IONVMeFamily of macOS 27.3.1 (26C91), for which Apple publishes no header.
//  Only IONVMeController.hpp includes this file. Made by
//  Tools/NVMe/apple-classes.py from the KDK; do not edit. The order of the methods is the order in Apple's vtable. Return types are not in the
//  binary: uint64_t stands for all that we do not know, so look at the method before you use more of a result than its low bits.
//

#ifndef IONVMeController_27_hpp
#define IONVMeController_27_hpp

#include <IOKit/IOFilterInterruptEventSource.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winconsistent-missing-override"
#pragma clang diagnostic ignored "-Wsuggest-override"
#pragma clang diagnostic ignored "-Woverloaded-virtual"

class AppleNVMeBuffer; class AppleNVMeRequest;
enum NVMePersistentMappingsFlags_t : int;
enum NVMeResetPersistentMappingsFlags_t : int;
struct AppleNVMeSubmissionQueue;
struct NVMeIdentifyControllerStruct;

class IONVMeController : public IOService
{
    OSDeclareDefaultStructors(IONVMeController)

public:
    virtual void free();
    virtual IOReturn setProperties(OSObject*);
    virtual bool willTerminate(IOService*, unsigned int);
    virtual bool didTerminate(IOService*, unsigned int, bool*);
    virtual void systemWillShutdown(unsigned int);
    virtual IOReturn configureReport(IOReportChannelList*, unsigned int, void*, void*);
    virtual IOReturn updateReport(IOReportChannelList*, unsigned int, void*, void*);
    virtual bool start(IOService*);
    virtual void stop(IOService*);
    virtual bool handleOpen(IOService*, unsigned int, void*);
    virtual void handleClose(IOService*, unsigned int);
    virtual bool handleIsOpen(IOService const*) const;
    virtual bool terminate(unsigned int);
    virtual bool finalize(unsigned int);
    virtual IOWorkLoop *getWorkLoop() const;
    virtual IOReturn callPlatformFunction(OSSymbol const*, bool, void*, void*, void*, void*);
    virtual IOReturn newUserClient(task_t, void*, unsigned int, OSDictionary*, IOUserClient**);
    virtual IOReturn setAggressiveness(unsigned long, unsigned long);
    virtual IOReturn setPowerState(unsigned long, IOService*);
    virtual unsigned long initialPowerStateForDomainState(unsigned long);
    virtual uint64_t CheckEDTProperties();
    virtual uint64_t InitializeController();
    virtual uint64_t CreateSim(task_t);
    virtual AppleNVMeBuffer *AllocateNVMeBuffer(unsigned int, unsigned int);
    virtual AppleNVMeBuffer *AllocateNVMeQueue(unsigned int, unsigned short, unsigned char);
    virtual uint64_t performNVMeShutdownTasks();
    virtual uint64_t SetUtilUser(unsigned char);
    virtual uint64_t ResetUtilUser(unsigned char);
    virtual uint64_t PolledEnableCompletionQueue(unsigned short);
    virtual uint64_t PolledEnableSubmissionQueue(unsigned short);
    virtual uint64_t EnablePersistentMappings();
    virtual uint64_t GetRequest(unsigned int, unsigned char, bool);
    virtual uint64_t ReturnRequest(AppleNVMeRequest*);
    virtual uint64_t IsGibraltarDevice();
    virtual uint64_t IsPMEnabled();
    virtual uint64_t IsLinearPRPSupported();
    virtual uint64_t IsQoSSupported();
    virtual uint64_t IsEncryptionSupported();
    virtual uint64_t IsBarrierSupported();
    virtual uint64_t IsDatasetManagementSupported();
    virtual uint64_t IsQueueRequired();
    virtual uint64_t IsNVMemuDevice();
    virtual uint64_t IsDataSetManagementWorkAroundRequired();
    virtual uint64_t IsBuiltIn();
    virtual uint64_t SetBWLimitsForPriorityTiers(unsigned int);
    virtual uint64_t GetBWLimitsForPriorityTiers();
    virtual uint64_t EnableController();
    virtual uint64_t InitializeNVMe(bool);
    virtual uint64_t PreCCEnableHook();
    virtual uint64_t SendShutdownNotification(bool);
    virtual uint64_t HandleAbruptShutdown();
    virtual uint64_t ShutdownNVMe(bool, bool);
    virtual uint64_t CheckWriteProtection();
    virtual uint64_t CheckSanitizeStatus(bool);
    virtual uint64_t IsSanitizeAllowed();
    virtual uint64_t WriteRegister64(unsigned int, unsigned long long);
    virtual uint64_t ReadRegister64(unsigned int);
    virtual uint64_t WriteRegister32(unsigned int, unsigned int);
    virtual uint64_t ReadRegister32(unsigned int);
    virtual uint64_t ClampLowPowerState();
    virtual uint64_t GetPanickedState();
    virtual uint64_t PCIeEarlyWakeup();
    virtual uint64_t GetMaxPendingCommands();
    virtual uint64_t GetErrorDetail(unsigned short);
    virtual uint64_t EnterLowPowerState();
    virtual uint64_t IsShaAcceleratorSupported();
    virtual uint64_t IsSwHashCalc();
    virtual uint64_t ForceANS2SHAGeneration();
    virtual uint64_t IsQueuedFlushSupported();
    virtual uint64_t IsFullInit();
    virtual uint64_t DisableTimers();
    virtual uint64_t StartController();
    virtual uint64_t MapPolledRequest(IOMemoryDescriptor*);
    virtual uint64_t UnmapPolledRequest();
    virtual uint64_t ProcessIdentifyData(NVMeIdentifyControllerStruct*);
    virtual uint64_t SetupAdminQueue();
    virtual uint64_t SetupIOQARegister();
    virtual uint64_t GetIOSQES();
    virtual uint64_t CreateSubmissionQueue(unsigned short, unsigned char);
    virtual uint64_t DeleteSubmissionQueue(unsigned short);
    virtual uint64_t EnableSubmissionQueue(unsigned short);
    virtual uint64_t EnableCompletionQueue(unsigned short);
    virtual uint64_t GetIOCQES();
    virtual uint64_t ForceAssert(unsigned int);
    virtual uint64_t CommandTimeout(AppleNVMeRequest*);
    virtual uint64_t SetFatalErrorString(char*, unsigned long);
    virtual uint64_t IsInterruptWorkaroundRequired();
    virtual uint64_t IsExternalDriveTimeoutWorkAroundRequired();
    virtual uint64_t CreateDeviceInterrupt(void (*)(OSObject*, IOInterruptEventSource*, int), bool (*)(OSObject*, IOFilterInterruptEventSource*), IOService*);
    virtual uint64_t GetDeviceTreeParent();
    virtual uint64_t EnableDeviceInterrupt();
    virtual uint64_t InitializePCI();
    virtual uint64_t UninitializePCI();
    virtual uint64_t EnablePCIPowerManagement();
    virtual uint64_t GetIOMappers();
    virtual uint64_t SetNVMeProperties();
    virtual uint64_t SetSystemRequirements(unsigned char);
    virtual uint64_t AllocateResources();
    virtual uint64_t ReleaseResources();
    virtual uint64_t InitializePowerManagement();
    virtual uint64_t GetDefaultRequestTimeout();
    virtual uint64_t GetDefaultInitTimeout(unsigned long long);
    virtual uint64_t GetDefaultSHNTimeout();
    virtual uint64_t GetDefaultSuspendTimeout();
    virtual uint64_t GetDefaultPolledRequestTimeout();
    virtual uint64_t GetBaseCommandID();
    virtual uint64_t GetSaturationByteCountKey();
    virtual uint64_t ReadPCIExpressLinkStatusRegister();
    virtual uint64_t GetHighThroughputOptions();
    virtual uint64_t CheckProviderProperties();
    virtual uint64_t SetPendingRequest(unsigned int, AppleNVMeRequest*);
    virtual uint64_t ClearPendingRequest(unsigned int, AppleNVMeRequest*, NVMeResetPersistentMappingsFlags_t);
    virtual uint64_t SetSQEntry(AppleNVMeRequest*, unsigned short, unsigned short, unsigned char*);
    virtual uint64_t GetSQIndex(AppleNVMeSubmissionQueue*, AppleNVMeRequest*);
    virtual uint64_t RingSQTailDoorbell(AppleNVMeSubmissionQueue*, AppleNVMeRequest*);
    virtual uint64_t NVMeCoastGuardSetTCB(AppleNVMeRequest*, NVMePersistentMappingsFlags_t);
    virtual void SubmitCommand(AppleNVMeSubmissionQueue*, AppleNVMeRequest*);
    virtual uint64_t NVMeCoastGuardIsEnabled();
    virtual uint64_t CheckForOk2Sleep();
    virtual uint64_t GetNVMeCoastGuardType();
    virtual uint64_t ThreadEntry();
    virtual uint64_t HandleControllerPowerOff();
    virtual uint64_t GetActivePowerState();
    virtual uint64_t GetNumPowerStates();
    virtual uint64_t ReturnPowerStatesArray();
    virtual uint64_t CreateIOReporter();
    virtual uint64_t AddReportingChannels();
    virtual uint64_t ReportPowerState();
    virtual uint64_t DisableHousekeepingServices();
    virtual uint64_t EnableSHA();
    virtual uint64_t GetAdminSQES();
    virtual uint64_t IsANSSMMUDart();
    virtual uint64_t SetNANDDebug();
    virtual uint64_t PollWait(unsigned int);
    virtual uint64_t PollBegin();
    virtual uint64_t PollEnd();
    virtual uint64_t PollWakeUp();
    virtual uint64_t SetFatalState(bool);

    // Outside the vtable
    void HandleInterruptRequest(IOInterruptEventSource*, int);
    IOReturn ProcessSyncNVMeRequest(AppleNVMeRequest*);
    static constexpr uintptr_t kRequestTimer = 0x128;        ///< Where the controller has its AppleNVMeRequestTimer, as CheckForTimeout() uses it
    static constexpr uintptr_t kAllocator = 0x220;        ///< Who makes the lists of pages: an object and a function, both empty in Apple's class. AllocateResources() hands their address on
    static constexpr uintptr_t kAllocatorType = 0x5972;        ///< The type with which that function is signed, as those who call it authenticate it
    static constexpr uintptr_t kCompletionQueues = 0x190;        ///< Both completion queues, 48 bytes each, the administrator's first, as HandleInterruptRequest() goes through them

    // The same for every macOS
    /// `how`: 1 waits for the drive's power, 3 does not
    AppleNVMeRequest *TakeRequest(unsigned int how) { return reinterpret_cast<AppleNVMeRequest *>(GetRequest(how, 0, false)); }

protected:
    UInt8 _apple[0x2e0 - sizeof(IOService)];
};
static_assert(sizeof(IONVMeController) == 0x2e0);

#pragma clang diagnostic pop

#endif /* IONVMeController_27_hpp */
