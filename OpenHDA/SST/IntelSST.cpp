//
//  IntelSST.cpp
//  OpenHDA
//

#include "IntelSST.hpp"
#include "../HDA/HDAOpenTransport.hpp"
#include <IOKit/IOLib.h>

namespace OpenHDA {

static constexpr uint32_t kRegLLCH        = 0x14u;  // Global Lower Link Capabilities Header
static constexpr uint32_t kExtCapPP       = 0x003u; // Processing Pipe (PP) capability ID
static constexpr uint32_t kRegPpCtlOffset = 0x04u;  // PPCTL register offset inside PP cap
static constexpr uint32_t kPpCtlGprocEn   = (1u << 30);

bool IntelSST::isSstController(uint16_t pciVendor, uint32_t pciClass) {
    return (pciVendor == 0x8086u) && (pciClass == 0x040100u || pciClass == 0x040380u);
}

void IntelSST::decoupleDspForHostHda(HDAOpenTransport *transport, uint16_t pciVendor, uint32_t pciClass) {
    if (!transport || !isSstController(pciVendor, pciClass)) return;

    IOLog("OpenHDA/SST: Intel SST/cAVS controller detected (class=0x%06X), decoupling DSP for host-DMA mode\n", pciClass);

    uint32_t capOff = transport->read32(kRegLLCH) & 0xFFFFu;
    for (int hops = 0; hops < 16 && capOff >= 0x100u && capOff < 0x1000u; ++hops) {
        const uint32_t hdr   = transport->read32(capOff);
        const uint32_t capId = (hdr >> 16) & 0xFFFu;
        if (capId == kExtCapPP) {
            const uint32_t ppctl = transport->read32(capOff + kRegPpCtlOffset);
            if (ppctl & kPpCtlGprocEn) {
                transport->write32(capOff + kRegPpCtlOffset, ppctl & ~kPpCtlGprocEn);
                IOLog("OpenHDA/SST: cleared PPCTL.GPROCEN at 0x%03X\n", capOff);
            }
            return;
        }
        capOff = hdr & 0xFFFFu;
    }
}

void IntelSST::logNoHdaCodecDiagnostic(bool isSst) {
    if (isSst) {
        IOLog("OpenHDA/SST: no HDA codec found on CORB/RIRB (pure I2S/SoundWire/DMIC SST requires Intel SOF DSP firmware)\n");
    } else {
        IOLog("OpenHDA: no analog/digital HDA codec found on CORB/RIRB\n");
    }
}

} // namespace OpenHDA
