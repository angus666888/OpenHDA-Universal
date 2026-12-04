//
//  AMDHDAController.cpp
//  OpenHDA
//

#include "AMDHDAController.hpp"
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/IOLib.h>

namespace OpenHDA {

static constexpr uint8_t kAmdSbMiscCntr2Reg = 0x42u; // ATI/AMD HDA snoop control register

bool AMDHDAController::isAmdController(uint16_t pciVendor) {
    return (pciVendor == 0x1022u || pciVendor == 0x1002u);
}

bool AMDHDAController::isRyzenAnalogHda(uint16_t pciVendor, uint16_t pciDevice) {
    return (pciVendor == 0x1022u) &&
           (pciDevice == 0x15E3u || pciDevice == 0x1457u || pciDevice == 0x157Au || pciDevice == 0x780Du);
}

void AMDHDAController::configurePciQuirks(IOPCIDevice *pci, uint16_t pciVendor, uint16_t pciDevice) {
    if (!pci || !isAmdController(pciVendor)) return;

    IOLog("OpenHDA/AMD: attached to %04X:%04X (%s)\n",
          pciVendor, pciDevice,
          isRyzenAnalogHda(pciVendor, pciDevice) ? "Ryzen/FCH Analog HDA" : "AMD/ATI HDA");

    // Do NOT touch Intel TCSEL (0x44). Instead, ensure PCIe No-Snoop is cleared and
    // enable ATI/AMD SB snoop bit (bit 0..2 / 0x42) when applicable on FCH controllers.
    if (pciVendor == 0x1022u) {
        const uint8_t misc2 = pci->configRead8(kAmdSbMiscCntr2Reg);
        if ((misc2 & 0x07u) != 0x02u) {
            pci->configWrite8(kAmdSbMiscCntr2Reg, static_cast<uint8_t>((misc2 & 0xF8u) | 0x02u));
        }
    }
}

void AMDHDAController::logNoAnalogCodec(uint16_t pciVendor, uint16_t pciDevice) {
    if (!isAmdController(pciVendor)) return;
    if (pciVendor == 0x1002u) {
        IOLog("OpenHDA/AMD: %04X:%04X is a Radeon HDMI/DP digital audio controller (no analog codec)\n",
              pciVendor, pciDevice);
    } else {
        IOLog("OpenHDA/AMD: no analog HDA codec responded on %04X:%04X (check s2idle/ACPI or AMD ACP 1022:15E2 PDM mic)\n",
              pciVendor, pciDevice);
    }
}

} // namespace OpenHDA
