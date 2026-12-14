#pragma once
/* BCM2712 PCIe1 (external FFC connector) root complex bring-up when the bootloader left the link down.
 * Sequence and register values follow Linux drivers/pci/controller/pcie-brcmstb.c (BCM2712 path),
 * drivers/reset/reset-brcmstb{,-rescal}.c and bcm2712.dtsi from raspberrypi/linux rpi-6.12.y. */

#include "vma2_kpi.hpp"

namespace ravyn::pcie {

/* Resets and configures the RC mapped at rc, trains the link (Gen max_gen) and assigns BAR0 of the
 * single endpoint (bus 1, device 0) at PCIe address 0, i.e. CPU address platform::kPcie1MemBase.
 * Returns false on any failure. */
bool bring_up_pcie1(MmioRegion &rc, uint8_t max_gen) noexcept;

/* Config space of the endpoint (bus 1, device 0, function 0) through the RC's EXT_CFG window. */
uint32_t ep_rd32(MmioRegion &rc, uint16_t off) noexcept;
void ep_wr32(MmioRegion &rc, uint16_t off, uint32_t val) noexcept;

}  // namespace ravyn::pcie
