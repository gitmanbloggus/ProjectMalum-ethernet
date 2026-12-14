/* BCM2712 PCIe1 root complex bring-up. Register offsets, bit masks and values are taken from
 * raspberrypi/linux rpi-6.12.y (GPL-2.0, register facts only; this is an independent implementation):
 *   drivers/pci/controller/pcie-brcmstb.c   brcm_pcie_probe/setup/start_link, BCM2712 cfg
 *   drivers/reset/reset-brcmstb.c           SW_INIT set/clear bank layout ("bridge" reset 43)
 *   drivers/reset/reset-brcmstb-rescal.c    RESCAL start/status handshake
 *   arch/arm64/boot/dts/broadcom/bcm2712.dtsi and bcm2712-rpi-5-b.dts (pcie1 windows, clkreq "safe")
 */

#include "pcie_bcm2712.hpp"
#include "malum_platform.hpp"

namespace ravyn::pcie {

namespace {

constexpr uint64_t kBcmResetPa = 0x1001504318ULL; /* brcm,brcmstb-reset @ soc 0x1504318 */
constexpr uint64_t kRescalPa = 0x1000119500ULL;   /* brcm,bcm7216-pcie-sata-rescal @ soc 0x119500 */
constexpr uint32_t kBridgeResetId = 43u;          /* pcie1 resets = <&bcm_reset 43> */
constexpr uint32_t kSwInitSet = 0x00u, kSwInitClear = 0x04u, kSwInitBankSize = 0x18u;
constexpr uint32_t kRescalStart = 0x0u, kRescalStatus = 0x8u;

/* RC registers (pcie_offsets_bcm7712 and pcie-brcmstb.c defines) */
constexpr uint32_t kCapRegs = 0x00acu;
constexpr uint32_t kVendorSpecificReg1 = 0x0188u;
constexpr uint32_t kPriv1IdVal3 = 0x043cu;
constexpr uint32_t kPriv1LinkCap = 0x04dcu;
constexpr uint32_t kPriv1RootCap = 0x04f8u;
constexpr uint32_t kMdioAddr = 0x1100u, kMdioWrData = 0x1104u;
constexpr uint32_t kPlPhyCtl15 = 0x184cu;
constexpr uint32_t kMiscCtrl = 0x4008u;
constexpr uint32_t kMemWin0Lo = 0x400cu, kMemWin0Hi = 0x4010u;
constexpr uint32_t kRcBar1CfgLo = 0x402cu, kRcBar1CfgHi = 0x4030u;
constexpr uint32_t kRcConfigRetryTimeout = 0x405cu;
constexpr uint32_t kPcieCtrl = 0x4064u;
constexpr uint32_t kPcieStatus = 0x4068u;
constexpr uint32_t kMemWin0BaseLimit = 0x4070u;
constexpr uint32_t kMemWin0BaseHi = 0x4080u, kMemWin0LimitHi = 0x4084u;
constexpr uint32_t kMiscCtrl1 = 0x40a0u, kUbusCtrl = 0x40a4u, kUbusTimeout = 0x40a8u;
constexpr uint32_t kUbusBar1RemapLo = 0x40acu, kUbusBar1RemapHi = 0x40b0u;
constexpr uint32_t kHardDebug = 0x4304u;
constexpr uint32_t kAxiIntfCtrl = 0x416cu, kAxiReadErrorData = 0x4170u;

constexpr uint32_t kCtrlPerstb = 1u << 2;
constexpr uint32_t kStatusPhyLinkUp = 1u << 4, kStatusDlActive = 1u << 5, kStatusRcMode = 1u << 7;
constexpr uint32_t kHdClkreqDebugEn = 1u << 1, kHdRefclkOvrdEn = 1u << 16, kHdRefclkOvrdOut = 1u << 20;
constexpr uint32_t kHdL1ssEnable = 1u << 21, kHdSerdesIddq = 1u << 27;
constexpr uint32_t kHdClkreqMask = kHdClkreqDebugEn | kHdRefclkOvrdEn | kHdRefclkOvrdOut | kHdL1ssEnable;

/* DT pcie1 windows: outbound PCIe 0 -> CPU 0x1b_0000_0000 (~4 GiB, 32-bit non-prefetchable);
 * inbound PCIe 0x10_0000_0000 -> CPU 0 (64 GiB, BAR1 size code log2(64G) - 15 = 0x15). */
constexpr uint64_t kOutboundSize = 0xfffffffcULL;
constexpr uint64_t kInboundPciBase = 0x1000000000ULL;
constexpr uint32_t kInboundSizeCode = 0x15u;

void rmw(MmioRegion &r, uint32_t off, uint32_t clear, uint32_t set) noexcept {
    r.wr32(off, (r.rd32(off) & ~clear) | set);
}

bool link_up(MmioRegion &rc) noexcept {
    const uint32_t st = rc.rd32(kPcieStatus);
    return (st & (kStatusPhyLinkUp | kStatusDlActive)) == (kStatusPhyLinkUp | kStatusDlActive);
}

void bridge_reset(MmioRegion &rst, bool assert) noexcept {
    const uint32_t off = (kBridgeResetId >> 5) * kSwInitBankSize + (assert ? kSwInitSet : kSwInitClear);
    rst.wr32(off, 1u << (kBridgeResetId & 31u));
    udelay(200u); /* reset-brcmstb: up to 14 us worst case, plus slack */
}

bool rescal(MmioRegion &r) noexcept {
    rmw(r, kRescalStart, 0u, 1u);
    if (!(r.rd32(kRescalStart) & 1u)) return false;
    bool done = false;
    for (uint32_t us = 0; us <= 1000u && !done; us += 100u) {
        done = (r.rd32(kRescalStatus) & 1u) != 0u;
        if (!done) udelay(100u);
    }
    rmw(r, kRescalStart, 1u, 0u);
    return done;
}

bool mdio_write(MmioRegion &rc, uint8_t regad, uint16_t data) noexcept {
    rc.wr32(kMdioAddr, regad); /* port 0, cmd write */
    (void)rc.rd32(kMdioAddr);
    rc.wr32(kMdioWrData, 0x80000000u | data);
    for (uint32_t us = 0; us <= 100u; us += 10u) {
        if (!(rc.rd32(kMdioWrData) & 0x80000000u)) return true;
        udelay(10u);
    }
    return false;
}

void set_outbound_win0(MmioRegion &rc, uint64_t cpu, uint64_t pci, uint64_t size) noexcept {
    rc.wr32(kMemWin0Lo, static_cast<uint32_t>(pci));
    rc.wr32(kMemWin0Hi, static_cast<uint32_t>(pci >> 32));
    const uint64_t base_mb = cpu >> 20, limit_mb = (cpu + size - 1u) >> 20;
    rmw(rc, kMemWin0BaseLimit, 0xfff0fff0u,
        ((static_cast<uint32_t>(base_mb) & 0xfffu) << 4) | ((static_cast<uint32_t>(limit_mb) & 0xfffu) << 20));
    rmw(rc, kMemWin0BaseHi, 0xffu, static_cast<uint32_t>(base_mb >> 12) & 0xffu);
    rmw(rc, kMemWin0LimitHi, 0xffu, static_cast<uint32_t>(limit_mb >> 12) & 0xffu);
}

/* brcm_pcie_post_setup_bcm2712: 54 MHz refclk PHY setup, timeouts, AXI QoS fixes. */
bool post_setup_bcm2712(MmioRegion &rc) noexcept {
    static constexpr uint8_t kRegs[] = {0x16, 0x17, 0x18, 0x19, 0x1b, 0x1c, 0x1e};
    static constexpr uint16_t kData[] = {0x50b9, 0xbda1, 0x0094, 0x97b4, 0x5030, 0x5030, 0x0007};
    if (!mdio_write(rc, 0x1f, 0x1600)) return false;
    for (uint32_t i = 0; i < sizeof(kRegs); ++i) {
        if (!mdio_write(rc, kRegs[i], kData[i])) return false;
    }
    udelay(200u);
    rmw(rc, kPlPhyCtl15, 0xffu, 0x12u); /* PM clock period 18.52 ns */
    rmw(rc, kUbusCtrl, 0u, (1u << 13) | (1u << 19)); /* no UBUS error replies; reads return all-ones */
    rc.wr32(kAxiReadErrorData, 0xffffffffu);
    rc.wr32(kUbusTimeout, 0x0B2D0000u);           /* ~250 ms */
    rc.wr32(kRcConfigRetryTimeout, 0x0ABA0000u);  /* ~240 ms */
    rmw(rc, kAxiIntfCtrl, 1u << 7, (1u << 13) | (1u << 12) | (1u << 11));
    if (!(rc.rd32(kAxiIntfCtrl) & (1u << 12))) rmw(rc, kAxiIntfCtrl, 0x3fu, 15u);
    rmw(rc, kMiscCtrl1, 1u << 5, 0u); /* VDM QoS reception off */
    return true;
}

/* Bridge bus numbers, BAR0 assignment at PCIe address 0, and a forwarding window covering it. */
bool configure_endpoint(MmioRegion &rc) noexcept {
    rc.wr32(0x18u, 0x00010100u); /* primary 0, secondary 1, subordinate 1 */
    const uint32_t cmd = ep_rd32(rc, 0x04u);
    ep_wr32(rc, 0x04u, cmd & ~0x7u); /* decode off while sizing */
    const uint32_t bar0 = ep_rd32(rc, 0x10u);
    const bool is64 = ((bar0 >> 1) & 3u) == 2u;
    ep_wr32(rc, 0x10u, 0xffffffffu);
    uint64_t mask = ep_rd32(rc, 0x10u) & ~0xfULL;
    if (is64) {
        ep_wr32(rc, 0x14u, 0xffffffffu);
        mask |= static_cast<uint64_t>(ep_rd32(rc, 0x14u)) << 32;
    } else {
        mask |= 0xffffffff00000000ULL;
    }
    const uint64_t size = ~mask + 1u;
    if (bar0 & 1u || size == 0u || size > 0x40000000ULL) {
        klog("[PI5-PCIE] Endpoint BAR0=0x%08x size=0x%llx unsupported\n", bar0, size);
        return false;
    }
    ep_wr32(rc, 0x10u, 0u);
    if (is64) ep_wr32(rc, 0x14u, 0u);
    const uint32_t limit = static_cast<uint32_t>((size - 1u) >> 16) & 0xfff0u;
    rc.wr32(0x20u, limit << 16);      /* memory base 0, limit covering BAR0 (1 MiB granularity) */
    rc.wr32(0x24u, 0x0000fff0u);      /* prefetchable window off (base > limit) */
    rc.wr32(0x28u, 0u);
    rc.wr32(0x2cu, 0u);
    rc.wr32(0x1cu, 0x000000f0u);      /* I/O window off */
    rmw(rc, 0x04u, 0u, 0x6u);         /* RC: memory space + bus master */
    klog("[PI5-PCIE] Endpoint BAR0 %s %llu KiB at PCIe 0x0\n", is64 ? "64-bit" : "32-bit", size >> 10);
    return true;
}

}  // namespace

uint32_t ep_rd32(MmioRegion &rc, uint16_t off) noexcept {
    rc.wr32(platform::kPcieExtCfgIndex, 1u << 20); /* bus 1, devfn 0 */
    platform::dsb_sy();
    return rc.rd32(platform::kPcieExtCfgData + (off & 0xffcu));
}

void ep_wr32(MmioRegion &rc, uint16_t off, uint32_t val) noexcept {
    rc.wr32(platform::kPcieExtCfgIndex, 1u << 20);
    platform::dsb_sy();
    rc.wr32(platform::kPcieExtCfgData + (off & 0xffcu), val);
    platform::dsb_sy();
}

bool bring_up_pcie1(MmioRegion &rc, uint8_t max_gen) noexcept {
    MmioRegion rst{}, rescal_regs{}, pcie2{};
    if (!rst.map(kBcmResetPa, 0x30u) || !rescal_regs.map(kRescalPa, 0x10u) ||
        !pcie2.map(platform::kPcie2RcBase, 0x10000u)) {
        return false;
    }

    /* brcm_pcie_probe: release bridge reset, run resistor calibration (BCM2712 has no PHY ctl).
     * RESCAL is shared by all RCs and Linux runs it once; if PCIe2 (RP1) is already linked, firmware
     * has calibrated, and re-running it under the live RP1 link is avoided. */
    bridge_reset(rst, false);
    if (link_up(pcie2)) {
        klog("[PI5-PCIE] RESCAL skipped: PCIe2 (RP1) link already up\n");
    } else if (!rescal(rescal_regs)) {
        klog("[PI5-PCIE] RESCAL timed out\n");
        return false;
    }

    /* brcm_pcie_setup. PERST# is asserted first so a bootloader-trained link is cleanly reset. */
    rmw(rc, kPcieCtrl, kCtrlPerstb, 0u);
    bridge_reset(rst, true);
    bridge_reset(rst, false);
    rmw(rc, kHardDebug, kHdSerdesIddq, 0u);
    udelay(200u);
    /* SCB_ACCESS_EN, CFG_READ_UR_MODE, MAX_BURST_SIZE=512 B (2), RCB_MPS_MODE, RCB_64B_MODE */
    rmw(rc, kMiscCtrl, 0x300000u, (1u << 12) | (1u << 13) | (2u << 20) | (1u << 10) | (1u << 7));
    rc.wr32(kRcBar1CfgLo, static_cast<uint32_t>(kInboundPciBase) | kInboundSizeCode);
    rc.wr32(kRcBar1CfgHi, static_cast<uint32_t>(kInboundPciBase >> 32));
    rc.wr32(kUbusBar1RemapLo, 0x0u | 1u); /* CPU 0, ACCESS_EN */
    rc.wr32(kUbusBar1RemapHi, 0x0u);
    if (!(rc.rd32(kPcieStatus) & kStatusRcMode)) {
        klog("[PI5-PCIE] Controller strapped as endpoint, not root complex\n");
        return false;
    }
    rmw(rc, kPriv1LinkCap, 0xc00u, 3u << 10);      /* advertise ASPM L0s + L1 */
    rmw(rc, kPriv1IdVal3, 0xffffffu, 0x060400u);   /* class: PCI-PCI bridge */
    set_outbound_win0(rc, platform::kPcie1MemBase, 0u, kOutboundSize);
    rmw(rc, kVendorSpecificReg1, 0xcu, 0u);        /* little-endian inbound */
    if (!post_setup_bcm2712(rc)) {
        klog("[PI5-PCIE] PHY MDIO write timed out\n");
        return false;
    }

    /* brcm_pcie_start_link */
    rmw(rc, kPriv1LinkCap, 0xfu, max_gen);
    rc.wr16(kCapRegs + 0x30u, static_cast<uint16_t>((rc.rd16(kCapRegs + 0x30u) & ~0xfu) | max_gen));
    rmw(rc, kHardDebug, kHdClkreqMask, 0u);
    rmw(rc, kPcieCtrl, 0u, kCtrlPerstb);
    kpi_IOSleep(100u); /* PCIe CEM: 100 ms after PERST# deassertion */
    for (uint32_t ms = 0; ms < 100u && !link_up(rc); ms += 5u) kpi_IOSleep(5u);
    if (!link_up(rc)) {
        klog("[PI5-PCIE] Link did not train (status=0x%08x)\n", rc.rd32(kPcieStatus));
        return false;
    }
    /* clkreq-mode "safe" (bcm2712-rpi-5-b.dts): RC drives refclk; L1 substates un-advertised */
    rmw(rc, kHardDebug, kHdClkreqMask, kHdRefclkOvrdOut | kHdRefclkOvrdEn);
    rmw(rc, kPriv1RootCap, 0xf8u, 2u << 3);
    if (rc.rd16(kCapRegs + 0x1eu) & 1u) { /* RTCAP.CRSVIS -> RTCTL.CRSSVE */
        rc.wr16(kCapRegs + 0x1cu, static_cast<uint16_t>(rc.rd16(kCapRegs + 0x1cu) | (1u << 4)));
    }
    const uint16_t lnksta = rc.rd16(kCapRegs + 0x12u);
    klog("[PI5-PCIE] PCIe1 link up: Gen%u x%u\n", lnksta & 0xfu, (lnksta >> 4) & 0x3fu);
    return configure_endpoint(rc);
}

}  // namespace ravyn::pcie
