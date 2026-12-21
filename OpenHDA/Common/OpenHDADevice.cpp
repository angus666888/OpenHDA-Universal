//
//  OpenHDADevice.cpp
//  OpenHDA
//

#include "OpenHDADevice.hpp"
#include "OpenHDADspHook.hpp"
#include "../SST/IntelSST.hpp"
#include "../AMD/AMDHDAController.hpp"
#include <IOKit/IOLib.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <pexpert/pexpert.h>

namespace OpenHDA {

namespace {
struct DevPlacementTag {};
} // namespace
// ============================================================================
// Optional runtime DSP plugin hook registry (lock-free read path)
// ============================================================================
namespace {
const OpenHDADspHook *gDspHook        = nullptr;
volatile int32_t      gDspActiveCalls = 0;
} // namespace

bool registerDspHook(const OpenHDADspHook *hook) {
    if (!hook || hook->version != kOpenHDADspHookVersion || hook->structSize < sizeof(OpenHDADspHook)) {
        return false;
    }
    __atomic_store_n(&gDspHook, hook, __ATOMIC_RELEASE);
    IOLog("OpenHDA: DSP hook registered (%s)\n", hook->name ? hook->name : "unnamed");
    return true;
}

bool unregisterDspHook(const OpenHDADspHook *hook) {
    const OpenHDADspHook *cur = __atomic_load_n(&gDspHook, __ATOMIC_ACQUIRE);
    if (hook && cur != hook) return false;
    __atomic_store_n(&gDspHook, static_cast<const OpenHDADspHook *>(nullptr), __ATOMIC_RELEASE);
    for (int i = 0; i < 2000; ++i) {
        if (__atomic_load_n(&gDspActiveCalls, __ATOMIC_ACQUIRE) == 0) break;
        IODelay(10);
    }
    IOLog("OpenHDA: DSP hook unregistered\n");
    return true;
}

void dspProcessOutput(bool isExternal,
                      float *interleavedSamples,
                      uint32_t numFrames,
                      uint32_t numChannels,
                      uint32_t sampleRate) {
    if (!__atomic_load_n(&gDspHook, __ATOMIC_RELAXED)) return;
    __atomic_add_fetch(&gDspActiveCalls, 1, __ATOMIC_ACQ_REL);
    const OpenHDADspHook *hook = __atomic_load_n(&gDspHook, __ATOMIC_ACQUIRE);
    if (hook && hook->processOutput) {
        hook->processOutput(hook->context, isExternal, interleavedSamples, numFrames, numChannels, sampleRate);
    }
    __atomic_sub_fetch(&gDspActiveCalls, 1, __ATOMIC_RELEASE);
}

void dspProcessInput(bool isExternal,
                     float *interleavedSamples,
                     uint32_t numFrames,
                     uint32_t numChannels,
                     uint32_t sampleRate) {
    if (!__atomic_load_n(&gDspHook, __ATOMIC_RELAXED)) return;
    __atomic_add_fetch(&gDspActiveCalls, 1, __ATOMIC_ACQ_REL);
    const OpenHDADspHook *hook = __atomic_load_n(&gDspHook, __ATOMIC_ACQUIRE);
    if (hook && hook->processInput) {
        hook->processInput(hook->context, isExternal, interleavedSamples, numFrames, numChannels, sampleRate);
    }
    __atomic_sub_fetch(&gDspActiveCalls, 1, __ATOMIC_RELEASE);
}

void dspNotifyReset(bool isInput, bool isExternal, uint32_t sampleRate) {
    if (!__atomic_load_n(&gDspHook, __ATOMIC_RELAXED)) return;
    __atomic_add_fetch(&gDspActiveCalls, 1, __ATOMIC_ACQ_REL);
    const OpenHDADspHook *hook = __atomic_load_n(&gDspHook, __ATOMIC_ACQUIRE);
    if (hook && hook->resetState) {
        hook->resetState(hook->context, isInput, isExternal, sampleRate);
    }
    __atomic_sub_fetch(&gDspActiveCalls, 1, __ATOMIC_RELEASE);
}

} // namespace OpenHDA

inline void *operator new(size_t, OpenHDA::DevPlacementTag, void *ptr) noexcept {
    return ptr;
}

namespace OpenHDA {

void DeviceImpl::onInterrupt(OSObject *owner, IOInterruptEventSource *, int) {
    auto *obj = reinterpret_cast<DynamicAudioDeviceObj *>(owner);
    if (obj && obj->impl) {
        obj->impl->mTransport.handleInterrupt();
    }
}

void DeviceImpl::onUnsolEvent(void *ctx, uint8_t cad, uint8_t tag) {
    auto *self = static_cast<DeviceImpl *>(ctx);
    if (self && cad == self->mCore.codecAddress()) {
        self->mCore.ensureActivePower();
        if (self->mCore.handleUnsolEvent(tag)) {
            self->syncJackStates();
        }
        self->scheduleIdleCheck();
    }
}

void DeviceImpl::onStreamWrap(void *ctx, uint8_t streamIndex) {
    auto *self = static_cast<DeviceImpl *>(ctx);
    if (!self) return;
    for (uint32_t i = 0; i < self->mEngineCount; ++i) {
        if (self->mEngines[i] && self->mEngines[i]->streamIndex() == streamIndex) {
            self->mEngines[i]->handleBufferWrapInterrupt();
            break;
        }
    }
}

void DeviceImpl::onJackPoll(OSObject *owner, IOTimerEventSource *sender) {
    auto *obj = reinterpret_cast<DynamicAudioDeviceObj *>(owner);
    if (obj && obj->impl) {
        if (obj->impl->mCore.pollJackSense()) {
            obj->impl->syncJackStates();
        }
        if (sender) sender->setTimeoutMS(5000);
    }
}

bool DeviceImpl::anyEngineRunning() const {
    for (uint32_t i = 0; i < mEngineCount; ++i) {
        if (mEngines[i] && mEngines[i]->isRunning()) return true;
    }
    return false;
}

void DeviceImpl::scheduleIdleCheck() {
    if (!mIdleTimer || mIdleTimeoutMs == 0) return;
    if (anyEngineRunning()) {
        mIdleTimer->cancelTimeout();
    } else {
        mIdleTimer->setTimeoutMS(mIdleTimeoutMs);
    }
}

void DeviceImpl::flushPendingJackSync() {
    if (__atomic_exchange_n(&mPendingJackSync, 0, __ATOMIC_ACQ_REL) != 0) {
        syncJackStates();
    }
}

void DeviceImpl::onEngineActivity(void *ctx, bool active) {
    auto *self = static_cast<DeviceImpl *>(ctx);
    if (!self) return;
    if (active) {
        if (self->mIdleTimer) self->mIdleTimer->cancelTimeout();
        if (self->mBootDriver) self->mBootDriver->ensurePoweredOnSync();
        self->flushPendingJackSync();
    } else {
        self->flushPendingJackSync();
        self->scheduleIdleCheck();
    }
}

void DeviceImpl::onIdleTimeout(OSObject *owner, IOTimerEventSource *) {
    auto *obj = reinterpret_cast<DynamicAudioDeviceObj *>(owner);
    if (!obj || !obj->impl) return;
    DeviceImpl *self = obj->impl;
    if (self->anyEngineRunning()) return;
    if (self->mBootDriver) {
        self->mBootDriver->requestPowerOff();
    }
}

void DeviceImpl::handlePmSuspend(bool forShutdown) {
    // Runs on IOKit PM thread: never touch mWorkLoop to avoid gate deadlock with ensurePoweredOnSync()
    mCore.enterIdlePower(forShutdown);
    mTransport.enterSystemD3(forShutdown);
    if (mOwner) {
        reinterpret_cast<IOService *>(mOwner)->setProperty("OpenHDAPowerState", "D3hot (Off)");
    }
}

void DeviceImpl::handlePmResume() {
    // Runs on IOKit PM thread after parent IOPCIDevice has restored D0 + ACPI _PS0
    mTransport.resumeFromSystemD3();
    mCore.setPowerState(true);
    // Defer syncJackStates() to mWorkLoop so jack plugs during D3hot create/remove Headphone engine safely
    __atomic_store_n(&mPendingJackSync, 1, __ATOMIC_RELEASE);
    if (mOwner) {
        reinterpret_cast<IOService *>(mOwner)->setProperty("OpenHDAPowerState", "D0 (Active)");
    }
}

bool DeviceImpl::hasEndpointEngine(EndpointKind kind) const {
    for (uint32_t i = 0; i < mEngineCount; ++i) {
        if (mEngines[i] && mEngines[i]->kind() == kind) return true;
    }
    return false;
}

void DeviceImpl::removeEndpointEngine(EndpointKind kind) {
    for (uint32_t i = 0; i < mEngineCount; ++i) {
        if (!mEngines[i] || mEngines[i]->kind() != kind) continue;
        EngineImpl *eng = mEngines[i];
        DynamicAudioEngineObj *engObj = mEngineObjs[i];
        for (uint32_t j = i; j + 1 < mEngineCount; ++j) {
            mEngines[j]    = mEngines[j + 1];
            mEngineObjs[j] = mEngineObjs[j + 1];
        }
        --mEngineCount;
        mEngines[mEngineCount]    = nullptr;
        mEngineObjs[mEngineCount] = nullptr;

        if (eng) eng->performAudioEngineStop();
        if (engObj) {
            auto *svc = reinterpret_cast<IOService *>(engObj);
            svc->terminate();
            if (mOwner) svc->detach(reinterpret_cast<IOService *>(mOwner));
            svc->release();
        }
        break;
    }
}

void DeviceImpl::syncJackStates() {
    const bool hpPlug  = mCore.currentHeadphonePlugged() && mCore.hasDualOutput();
    const bool micPlug = mAllowInput && mCore.currentExtMicPlugged() && mCore.hasDualInput();

    if (mCore.effectiveDmaMode() == HDADmaMode::Mux2) {
        mCore.setMuxOutputExternal(hpPlug);
        if (mAllowInput) mCore.setMuxInputExternal(micPlug);
        if (mOwner) {
            char jbuf[192]; mCore.formatJackDiag(jbuf, sizeof(jbuf));
            reinterpret_cast<IOService *>(mOwner)->setProperty("OpenHDADiagJack", jbuf);
            char mbuf[288]; mCore.formatMicDiag(mbuf, sizeof(mbuf));
            reinterpret_cast<IOService *>(mOwner)->setProperty("OpenHDADiagMic", mbuf);
        }
        return;
    }

    if (hpPlug && !hasEndpointEngine(EndpointKind::Headphone)) {
        if (addEndpointEngine(EndpointKind::Headphone, 1)) {
            IOSleep(150);
            for (uint32_t i = 0; i < mEngineCount; ++i) {
                if (mEngines[i] && mEngines[i]->kind() == EndpointKind::Headphone) {
                    mEngines[i]->updateJackConnected(true);
                }
            }
        }
    } else if (!hpPlug && hasEndpointEngine(EndpointKind::Headphone)) {
        removeEndpointEngine(EndpointKind::Headphone);
    }

    if (micPlug && !hasEndpointEngine(EndpointKind::ExternalMic)) {
        if (addEndpointEngine(EndpointKind::ExternalMic, 1)) {
            IOSleep(150);
            for (uint32_t i = 0; i < mEngineCount; ++i) {
                if (mEngines[i] && mEngines[i]->kind() == EndpointKind::ExternalMic) {
                    mEngines[i]->updateJackConnected(true);
                }
            }
        }
    } else if (!micPlug && hasEndpointEngine(EndpointKind::ExternalMic)) {
        removeEndpointEngine(EndpointKind::ExternalMic);
    }

    if (mOwner) {
        char jbuf[192];
        mCore.formatJackDiag(jbuf, sizeof(jbuf));
        reinterpret_cast<IOService *>(mOwner)->setProperty("OpenHDADiagJack", jbuf);

        char mbuf[288];
        mCore.formatMicDiag(mbuf, sizeof(mbuf));
        reinterpret_cast<IOService *>(mOwner)->setProperty("OpenHDADiagMic", mbuf);
    }
}

bool DeviceImpl::addEndpointEngine(EndpointKind kind, uint8_t dmaSlot) {
    if (mEngineCount >= kMaxEngines) return false;
    void *engMem = IOMalloc(sizeof(EngineImpl));
    if (!engMem) return false;
    auto *eng = ::new (DevPlacementTag{}, engMem) EngineImpl();
    eng->setActivityCallback(this, &DeviceImpl::onEngineActivity);
    if (!eng->configure(&mTransport, &mCore, kind, dmaSlot)) {
        eng->~EngineImpl();
        IOFree(eng, sizeof(EngineImpl));
        return false;
    }

    DynamicAudioEngineObj *engObj = IOAudioBridge::allocEngine(eng);
    if (!engObj || !IOAudioBridge::engInit(engObj, nullptr)) {
        if (engObj) {
            reinterpret_cast<OSObject *>(engObj)->release();
        } else {
            eng->~EngineImpl();
            IOFree(eng, sizeof(EngineImpl));
        }
        return false;
    }

    if (IOAudioBridge::devActivateEngine(mOwner, engObj) != kIOReturnSuccess) {
        reinterpret_cast<OSObject *>(engObj)->release();
        return false;
    }

    mEngines[mEngineCount]    = eng;
    mEngineObjs[mEngineCount] = engObj;
    ++mEngineCount;
    return true;
}

bool DeviceImpl::initHardware(DynamicAudioDeviceObj *owner, IOService *provider) {
    if (!owner || !provider) return false;
    mOwner = owner;

    auto *pci = OSDynamicCast(IOPCIDevice, provider);
    if (!pci) return false;

    int debugFlag = 0;
    int forceGen  = 0;
    int disableIn = 0;
    int idleSec   = 15;
    PE_parse_boot_argn("openhda_debug",   &debugFlag, sizeof(debugFlag));
    PE_parse_boot_argn("openhda_generic", &forceGen,  sizeof(forceGen));
    PE_parse_boot_argn("openhda_noinput", &disableIn, sizeof(disableIn));
    PE_parse_boot_argn("openhda_idle",    &idleSec,   sizeof(idleSec));
    mAllowInput    = (disableIn == 0);
    mIdleTimeoutMs = (idleSec > 0) ? (static_cast<uint32_t>(idleSec) * 1000u) : 0u;

    IOWorkLoop *wl = IOAudioBridge::devGetWorkLoop(mOwner);
    if (!wl) return false;
    mWorkLoop = wl;

    mTransport.setCallbacks(this, &DeviceImpl::onUnsolEvent, &DeviceImpl::onStreamWrap);
    if (mBootDriver) {
        mTransport.setPowerWakeCallback(mBootDriver, &OpenHDABootDriver::sEnsurePoweredOnSync);
    }
    if (!mTransport.init(reinterpret_cast<OSObject *>(mOwner), &DeviceImpl::onInterrupt, pci, wl, debugFlag != 0)) {
        return false;
    }

    const uint16_t codecMask = mTransport.getCodecMask();
    bool probed = false;
    for (uint8_t cad = 0; cad < 15; ++cad) {
        if ((codecMask & (1u << cad)) == 0) continue;
        if (mCore.probe(&mTransport, cad, forceGen != 0)) {
            probed = true;
            break;
        }
    }
    if (!probed) {
        const uint16_t pVen = pci->configRead16(kIOPCIConfigVendorID);
        const uint16_t pDev = pci->configRead16(kIOPCIConfigDeviceID);
        const uint32_t pCls = pci->configRead32(kIOPCIConfigRevisionID) >> 8;
        if (AMDHDAController::isAmdController(pVen)) {
            AMDHDAController::logNoAnalogCodec(pVen, pDev);
        } else {
            IntelSST::logNoHdaCodecDiagnostic(IntelSST::isSstController(pVen, pCls));
        }
        mTransport.release();
        return false;
    }

    IOAudioBridge::devSetName(mOwner, mCore.profile().name ? mCore.profile().name : "OpenHDA Audio");
    IOAudioBridge::devSetShortName(mOwner, "OpenHDA");
    IOAudioBridge::devSetManufacturer(mOwner, "OpenHDA");
    IOAudioBridge::devSetTransportType(mOwner, kIOAudioDeviceTransportTypeBuiltIn);
    // Let OpenHDABootDriver be the sole IOPowerManagement child of IOPCIDevice (HDAS)
    // so idle changePowerStateTo(0) drops parent HDAS CurrentPowerState -> 0 and runs ACPI _PS3.
    IOAudioBridge::devSetFamilyManagePower(mOwner, false);
    reinterpret_cast<IOService *>(mOwner)->setProperty("OpenHDAPowerState", "D0 (Active)");

    const auto &prof = mCore.profile();
    const bool isAllMode = (mCore.effectiveDmaMode() == HDADmaMode::AllFeasible);
    uint8_t nextOutSlot = 0;
    if (prof.speaker.dacNid) {
        addEndpointEngine(EndpointKind::Speaker, nextOutSlot++);
    } else if (prof.headphone.dacNid) {
        addEndpointEngine(EndpointKind::Headphone, nextOutSlot++);
    }
    if (isAllMode && prof.spdifOut.dacNid) {
        addEndpointEngine(EndpointKind::SpdifOut, 2);
    }
    if (disableIn == 0 && prof.internalMic.adcNid) {
        addEndpointEngine(EndpointKind::InternalMic, 0);
    } else if (disableIn == 0 && prof.externalMic.adcNid) {
        addEndpointEngine(EndpointKind::ExternalMic, 0);
    }
    // External Headphones & External Microphone are dynamically activated only when plugged in

    if (mEngineCount == 0) {
        mTransport.release();
        return false;
    }

    syncJackStates();

    if (!mCore.hasUnsolJackDetect()) {
        mJackTimer = IOTimerEventSource::timerEventSource(reinterpret_cast<OSObject *>(mOwner), &DeviceImpl::onJackPoll);
        if (mJackTimer && mWorkLoop->addEventSource(mJackTimer) == kIOReturnSuccess) {
            mJackTimer->setTimeoutMS(5000);
        } else if (mJackTimer) {
            mJackTimer->release();
            mJackTimer = nullptr;
        }
    }

    if (mIdleTimeoutMs > 0) {
        mIdleTimer = IOTimerEventSource::timerEventSource(reinterpret_cast<OSObject *>(mOwner), &DeviceImpl::onIdleTimeout);
        if (mIdleTimer && mWorkLoop->addEventSource(mIdleTimer) == kIOReturnSuccess) {
            mIdleTimer->setTimeoutMS(mIdleTimeoutMs);
        } else if (mIdleTimer) {
            mIdleTimer->release();
            mIdleTimer = nullptr;
        }
    }

    IOLog("OpenHDA: ready (%s, %u independent audio engines)\n", prof.name, mEngineCount);
    return true;
}

void DeviceImpl::onStop(IOService *) {
    if (mJackTimer) mJackTimer->cancelTimeout();
    if (mIdleTimer) mIdleTimer->cancelTimeout();
    for (uint32_t i = 0; i < mEngineCount; ++i) {
        if (mEngines[i]) mEngines[i]->performAudioEngineStop();
    }
    mTransport.stopController();
}

void DeviceImpl::onFree() {
    if (mJackTimer) {
        mJackTimer->cancelTimeout();
        if (mWorkLoop) mWorkLoop->removeEventSource(mJackTimer);
        mJackTimer->release();
        mJackTimer = nullptr;
    }
    if (mIdleTimer) {
        mIdleTimer->cancelTimeout();
        if (mWorkLoop) mWorkLoop->removeEventSource(mIdleTimer);
        mIdleTimer->release();
        mIdleTimer = nullptr;
    }
    mWorkLoop = nullptr;
    for (uint32_t i = 0; i < mEngineCount; ++i) {
        if (mEngineObjs[i]) {
            reinterpret_cast<OSObject *>(mEngineObjs[i])->release();
            mEngineObjs[i] = nullptr;
            mEngines[i]    = nullptr;
        }
    }
    mEngineCount = 0;
    mTransport.release();
}

IOReturn DeviceImpl::performPowerStateChange(AudioDevicePowerState oldPowerState,
                                             AudioDevicePowerState newPowerState,
                                             UInt32 *microsecondsUntilComplete) {
    if (microsecondsUntilComplete) *microsecondsUntilComplete = 0;

    if (newPowerState == kAudioDeviceSleep && oldPowerState != kAudioDeviceSleep) {
        if (mJackTimer) mJackTimer->cancelTimeout();
    if (mIdleTimer) mIdleTimer->cancelTimeout();
        for (uint32_t i = 0; i < mEngineCount; ++i) {
            if (mEngines[i]) mEngines[i]->performAudioEngineStop();
        }
        mCore.setPowerState(false);
        mTransport.stopController();
    } else if (oldPowerState == kAudioDeviceSleep && newPowerState != kAudioDeviceSleep) {
        if (mTransport.resumeController()) {
            mCore.setPowerState(true);
            syncJackStates();
            for (uint32_t i = 0; i < mEngineCount; ++i) {
                if (mEngines[i]) mEngines[i]->restoreStreamsAfterWake();
            }
            if (mOwner) IOAudioBridge::devFlushAudioControls(mOwner);
            if (mJackTimer) mJackTimer->setTimeoutMS(5000);
            scheduleIdleCheck();
        }
    }
    return kIOReturnSuccess;
}

} // namespace OpenHDA

// ============================================================================
// OpenHDABootDriver: Early-boot PCI matcher that waits for IOAudioFamily
// ============================================================================
enum : unsigned long {
    kOpenHDAPowerStateOff   = 0, // PCI D3hot + ACPI _PS3
    kOpenHDAPowerStateOn    = 1, // PCI D0 + ACPI _PS0
    kOpenHDAPowerStateCount = 2
};

static IOPMPowerState gOpenHDAPowerStates[kOpenHDAPowerStateCount] = {
    { kIOPMPowerStateVersion1, 0,                 0,           0,           0, 0, 0, 0, 0, 0, 0, 0 },
    { kIOPMPowerStateVersion1, kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0 }
};

#define super IOService
OSDefineMetaClassAndStructors(OpenHDABootDriver, IOService)

bool OpenHDABootDriver::start(IOService *provider) {
    if (!super::start(provider)) return false;

    mPci = OSDynamicCast(IOPCIDevice, provider);
    if (!mPci) {
        IOLog("OpenHDA: boot driver provider is not IOPCIDevice\n");
        return false;
    }

    mWantPowerOn     = 1;
    mHardwarePowerOn = 1;
    mShuttingDown    = 0;

    // Enable native PCI D3hot power management & join HDAS IOPowerManagement tree
    mPci->enablePCIPowerManagement(kPCIPMCSPowerStateD3);
    PMinit();
    provider->joinPMtree(this);
    registerPowerDriver(this, gOpenHDAPowerStates, kOpenHDAPowerStateCount);
    changePowerStateTo(kOpenHDAPowerStateOn);
    setProperty("OpenHDAPowerState", "D0 (Active)");
    mSleepWakeNotifier = registerPrioritySleepWakeInterest(&OpenHDABootDriver::sSystemPowerHandler, this, nullptr);

    IOLog("OpenHDA: boot driver attached to PCI %04X:%04X, waiting for IOAudioFamily...\n",
          mPci->configRead16(kIOPCIConfigVendorID),
          mPci->configRead16(kIOPCIConfigDeviceID));

    // Publish OpenHDABootDriver in IORegistry so companion kexts (e.g. OpenDolby) can match it
    registerService();

    // If IOAudioFamily is already loaded (e.g., manual kmutil load), bind immediately
    if (OpenHDA::IOAudioBridge::bind()) {
        tryBindAndStartAudio();
        return true;
    }

    mWorkLoop = IOWorkLoop::workLoop();
    if (!mWorkLoop) return false;

    mTimer = IOTimerEventSource::timerEventSource(this, &OpenHDABootDriver::onPollTimer);
    if (!mTimer || mWorkLoop->addEventSource(mTimer) != kIOReturnSuccess) {
        return false;
    }
    mTimer->setTimeoutMS(500);
    return true;
}

void OpenHDABootDriver::onPollTimer(OSObject *owner, IOTimerEventSource *) {
    auto *self = OSDynamicCast(OpenHDABootDriver, owner);
    if (self) self->tryBindAndStartAudio();
}

void OpenHDABootDriver::tryBindAndStartAudio() {
    if (mAudioDev) return;

    ++mPollTicks;

    if (!OpenHDA::IOAudioBridge::bind()) {
        // Retry demand-loading IOAudioFamily every 3s once kernelmanagerd comes up
        // (early t=2s attempts often fail before userspace launchd/kernelmanagerd is ready)
        if (!mRequestedLoad && mPollTicks >= 4 && ((mPollTicks - 4) % 6) == 0) {
            if (OpenHDA::IOAudioBridge::requestLoadFamily() == kOSReturnSuccess) {
                mRequestedLoad = true;
            }
        }
        if (mPollTicks < 180 && mTimer) {
            mTimer->setTimeoutMS(500);
        } else {
            IOLog("OpenHDA: timed out waiting for IOAudioFamily after 90s\n");
        }
        return;
    }

    void *devMem = IOMalloc(sizeof(OpenHDA::DeviceImpl));
    if (!devMem) return;
    auto *devImpl = ::new (OpenHDA::DevPlacementTag{}, devMem) OpenHDA::DeviceImpl();
    devImpl->setBootDriver(this);

    mAudioDev = OpenHDA::IOAudioBridge::allocDevice(devImpl);
    if (!mAudioDev) {
        devImpl->~DeviceImpl();
        IOFree(devImpl, sizeof(OpenHDA::DeviceImpl));
        return;
    }

    if (!OpenHDA::IOAudioBridge::devInit(mAudioDev, nullptr)) {
        IOLog("OpenHDA: dynamic OpenHDADevice::init failed\n");
        reinterpret_cast<OSObject *>(mAudioDev)->release();
        mAudioDev = nullptr;
        return;
    }

    auto *devService = reinterpret_cast<IOService *>(mAudioDev);
    if (!devService->attach(mPci)) {
        IOLog("OpenHDA: failed to attach OpenHDADevice to IOPCIDevice\n");
        devService->release();
        mAudioDev = nullptr;
        return;
    }

    if (!OpenHDA::IOAudioBridge::devStart(mAudioDev, mPci)) {
        IOLog("OpenHDA: dynamic OpenHDADevice::start failed\n");
        devService->detach(mPci);
        devService->release();
        mAudioDev = nullptr;
        return;
    }

    IOLog("OpenHDA: delayed binding complete; OpenHDADevice started under PCI controller\n");
}

IOReturn OpenHDABootDriver::callPlatformFunction(const OSSymbol *functionName,
                                                 bool waitForFunction,
                                                 void *param1, void *param2,
                                                 void *param3, void *param4) {
    if (functionName) {
        if (functionName->isEqualTo(OpenHDA::kOpenHDARegisterDspHookFunc)) {
            const auto *hook = static_cast<const OpenHDA::OpenHDADspHook *>(param1);
            if (!OpenHDA::registerDspHook(hook)) return kIOReturnBadArgument;
            setProperty("OpenHDADspAttached", true);
            if (hook->name) setProperty("OpenHDADspName", hook->name);
            return kIOReturnSuccess;
        }
        if (functionName->isEqualTo(OpenHDA::kOpenHDAUnregisterDspHookFunc)) {
            const auto *hook = static_cast<const OpenHDA::OpenHDADspHook *>(param1);
            if (!OpenHDA::unregisterDspHook(hook)) return kIOReturnNotFound;
            setProperty("OpenHDADspAttached", false);
            removeProperty("OpenHDADspName");
            return kIOReturnSuccess;
        }
    }
    return super::callPlatformFunction(functionName, waitForFunction, param1, param2, param3, param4);
}

IOReturn OpenHDABootDriver::setPowerState(unsigned long powerStateOrdinal, IOService *whatDevice) {
    (void)whatDevice;
    if (powerStateOrdinal == kOpenHDAPowerStateOff) {
        if (__atomic_load_n(&mHardwarePowerOn, __ATOMIC_ACQUIRE) != 0) {
            if (mAudioDev && mAudioDev->impl) {
                mAudioDev->impl->handlePmSuspend();
            }
            __atomic_store_n(&mHardwarePowerOn, 0, __ATOMIC_RELEASE);
            setProperty("OpenHDAPowerState", "D3hot (Off)");
        }
    } else {
        if (__atomic_load_n(&mShuttingDown, __ATOMIC_ACQUIRE) != 0) {
            return kIOPMAckImplied;
        }
        if (__atomic_load_n(&mHardwarePowerOn, __ATOMIC_ACQUIRE) == 0) {
            if (mAudioDev && mAudioDev->impl) {
                mAudioDev->impl->handlePmResume();
            }
            __atomic_store_n(&mHardwarePowerOn, 1, __ATOMIC_RELEASE);
            setProperty("OpenHDAPowerState", "D0 (Active)");
        }
    }
    return kIOPMAckImplied;
}

void OpenHDABootDriver::requestPowerOff() {
    __atomic_store_n(&mWantPowerOn, 0, __ATOMIC_RELEASE);
    changePowerStateTo(kOpenHDAPowerStateOff);
}

void OpenHDABootDriver::ensurePoweredOnSync() {
    // Never re-wake HDAS / re-enable EAPD once system shutdown or warm reboot has begun
    if (__atomic_load_n(&mShuttingDown, __ATOMIC_ACQUIRE) != 0) {
        return;
    }
    __atomic_store_n(&mWantPowerOn, 1, __ATOMIC_RELEASE);
    if (__atomic_load_n(&mHardwarePowerOn, __ATOMIC_ACQUIRE) != 0 &&
        getPowerState() == kOpenHDAPowerStateOn) {
        return;
    }
    changePowerStateTo(kOpenHDAPowerStateOn);
    for (int i = 0; i < 500; ++i) {
        if (__atomic_load_n(&mHardwarePowerOn, __ATOMIC_ACQUIRE) != 0 &&
            getPowerState() == kOpenHDAPowerStateOn) {
            break;
        }
        IOSleep(1);
    }
}

void OpenHDABootDriver::sEnsurePoweredOnSync(void *ctx) {
    auto *self = static_cast<OpenHDABootDriver *>(ctx);
    if (self) self->ensurePoweredOnSync();
}

IOReturn OpenHDABootDriver::sSystemPowerHandler(void *target, void *,
                                                UInt32 messageType, IOService *,
                                                void *, vm_size_t) {
    auto *self = static_cast<OpenHDABootDriver *>(target);
    if (!self) return kIOReturnSuccess;
    if (messageType == kIOMessageSystemWillPowerOff || messageType == kIOMessageSystemWillRestart) {
        // Latch shutdown FIRST so late coreaudiod teardown verbs cannot re-wake HDAS/EAPD
        __atomic_store_n(&self->mShuttingDown, 1, __ATOMIC_RELEASE);
        if (__atomic_load_n(&self->mHardwarePowerOn, __ATOMIC_ACQUIRE) != 0) {
            if (self->mAudioDev && self->mAudioDev->impl) {
                self->mAudioDev->impl->handlePmSuspend(true);
            }
            __atomic_store_n(&self->mHardwarePowerOn, 0, __ATOMIC_RELEASE);
            self->setProperty("OpenHDAPowerState", "D3hot (Off)");
        }
    }
    return kIOReturnSuccess;
}

void OpenHDABootDriver::systemWillShutdown(IOOptionBits specifier) {
    __atomic_store_n(&mShuttingDown, 1, __ATOMIC_RELEASE);
    if (__atomic_load_n(&mHardwarePowerOn, __ATOMIC_ACQUIRE) != 0) {
        if (mAudioDev && mAudioDev->impl) {
            mAudioDev->impl->handlePmSuspend(true);
        }
        __atomic_store_n(&mHardwarePowerOn, 0, __ATOMIC_RELEASE);
        setProperty("OpenHDAPowerState", "D3hot (Off)");
    }
    super::systemWillShutdown(specifier);
}

void OpenHDABootDriver::stop(IOService *provider) {
    if (mSleepWakeNotifier) {
        mSleepWakeNotifier->remove();
        mSleepWakeNotifier = nullptr;
    }
    PMstop();
    OpenHDA::unregisterDspHook(nullptr);
    if (mTimer) {
        mTimer->cancelTimeout();
    }
    if (mAudioDev) {
        auto *devService = reinterpret_cast<IOService *>(mAudioDev);
        devService->terminate();
        devService->detach(mPci);
        devService->release();
        mAudioDev = nullptr;
    }
    super::stop(provider);
}

void OpenHDABootDriver::free() {
    if (mTimer) {
        if (mWorkLoop) mWorkLoop->removeEventSource(mTimer);
        mTimer->release();
        mTimer = nullptr;
    }
    OSSafeReleaseNULL(mWorkLoop);
    super::free();
}
