//
//  OpenHDADevice.hpp
//  OpenHDA
//
//  - OpenHDABootDriver (IOService): matches PCI Class 0x0403 at early boot (BootKC),
//    waits for SystemKernelExtensions.kc IOAudioFamily, dynamically binds via IOAudioBridge,
//    and attaches OpenHDADevice directly to the PCI controller.
//  - OpenHDA::DeviceImpl: owns HDAOpenTransport, HDACore, and OpenHDA::EngineImpl.
//

#ifndef OPENHDA_DEVICE_HPP
#define OPENHDA_DEVICE_HPP

#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/pci/IOPCIDevice.h>
#include "IOAudioBridge.hpp"
#include "../HDA/HDAOpenTransport.hpp"
#include "../HDA/HDACore.hpp"
#include "OpenHDAEngine.hpp"

class OpenHDABootDriver;

namespace OpenHDA {

class DeviceImpl {
public:
    DeviceImpl() = default;
    ~DeviceImpl() = default;

    bool     initHardware(DynamicAudioDeviceObj *owner, IOService *provider);
    void     onStop(IOService *provider);
    void     onFree();
    IOReturn performPowerStateChange(AudioDevicePowerState oldPowerState,
                                     AudioDevicePowerState newPowerState,
                                     UInt32 *microsecondsUntilComplete);
    void     setBootDriver(OpenHDABootDriver *boot) { mBootDriver = boot; }
    void     handlePmSuspend(bool forShutdown = false);
    void     handlePmResume();

private:
    static void onInterrupt(OSObject *owner, IOInterruptEventSource *src, int count);
    static void onUnsolEvent(void *ctx, uint8_t cad, uint8_t tag);
    static void onStreamWrap(void *ctx, uint8_t streamIndex);
    static void onJackPoll(OSObject *owner, IOTimerEventSource *sender);
    static void onIdleTimeout(OSObject *owner, IOTimerEventSource *sender);
    static void onEngineActivity(void *ctx, bool active);
    bool        anyEngineRunning() const;
    void        scheduleIdleCheck();
    void        flushPendingJackSync();

    DynamicAudioDeviceObj *mOwner      = nullptr;
    OpenHDABootDriver     *mBootDriver = nullptr;
    HDAOpenTransport       mTransport;
    HDACore                mCore;
    static constexpr uint32_t kMaxEngines = 6;
    bool                   addEndpointEngine(EndpointKind kind, uint8_t dmaSlot);
    void                   removeEndpointEngine(EndpointKind kind);
    bool                   hasEndpointEngine(EndpointKind kind) const;
    void                   syncJackStates();

    DynamicAudioEngineObj *mEngineObjs[kMaxEngines] = {};
    EngineImpl            *mEngines[kMaxEngines]    = {};
    uint32_t               mEngineCount             = 0;
    bool                   mAllowInput              = true;
    IOWorkLoop            *mWorkLoop  = nullptr;
    IOTimerEventSource    *mJackTimer       = nullptr;
    IOTimerEventSource    *mIdleTimer       = nullptr;
    uint32_t               mIdleTimeoutMs   = 15000;
    volatile int32_t       mPendingJackSync = 0;
};

} // namespace OpenHDA

// Lightweight early-boot IOService injected via OpenCore EFI (zero IOAudioFamily link dep)
class OpenHDABootDriver : public IOService {
    OSDeclareDefaultStructors(OpenHDABootDriver)

public:
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;
    virtual void free() override;
    virtual void systemWillShutdown(IOOptionBits specifier) override;
    virtual IOReturn setPowerState(unsigned long powerStateOrdinal,
                                   IOService *whatDevice) override;
    virtual IOReturn callPlatformFunction(const OSSymbol *functionName,
                                          bool waitForFunction,
                                          void *param1, void *param2,
                                          void *param3, void *param4) override;

    void        requestPowerOff();
    void        ensurePoweredOnSync();
    static void sEnsurePoweredOnSync(void *ctx);

private:
    static void     onPollTimer(OSObject *owner, IOTimerEventSource *sender);
    static IOReturn sSystemPowerHandler(void *target, void *refCon,
                                        UInt32 messageType, IOService *provider,
                                        void *messageArgument, vm_size_t argSize);
    void            tryBindAndStartAudio();

    IOPCIDevice                     *mPci               = nullptr;
    IOWorkLoop                      *mWorkLoop          = nullptr;
    IOTimerEventSource              *mTimer             = nullptr;
    IONotifier                      *mSleepWakeNotifier = nullptr;
    OpenHDA::DynamicAudioDeviceObj  *mAudioDev          = nullptr;
    uint32_t                         mPollTicks       = 0;
    bool                             mRequestedLoad   = false;
    volatile int32_t                 mWantPowerOn     = 1;
    volatile int32_t                 mHardwarePowerOn = 1;
    volatile int32_t                 mShuttingDown    = 0;
};

#endif // OPENHDA_DEVICE_HPP
