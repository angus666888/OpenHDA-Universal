//
//  IntelSST.hpp
//  OpenHDA
//
//  Isolated Intel Smart Sound Technology (SST / cAVS) controller helpers:
//    - Detects Intel cAVS/SST PCI classes (0x040100 / 0x040380)
//    - Walks HDA Extended Capabilities (AZX_REG_LLCH 0x14) to locate Processing Pipe (PP)
//    - Clears PPCTL.GPROCEN to decouple Xtensa DSP and enable standard Host-DMA HDA mode
//

#ifndef OPENHDA_INTEL_SST_HPP
#define OPENHDA_INTEL_SST_HPP

#include <stdint.h>

namespace OpenHDA {

class HDAOpenTransport;

class IntelSST {
public:
    static bool isSstController(uint16_t pciVendor, uint32_t pciClass);
    static void decoupleDspForHostHda(HDAOpenTransport *transport, uint16_t pciVendor, uint32_t pciClass);
    static void logNoHdaCodecDiagnostic(bool isSst);
};

} // namespace OpenHDA

#endif // OPENHDA_INTEL_SST_HPP
