//
//  AMDHDAController.hpp
//  OpenHDA
//
//  Isolated AMD / ATI Azalia & Ryzen HD Audio controller helpers:
//    - Detects AMD Ryzen / FCH HDA controllers (0x1022, e.g. 1022:15E3) and ATI HDA (0x1002)
//    - Applies AMD-specific PCI/DMA coherency & CORB/RIRB sync-write quirks (without touching Intel TCSEL)
//    - Distinguishes analog Ryzen HDA (1022:15E3) from GPU HDMI HDA (1002:xxxx) & logs ACP PDM boundary
//

#ifndef OPENHDA_AMD_HDA_CONTROLLER_HPP
#define OPENHDA_AMD_HDA_CONTROLLER_HPP

#include <stdint.h>

class IOPCIDevice;

namespace OpenHDA {

class AMDHDAController {
public:
    static bool isAmdController(uint16_t pciVendor);
    static bool isRyzenAnalogHda(uint16_t pciVendor, uint16_t pciDevice);
    static void configurePciQuirks(IOPCIDevice *pci, uint16_t pciVendor, uint16_t pciDevice);
    static void logNoAnalogCodec(uint16_t pciVendor, uint16_t pciDevice);
};

} // namespace OpenHDA

#endif // OPENHDA_AMD_HDA_CONTROLLER_HPP
