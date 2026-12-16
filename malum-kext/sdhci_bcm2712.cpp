/* Clean-room Ultra-High-Speed BCM2712 SDHCI v3.0 (0x1000fff000) driver &
 * IOBlockStorageDevice service for Project Malum (macOS 27.2.1 on Raspberry Pi 5).
 *
 * Features:
 *   - Clean hardware microSD VCC power-cycle via gio_aon[4] (safe warm reboots from 1.8V)
 *   - BCM2712 Delay-Line PHY unlock via SDIO_CFG (+0x400: MAX_50MHZ_MODE + SD_PIN_SEL)
 *   - Full SD 3.01 UHS-I 1.8V signaling handshake (ACMD41 S18R/XPC + CMD11 + gio_aon[3])
 *   - UHS-I SDR104 (200 MHz) / SDR50 (100 MHz) / DDR50 / High-Speed (50 MHz) auto-negotiation
 *     with 800 mA / 400 mA current limit selection + Hardware CMD19 Sampling Clock Tuning
 *   - Zero-CPU-overhead 64-bit ADMA2 Scatter-Gather Direct DMA (512 KiB bursts + Auto-CMD23)
 *   - Automatic CRC/GPT verification + graceful speed/PIO fallback if any card declines UHS
 */

#include "sdhci_bcm2712.hpp"
#include "led_bcm2712.hpp"
#include "vma2_kpi.hpp"

namespace ravyn::sdhci {

namespace {

inline constexpr uint64_t kSdhciPhys       = 0x1000fff000ULL;
inline constexpr uint64_t kGioAonPhys      = 0x107d517c00ULL;
inline constexpr uint64_t kBlockSize       = 512ULL;
inline constexpr uint32_t kMaxChunkSectors = 1024u;  /* 512 KiB ADMA2 bursts! */
inline constexpr size_t   kDmaBufBytes     = kMaxChunkSectors * kBlockSize;
inline constexpr uint32_t kMaxAdmaDescs    = 128u;

/* SDHCI v3.0 standard register offsets */
inline constexpr uint32_t kRegSdmaArg2   = 0x00u;  /* Auto-CMD23 block count in ADMA2 mode */
inline constexpr uint32_t kRegBlkSizeCnt = 0x04u;
inline constexpr uint32_t kRegArg        = 0x08u;
inline constexpr uint32_t kRegXferCmd    = 0x0Cu;
inline constexpr uint32_t kRegResp0      = 0x10u;
inline constexpr uint32_t kRegDataPort   = 0x20u;
inline constexpr uint32_t kRegPresent    = 0x24u;
inline constexpr uint32_t kRegHostCtl1   = 0x28u;
inline constexpr uint32_t kRegClockCtl   = 0x2Cu;
inline constexpr uint32_t kRegIntStatus  = 0x30u;
inline constexpr uint32_t kRegIntStsEn   = 0x34u;
inline constexpr uint32_t kRegIntSigEn   = 0x38u;
inline constexpr uint32_t kRegAutoCmdErr = 0x3Cu;
inline constexpr uint32_t kRegHostCtl2_16= 0x3Eu;  /* 16-bit Host Control 2 */
inline constexpr uint32_t kRegCap0       = 0x40u;
inline constexpr uint32_t kRegCap1       = 0x44u;
inline constexpr uint32_t kRegAdmaErr    = 0x54u;
inline constexpr uint32_t kRegAdmaAddrLo = 0x58u;
inline constexpr uint32_t kRegAdmaAddrHi = 0x5Cu;

/* BCM2712 SDIO_CFG register block (at kSdhciPhys + 0x400) */
inline constexpr uint32_t kCfgBase           = 0x400u;
inline constexpr uint32_t kCfgSdPinSel       = kCfgBase + 0x044u;
inline constexpr uint32_t kCfgCqCapability   = kCfgBase + 0x04Cu;
inline constexpr uint32_t kCfgMax50MhzMode   = kCfgBase + 0x1ACu;

/* BCM2712 Always-On GPIO (gio_aon @ 0x107d517c00)
 * bcm2712-rpi-5-b.dts:
 *   pin 3: sd_io_1v8_reg (0 = 3.3V, 1 = 1.8V)
 *   pin 4: sd_vcc_reg    (0 = OFF,  1 = 3.3V ON) */
inline constexpr uint32_t kGioData  = 0x04u;
inline constexpr uint32_t kGioIoDir = 0x08u;
inline constexpr uint32_t kPinIo1v8 = (1u << 3);
inline constexpr uint32_t kPinVccEn = (1u << 4);

/* SDHCI Host Control 2 (16-bit @ 0x3E) bits */
inline constexpr uint16_t kHc2UhsMask   = 0x0007u;
inline constexpr uint16_t kHc2UhsSdr25  = 0x0001u;
inline constexpr uint16_t kHc2UhsSdr50  = 0x0002u;
inline constexpr uint16_t kHc2UhsSdr104 = 0x0003u;
inline constexpr uint16_t kHc2UhsDdr50  = 0x0004u;
inline constexpr uint16_t kHc2Sig1v8    = 0x0008u;
inline constexpr uint16_t kHc2ExecTune  = 0x0040u;
inline constexpr uint16_t kHc2TunedClk  = 0x0080u;

/* SDHCI command response flags (placed in upper 16 bits of kRegXferCmd) */
inline constexpr uint32_t kRespNone    = 0x00u;
inline constexpr uint32_t kResp136     = 0x01u | 0x08u;          /* R2 */
inline constexpr uint32_t kResp48      = 0x02u | 0x08u | 0x10u;  /* R1/R6/R7 */
inline constexpr uint32_t kResp48NoCrc = 0x02u;                  /* R3 (ACMD41) */
inline constexpr uint32_t kResp48Busy  = 0x03u | 0x08u | 0x10u;  /* R1b */

/* SDHCI v3.0 64-bit ADMA2 descriptor (96-bit / 12 bytes, packed) */
struct __attribute__((packed, aligned(4))) Adma2Desc64 {
    uint16_t cmd;      /* bit0=Valid, bit1=End, bits[5:4]=10 (Tran) -> 0x21 / 0x23 */
    uint16_t len;      /* transfer bytes (0 encodes 65536 bytes) */
    uint32_t addr_lo;
    uint32_t addr_hi;
};
static_assert(sizeof(Adma2Desc64) == 12u, "SDHCI v3.0 ADMA2 64-bit descriptor must be 12 bytes");

struct PhysSeg {
    uint64_t phys;
    uint32_t len;
};

/* Object layout: 0x200 bytes total (base IOBlockStorageDevice <= 0x100 bytes). */
inline constexpr uint32_t kInstanceSize = 0x200u;

struct Controller {
    MmioRegion mmio;
    MmioRegion gio_aon;
    IOLock *lock;

    /* Physically-backed DMA descriptor ring + 512 KiB data buffer */
    IOBufferMemoryDescriptor *desc_md;
    Adma2Desc64 *desc_va;
    uint64_t desc_pa;

    IOBufferMemoryDescriptor *dma_md;
    uint8_t *bounce;
    PhysSeg dma_segs[kMaxAdmaDescs];
    uint32_t dma_seg_count;

    uint64_t block_count;
    uint64_t capacity_bytes;
    uint32_t base_clock_hz;
    uint32_t active_mhz;
    uint32_t rca;
    bool sdhc;
    bool uhs_1v8;
    bool use_adma2;
    bool has_cmd23;
    bool read_only;
    bool online;
    const char *mode_name;
};

Controller g_ctl{};
CustomMetaClass g_meta{};
uint64_t *g_vptr = nullptr;
void *g_instance = nullptr;

/* =========================================================================
 * Low-level BCM2712 GPIO / PHY / Clock / Command Helpers
 * ========================================================================= */
void gio_set_sd_rails(bool vcc_on, bool io_1v8) noexcept {
    if (!g_ctl.gio_aon.valid()) return;
    /* Configure pins 3 and 4 as outputs (IODIR bit = 0 means output on brcmstb-gpio) */
    uint32_t dir = g_ctl.gio_aon.rd32(kGioIoDir);
    dir &= ~(kPinIo1v8 | kPinVccEn);
    g_ctl.gio_aon.wr32(kGioIoDir, dir);

    uint32_t data = g_ctl.gio_aon.rd32(kGioData);
    if (io_1v8) data |= kPinIo1v8; else data &= ~kPinIo1v8;
    if (vcc_on) data |= kPinVccEn; else data &= ~kPinVccEn;
    g_ctl.gio_aon.wr32(kGioData, data);
}

void cfg_init_2712(uint32_t base_mhz) noexcept {
    /* Unlock BCM2712 Delay-Line PHY for clocks > 50 MHz (SDR50 / SDR104 200 MHz!) */
    uint32_t m50 = g_ctl.mmio.rd32(kCfgMax50MhzMode);
    m50 &= ~1u;
    m50 |= (1u << 31);
    g_ctl.mmio.wr32(kCfgMax50MhzMode, m50);

    /* Select SD pin timing (not eMMC) */
    uint32_t psel = g_ctl.mmio.rd32(kCfgSdPinSel);
    psel = (psel & ~3u) | 2u;
    g_ctl.mmio.wr32(kCfgSdPinSel, psel);

    /* Program CQ timer frequency */
    g_ctl.mmio.wr32(kCfgCqCapability, (3u << 12) | (base_mhz ? base_mhz : 200u));
}

bool reset_lines(uint32_t mask) noexcept {
    const uint32_t reg = g_ctl.mmio.rd32(kRegClockCtl);
    g_ctl.mmio.wr32(kRegClockCtl, (reg & 0x00FFFFFFu) | ((mask & 0x07u) << 24));
    for (uint32_t i = 0; i < 100000u; ++i) {
        if (((g_ctl.mmio.rd32(kRegClockCtl) >> 24) & mask) == 0u) return true;
        udelay(2u);
    }
    return false;
}

bool set_clock(uint32_t target_hz) noexcept {
    /* Keep timeout counter at max (0x0E) while gating SD clock off */
    g_ctl.mmio.wr32(kRegClockCtl, (0x0Eu << 16));
    udelay(50u);

    /* Ensure BCM2712 SD pin timing is active before changing clock */
    uint32_t psel = g_ctl.mmio.rd32(kCfgSdPinSel);
    g_ctl.mmio.wr32(kCfgSdPinSel, (psel & ~3u) | 2u);

    if (target_hz == 0u) return true;

    uint32_t div = 0u;
    if (g_ctl.base_clock_hz > target_hz) {
        div = (g_ctl.base_clock_hz + (2u * target_hz) - 1u) / (2u * target_hz);
        if (div == 0u) div = 1u;
        if (div > 1023u) div = 1023u;
    }

    const uint32_t clk = ((div & 0xFFu) << 8) | (((div >> 8) & 0x03u) << 6) | 0x01u;
    g_ctl.mmio.wr32(kRegClockCtl, (0x0Eu << 16) | clk);

    bool stable = false;
    for (uint32_t i = 0; i < 50000u; ++i) {
        if ((g_ctl.mmio.rd32(kRegClockCtl) & 0x02u) != 0u) {
            stable = true;
            break;
        }
        udelay(2u);
    }
    if (!stable) {
        klog("[RAVYN-SDHCI] internal clock failed to stabilize (target=%u Hz)\n", target_hz);
        return false;
    }

    g_ctl.mmio.wr32(kRegClockCtl, (0x0Eu << 16) | clk | 0x04u);
    udelay(2000u);
    return true;
}

bool wait_inhibit(uint32_t mask, uint32_t timeout_ms) noexcept {
    const uint32_t iters = timeout_ms * 200u;
    for (uint32_t i = 0; i < iters; ++i) {
        if ((g_ctl.mmio.rd32(kRegPresent) & mask) == 0u) return true;
        if (i < 64u) __asm__ volatile("yield");
        else udelay(5u);
    }
    return false;
}

bool send_cmd(uint32_t cmd_idx, uint32_t arg, uint32_t resp_flags, uint32_t out_resp[4]) noexcept {
    uint32_t inhibit = 0x01u;
    if ((resp_flags & 0x03u) == 0x03u && cmd_idx != 12u) inhibit |= 0x02u;
    if (!wait_inhibit(inhibit, 500u)) {
        klog("[RAVYN-SDHCI] CMD%u inhibit timeout (PSTATE=0x%08x)\n",
             cmd_idx, g_ctl.mmio.rd32(kRegPresent));
        return false;
    }

    g_ctl.mmio.wr32(kRegIntStatus, 0xFFFFFFFFu);
    g_ctl.mmio.wr32(kRegArg, arg);
    const uint32_t cmd_word = ((cmd_idx & 0x3Fu) << 8) | (resp_flags & 0xFFu);
    g_ctl.mmio.wr32(kRegXferCmd, cmd_word << 16);

    bool done = false;
    for (uint32_t i = 0; i < 200000u; ++i) {
        const uint32_t st = g_ctl.mmio.rd32(kRegIntStatus);
        if ((st & 0x8000u) != 0u) {
            g_ctl.mmio.wr32(kRegIntStatus, st);
            reset_lines(0x06u);
            return false;
        }
        if ((st & 0x01u) != 0u) {
            g_ctl.mmio.wr32(kRegIntStatus, 0x01u);
            done = true;
            break;
        }
        if (i < 256u) __asm__ volatile("yield");
        else udelay(2u);
    }
    if (!done) {
        reset_lines(0x06u);
        return false;
    }

    if ((resp_flags & 0x03u) == 0x03u) {
        for (uint32_t i = 0; i < 250000u; ++i) {
            const uint32_t st = g_ctl.mmio.rd32(kRegIntStatus);
            if ((st & 0x8000u) != 0u) {
                g_ctl.mmio.wr32(kRegIntStatus, st);
                reset_lines(0x06u);
                return false;
            }
            if ((st & 0x02u) != 0u) {
                g_ctl.mmio.wr32(kRegIntStatus, 0x02u);
                break;
            }
            udelay(2u);
        }
        wait_inhibit(0x02u, 500u);
    }

    if (out_resp) {
        out_resp[0] = g_ctl.mmio.rd32(kRegResp0 + 0x0u);
        out_resp[1] = g_ctl.mmio.rd32(kRegResp0 + 0x4u);
        out_resp[2] = g_ctl.mmio.rd32(kRegResp0 + 0x8u);
        out_resp[3] = g_ctl.mmio.rd32(kRegResp0 + 0xCu);
    }
    return true;
}

/* Generic small single-block PIO read (used for CMD6 64-byte status and ACMD51 8-byte SCR) */
bool read_small_pio(uint32_t cmd_idx, uint32_t arg, uint32_t nbytes, uint8_t *out) noexcept {
    if (!wait_inhibit(0x03u, 500u)) return false;
    g_ctl.mmio.wr32(kRegIntStatus, 0xFFFFFFFFu);
    g_ctl.mmio.wr32(kRegBlkSizeCnt, (1u << 16) | 0x7000u | (nbytes & 0x0FFFu));
    g_ctl.mmio.wr32(kRegArg, arg);
    g_ctl.mmio.wr32(kRegXferCmd, (((cmd_idx << 8) | 0x3Au) << 16) | 0x0010u);

    bool cmd_ok = false;
    for (uint32_t i = 0; i < 100000u; ++i) {
        const uint32_t st = g_ctl.mmio.rd32(kRegIntStatus);
        if ((st & 0x8000u) != 0u) {
            g_ctl.mmio.wr32(kRegIntStatus, st);
            reset_lines(0x06u);
            return false;
        }
        if ((st & 0x01u) != 0u) {
            g_ctl.mmio.wr32(kRegIntStatus, 0x01u);
            cmd_ok = true;
            break;
        }
        udelay(1u);
    }
    if (!cmd_ok) {
        reset_lines(0x06u);
        return false;
    }

    bool brr_ok = false;
    for (uint32_t i = 0; i < 100000u; ++i) {
        const uint32_t st = g_ctl.mmio.rd32(kRegIntStatus);
        if ((st & 0x8000u) != 0u) {
            g_ctl.mmio.wr32(kRegIntStatus, st);
            reset_lines(0x06u);
            return false;
        }
        if ((st & 0x20u) != 0u) {
            g_ctl.mmio.wr32(kRegIntStatus, 0x20u);
            brr_ok = true;
            break;
        }
        udelay(1u);
    }
    if (!brr_ok) {
        reset_lines(0x06u);
        return false;
    }

    auto *data_port = reinterpret_cast<volatile uint32_t *>(g_ctl.mmio.raw() + kRegDataPort);
    const uint32_t nwords = (nbytes + 3u) / 4u;
    auto *dst32 = reinterpret_cast<uint32_t *>(out);
    for (uint32_t w = 0; w < nwords; ++w) dst32[w] = *data_port;
    __asm__ volatile("dsb sy" ::: "memory");

    for (uint32_t i = 0; i < 100000u; ++i) {
        const uint32_t st = g_ctl.mmio.rd32(kRegIntStatus);
        if ((st & 0x02u) != 0u) {
            g_ctl.mmio.wr32(kRegIntStatus, 0x02u);
            break;
        }
        udelay(1u);
    }
    return true;
}

/* SD 3.01 CMD11 3.3V -> 1.8V signaling switch (uses gio_aon pin 3 = 1) */
bool switch_to_1v8_signaling() noexcept {
    uint32_t resp[4] = {};
    if (!send_cmd(11u, 0u, kResp48, resp)) return false;

    /* 1. Stop SDCLK and wait for DAT[3:0] (PSTATE bits [23:20]) to go LOW */
    uint32_t clk = g_ctl.mmio.rd32(kRegClockCtl);
    g_ctl.mmio.wr32(kRegClockCtl, clk & ~0x04u);

    bool dat_low = false;
    for (uint32_t i = 0; i < 5000u; ++i) {
        if (((g_ctl.mmio.rd32(kRegPresent) >> 20) & 0x0Fu) == 0u) {
            dat_low = true;
            break;
        }
        udelay(2u);
    }
    if (!dat_low) {
        klog("[RAVYN-SDHCI] CMD11 DAT[3:0] stayed high (PSTATE=0x%08x)\n",
             g_ctl.mmio.rd32(kRegPresent));
        return false;
    }

    /* 2. Switch hardware 1.8V I/O regulator + SDHCI 1.8V Signaling Enable */
    gio_set_sd_rails(true, true);
    uint16_t hc2 = g_ctl.mmio.rd16(kRegHostCtl2_16);
    hc2 |= kHc2Sig1v8;
    g_ctl.mmio.wr16(kRegHostCtl2_16, hc2);
    udelay(6000u);  /* regulator-settling-time-us = 5000 + margin */

    if ((g_ctl.mmio.rd16(kRegHostCtl2_16) & kHc2Sig1v8) == 0u) {
        klog("[RAVYN-SDHCI] HOST_CTL2 1.8V bit did not stick\n");
        return false;
    }

    /* 3. Re-enable SDCLK and wait >= 1 ms for DAT[3:0] to return HIGH */
    g_ctl.mmio.wr32(kRegClockCtl, clk | 0x04u);
    udelay(2000u);

    bool dat_high = false;
    for (uint32_t i = 0; i < 5000u; ++i) {
        if (((g_ctl.mmio.rd32(kRegPresent) >> 20) & 0x0Fu) == 0x0Fu) {
            dat_high = true;
            break;
        }
        udelay(2u);
    }
    if (!dat_high) {
        klog("[RAVYN-SDHCI] CMD11 DAT[3:0] did not return high at 1.8V (PSTATE=0x%08x)\n",
             g_ctl.mmio.rd32(kRegPresent));
        return false;
    }
    return true;
}

/* SDHCI v3.0 Hardware CMD19 64-byte Sampling Clock Tuning (for SDR104 / SDR50) */
bool execute_tuning(uint32_t *out_loops) noexcept {
    if (!wait_inhibit(0x03u, 500u)) return false;

    uint16_t hc2 = g_ctl.mmio.rd16(kRegHostCtl2_16);
    hc2 |= kHc2ExecTune;
    g_ctl.mmio.wr16(kRegHostCtl2_16, hc2);

    uint32_t loops = 0;
    bool tuned = false;
    for (loops = 1u; loops <= 40u; ++loops) {
        g_ctl.mmio.wr32(kRegIntStatus, 0xFFFFFFFFu);
        g_ctl.mmio.wr32(kRegBlkSizeCnt, (1u << 16) | 0x7040u); /* 64-byte tuning block */
        g_ctl.mmio.wr32(kRegArg, 0u);
        g_ctl.mmio.wr32(kRegXferCmd, (((19u << 8) | 0x3Au) << 16) | 0x0010u);

        for (uint32_t i = 0; i < 50000u; ++i) {
            const uint32_t st = g_ctl.mmio.rd32(kRegIntStatus);
            if ((st & 0x20u) != 0u) {
                g_ctl.mmio.wr32(kRegIntStatus, st);
                break;
            }
            if ((st & 0x8000u) != 0u) {
                g_ctl.mmio.wr32(kRegIntStatus, st);
                break;
            }
            udelay(1u);
        }

        hc2 = g_ctl.mmio.rd16(kRegHostCtl2_16);
        if ((hc2 & kHc2ExecTune) == 0u) {
            tuned = ((hc2 & kHc2TunedClk) != 0u);
            break;
        }
    }

    g_ctl.mmio.wr32(kRegIntStatus, 0xFFFFFFFFu);
    reset_lines(0x06u);
    if (out_loops) *out_loops = loops;
    return tuned;
}

bool switch_cmd6_mode(uint32_t access_mode, uint32_t cur_limit) noexcept {
    uint8_t status[64]{};
    const uint32_t arg = 0x80FF0000u | ((cur_limit & 0xFu) << 12) | 0x0F00u | 0x00F0u | (access_mode & 0xFu);
    if (!read_small_pio(6u, arg, 64u, status)) return false;
    return ((status[16] & 0x0Fu) == (access_mode & 0x0Fu));
}

/* =========================================================================
 * Data Transfer Engines: 64-bit ADMA2 Scatter-Gather Direct DMA + PIO Fallback
 * ========================================================================= */
bool transfer_adma2_once(uint64_t lba, uint32_t count, bool is_read) noexcept {
    if (!g_ctl.use_adma2 || !g_ctl.desc_va || count == 0u || count > kMaxChunkSectors) return false;
    if (!wait_inhibit(0x03u, 1000u)) return false;

    const uint32_t total_bytes = count * 512u;
    /* Build 64-bit ADMA2 descriptor chain covering the pre-extracted physical segments of bounce */
    uint32_t rem = total_bytes;
    uint32_t desc_cnt = 0u;
    for (uint32_t s = 0; s < g_ctl.dma_seg_count && rem > 0u; ++s) {
        uint64_t pa = g_ctl.dma_segs[s].phys;
        uint32_t slen = g_ctl.dma_segs[s].len;
        if (slen > rem) slen = rem;
        while (slen > 0u) {
            if (desc_cnt >= kMaxAdmaDescs) return false;
            const uint32_t piece = (slen > 65536u) ? 65536u : slen;
            Adma2Desc64 &d = g_ctl.desc_va[desc_cnt++];
            d.cmd = 0x0021u;  /* TRAN | VALID */
            d.len = (piece == 65536u) ? 0u : static_cast<uint16_t>(piece);
            d.addr_lo = static_cast<uint32_t>(pa & 0xFFFFFFFFULL);
            d.addr_hi = static_cast<uint32_t>(pa >> 32);
            pa += piece;
            slen -= piece;
            rem -= piece;
        }
    }
    if (rem != 0u || desc_cnt == 0u) return false;
    g_ctl.desc_va[desc_cnt - 1u].cmd |= 0x0002u;  /* END bit on final descriptor */

    /* Ensure descriptor table & data buffer are coherent with SDHCI DMA master */
    cpu_cache_clean_inv(g_ctl.desc_va, static_cast<size_t>(desc_cnt) * sizeof(Adma2Desc64));
    cpu_cache_clean_inv(g_ctl.bounce, total_bytes);

    /* Select 64-bit ADMA2 in HOST_CTL1 bits [4:3] = 0b11 (0x18) */
    uint32_t hc1 = g_ctl.mmio.rd32(kRegHostCtl1);
    hc1 = (hc1 & ~0x18u) | 0x18u;
    g_ctl.mmio.wr32(kRegHostCtl1, hc1);

    g_ctl.mmio.wr32(kRegIntStatus, 0xFFFFFFFFu);
    g_ctl.mmio.wr32(kRegAdmaAddrLo, static_cast<uint32_t>(g_ctl.desc_pa & 0xFFFFFFFFULL));
    g_ctl.mmio.wr32(kRegAdmaAddrHi, static_cast<uint32_t>(g_ctl.desc_pa >> 32));
    g_ctl.mmio.wr32(kRegBlkSizeCnt, (count << 16) | 0x7200u);
    g_ctl.mmio.wr32(kRegArg, g_ctl.sdhc ? static_cast<uint32_t>(lba)
                                        : static_cast<uint32_t>(lba * 512ULL));

    uint32_t cmd_idx = 0;
    uint32_t xfer_mode = 0x0001u;  /* DMA_ENABLE */
    if (count == 1u) {
        cmd_idx = is_read ? 17u : 24u;
        if (is_read) xfer_mode |= 0x0010u;
    } else {
        cmd_idx = is_read ? 18u : 25u;
        xfer_mode |= 0x0022u | (is_read ? 0x0010u : 0x0000u); /* MULTI_BLK | BLK_CNT_EN */
        if (g_ctl.has_cmd23) {
            g_ctl.mmio.wr32(kRegSdmaArg2, count);
            xfer_mode |= 0x0008u;  /* Auto-CMD23: eliminates CMD12 stop stall! */
        } else {
            xfer_mode |= 0x0004u;  /* Auto-CMD12 */
        }
    }
    const uint32_t cmd_word = (cmd_idx << 8) | 0x3Au;
    g_ctl.mmio.wr32(kRegXferCmd, (cmd_word << 16) | xfer_mode);

    bool xfer_ok = false;
    for (uint32_t i = 0; i < 2000000u; ++i) {
        const uint32_t st = g_ctl.mmio.rd32(kRegIntStatus);
        if ((st & 0x8000u) != 0u) {
            const uint32_t aerr = g_ctl.mmio.rd32(kRegAdmaErr);
            const uint32_t cerr = g_ctl.mmio.rd32(kRegAutoCmdErr) & 0xFFFFu;
            g_ctl.mmio.wr32(kRegIntStatus, st);
            klog("[RAVYN-SDHCI] ADMA2 err st=0x%08x admaErr=0x%x acmdErr=0x%x lba=%llu cnt=%u\n",
                 st, aerr, cerr, static_cast<unsigned long long>(lba), count);
            return false;
        }
        if ((st & 0x02u) != 0u) {
            g_ctl.mmio.wr32(kRegIntStatus, st);
            xfer_ok = true;
            break;
        }
        if (i < 4096u) {
            __asm__ volatile("yield");
        } else {
            udelay(1u);
        }
    }
    if (!xfer_ok) return false;

    if (is_read) {
        cpu_cache_clean_inv(g_ctl.bounce, total_bytes);
    } else {
        wait_inhibit(0x02u, 1000u);
    }
    return true;
}

bool transfer_pio_once(uint64_t lba, uint32_t count, bool is_read, uint8_t *buf) noexcept {
    if (!wait_inhibit(0x03u, 1000u)) return false;

    /* Clear DMA select bits for PIO */
    uint32_t hc1 = g_ctl.mmio.rd32(kRegHostCtl1);
    g_ctl.mmio.wr32(kRegHostCtl1, hc1 & ~0x18u);

    g_ctl.mmio.wr32(kRegIntStatus, 0xFFFFFFFFu);
    g_ctl.mmio.wr32(kRegBlkSizeCnt, (count << 16) | 0x7200u);
    g_ctl.mmio.wr32(kRegArg, g_ctl.sdhc ? static_cast<uint32_t>(lba)
                                        : static_cast<uint32_t>(lba * 512ULL));

    uint32_t cmd_idx = 0;
    uint32_t xfer_mode = 0;
    if (count == 1u) {
        cmd_idx = is_read ? 17u : 24u;
        xfer_mode = is_read ? 0x0010u : 0x0000u;
    } else {
        cmd_idx = is_read ? 18u : 25u;
        xfer_mode = 0x0026u | (is_read ? 0x0010u : 0x0000u);
    }
    const uint32_t cmd_word = (cmd_idx << 8) | 0x3Au;
    g_ctl.mmio.wr32(kRegXferCmd, (cmd_word << 16) | xfer_mode);

    bool cmd_ok = false;
    for (uint32_t i = 0; i < 200000u; ++i) {
        const uint32_t st = g_ctl.mmio.rd32(kRegIntStatus);
        if ((st & 0x8000u) != 0u) {
            const uint32_t aerr = g_ctl.mmio.rd32(kRegAdmaErr);
            const uint32_t cerr = g_ctl.mmio.rd32(kRegAutoCmdErr) & 0xFFFFu;
            g_ctl.mmio.wr32(kRegIntStatus, st);
            klog("[RAVYN-SDHCI] ADMA2 err st=0x%08x admaErr=0x%x acmdErr=0x%x lba=%llu cnt=%u\n",
                 st, aerr, cerr, static_cast<unsigned long long>(lba), count);
            return false;
        }
        if ((st & 0x01u) != 0u) {
            g_ctl.mmio.wr32(kRegIntStatus, 0x01u);
            cmd_ok = true;
            break;
        }
        if (i < 512u) __asm__ volatile("yield");
        else udelay(1u);
    }
    if (!cmd_ok) return false;

    auto *data_port = reinterpret_cast<volatile uint32_t *>(g_ctl.mmio.raw() + kRegDataPort);
    const uint32_t ready_bit = is_read ? 0x20u : 0x10u;

    for (uint32_t b = 0; b < count; ++b) {
        bool blk_ready = false;
        for (uint32_t i = 0; i < 400000u; ++i) {
            const uint32_t st = g_ctl.mmio.rd32(kRegIntStatus);
            if ((st & 0x8000u) != 0u) {
                g_ctl.mmio.wr32(kRegIntStatus, st);
                return false;
            }
            if ((st & ready_bit) != 0u) {
                g_ctl.mmio.wr32(kRegIntStatus, ready_bit);
                blk_ready = true;
                break;
            }
            if (i < 2048u) __asm__ volatile("yield");
            else udelay(1u);
        }
        if (!blk_ready) return false;

        auto *words = reinterpret_cast<uint32_t *>(buf + static_cast<size_t>(b) * 512u);
        if (is_read) {
            for (uint32_t w = 0; w < 128u; ++w) words[w] = *data_port;
        } else {
            for (uint32_t w = 0; w < 128u; ++w) *data_port = words[w];
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }

    bool xfer_ok = false;
    for (uint32_t i = 0; i < 500000u; ++i) {
        const uint32_t st = g_ctl.mmio.rd32(kRegIntStatus);
        if ((st & 0x8000u) != 0u) {
            const uint32_t aerr = g_ctl.mmio.rd32(kRegAdmaErr);
            const uint32_t cerr = g_ctl.mmio.rd32(kRegAutoCmdErr) & 0xFFFFu;
            g_ctl.mmio.wr32(kRegIntStatus, st);
            klog("[RAVYN-SDHCI] ADMA2 err st=0x%08x admaErr=0x%x acmdErr=0x%x lba=%llu cnt=%u\n",
                 st, aerr, cerr, static_cast<unsigned long long>(lba), count);
            return false;
        }
        if ((st & 0x02u) != 0u) {
            g_ctl.mmio.wr32(kRegIntStatus, 0x02u);
            xfer_ok = true;
            break;
        }
        if (i < 512u) __asm__ volatile("yield");
        else udelay(1u);
    }
    if (!xfer_ok) return false;

    if (!is_read) wait_inhibit(0x02u, 1000u);
    return true;
}

bool transfer(uint64_t lba, uint32_t count, bool is_read, uint8_t *buf) noexcept {
    const bool can_adma = g_ctl.use_adma2 && (buf == g_ctl.bounce);
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (can_adma && attempt < 2) {
            if (transfer_adma2_once(lba, count, is_read)) return true;
        } else {
            if (transfer_pio_once(lba, count, is_read, buf)) return true;
        }
        reset_lines(0x06u);
        if (count > 1u) {
            uint32_t r[4];
            send_cmd(12u, 0u, kResp48Busy, r);
        }
        udelay(1000u);
    }
    klog("[RAVYN-SDHCI] transfer failed after 3 attempts (lba=%llu cnt=%u rd=%d adma=%d)\n",
         static_cast<unsigned long long>(lba), count, is_read ? 1 : 0, can_adma ? 1 : 0);
    return false;
}

/* =========================================================================
 * Card Initialization: UHS-I SDR104 (200 MHz) + Tuning + Safe Fallback
 * ========================================================================= */
bool verify_lba0_gpt() noexcept {
    if (!transfer(0ULL, 34u, true, g_ctl.bounce)) return false;
    const uint16_t mbr = *reinterpret_cast<const uint16_t *>(g_ctl.bounce + 510);
    const uint64_t gpt = *reinterpret_cast<const uint64_t *>(g_ctl.bounce + 512);
    return (mbr == 0xAA55u) && (gpt == 0x5452415020494645ULL || gpt == 0ULL);
}

bool init_card_pass(bool allow_uhs_1v8) noexcept {
    const uint32_t cap0 = g_ctl.mmio.rd32(kRegCap0);
    const uint32_t cap1 = g_ctl.mmio.rd32(kRegCap1);
    const uint32_t pstate0 = g_ctl.mmio.rd32(kRegPresent);
    if (allow_uhs_1v8) {
        klog("[RAVYN-SDHCI] CAP0=0x%08x CAP1=0x%08x PSTATE=0x%08x\n", cap0, cap1, pstate0);
    }

    uint32_t base_mhz = (cap0 >> 8) & 0xFFu;
    if (base_mhz == 0u) base_mhz = 200u;
    g_ctl.base_clock_hz = base_mhz * 1000000u;
    g_ctl.uhs_1v8 = false;
    g_ctl.has_cmd23 = false;
    g_ctl.mode_name = "HS-50";

    /* Configure BCM2712 Delay-Line PHY before card init */
    cfg_init_2712(base_mhz);

    /* Clean hardware power-cycle of microSD VCC & 1.8V rail via gio_aon */
    g_ctl.mmio.wr32(kRegHostCtl1, 0u);
    g_ctl.mmio.wr16(kRegHostCtl2_16, 0u);
    gio_set_sd_rails(false, false);
    udelay(25000u);
    gio_set_sd_rails(true, false);
    udelay(25000u);

    if (!reset_lines(0x01u)) {
        klog("[RAVYN-SDHCI] SW_RESET_ALL failed\n");
        return false;
    }

    g_ctl.mmio.wr16(kRegHostCtl2_16, 0u);
    g_ctl.mmio.wr32(kRegHostCtl1, 0x00000F00u);  /* 3.3V | Bus Power ON */
    udelay(15000u);

    g_ctl.mmio.wr32(kRegIntStsEn, 0xFFFFFFFFu);
    g_ctl.mmio.wr32(kRegIntSigEn, 0u);
    g_ctl.mmio.wr32(kRegIntStatus, 0xFFFFFFFFu);

    if (!set_clock(400000u)) return false;

    uint32_t resp[4] = {};
    if (!send_cmd(0u, 0u, kRespNone, nullptr)) {
        klog("[RAVYN-SDHCI] CMD0 failed\n");
        return false;
    }
    udelay(2000u);

    const bool v2 = send_cmd(8u, 0x000001AAu, kResp48, resp) && ((resp[0] & 0xFFFu) == 0x1AAu);
    /* Request HCS (SDHC/SDXC), XPC (Max Performance power budget), and S18R (1.8V UHS-I!) */
    uint32_t acmd41_arg = 0x00FF8000u;
    if (v2) {
        acmd41_arg |= 0x40000000u | 0x10000000u;
        if (allow_uhs_1v8) acmd41_arg |= 0x01000000u;  /* S18R */
    }

    uint32_t ocr = 0;
    bool ready = false;
    for (uint32_t attempt = 0; attempt < 500u; ++attempt) {
        if (!send_cmd(55u, 0u, kResp48, resp)) {
            udelay(2000u);
            continue;
        }
        if (send_cmd(41u, acmd41_arg, kResp48NoCrc, resp)) {
            ocr = resp[0];
            if ((ocr & 0x80000000u) != 0u) {
                ready = true;
                break;
            }
        }
        udelay(2000u);
    }
    if (!ready) {
        klog("[RAVYN-SDHCI] ACMD41 timeout (v2=%d ocr=0x%08x)\n", v2 ? 1 : 0, ocr);
        return false;
    }
    g_ctl.sdhc = ((ocr & 0x40000000u) != 0u);

    /* Execute SD 3.01 CMD11 1.8V voltage switch if card accepted S18A */
    if (allow_uhs_1v8 && ((ocr & 0x01000000u) != 0u)) {
        if (switch_to_1v8_signaling()) {
            g_ctl.uhs_1v8 = true;
            klog("[RAVYN-SDHCI] CMD11 1.8V UHS-I signaling switch OK! (ocr=0x%08x)\n", ocr);
        } else {
            klog("[RAVYN-SDHCI] CMD11 1.8V switch failed -> retrying clean 3.3V init\n");
            return false;
        }
    }

    if (!send_cmd(2u, 0u, kResp136, resp)) {
        klog("[RAVYN-SDHCI] CMD2 failed\n");
        return false;
    }
    const uint32_t cid3 = resp[3];
    const uint32_t cid2 = resp[2];

    if (!send_cmd(3u, 0u, kResp48, resp)) {
        klog("[RAVYN-SDHCI] CMD3 failed\n");
        return false;
    }
    g_ctl.rca = resp[0] & 0xFFFF0000u;

    if (!send_cmd(9u, g_ctl.rca, kResp136, resp)) {
        klog("[RAVYN-SDHCI] CMD9 failed\n");
        return false;
    }
    const uint32_t csd_ver = (resp[3] >> 22) & 0x3u;
    if (csd_ver == 1u) {
        const uint64_t c_size = static_cast<uint64_t>((resp[1] >> 8) & 0x3FFFFFu);
        g_ctl.block_count = (c_size + 1ULL) * 1024ULL;
        g_ctl.capacity_bytes = g_ctl.block_count * kBlockSize;
    } else {
        const uint32_t read_bl_len = (resp[2] >> 8) & 0xFu;
        const uint32_t c_size = ((resp[2] & 0x03u) << 10) | ((resp[1] >> 22) & 0x3FFu);
        const uint32_t c_size_mult = (resp[1] >> 7) & 0x7u;
        g_ctl.capacity_bytes =
            (static_cast<uint64_t>(c_size + 1u) << (c_size_mult + 2u)) << read_bl_len;
        g_ctl.block_count = g_ctl.capacity_bytes / kBlockSize;
    }

    if (!send_cmd(7u, g_ctl.rca, kResp48Busy, resp)) {
        klog("[RAVYN-SDHCI] CMD7 failed\n");
        return false;
    }

    /* Switch to 4-bit bus */
    if (send_cmd(55u, g_ctl.rca, kResp48, resp) && send_cmd(6u, 2u, kResp48, resp)) {
        g_ctl.mmio.wr32(kRegHostCtl1, 0x00000F02u);  /* 3.3V ON | 4-bit bus */
    }
    if (!g_ctl.sdhc) send_cmd(16u, 512u, kResp48, resp);

    /* Read 8-byte SCR via ACMD51 to check CMD23 (SET_BLOCK_COUNT) support */
    uint8_t scr[8]{};
    if (send_cmd(55u, g_ctl.rca, kResp48, resp) && read_small_pio(51u, 0u, 8u, scr)) {
        /* SCR[33] = byte 3 bit 1 -> SET_BLOCK_COUNT (CMD23) supported */
        g_ctl.has_cmd23 = ((scr[3] & 0x02u) != 0u);
        klog("[RAVYN-SDHCI] SCR=%02x%02x%02x%02x cmd23=%d\n",
             scr[0], scr[1], scr[2], scr[3], g_ctl.has_cmd23 ? 1 : 0);
    }

    /* Switch to fastest supported bus speed mode */
    uint32_t target_mhz = 50u;
    int max_mhz_arg = 200;
    kpi_PE_parse_boot_argn("ravyn_sdhci_mhz", &max_mhz_arg, sizeof(max_mhz_arg));
    if (max_mhz_arg < 1 || max_mhz_arg > 200) max_mhz_arg = 200;

    bool mode_set = false;
    if (g_ctl.uhs_1v8 && max_mhz_arg >= 50) {
        /* Query card CMD6 supported Access Modes (Group 1 = byte 13) & Current Limits (Group 4 = byte 7) */
        uint8_t sw_cap[64]{};
        uint8_t g1_mask = 0x03u;
        uint8_t g4_mask = 0x01u;
        if (read_small_pio(6u, 0x00FFFFFFu, 64u, sw_cap)) {
            g1_mask = sw_cap[13];
            g4_mask = sw_cap[7];
            klog("[RAVYN-SDHCI] CMD6 caps: access_g1=0x%02x curlim_g4=0x%02x\n", g1_mask, g4_mask);
        }
        uint32_t cur_lim = 0u; /* 200 mA */
        if ((g4_mask & (1u << 3)) != 0u) cur_lim = 3u;       /* 800 mA */
        else if ((g4_mask & (1u << 2)) != 0u) cur_lim = 2u;  /* 600 mA */
        else if ((g4_mask & (1u << 1)) != 0u) cur_lim = 1u;  /* 400 mA */

        /* Try UHS-I SDR104 (200 MHz!) first */
        if (!mode_set && max_mhz_arg >= 200 && ((g1_mask & (1u << 3)) != 0u) &&
            switch_cmd6_mode(3u, cur_lim)) {
            uint16_t hc2 = (g_ctl.mmio.rd16(kRegHostCtl2_16) & ~kHc2UhsMask) | kHc2UhsSdr104;
            g_ctl.mmio.wr16(kRegHostCtl2_16, hc2);
            g_ctl.mmio.wr32(kRegHostCtl1, g_ctl.mmio.rd32(kRegHostCtl1) | 0x04u);
            if (set_clock(200000000u)) {
                uint32_t tloops = 0;
                const bool tuned = execute_tuning(&tloops);
                if (tuned && verify_lba0_gpt()) {
                    target_mhz = 200u;
                    g_ctl.mode_name = "UHS-SDR104";
                    mode_set = true;
                    klog("[RAVYN-SDHCI] SDR104 200MHz TUNED & VERIFIED! (loops=%u HC2=0x%04x curLim=%u)\n",
                         tloops, g_ctl.mmio.rd16(kRegHostCtl2_16), cur_lim);
                } else {
                    klog("[RAVYN-SDHCI] SDR104 tuning/verify failed (tuned=%d loops=%u) -> trying SDR50\n",
                         tuned ? 1 : 0, tloops);
                    set_clock(25000000u);
                }
            }
        }

        /* Fallback 1: UHS-I SDR50 (100 MHz) */
        if (!mode_set && max_mhz_arg >= 100 && ((g1_mask & (1u << 2)) != 0u) &&
            switch_cmd6_mode(2u, cur_lim)) {
            uint16_t hc2 = (g_ctl.mmio.rd16(kRegHostCtl2_16) & ~(kHc2UhsMask | kHc2TunedClk)) | kHc2UhsSdr50;
            g_ctl.mmio.wr16(kRegHostCtl2_16, hc2);
            g_ctl.mmio.wr32(kRegHostCtl1, g_ctl.mmio.rd32(kRegHostCtl1) | 0x04u);
            if (set_clock(100000000u)) {
                uint32_t tloops = 0;
                const bool tuned = execute_tuning(&tloops);
                if (tuned && verify_lba0_gpt()) {
                    target_mhz = 100u;
                    g_ctl.mode_name = "UHS-SDR50";
                    mode_set = true;
                    klog("[RAVYN-SDHCI] SDR50 100MHz TUNED & VERIFIED! (loops=%u HC2=0x%04x)\n",
                         tloops, g_ctl.mmio.rd16(kRegHostCtl2_16));
                } else {
                    set_clock(25000000u);
                }
            }
        }

        /* Fallback 2: UHS-I DDR50 (50 MHz DDR = 50 MB/s) */
        if (!mode_set && ((g1_mask & (1u << 4)) != 0u) && switch_cmd6_mode(4u, cur_lim)) {
            uint16_t hc2 = (g_ctl.mmio.rd16(kRegHostCtl2_16) & ~(kHc2UhsMask | kHc2TunedClk)) | kHc2UhsDdr50;
            g_ctl.mmio.wr16(kRegHostCtl2_16, hc2);
            g_ctl.mmio.wr32(kRegHostCtl1, g_ctl.mmio.rd32(kRegHostCtl1) | 0x04u);
            if (set_clock(50000000u) && verify_lba0_gpt()) {
                target_mhz = 50u;
                g_ctl.mode_name = "UHS-DDR50";
                mode_set = true;
            }
        }
    }

    if (!mode_set) {
        target_mhz = (max_mhz_arg >= 50) ? 50u : static_cast<uint32_t>(max_mhz_arg);
        if (target_mhz > 25u) {
            if (switch_cmd6_mode(1u, 0u)) {
                g_ctl.mmio.wr32(kRegHostCtl1, g_ctl.mmio.rd32(kRegHostCtl1) | 0x04u);
                if (g_ctl.uhs_1v8) {
                    uint16_t hc2 = (g_ctl.mmio.rd16(kRegHostCtl2_16) & ~(kHc2UhsMask | kHc2TunedClk)) | kHc2UhsSdr25;
                    g_ctl.mmio.wr16(kRegHostCtl2_16, hc2);
                }
                g_ctl.mode_name = g_ctl.uhs_1v8 ? "UHS-SDR25" : "HS-50";
            } else {
                target_mhz = 25u;
                g_ctl.mode_name = "DS-25";
            }
        } else {
            g_ctl.mode_name = "DS-25";
        }
        if (!set_clock(target_mhz * 1000000u)) return false;
    }

    g_ctl.active_mhz = target_mhz;

    /* Default to read-only protection unless explicit ravyn_sdhci_rw=1 is passed. */
    g_ctl.read_only = true;
    int rw_arg = 0;
    if (kpi_PE_parse_boot_argn("ravyn_sdhci_rw", &rw_arg, sizeof(rw_arg)) && rw_arg == 1) {
        g_ctl.read_only = false;
    }

    /* Quick 8 MiB sequential read self-benchmark (16 x 512 KiB ADMA2 bursts!) */
    uint32_t mbps = 0u;
    if (g_ctl.block_count >= 16384ULL) {
        const uint64_t t0 = now_usec();
        bool bench_ok = true;
        for (uint32_t i = 0; i < 16u; ++i) {
            if (!transfer(static_cast<uint64_t>(i) * kMaxChunkSectors, kMaxChunkSectors, true, g_ctl.bounce)) {
                bench_ok = false;
                break;
            }
        }
        const uint64_t dt = now_usec() - t0;
        if (bench_ok && dt > 0ULL) {
            /* 8 MiB = 8,388,608 bytes; MB/s = (8388608 / dt_us) */
            mbps = static_cast<uint32_t>((8ULL * 1000000ULL) / dt);
        }
    }

    klog("[RAVYN-SDHCI] ONLINE! mode=%s clk=%uMHz dma=%s cmd23=%d bench=%uMB/s RCA=0x%04x "
         "SDHC=%d CSDv%u CID=%08x:%08x ro=%d sectors=%llu (%llu MiB)\n",
         g_ctl.mode_name, g_ctl.active_mhz, g_ctl.use_adma2 ? "ADMA2-64" : "PIO",
         g_ctl.has_cmd23 ? 1 : 0, mbps,
         g_ctl.rca >> 16, g_ctl.sdhc ? 1 : 0, csd_ver + 1u, cid3, cid2,
         g_ctl.read_only ? 1 : 0,
         static_cast<unsigned long long>(g_ctl.block_count),
         static_cast<unsigned long long>(g_ctl.capacity_bytes / (1024ULL * 1024ULL)));
    return true;
}

bool init_card() noexcept {
    int no_uhs = 0;
    kpi_PE_parse_boot_argn("ravyn_sdhci_no_uhs", &no_uhs, sizeof(no_uhs));
    if (!no_uhs) {
        if (init_card_pass(true)) return true;
        klog("[RAVYN-SDHCI] UHS-I init pass failed -> falling back to 3.3V High-Speed\n");
    }
    return init_card_pass(false);
}

/* =========================================================================
 * IOBlockStorageDevice virtual method implementations
 * ========================================================================= */
const OSMetaClass *mc_getMetaClass(const void *) noexcept { return g_meta.as_meta(); }
OSObject *mc_alloc(const OSMetaClass *) noexcept { return nullptr; }
void dtor_noop(void *) noexcept {}

IOReturn blk_doEjectMedia(void *) noexcept { return kIOReturnUnsupported; }
IOReturn blk_doFormatMedia(void *, uint64_t) noexcept { return kIOReturnUnsupported; }

uint32_t blk_doGetFormatCapacities(const void *, uint64_t *capacities, uint32_t max_count) noexcept {
    if (capacities && max_count >= 1u) capacities[0] = g_ctl.capacity_bytes;
    return 1u;
}

IOReturn blk_doLockUnlockMedia(void *, bool) noexcept { return kIOReturnUnsupported; }
IOReturn blk_doSynchronizeCache(void *) noexcept { return kIOReturnSuccess; }
IOReturn blk_doSynchronize(void *, uint64_t, uint64_t, uint32_t) noexcept { return kIOReturnSuccess; }

char *blk_getVendorString(void *) noexcept {
    static char s[] = "Broadcom";
    return s;
}
char *blk_getProductString(void *) noexcept {
    static char s[] = "BCM2712 SDHCI UHS-I SDXC";
    return s;
}
char *blk_getRevisionString(void *) noexcept {
    static char s[] = "2.0";
    return s;
}
char *blk_getAdditionalInfo(void *) noexcept {
    static char s[] = "Project Malum BCM2712 SDR104 ADMA2-64";
    return s;
}

IOReturn blk_reportBlockSize(void *, uint64_t *out) noexcept {
    if (!out) return kIOReturnBadArgument;
    *out = kBlockSize;
    return kIOReturnSuccess;
}

IOReturn blk_reportMaxValidBlock(void *, uint64_t *out) noexcept {
    if (!out) return kIOReturnBadArgument;
    *out = (g_ctl.block_count > 0u) ? (g_ctl.block_count - 1ULL) : 0ULL;
    return kIOReturnSuccess;
}

IOReturn blk_reportMediaState(void *, bool *media_present, bool *changed_state) noexcept {
    if (media_present) *media_present = g_ctl.online;
    if (changed_state) *changed_state = false;
    return kIOReturnSuccess;
}

IOReturn blk_reportEjectability(void *, bool *out) noexcept {
    if (!out) return kIOReturnBadArgument;
    *out = false;
    return kIOReturnSuccess;
}

IOReturn blk_reportLockability(void *, bool *out) noexcept {
    if (!out) return kIOReturnBadArgument;
    *out = false;
    return kIOReturnSuccess;
}

IOReturn blk_reportPollRequirements(void *, bool *poll_req, bool *poll_exp) noexcept {
    if (poll_req) *poll_req = false;
    if (poll_exp) *poll_exp = false;
    return kIOReturnSuccess;
}

IOReturn blk_reportRemovability(void *, bool *out) noexcept {
    if (!out) return kIOReturnBadArgument;
    *out = false;
    return kIOReturnSuccess;
}

IOReturn blk_reportWriteProtection(void *, bool *out) noexcept {
    if (!out) return kIOReturnBadArgument;
    *out = g_ctl.read_only;
    return kIOReturnSuccess;
}

IOReturn blk_getWriteCacheState(void *, bool *out) noexcept {
    if (!out) return kIOReturnBadArgument;
    *out = false;
    return kIOReturnSuccess;
}

IOReturn blk_setWriteCacheState(void *, bool) noexcept { return kIOReturnUnsupported; }

IOReturn blk_doAsyncReadWrite(void *, IOMemoryDescriptor *buffer, uint64_t block, uint64_t count,
                              IOStorageAttributes *, IOStorageCompletion *completion) noexcept {
    if (!buffer || !completion || !completion->action || !g_ctl.lock || count == 0u ||
        block >= g_ctl.block_count || count > g_ctl.block_count - block) {
        return kIOReturnBadArgument;
    }

    const IOByteCount length = count * kBlockSize;
    const IODirection dir = kpi_IOMemoryDescriptor_getDirection(buffer) & 0x3u;
    if (kpi_IOMemoryDescriptor_getLength(buffer) < length ||
        (dir != kIODirectionIn && dir != kIODirectionOut)) {
        return kIOReturnBadArgument;
    }

    kpi_IOLockLock(g_ctl.lock);
    static uint32_t s_io_logs = 0;
    if (s_io_logs < 6u) {
        s_io_logs++;
        klog("[RAVYN-SDHCI] I/O #%u dir=%u lba=%llu cnt=%llu\n",
             s_io_logs, dir, static_cast<unsigned long long>(block),
             static_cast<unsigned long long>(count));
    }
    if (!g_ctl.online) {
        kpi_IOLockUnlock(g_ctl.lock);
        return kIOReturnOffline;
    }
    if (dir == kIODirectionOut && g_ctl.read_only) {
        kpi_IOLockUnlock(g_ctl.lock);
        complete_storage(completion, kIOReturnLockedWrite, 0u);
        return kIOReturnSuccess;
    }

    led::activity();
    uint64_t cur_lba = block;
    uint64_t rem = count;
    IOByteCount buf_off = 0;
    bool ok = true;

    while (rem > 0u) {
        const uint32_t chunk = static_cast<uint32_t>((rem > kMaxChunkSectors) ? kMaxChunkSectors : rem);
        const IOByteCount chunk_bytes = static_cast<IOByteCount>(chunk) * kBlockSize;

        if (dir == kIODirectionIn) {
            if (!transfer(cur_lba, chunk, true, g_ctl.bounce) ||
                kpi_IOMemoryDescriptor_writeBytes(buffer, buf_off, g_ctl.bounce, chunk_bytes) != chunk_bytes) {
                ok = false;
                break;
            }
        } else {
            if (kpi_IOMemoryDescriptor_readBytes(buffer, buf_off, g_ctl.bounce, chunk_bytes) != chunk_bytes ||
                !transfer(cur_lba, chunk, false, g_ctl.bounce)) {
                ok = false;
                break;
            }
        }
        cur_lba += chunk;
        rem -= chunk;
        buf_off += chunk_bytes;
    }

    kpi_IOLockUnlock(g_ctl.lock);
    complete_storage(completion, ok ? kIOReturnSuccess : kIOReturnIOError, buf_off);
    return kIOReturnSuccess;
}

uint32_t crc32_ieee(const uint8_t *data, size_t len) noexcept {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

bool repair_primary_gpt_from_backup() noexcept {
    if (g_ctl.block_count <= 64ULL) return false;
    uint8_t *lba01 = g_ctl.bounce;
    uint8_t *bak   = g_ctl.bounce + 4096u;

    if (!transfer(0ULL, 2u, true, lba01)) return false;
    const uint16_t cur_mbr = *reinterpret_cast<const uint16_t *>(lba01 + 510);
    const uint64_t cur_gpt = *reinterpret_cast<const uint64_t *>(lba01 + 512);
    if (cur_mbr != 0u || cur_gpt != 0ULL) return false;

    const uint64_t last_lba = g_ctl.block_count - 1ULL;
    if (!transfer(last_lba, 1u, true, bak)) return false;
    if (*reinterpret_cast<const uint64_t *>(bak) != 0x5452415020494645ULL) return false;
    const uint32_t hdr_sz = *reinterpret_cast<const uint32_t *>(bak + 12);
    const uint32_t orig_crc = *reinterpret_cast<const uint32_t *>(bak + 16);
    if (hdr_sz < 92u || hdr_sz > 512u) return false;

    uint8_t hdr[512];
    mem_copy(hdr, bak, 512u);
    *reinterpret_cast<uint32_t *>(hdr + 16) = 0u;
    if (crc32_ieee(hdr, hdr_sz) != orig_crc) return false;

    *reinterpret_cast<uint64_t *>(hdr + 24) = 1ULL;
    *reinterpret_cast<uint64_t *>(hdr + 32) = last_lba;
    *reinterpret_cast<uint64_t *>(hdr + 72) = 2ULL;
    *reinterpret_cast<uint32_t *>(hdr + 16) = 0u;
    const uint32_t new_crc = crc32_ieee(hdr, hdr_sz);
    *reinterpret_cast<uint32_t *>(hdr + 16) = new_crc;

    uint8_t mbr[512];
    mem_zero(mbr, 512u);
    mbr[446 + 1] = 0x00u; mbr[446 + 2] = 0x02u; mbr[446 + 3] = 0x00u;
    mbr[446 + 4] = 0xEEu; mbr[446 + 5] = 0xFFu; mbr[446 + 6] = 0xFFu; mbr[446 + 7] = 0xFFu;
    *reinterpret_cast<uint32_t *>(mbr + 446 + 8) = 1u;
    const uint32_t mbr_secs = (last_lba > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(last_lba);
    *reinterpret_cast<uint32_t *>(mbr + 446 + 12) = mbr_secs;
    mbr[510] = 0x55u; mbr[511] = 0xAAu;

    mem_copy(lba01, mbr, 512u);
    mem_copy(lba01 + 512u, hdr, 512u);
    if (!transfer(0ULL, 2u, false, lba01)) return false;
    klog("[RAVYN-SDHCI] RESTORED Protective MBR + Primary GPT (crc=0x%08x)\n", new_crc);
    return true;
}

bool setup_dma_buffers() noexcept {
    int no_dma = 0;
    kpi_PE_parse_boot_argn("ravyn_sdhci_no_dma", &no_dma, sizeof(no_dma));

    g_ctl.dma_md = kpi_IOBufferMemoryDescriptor_withOptions(
        kIODirectionInOut, kDmaBufBytes, kHostPageSize);
    g_ctl.desc_md = kpi_IOBufferMemoryDescriptor_withOptions(
        kIODirectionInOut, kHostPageSize, kHostPageSize);

    if (g_ctl.dma_md && g_ctl.desc_md) {
        auto *dmd = reinterpret_cast<IOMemoryDescriptor *>(g_ctl.dma_md);
        auto *tmd = reinterpret_cast<IOMemoryDescriptor *>(g_ctl.desc_md);
        if (kpi_IOGeneralMemoryDescriptor_prepare(dmd, kIODirectionInOut) == kIOReturnSuccess &&
            kpi_IOGeneralMemoryDescriptor_prepare(tmd, kIODirectionInOut) == kIOReturnSuccess) {
            g_ctl.bounce = static_cast<uint8_t *>(kpi_IOBufferMemoryDescriptor_getBytesNoCopy(g_ctl.dma_md));
            g_ctl.desc_va = static_cast<Adma2Desc64 *>(kpi_IOBufferMemoryDescriptor_getBytesNoCopy(g_ctl.desc_md));
            IOByteCount tlen = 0;
            g_ctl.desc_pa = kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(tmd, 0u, &tlen, 0u);

            IOByteCount off = 0;
            g_ctl.dma_seg_count = 0u;
            while (off < kDmaBufBytes && g_ctl.dma_seg_count < kMaxAdmaDescs) {
                IOByteCount slen = 0;
                const uint64_t spa = kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(dmd, off, &slen, 0u);
                if (!spa || !slen) break;
                if (off + slen > kDmaBufBytes) slen = kDmaBufBytes - off;
                g_ctl.dma_segs[g_ctl.dma_seg_count++] = {spa, static_cast<uint32_t>(slen)};
                off += slen;
            }
            if (!no_dma && g_ctl.bounce && g_ctl.desc_va && g_ctl.desc_pa &&
                tlen >= sizeof(Adma2Desc64) * kMaxAdmaDescs && off == kDmaBufBytes) {
                g_ctl.use_adma2 = true;
                klog("[RAVYN-SDHCI] ADMA2-64 DMA ready: 512KiB (%u phys segs), desc_pa=0x%llx\n",
                     g_ctl.dma_seg_count, static_cast<unsigned long long>(g_ctl.desc_pa));
                return true;
            }
        }
    }

    /* Fallback to plain PIO bounce buffer if DMA buffer allocation failed */
    if (!g_ctl.bounce) {
        g_ctl.bounce = static_cast<uint8_t *>(kpi_IOMallocData(64u * 1024u));
    }
    g_ctl.use_adma2 = false;
    return (g_ctl.bounce != nullptr);
}

}  // namespace

bool register_service() noexcept {
    if (g_ctl.online) return true;

    g_ctl.lock = kpi_IOLockAlloc();
    if (!g_ctl.lock || !setup_dma_buffers()) {
        klog("[RAVYN-SDHCI] failed to allocate lock/DMA buffers\n");
        return false;
    }
    if (!g_ctl.mmio.map(kSdhciPhys, 0x1000u)) {
        klog("[RAVYN-SDHCI] failed to map SDHCI MMIO @ 0x%llx\n",
             static_cast<unsigned long long>(kSdhciPhys));
        return false;
    }
    if (!g_ctl.gio_aon.map(kGioAonPhys, 0x1000u)) {
        klog("[RAVYN-SDHCI] warning: failed to map gio_aon @ 0x%llx (1.8V UHS disabled)\n",
             static_cast<unsigned long long>(kGioAonPhys));
    }
    if (!init_card()) return false;
    g_ctl.online = true;

    int repair_arg = 0;
    if (kpi_PE_parse_boot_argn("ravyn_gpt_repair", &repair_arg, sizeof(repair_arg)) && repair_arg == 1) {
        repair_primary_gpt_from_backup();
    }

    if (transfer(0ULL, 6u, true, g_ctl.bounce)) {
        const uint16_t mbr_sig = *reinterpret_cast<const uint16_t *>(g_ctl.bounce + 510);
        const uint64_t gpt_sig = *reinterpret_cast<const uint64_t *>(g_ctl.bounce + 512);
        klog("[RAVYN-SDHCI] LBA0 MBR=0x%04x LBA1 GPT=0x%016llx\n",
             mbr_sig, static_cast<unsigned long long>(gpt_sig));
    }

    void *mod = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    if (!g_meta.init("RavynPi5SDHCI", &kpi_gMetaClass_IOBlockStorageDevice, kInstanceSize, mc_alloc)) {
        if (mod) kpi_OSMetaClass_postModLoad(mod);
        klog("[RAVYN-SDHCI] failed to initialize OSMetaClass\n");
        return false;
    }
    if (mod) kpi_OSMetaClass_postModLoad(mod);
    g_vptr = clone_vtable(kpi_vtable_IOBlockStorageDevice, kpi::kVtableSlotsIOBlockStorageDevice);
    g_instance = kpi_IOMallocData(kInstanceSize);
    if (!g_vptr || !g_instance) {
        klog("[RAVYN-SDHCI] failed to allocate vtable/instance\n");
        return false;
    }
    mem_zero(g_instance, kInstanceSize);

    set_vslot(g_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(g_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(g_vptr, kpi::kSlotGetMetaClass, mc_getMetaClass);
    set_vslot(g_vptr, kpi::kSlotBlkDoEjectMedia, blk_doEjectMedia);
    set_vslot(g_vptr, kpi::kSlotBlkDoFormatMedia, blk_doFormatMedia);
    set_vslot(g_vptr, kpi::kSlotBlkDoGetFormatCapacities, blk_doGetFormatCapacities);
    set_vslot(g_vptr, kpi::kSlotBlkDoLockUnlockMedia, blk_doLockUnlockMedia);
    set_vslot(g_vptr, kpi::kSlotBlkDoSynchronizeCache, blk_doSynchronizeCache);
    set_vslot(g_vptr, kpi::kSlotBlkGetVendorString, blk_getVendorString);
    set_vslot(g_vptr, kpi::kSlotBlkGetProductString, blk_getProductString);
    set_vslot(g_vptr, kpi::kSlotBlkGetRevisionString, blk_getRevisionString);
    set_vslot(g_vptr, kpi::kSlotBlkGetAdditionalInfo, blk_getAdditionalInfo);
    set_vslot(g_vptr, kpi::kSlotBlkReportBlockSize, blk_reportBlockSize);
    set_vslot(g_vptr, kpi::kSlotBlkReportEjectability, blk_reportEjectability);
    set_vslot(g_vptr, kpi::kSlotBlkReportLockability, blk_reportLockability);
    set_vslot(g_vptr, kpi::kSlotBlkReportMaxValidBlock, blk_reportMaxValidBlock);
    set_vslot(g_vptr, kpi::kSlotBlkReportMediaState, blk_reportMediaState);
    set_vslot(g_vptr, kpi::kSlotBlkReportPollRequirements, blk_reportPollRequirements);
    set_vslot(g_vptr, kpi::kSlotBlkReportRemovability, blk_reportRemovability);
    set_vslot(g_vptr, kpi::kSlotBlkReportWriteProtection, blk_reportWriteProtection);
    set_vslot(g_vptr, kpi::kSlotBlkGetWriteCacheState, blk_getWriteCacheState);
    set_vslot(g_vptr, kpi::kSlotBlkSetWriteCacheState, blk_setWriteCacheState);
    set_vslot(g_vptr, kpi::kSlotBlkDoAsyncReadWrite, blk_doAsyncReadWrite);
    set_vslot(g_vptr, kpi::kSlotBlkDoSynchronize, blk_doSynchronize);

    kpi_IOBlockStorageDevice_ctor(g_instance, g_meta.as_meta());
    install_vptr(g_instance, g_vptr);
    kpi_OSMetaClass_instanceConstructed(g_meta.as_meta());

    if (!kpi_IOBlockStorageDevice_init(g_instance, nullptr)) {
        klog("[RAVYN-SDHCI] IOBlockStorageDevice::init failed\n");
        return false;
    }

    auto *svc = static_cast<IOService *>(g_instance);
    kpi_IORegistryEntry_setName(svc, "RavynPi5SDHCI", nullptr);
    kpi_IORegistryEntry_setPropStr(svc, "IOClass", "RavynPi5SDHCI");
    kpi_IORegistryEntry_setPropU64(svc, "IOMaximumByteCountRead", kDmaBufBytes, 64u);
    kpi_IORegistryEntry_setPropU64(svc, "IOMaximumByteCountWrite", kDmaBufBytes, 64u);
    kpi_IORegistryEntry_setPropU64(svc, "IOMaximumBlockCountRead", kMaxChunkSectors, 64u);
    kpi_IORegistryEntry_setPropU64(svc, "IOMaximumBlockCountWrite", kMaxChunkSectors, 64u);

    IOService *resources = kpi_IOService_getResourceService();
    if (!resources || !kpi_IOService_attach(svc, resources)) {
        klog("[RAVYN-SDHCI] attach to IOResources failed\n");
        return false;
    }
    kpi_IOService_start(svc, resources);
    kpi_IOService_registerService(svc, 0u);
    klog("[RAVYN-SDHCI] Registered IOBlockStorageDevice -> publishing disk0/APFS!\n");
    return true;
}

bool is_online() noexcept { return g_ctl.online; }

}  // namespace ravyn::sdhci
