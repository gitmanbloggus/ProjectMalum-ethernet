/* Clean-room BCM2712 PCIe1 x1 Root Complex & NVMe 1.4+ Storage Driver (`RavynPi5NVMe`).
 *
 * Implements native PCIe1 link/ECAM bring-up, proven BCM2712 RC_BAR4+UBUS inbound DMA,
 * NVMe Admin & I/O queues, Identify/SMART telemetry, PRP1/PRP2/PRP-List 64-bit DMA with
 * explicit ARM64 cache maintenance, TRIM/DSM, Flush, CSTS.CFS/timeout reset recovery,
 * and macOS IOBlockStorageDevice registration.
 */

#include "nvme_bcm2712.hpp"
#include "malum_platform.hpp"
#include "pcie_bcm2712.hpp"
#include "vma2_kpi.hpp"

namespace ravyn::nvme {

namespace {

/* NVMe Controller Registers (BAR0) */
inline constexpr uint32_t kRegCapLo = 0x0000u;
inline constexpr uint32_t kRegCapHi = 0x0004u;
inline constexpr uint32_t kRegVs = 0x0008u;
inline constexpr uint32_t kRegIntms = 0x000Cu;
inline constexpr uint32_t kRegCc = 0x0014u;
inline constexpr uint32_t kRegCsts = 0x001Cu;
inline constexpr uint32_t kRegAqa = 0x0024u;
inline constexpr uint32_t kRegAsqLo = 0x0028u;
inline constexpr uint32_t kRegAsqHi = 0x002Cu;
inline constexpr uint32_t kRegAcqLo = 0x0030u;
inline constexpr uint32_t kRegAcqHi = 0x0034u;
inline constexpr uint32_t kRegDoorbellBase = 0x1000u;

/* NVMe Opcodes */
inline constexpr uint8_t kAdminCreateIoSq = 0x01u;
inline constexpr uint8_t kAdminGetLogPage = 0x02u;
inline constexpr uint8_t kAdminCreateIoCq = 0x05u;
inline constexpr uint8_t kAdminIdentify = 0x06u;
inline constexpr uint8_t kAdminSetFeatures = 0x09u;

inline constexpr uint8_t kIoFlush = 0x00u;
inline constexpr uint8_t kIoWrite = 0x01u;
inline constexpr uint8_t kIoRead = 0x02u;
inline constexpr uint8_t kIoDsm = 0x09u;

inline constexpr uint32_t kAdminQDepth = 32u;
inline constexpr uint32_t kIoQDepth = 64u;
inline constexpr uint32_t kPrpPageSize = 4096u;
inline constexpr uint32_t kMaxPrpListEntries = 512u;
inline constexpr uint32_t kBlkInstanceSize = 0x400u;
inline constexpr uint32_t kProvInstanceSize = 0x200u;

inline constexpr uint32_t kPcieStatusPhylinkup = (1u << 4);
inline constexpr uint32_t kPcieStatusDlActive = (1u << 5);
inline constexpr uint32_t kPcieCapLinkStatusOff = 0xBCu;

struct alignas(64) NvmeSqe {
    uint8_t opc;
    uint8_t flags;
    uint16_t cid;
    uint32_t nsid;
    uint64_t rsvd2;
    uint64_t mptr;
    uint64_t prp1;
    uint64_t prp2;
    uint32_t cdw10;
    uint32_t cdw11;
    uint32_t cdw12;
    uint32_t cdw13;
    uint32_t cdw14;
    uint32_t cdw15;
};
static_assert(sizeof(NvmeSqe) == 64u, "NVMe SQE must be 64 bytes");

struct alignas(16) NvmeCqe {
    uint32_t dw0;
    uint32_t dw1;
    uint16_t sq_head;
    uint16_t sq_id;
    uint16_t cid;
    uint16_t status;
};
static_assert(sizeof(NvmeCqe) == 16u, "NVMe CQE must be 16 bytes");

struct NvmeDsmRange {
    uint32_t cattr;
    uint32_t nlb;
    uint64_t slba;
};
static_assert(sizeof(NvmeDsmRange) == 16u, "NVMe DSM range must be 16 bytes");

struct QueuePair {
    platform::UncachedDmaRegion sq_dma;
    platform::UncachedDmaRegion cq_dma;
    uint32_t depth;
    uint16_t qid;
    uint16_t sq_tail;
    uint16_t cq_head;
    uint16_t next_cid;
    uint8_t cq_phase;
};

struct NvmeDriver {
    bool online;
    bool needs_reset; /* a command timed out or completed out of order: queues are out of sync */
    IOLock *lock;
    MmioRegion rc;
    MmioRegion bar0;
    uint32_t db_stride_bytes;
    uint32_t timeout_ms;
    QueuePair admin_q;
    QueuePair io_q;
    platform::UncachedDmaRegion scratch_dma;
    platform::UncachedDmaRegion prp_list_dma;
    ControllerInfo info;
    uint64_t read_ops;
    uint64_t write_ops;
    uint64_t trim_ops;
    uint64_t io_errors;
    uint32_t resets;
};

NvmeDriver *g_nvme = nullptr;
CustomMetaClass g_prov_meta{};
CustomMetaClass g_blk_meta{};
uint64_t *g_prov_vptr = nullptr;
uint64_t *g_blk_vptr = nullptr;
void *g_prov_inst = nullptr;
void *g_blk_inst = nullptr;

inline void trim_ascii(char *dst, const uint8_t *src, size_t len) noexcept {
    size_t end = len;
    while (end > 0u && (src[end - 1u] == ' ' || src[end - 1u] == '\0'))
        --end;
    for (size_t i = 0; i < end; ++i) {
        const uint8_t ch = src[i];
        dst[i] = (ch >= 0x20u && ch <= 0x7Eu) ? static_cast<char>(ch) : ' ';
    }
    dst[end] = 0;
}

inline uint64_t read_le64(const uint8_t *p) noexcept {
    uint64_t v = 0ULL;
    for (uint32_t i = 0; i < 8u; ++i)
        v |= static_cast<uint64_t>(p[i]) << (i * 8u);
    return v;
}

inline uint32_t read_le32(const uint8_t *p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

inline uint16_t read_le16(const uint8_t *p) noexcept {
    return static_cast<uint16_t>(p[0]) | static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

inline void ring_sq_doorbell(NvmeDriver &d, const QueuePair &q) noexcept {
    const uint32_t off = kRegDoorbellBase + static_cast<uint32_t>(2u * q.qid) * d.db_stride_bytes;
    d.bar0.wr32(off, q.sq_tail);
    platform::dsb_st();
}

inline void ring_cq_doorbell(NvmeDriver &d, const QueuePair &q) noexcept {
    const uint32_t off = kRegDoorbellBase + static_cast<uint32_t>(2u * q.qid + 1u) * d.db_stride_bytes;
    d.bar0.wr32(off, q.cq_head);
    platform::dsb_st();
}

void reset_queue_indices(QueuePair &q) noexcept {
    if (q.sq_dma.valid()) mem_zero(reinterpret_cast<void *>(q.sq_dma.uncached_va), q.sq_dma.size_bytes);
    if (q.cq_dma.valid()) mem_zero(reinterpret_cast<void *>(q.cq_dma.uncached_va), q.cq_dma.size_bytes);
    q.sq_tail = 0u;
    q.cq_head = 0u;
    q.next_cid = 1u;
    q.cq_phase = 1u;
    platform::dsb_sy();
}

bool init_queue_pair(QueuePair &q, uint16_t qid, uint32_t depth) noexcept {
    if (!q.sq_dma.alloc(depth * sizeof(NvmeSqe), 4096u)) return false;
    if (!q.cq_dma.alloc(depth * sizeof(NvmeCqe), 4096u)) {
        q.sq_dma.release();
        return false;
    }
    q.qid = qid;
    q.depth = depth;
    reset_queue_indices(q);
    return true;
}

void release_queue_pair(QueuePair &q) noexcept {
    q.sq_dma.release();
    q.cq_dma.release();
    q.depth = 0u;
}

void cleanup_driver(NvmeDriver *drv) noexcept {
    if (!drv) return;
    release_queue_pair(drv->io_q);
    release_queue_pair(drv->admin_q);
    drv->prp_list_dma.release();
    drv->scratch_dma.release();
    if (drv->lock) {
        kpi_IOLockFree(drv->lock);
        drv->lock = nullptr;
    }
    kpi_IOFreeData(drv, sizeof(NvmeDriver));
}

bool submit_sync_cmd(NvmeDriver &d, QueuePair &q, NvmeSqe cmd, uint64_t timeout_us,
                     uint32_t *dw0_out = nullptr) noexcept {
    auto *sq = q.sq_dma.as<volatile NvmeSqe>();
    auto *cq = q.cq_dma.as<volatile NvmeCqe>();
    const uint16_t cid = q.next_cid++;
    if (q.next_cid == 0u) q.next_cid = 1u;
    cmd.cid = cid;

    const uint16_t slot = q.sq_tail;
    mem_copy(const_cast<NvmeSqe *>(&sq[slot]), &cmd, sizeof(NvmeSqe));
    platform::dsb_st();

    q.sq_tail = static_cast<uint16_t>((q.sq_tail + 1u) % q.depth);
    ring_sq_doorbell(d, q);

    const bool got_cqe = platform::wait_us_until(timeout_us, 1u, [&]() noexcept {
        platform::dsb_ld();
        return (cq[q.cq_head].status & 1u) == q.cq_phase;
    });
    if (!got_cqe) {
        /* The command is still outstanding: its late CQE would be consumed by the next command,
         * leaving every later completion off by one. Only a controller reset resynchronizes. */
        ++d.io_errors;
        d.needs_reset = true;
        return false;
    }

    const uint32_t dw0 = cq[q.cq_head].dw0;
    const uint16_t cqe_cid = cq[q.cq_head].cid;
    const uint16_t status_code = static_cast<uint16_t>(cq[q.cq_head].status >> 1);

    q.cq_head = static_cast<uint16_t>(q.cq_head + 1u);
    if (q.cq_head >= q.depth) {
        q.cq_head = 0u;
        q.cq_phase ^= 1u;
    }
    ring_cq_doorbell(d, q);

    if (dw0_out) *dw0_out = dw0;
    if (cqe_cid != cid) d.needs_reset = true;
    if (cqe_cid != cid || status_code != 0u) {
        ++d.io_errors;
        return false;
    }
    return true;
}

bool wait_csts_ready(NvmeDriver &d, bool expect_ready) noexcept {
    const uint64_t wait_us = static_cast<uint64_t>(d.timeout_ms) * 1000ULL;
    return platform::wait_us_until(wait_us, 100u, [&]() noexcept {
        const uint32_t csts = d.bar0.rd32(kRegCsts);
        if (expect_ready && (csts & (1u << 1))) return false; /* CSTS.CFS */
        return ((csts & 1u) != 0u) == expect_ready;
    });
}

bool enable_controller_and_create_ioq(NvmeDriver &d) noexcept {
    d.bar0.wr32(kRegIntms, 0xFFFFFFFFu);
    d.bar0.wr32(kRegCc, 0u);
    if (!wait_csts_ready(d, false)) return false;

    reset_queue_indices(d.admin_q);
    const uint64_t asq_dma = platform::phys_to_bcm2712_dma(d.admin_q.sq_dma.phys);
    const uint64_t acq_dma = platform::phys_to_bcm2712_dma(d.admin_q.cq_dma.phys);
    d.bar0.wr32(kRegAqa, (kAdminQDepth - 1u) | ((kAdminQDepth - 1u) << 16));
    d.bar0.wr32(kRegAsqLo, static_cast<uint32_t>(asq_dma));
    d.bar0.wr32(kRegAsqHi, static_cast<uint32_t>(asq_dma >> 32));
    d.bar0.wr32(kRegAcqLo, static_cast<uint32_t>(acq_dma));
    d.bar0.wr32(kRegAcqHi, static_cast<uint32_t>(acq_dma >> 32));
    platform::dsb_st();
    d.bar0.wr32(kRegCc, 1u | (6u << 16) | (4u << 20));
    if (!wait_csts_ready(d, true)) return false;

    NvmeSqe set_nq{};
    set_nq.opc = kAdminSetFeatures;
    set_nq.cdw10 = 0x07u;
    set_nq.cdw11 = 0u;
    if (!submit_sync_cmd(d, d.admin_q, set_nq, 1000000ULL)) return false;

    reset_queue_indices(d.io_q);
    NvmeSqe mk_cq{};
    mk_cq.opc = kAdminCreateIoCq;
    mk_cq.prp1 = platform::phys_to_bcm2712_dma(d.io_q.cq_dma.phys);
    mk_cq.cdw10 = 1u | ((kIoQDepth - 1u) << 16);
    mk_cq.cdw11 = 1u;
    if (!submit_sync_cmd(d, d.admin_q, mk_cq, 1000000ULL)) return false;

    NvmeSqe mk_sq{};
    mk_sq.opc = kAdminCreateIoSq;
    mk_sq.prp1 = platform::phys_to_bcm2712_dma(d.io_q.sq_dma.phys);
    mk_sq.cdw10 = 1u | ((kIoQDepth - 1u) << 16);
    mk_sq.cdw11 = 1u | (1u << 16);
    if (!submit_sync_cmd(d, d.admin_q, mk_sq, 1000000ULL)) return false;
    d.needs_reset = false;
    return true;
}

bool nvme_recover_controller_locked(NvmeDriver &d) noexcept {
    ++d.resets;
    klog("[PI5-NVME] Controller timeout/CFS detected; executing reset recovery #%u\n", d.resets);
    const bool ok = enable_controller_and_create_ioq(d);
    if (!ok) {
        d.online = false;
        d.info.online = false;
        klog("[PI5-NVME] Controller reset recovery failed; marking offline\n");
    }
    return ok;
}

/* Run one I/O-queue command; if it leaves the queues out of sync (timeout, stray CQE, CFS),
 * reset the controller so later commands work. The failed command itself is never replayed. */
bool submit_io_cmd_locked(NvmeDriver &d, const NvmeSqe &cmd, uint64_t timeout_us) noexcept {
    if (!d.online) return false;
    if (d.needs_reset && !nvme_recover_controller_locked(d)) return false;
    const bool ok = submit_sync_cmd(d, d.io_q, cmd, timeout_us);
    if (!ok && (d.needs_reset || (d.bar0.rd32(kRegCsts) & (1u << 1)) != 0u)) {
        (void)nvme_recover_controller_locked(d);
    }
    return ok;
}

bool nvme_identify_and_smart(NvmeDriver &d) noexcept {
    NvmeSqe id_ctrl{};
    id_ctrl.opc = kAdminIdentify;
    id_ctrl.prp1 = platform::phys_to_bcm2712_dma(d.scratch_dma.phys);
    id_ctrl.cdw10 = 1u;
    if (!submit_sync_cmd(d, d.admin_q, id_ctrl, 2000000ULL)) return false;

    const auto *ctrl = d.scratch_dma.as<const uint8_t>();
    trim_ascii(d.info.serial, ctrl + 4u, 20u);
    trim_ascii(d.info.model, ctrl + 24u, 40u);
    trim_ascii(d.info.firmware, ctrl + 64u, 8u);
    const uint8_t mdts = ctrl[77u];
    d.info.hmpre_pages = read_le32(ctrl + 272u);
    d.info.hmmin_pages = read_le32(ctrl + 276u);
    const uint16_t oncs = read_le16(ctrl + 520u);
    const uint8_t vwc = ctrl[525u];
    d.info.supports_trim = (oncs & (1u << 2)) != 0u;
    d.info.supports_vwc = (vwc & 1u) != 0u;
    const uint32_t mdts_bytes = (mdts > 0u && mdts < 12u) ? (kPrpPageSize << mdts) : (256u * 1024u);
    d.info.max_transfer_bytes =
        mdts_bytes > (kMaxPrpListEntries * kPrpPageSize) ? (kMaxPrpListEntries * kPrpPageSize) : mdts_bytes;

    NvmeSqe id_ns{};
    id_ns.opc = kAdminIdentify;
    id_ns.nsid = 1u;
    id_ns.prp1 = platform::phys_to_bcm2712_dma(d.scratch_dma.phys);
    id_ns.cdw10 = 0u;
    if (!submit_sync_cmd(d, d.admin_q, id_ns, 2000000ULL)) return false;

    const auto *ns = d.scratch_dma.as<const uint8_t>();
    d.info.total_blocks = read_le64(ns + 0u);
    const uint8_t flbas = ns[26u] & 0x0Fu;
    const uint32_t lbaf = read_le32(ns + 128u + static_cast<size_t>(flbas) * 4u);
    const uint8_t lbads = static_cast<uint8_t>((lbaf >> 16) & 0xFFu);
    if (lbads < 9u || lbads > 16u || d.info.total_blocks == 0ULL) return false;
    d.info.sector_bytes = 1u << lbads;

    NvmeSqe smart_cmd{};
    smart_cmd.opc = kAdminGetLogPage;
    smart_cmd.nsid = 0xFFFFFFFFu;
    smart_cmd.prp1 = platform::phys_to_bcm2712_dma(d.scratch_dma.phys);
    smart_cmd.cdw10 = 0x02u | (127u << 16);
    if (submit_sync_cmd(d, d.admin_q, smart_cmd, 1000000ULL)) {
        const auto *sm = d.scratch_dma.as<const uint8_t>();
        d.info.smart.valid = true;
        d.info.smart.critical_warning = sm[0u];
        d.info.smart.temperature_k = read_le16(sm + 1u);
        d.info.smart.avail_spare = sm[3u];
        d.info.smart.avail_spare_thresh = sm[4u];
        d.info.smart.pct_used = sm[5u];
        d.info.smart.data_units_read = read_le64(sm + 32u);
        d.info.smart.data_units_written = read_le64(sm + 48u);
        d.info.smart.power_cycles = read_le64(sm + 112u);
        d.info.smart.power_on_hours = read_le64(sm + 128u);
        d.info.smart.media_errors = read_le64(sm + 160u);
    }
    return true;
}

/* Explicit ARM64 cache maintenance on host block buffer before WRITE and after READ. */
void cache_sync_md_slice(IOMemoryDescriptor *md, uint64_t offset, uint64_t bytes) noexcept {
    if (!md || bytes == 0ULL) return;
    IOMemoryMap *mp = kpi_IOMemoryDescriptor_map(md, 0u);
    if (!mp) return;
    const uintptr_t va = kpi_IOMemoryMap_getVirtualAddress(mp);
    const uint64_t md_len = kpi_IOMemoryDescriptor_getLength(md);
    if (va != 0u && offset < md_len) {
        const uint64_t avail = md_len - offset;
        const size_t sync_len = static_cast<size_t>(bytes < avail ? bytes : avail);
        cpu_cache_clean_inv(reinterpret_cast<void *>(va + static_cast<uintptr_t>(offset)), sync_len);
    }
    kpi_OSObject_release(reinterpret_cast<const OSObject *>(mp));
}

bool nvme_rw_chunk_locked(NvmeDriver &d, IOMemoryDescriptor *md, uint64_t md_offset, uint64_t lba,
                          uint32_t nblocks, bool is_write) noexcept {
    if (nblocks == 0u || lba >= d.info.total_blocks || nblocks > (d.info.total_blocks - lba)) return false;
    const uint64_t total_bytes = static_cast<uint64_t>(nblocks) * d.info.sector_bytes;
    if (total_bytes > d.info.max_transfer_bytes) return false;

    /* Flush dirty CPU lines before DMA WRITE (or evict stale lines before DMA READ) */
    cache_sync_md_slice(md, md_offset, total_bytes);

    auto *prp_list = d.prp_list_dma.as<volatile uint64_t>();
    uint64_t prp1 = 0ULL;
    uint64_t prp2 = 0ULL;
    uint32_t list_count = 0u;
    uint64_t done = 0ULL;

    while (done < total_bytes) {
        uint64_t seg_len = 0ULL;
        const uint64_t pa =
            kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(md, md_offset + done, &seg_len, 0u);
        if (pa == 0ULL || seg_len == 0ULL) return false;

        uint64_t rem_seg = seg_len;
        uint64_t cur_pa = pa;
        while (rem_seg > 0ULL && done < total_bytes) {
            const uint64_t page_off = cur_pa & (kPrpPageSize - 1u);
            uint64_t chunk = kPrpPageSize - page_off;
            if (chunk > rem_seg) chunk = rem_seg;
            if (chunk > (total_bytes - done)) chunk = total_bytes - done;
            /* PRP entries describe whole pages: every chunk but the last must end on a page
             * boundary, or the controller would read/write past it into the wrong memory. */
            if (done + chunk < total_bytes && ((cur_pa + chunk) & (kPrpPageSize - 1u)) != 0ULL) return false;

            const uint64_t dma_addr = platform::phys_to_bcm2712_dma(cur_pa);
            if (done == 0ULL) {
                prp1 = dma_addr;
            } else {
                if (page_off != 0ULL) return false;
                if (list_count >= kMaxPrpListEntries) return false;
                prp_list[list_count++] = dma_addr;
            }
            cur_pa += chunk;
            rem_seg -= chunk;
            done += chunk;
        }
    }

    if (list_count == 1u) {
        prp2 = prp_list[0];
    } else if (list_count > 1u) {
        platform::dsb_st();
        prp2 = platform::phys_to_bcm2712_dma(d.prp_list_dma.phys);
    }

    NvmeSqe io{};
    io.opc = is_write ? kIoWrite : kIoRead;
    io.nsid = 1u;
    io.prp1 = prp1;
    io.prp2 = prp2;
    io.cdw10 = static_cast<uint32_t>(lba & 0xFFFFFFFFULL);
    io.cdw11 = static_cast<uint32_t>(lba >> 32);
    io.cdw12 = nblocks - 1u;

    bool ok = submit_io_cmd_locked(d, io, 5000000ULL);
    if (!ok && !is_write && d.online) {
        /* Reads are idempotent: retry once (after any reset above). Failed writes are never replayed. */
        ok = submit_io_cmd_locked(d, io, 5000000ULL);
    }
    if (!is_write) {
        cache_sync_md_slice(md, md_offset, total_bytes);
    }
    if (ok) {
        if (is_write) {
            ++d.write_ops;
        } else {
            ++d.read_ops;
        }
    }
    return ok;
}

/* =========================================================================
 * IOBlockStorageDevice virtual methods (`RavynPi5NVMe`)
 * ========================================================================= */
const OSMetaClass *prov_getMetaClass(const void *) noexcept {
    return g_prov_meta.as_meta();
}
const OSMetaClass *blk_getMetaClass(const void *) noexcept {
    return g_blk_meta.as_meta();
}
OSObject *meta_alloc_null(const OSMetaClass *) noexcept {
    return nullptr;
}
void dtor_noop(void *) noexcept {}

IOReturn blk_doEjectMedia(void *) noexcept {
    return kIOReturnUnsupported;
}
IOReturn blk_doFormatMedia(void *, uint64_t) noexcept {
    return kIOReturnUnsupported;
}
uint32_t blk_doGetFormatCapacities(void *, uint64_t *caps, uint32_t max_caps) noexcept {
    if (caps && max_caps > 0u && g_nvme) {
        caps[0] = g_nvme->info.total_blocks * g_nvme->info.sector_bytes;
        return 1u;
    }
    return 0u;
}
IOReturn blk_doLockUnlockMedia(void *, bool) noexcept {
    return kIOReturnSuccess;
}
IOReturn blk_doSynchronizeCache(void *) noexcept {
    if (!g_nvme || !g_nvme->online) return kIOReturnNotReady;
    platform::ScopedIoLock guard(g_nvme->lock);
    NvmeSqe fl{};
    fl.opc = kIoFlush;
    fl.nsid = 1u;
    return submit_io_cmd_locked(*g_nvme, fl, 5000000ULL) ? kIOReturnSuccess : kIOReturnIOError;
}
const char *blk_getVendor(void *) noexcept {
    return "NVMe";
}
const char *blk_getProduct(void *) noexcept {
    return (g_nvme && g_nvme->info.model[0]) ? g_nvme->info.model : "BCM2712 NVMe";
}
const char *blk_getRevision(void *) noexcept {
    return (g_nvme && g_nvme->info.firmware[0]) ? g_nvme->info.firmware : "1.4";
}
const char *blk_getInfo(void *) noexcept {
    return "BCM2712 PCIe1 NVMe";
}
IOReturn blk_reportBlockSize(void *, uint64_t *bs) noexcept {
    if (!bs || !g_nvme) return kIOReturnBadArgument;
    *bs = g_nvme->info.sector_bytes;
    return kIOReturnSuccess;
}
IOReturn blk_reportEjectability(void *, bool *ej) noexcept {
    if (ej) *ej = false;
    return kIOReturnSuccess;
}
IOReturn blk_reportLockability(void *, bool *lk) noexcept {
    if (lk) *lk = false;
    return kIOReturnSuccess;
}
IOReturn blk_reportMaxValidBlock(void *, uint64_t *mb) noexcept {
    if (!mb || !g_nvme || g_nvme->info.total_blocks == 0ULL) return kIOReturnBadArgument;
    *mb = g_nvme->info.total_blocks - 1ULL;
    return kIOReturnSuccess;
}
IOReturn blk_reportMediaState(void *, bool *pres, bool *chg) noexcept {
    if (pres) *pres = (g_nvme && g_nvme->online);
    if (chg) *chg = false;
    return kIOReturnSuccess;
}
IOReturn blk_reportPollReqs(void *, bool *pr, bool *pe) noexcept {
    if (pr) *pr = false;
    if (pe) *pe = false;
    return kIOReturnSuccess;
}
IOReturn blk_reportRemovability(void *, bool *rm) noexcept {
    if (rm) *rm = false;
    return kIOReturnSuccess;
}
IOReturn blk_reportWriteProtection(void *, bool *wp) noexcept {
    if (wp) *wp = false;
    return kIOReturnSuccess;
}
IOReturn blk_getWriteCache(void *, bool *en) noexcept {
    if (en) *en = g_nvme && g_nvme->info.supports_vwc;
    return kIOReturnSuccess;
}
IOReturn blk_setWriteCache(void *, bool) noexcept {
    return kIOReturnSuccess;
}
IOReturn blk_doSynchronize(void *self, uint64_t, uint64_t, uint32_t) noexcept {
    return blk_doSynchronizeCache(self);
}

IOReturn blk_doAsyncReadWrite(void *, IOMemoryDescriptor *buffer, uint64_t block, uint64_t nblks,
                              IOStorageAttributes *, IOStorageCompletion *completion) noexcept {
    if (!g_nvme || !g_nvme->online || !buffer) return kIOReturnBadArgument;
    const IODirection dir = kpi_IOMemoryDescriptor_getDirection(buffer);
    const bool is_write = (dir == kIODirectionOut);
    const uint32_t max_blks_per_cmd = g_nvme->info.max_transfer_bytes / g_nvme->info.sector_bytes;
    if (max_blks_per_cmd == 0u) return kIOReturnIOError;

    uint64_t done_blks = 0ULL;
    bool ok = true;
    {
        platform::ScopedIoLock guard(g_nvme->lock);
        while (done_blks < nblks) {
            const uint32_t chunk = ((nblks - done_blks) > max_blks_per_cmd)
                                       ? max_blks_per_cmd
                                       : static_cast<uint32_t>(nblks - done_blks);
            if (!nvme_rw_chunk_locked(*g_nvme, buffer, done_blks * g_nvme->info.sector_bytes,
                                      block + done_blks, chunk, is_write)) {
                ok = false;
                break;
            }
            done_blks += chunk;
        }
    }

    const uint64_t bytes = done_blks * g_nvme->info.sector_bytes;
    const IOReturn st = ok ? kIOReturnSuccess : kIOReturnIOError;
    if (completion && completion->action) {
        completion->action(completion->target, completion->parameter, st, bytes);
    }
    return kIOReturnSuccess;
}

} // namespace

bool is_online() noexcept {
    return g_nvme != nullptr && g_nvme->online;
}

void query_info(ControllerInfo &out) noexcept {
    if (!g_nvme) {
        mem_zero(&out, sizeof(out));
        return;
    }
    mem_copy(&out, &g_nvme->info, sizeof(out));
}

bool trim_range(uint64_t start_lba, uint32_t block_count) noexcept {
    if (!g_nvme || !g_nvme->online || !g_nvme->info.supports_trim || block_count == 0u) return false;
    if (start_lba >= g_nvme->info.total_blocks || block_count > (g_nvme->info.total_blocks - start_lba)) {
        return false;
    }
    platform::ScopedIoLock guard(g_nvme->lock);
    auto *rng = g_nvme->scratch_dma.as<NvmeDsmRange>();
    rng->cattr = 0u;
    rng->nlb = block_count;
    rng->slba = start_lba;
    platform::dsb_st();

    NvmeSqe dsm{};
    dsm.opc = kIoDsm;
    dsm.nsid = 1u;
    dsm.prp1 = platform::phys_to_bcm2712_dma(g_nvme->scratch_dma.phys);
    dsm.cdw10 = 0u;
    dsm.cdw11 = (1u << 2);
    const bool ok = submit_io_cmd_locked(*g_nvme, dsm, 5000000ULL);
    if (ok) ++g_nvme->trim_ops;
    return ok;
}

bool register_nvme() noexcept {
    if (g_nvme && g_nvme->online) return true;

    MmioRegion rc{};
    if (!rc.map(platform::kPcie1RcBase, 0x10000u)) return false;

    const uint32_t pcie_st = rc.rd32(platform::kPcieMiscPcieStatus);
    if ((pcie_st & (kPcieStatusPhylinkup | kPcieStatusDlActive)) !=
        (kPcieStatusPhylinkup | kPcieStatusDlActive)) {
        uint32_t gen = 2u; /* bcm2712.dtsi max-link-speed */
        kpi_PE_parse_boot_argn("pi5_pcie_gen", &gen, sizeof(gen));
        if (gen < 1u || gen > 3u) gen = 2u;
        klog("[PI5-NVME] PCIe1 link down (status=0x%08x); bringing up RC at Gen%u\n", pcie_st, gen);
        if (!pcie::bring_up_pcie1(rc, static_cast<uint8_t>(gen))) {
            klog("[PI5-NVME] PCIe1 bring-up failed (no NVMe SSD attached?)\n");
            return false;
        }
    }

    const uint32_t lnksta = rc.rd32(kPcieCapLinkStatusOff) >> 16;
    const uint8_t link_gen = static_cast<uint8_t>(lnksta & 0xFu);
    const uint8_t link_width = static_cast<uint8_t>((lnksta >> 4) & 0x3Fu);

    /* Program proven BCM2712 64 GiB hole-free inbound DMA (RC_BAR4=0x15 + UBUS_BAR4_REMAP) */
    platform::configure_bcm2712_inbound_dma(rc);

    const uint32_t id = pcie::ep_rd32(rc, 0x00u);
    const uint32_t cls = pcie::ep_rd32(rc, 0x08u);
    if (id == 0xFFFFFFFFu || id == 0u || ((cls >> 8) & 0xFFFFFFu) != 0x010802u) {
        klog("[PI5-NVME] PCIe1 Gen%u x%u endpoint id=0x%08x class=0x%06x is not NVMe\n", link_gen, link_width,
             id, (cls >> 8) & 0xFFFFFFu);
        return false;
    }

    const uint32_t cmd_reg = pcie::ep_rd32(rc, 0x04u);
    pcie::ep_wr32(rc, 0x04u, (cmd_reg & 0xFFFFu) | 0x0006u);

    const uint32_t bar0_lo = pcie::ep_rd32(rc, 0x10u) & ~0xFu;
    const uint32_t bar0_hi = pcie::ep_rd32(rc, 0x14u);
    uint64_t bar0_pa = (static_cast<uint64_t>(bar0_hi) << 32) | bar0_lo;
    if (bar0_pa < platform::kPcie1MemBase) bar0_pa = platform::kPcie1MemBase | (bar0_pa & 0xFFFFFFFu);

    auto *drv = static_cast<NvmeDriver *>(kpi_IOMallocData(sizeof(NvmeDriver)));
    if (!drv) return false;
    mem_zero(drv, sizeof(NvmeDriver));
    drv->lock = kpi_IOLockAlloc();
    drv->rc = rc;
    drv->info.pcie_gen = link_gen;
    drv->info.pcie_width = link_width;
    drv->info.vendor_id = static_cast<uint16_t>(id & 0xFFFFu);
    drv->info.device_id = static_cast<uint16_t>(id >> 16);

    if (!drv->lock || !drv->bar0.map(bar0_pa, 0x10000u) || !drv->scratch_dma.alloc(4096u, 4096u) ||
        !drv->prp_list_dma.alloc(kMaxPrpListEntries * sizeof(uint64_t), 4096u) ||
        !init_queue_pair(drv->admin_q, 0u, kAdminQDepth) || !init_queue_pair(drv->io_q, 1u, kIoQDepth)) {
        klog("[PI5-NVME] Failed to map BAR0 @ 0x%llx or allocate DMA rings\n", bar0_pa);
        cleanup_driver(drv);
        return false;
    }

    const uint64_t cap = static_cast<uint64_t>(drv->bar0.rd32(kRegCapLo)) |
                         (static_cast<uint64_t>(drv->bar0.rd32(kRegCapHi)) << 32);
    drv->info.nvme_version = drv->bar0.rd32(kRegVs);
    drv->db_stride_bytes = 4u << ((cap >> 32) & 0xFu);
    const uint32_t to_500ms = static_cast<uint32_t>((cap >> 24) & 0xFFu);
    drv->timeout_ms = (to_500ms ? to_500ms : 10u) * 500u;

    if (!enable_controller_and_create_ioq(*drv) || !nvme_identify_and_smart(*drv)) {
        klog("[PI5-NVME] NVMe controller init/Identify failed\n");
        cleanup_driver(drv);
        return false;
    }

    drv->online = true;
    drv->info.online = true;
    g_nvme = drv;

    klog("[PI5-NVME] Online! PCIe1 Gen%u x%u %04x:%04x '%s' fw=%s %llu blks x %uB (%llu MiB) TRIM=%u HMB=%u "
         "SMART=%u temp=%uC\n",
         drv->info.pcie_gen, drv->info.pcie_width, drv->info.vendor_id, drv->info.device_id, drv->info.model,
         drv->info.firmware, drv->info.total_blocks, drv->info.sector_bytes,
         (drv->info.total_blocks * drv->info.sector_bytes) >> 20, drv->info.supports_trim ? 1u : 0u,
         drv->info.hmpre_pages, drv->info.smart.valid ? 1u : 0u,
         drv->info.smart.temperature_k > 273u ? (drv->info.smart.temperature_k - 273u) : 0u);

    void *mod = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    if (!g_prov_meta.init("RavynPi5NVMeController", &kpi_gMetaClass_IOService, kProvInstanceSize,
                          meta_alloc_null) ||
        !g_blk_meta.init("RavynPi5NVMe", &kpi_gMetaClass_IOBlockStorageDevice, kBlkInstanceSize,
                         meta_alloc_null)) {
        if (mod) kpi_OSMetaClass_postModLoad(mod);
        return false;
    }
    if (mod) kpi_OSMetaClass_postModLoad(mod);

    g_prov_vptr = clone_vtable(kpi_vtable_IOService, kpi::kVtableSlotsIOService);
    g_blk_vptr = clone_vtable(kpi_vtable_IOBlockStorageDevice, kpi::kVtableSlotsIOBlockStorageDevice);
    g_prov_inst = kpi_IOMallocData(kProvInstanceSize);
    g_blk_inst = kpi_IOMallocData(kBlkInstanceSize);
    if (!g_prov_vptr || !g_blk_vptr || !g_prov_inst || !g_blk_inst) return false;

    mem_zero(g_prov_inst, kProvInstanceSize);
    set_vslot(g_prov_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(g_prov_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(g_prov_vptr, kpi::kSlotGetMetaClass, prov_getMetaClass);
    auto *prov = static_cast<IOService *>(g_prov_inst);
    kpi_IOService_ctor(prov, g_prov_meta.as_meta());
    install_vptr(prov, g_prov_vptr);
    kpi_OSMetaClass_instanceConstructed(g_prov_meta.as_meta());
    if (!kpi_IOService_init(prov, nullptr)) return false;
    kpi_IORegistryEntry_setName(prov, "RavynPi5NVMeController", nullptr);
    kpi_IORegistryEntry_setPropStr(prov, "Model", drv->info.model);
    kpi_IORegistryEntry_setPropStr(prov, "Serial Number", drv->info.serial);
    kpi_IORegistryEntry_setPropStr(prov, "Firmware Revision", drv->info.firmware);
    kpi_IORegistryEntry_setPropU64(prov, "PCIeLinkGen", drv->info.pcie_gen, 32u);
    kpi_IORegistryEntry_setPropU64(prov, "HMBPreferredPages", drv->info.hmpre_pages, 32u);
    kpi_IORegistryEntry_setPropU64(
        prov, "SMARTTemperatureC",
        drv->info.smart.temperature_k > 273u ? (drv->info.smart.temperature_k - 273u) : 0u, 32u);
    kpi_IORegistryEntry_setPropU64(prov, "SMARTPercentUsed", drv->info.smart.pct_used, 32u);

    mem_zero(g_blk_inst, kBlkInstanceSize);
    set_vslot(g_blk_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(g_blk_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(g_blk_vptr, kpi::kSlotGetMetaClass, blk_getMetaClass);
    set_vslot(g_blk_vptr, kpi::kSlotBlkDoEjectMedia, blk_doEjectMedia);
    set_vslot(g_blk_vptr, kpi::kSlotBlkDoFormatMedia, blk_doFormatMedia);
    set_vslot(g_blk_vptr, kpi::kSlotBlkDoGetFormatCapacities, blk_doGetFormatCapacities);
    set_vslot(g_blk_vptr, kpi::kSlotBlkDoLockUnlockMedia, blk_doLockUnlockMedia);
    set_vslot(g_blk_vptr, kpi::kSlotBlkDoSynchronizeCache, blk_doSynchronizeCache);
    set_vslot(g_blk_vptr, kpi::kSlotBlkGetVendorString, blk_getVendor);
    set_vslot(g_blk_vptr, kpi::kSlotBlkGetProductString, blk_getProduct);
    set_vslot(g_blk_vptr, kpi::kSlotBlkGetRevisionString, blk_getRevision);
    set_vslot(g_blk_vptr, kpi::kSlotBlkGetAdditionalInfo, blk_getInfo);
    set_vslot(g_blk_vptr, kpi::kSlotBlkReportBlockSize, blk_reportBlockSize);
    set_vslot(g_blk_vptr, kpi::kSlotBlkReportEjectability, blk_reportEjectability);
    set_vslot(g_blk_vptr, kpi::kSlotBlkReportLockability, blk_reportLockability);
    set_vslot(g_blk_vptr, kpi::kSlotBlkReportMaxValidBlock, blk_reportMaxValidBlock);
    set_vslot(g_blk_vptr, kpi::kSlotBlkReportMediaState, blk_reportMediaState);
    set_vslot(g_blk_vptr, kpi::kSlotBlkReportPollRequirements, blk_reportPollReqs);
    set_vslot(g_blk_vptr, kpi::kSlotBlkReportRemovability, blk_reportRemovability);
    set_vslot(g_blk_vptr, kpi::kSlotBlkReportWriteProtection, blk_reportWriteProtection);
    set_vslot(g_blk_vptr, kpi::kSlotBlkGetWriteCacheState, blk_getWriteCache);
    set_vslot(g_blk_vptr, kpi::kSlotBlkSetWriteCacheState, blk_setWriteCache);
    set_vslot(g_blk_vptr, kpi::kSlotBlkDoAsyncReadWrite, blk_doAsyncReadWrite);
    set_vslot(g_blk_vptr, kpi::kSlotBlkDoSynchronize, blk_doSynchronize);

    auto *blk = static_cast<IOService *>(g_blk_inst);
    kpi_IOBlockStorageDevice_ctor(blk, g_blk_meta.as_meta());
    install_vptr(blk, g_blk_vptr);
    kpi_OSMetaClass_instanceConstructed(g_blk_meta.as_meta());
    if (!kpi_IOBlockStorageDevice_init(blk, nullptr)) return false; /* see usb_storage_rp1.cpp */
    kpi_IORegistryEntry_setName(blk, "RavynPi5NVMe", nullptr);
    kpi_IORegistryEntry_setPropStr(blk, "IOMediaIcon", "Internal");

    IOService *resources = kpi_IOService_getResourceService();
    if (!resources || !kpi_IOService_attach(prov, resources)) return false;
    kpi_IOService_start(prov, resources);
    if (!kpi_IOService_attach(blk, prov)) return false;
    kpi_IOService_start(blk, prov);
    kpi_IOService_registerService(blk, 0u);
    return true;
}

} // namespace ravyn::nvme
