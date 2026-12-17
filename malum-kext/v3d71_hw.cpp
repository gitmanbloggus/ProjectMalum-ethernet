/* Clean-room Broadcom VideoCore VII (V3D 7.1.7) hardware driver implementation. */

#include "v3d71_hw.hpp"
#include "malum_platform.hpp"
#include "vc_mailbox.hpp"

namespace ravyn::v3d {

namespace {

/* Verified BCM2712 V3D 7.1.7 physical hardware map */
inline constexpr uint64_t kPmBasePhys     = 0x107d200000ULL;
inline constexpr uint64_t kV3dHubPhys     = 0x1002000000ULL;
inline constexpr uint64_t kV3dCore0Phys   = 0x1002008000ULL;
inline constexpr uint64_t kV3dSmsPhys     = 0x1002030800ULL;

/* Low-RAM V3D MMU arenas (below 0x08000000 initramfs and 0x40000000 XNU RAM) */
inline constexpr uint64_t kV3dScratchPhys = 0x06001000ULL;  /* 4 KiB illegal-addr scratch */
inline constexpr uint64_t kV3dPtPhys      = 0x06400000ULL;  /* 4 MiB flat 1-level PT */
inline constexpr uint32_t kV3dPtBytes     = 4u * 1024u * 1024u;
inline constexpr uint32_t kV3dPtEntries   = kV3dPtBytes / 4u;  /* 1M x 4 KiB = 4 GiB VA */

/* PM_GRAFX_2712 */
inline constexpr uint32_t kPmPassword  = 0x5a000000u;
inline constexpr uint32_t kPmGrafx2712 = 0x304u;
inline constexpr uint32_t kPmV3dRstn   = (1u << 6);

/* V3D 7.1 SMS */
inline constexpr uint32_t kSmsReeCs          = 0x000u;
inline constexpr uint32_t kSmsTeeCs          = 0x400u;
inline constexpr uint32_t kSmsClearPowerOff  = (1u << 29);
inline constexpr uint32_t kSmsStateMask      = 0xfu;
inline constexpr uint32_t kSmsIdle           = 0x0u;
inline constexpr uint32_t kSmsIsolatingReset = 0xau;
inline constexpr uint32_t kSmsResetting      = 0xbu;

/* V3D 7.1 HUB registers */
inline constexpr uint32_t kHubIdent0    = 0x00008u;
inline constexpr uint32_t kHubIdent1    = 0x0000cu;
inline constexpr uint32_t kHubIdent2    = 0x00010u;
inline constexpr uint32_t kHubIdent3    = 0x00014u;
inline constexpr uint32_t kHubIntSts    = 0x00050u;
inline constexpr uint32_t kHubIntClr    = 0x00058u;
inline constexpr uint32_t kHubIntMskClr = 0x00064u;
inline constexpr uint32_t kHubIntTfuC   = (1u << 1);
inline constexpr uint32_t kHubIntMmuCap = (1u << 3);
inline constexpr uint32_t kHubIntMmuPti = (1u << 4);
inline constexpr uint32_t kHubIntMmuWrv = (1u << 5);
inline constexpr uint32_t kHubIntMmuErr = kHubIntMmuWrv | kHubIntMmuPti | kHubIntMmuCap;

/* V3D 7.1 TFU registers (HUB offsets) */
inline constexpr uint32_t kTfuCs      = 0x00700u;
inline constexpr uint32_t kTfuIcfg    = 0x00708u;
inline constexpr uint32_t kTfuIia     = 0x0070cu;
inline constexpr uint32_t kTfuIca     = 0x00710u;
inline constexpr uint32_t kTfuIis     = 0x00714u;
inline constexpr uint32_t kTfuIua     = 0x00718u;
inline constexpr uint32_t kTfuIoc     = 0x0071cu;
inline constexpr uint32_t kTfuIoa     = 0x00720u;
inline constexpr uint32_t kTfuIos     = 0x00724u;
inline constexpr uint32_t kTfuCoef0   = 0x00728u;
inline constexpr uint32_t kTfuCoef1   = 0x0072cu;
inline constexpr uint32_t kTfuCoef2   = 0x00730u;
inline constexpr uint32_t kTfuCoef3   = 0x00734u;
inline constexpr uint32_t kTfuIcfgIoc = (1u << 0);

/* V3D 7.1 MMU registers (HUB offsets) */
inline constexpr uint32_t kMmucControl       = 0x01000u;
inline constexpr uint32_t kMmucEnable        = (1u << 0);
inline constexpr uint32_t kMmucFlush         = (1u << 1);
inline constexpr uint32_t kMmucFlushing      = (1u << 2);
inline constexpr uint32_t kMmuCtl            = 0x01200u;
inline constexpr uint32_t kMmuCtlEnable      = (1u << 0);
inline constexpr uint32_t kMmuCtlTlbClear    = (1u << 2);
inline constexpr uint32_t kMmuCtlTlbClearing = (1u << 7);
inline constexpr uint32_t kMmuCtlWrvInt      = (1u << 10);
inline constexpr uint32_t kMmuCtlWrvAbort    = (1u << 11);
inline constexpr uint32_t kMmuCtlPtiEnable   = (1u << 16);
inline constexpr uint32_t kMmuCtlPtiInt      = (1u << 18);
inline constexpr uint32_t kMmuCtlPtiAbort    = (1u << 19);
inline constexpr uint32_t kMmuCtlCapInt      = (1u << 25);
inline constexpr uint32_t kMmuCtlCapAbort    = (1u << 26);
inline constexpr uint32_t kMmuPtPaBase       = 0x01204u;
inline constexpr uint32_t kMmuIllegalAddr    = 0x01230u;
inline constexpr uint32_t kMmuIllegalEnable  = (1u << 31);
inline constexpr uint32_t kMmuVioAddr        = 0x01234u;
inline constexpr uint32_t kMmuDebugInfo      = 0x01238u;

inline constexpr uint32_t kPteWriteable = (1u << 29);
inline constexpr uint32_t kPteValid     = (1u << 28);

/* V3D 7.1 CORE0 registers */
inline constexpr uint32_t kCtlIdent0    = 0x00000u;
inline constexpr uint32_t kCtlIdent1    = 0x00004u;
inline constexpr uint32_t kCtlIdent2    = 0x00008u;
inline constexpr uint32_t kCtlSlcaCtl   = 0x00024u;
inline constexpr uint32_t kCtlL2tcaCtl  = 0x00030u;
inline constexpr uint32_t kCtlL2tFlSta  = 0x00034u;
inline constexpr uint32_t kCtlL2tFlEnd  = 0x00038u;
inline constexpr uint32_t kCtlIntSts    = 0x00050u;
inline constexpr uint32_t kCtlIntClr    = 0x00058u;
inline constexpr uint32_t kCtlIntMskClr = 0x00064u;
inline constexpr uint32_t kIntFrDone    = (1u << 0);
inline constexpr uint32_t kIntFlDone    = (1u << 1);
inline constexpr uint32_t kIntOutOMem   = (1u << 2);
inline constexpr uint32_t kIntCsdDoneV7 = (1u << 6);

/* V3D 7.1 CLE registers (CORE0 offsets) */
inline constexpr uint32_t kCleCt0Cs  = 0x00100u;
inline constexpr uint32_t kCleCt1Cs  = 0x00104u;
inline constexpr uint32_t kCleCt0Qts = 0x0015cu;
inline constexpr uint32_t kCleCt0Qba = 0x00160u;
inline constexpr uint32_t kCleCt1Qba = 0x00164u;
inline constexpr uint32_t kCleCt0Qea = 0x00168u;
inline constexpr uint32_t kCleCt1Qea = 0x0016cu;
inline constexpr uint32_t kCleCt0Qma = 0x00170u;
inline constexpr uint32_t kCleCt0Qms = 0x00174u;
inline constexpr uint32_t kPtbBpoa   = 0x00300u;
inline constexpr uint32_t kPtbBpos   = 0x00304u;

/* V3D 7.1 CSD registers (CORE0 offsets) */
inline constexpr uint32_t kCsdStatus     = 0x00900u;
inline constexpr uint32_t kCsdQueuedCfg0 = 0x00930u;
inline constexpr uint32_t kCsdQueuedCfg7 = 0x0094cu;

inline constexpr uint32_t kMaxBos = 2048u;
inline constexpr uint32_t kMaxFreeSpans = 512u;

enum BoKind : uint8_t {
    kBoKindAlloc = 0,
    kBoKindIOSurface = 1,
    kBoKindPhys = 2,
};

struct VaSpan {
    uint32_t start_page;
    uint32_t page_count;
};

struct BoEntry {
    bool used;
    uint8_t kind;
    bool prepared;
    uint8_t pad_;
    uint32_t handle;
    uint32_t gpu_va;
    uint32_t num_pages_4k;
    uint32_t va_alloc_pages;
    size_t size_bytes;
    IOBufferMemoryDescriptor *mem;
    IOSurface *iosurf;
    IOMemoryDescriptor *ext_md;
    IOMemoryMap *iomap;
    void *kvaddr;
    uintptr_t owner; /* opaque user-client id; kKernelOwner for driver-internal BOs */
};

struct State {
    bool online;
    IOLock *lock;
    MmioRegion pm;
    MmioRegion sms;
    MmioRegion hub;
    MmioRegion core0;
    MmioRegion pt_map;
    MmioRegion scratch_map;
    volatile uint32_t *pt;

    uint32_t hub_ident0, hub_ident1, hub_ident2, hub_ident3;
    uint32_t core_ident0, core_ident1, core_ident2;
    uint32_t mmu_debug;
    uint32_t ver, iprev, ncores, nslc, qups, total_qpus, va_width, pa_width;

    uint32_t next_va_page;
    uint32_t next_handle;
    BoEntry *bos;
    VaSpan *free_spans;
    uint32_t free_span_count;
    IOSurfaceRoot *surface_root;
    uint32_t oom_bo_handle;
    uint32_t oom_bo_va;
    uint32_t oom_bo_size;
    uint32_t fb_bo_handle;
    uint32_t fb_bo_va;
    uint64_t fb_bo_phys;
    size_t   fb_bo_size;

    uint64_t tfu_jobs, cl_jobs, csd_jobs;
    uint32_t self_test_pass, self_test_mbps;
    uint32_t csd_self_test_pass, csd_gflops_x10;
};

State g{};

bool wait_hub_clear(uint32_t reg, uint32_t mask, uint32_t timeout_us) noexcept {
    for (uint32_t i = 0; i < timeout_us; ++i) {
        if ((g.hub.rd32(reg) & mask) == 0u) return true;
        udelay(1u);
    }
    return false;
}

bool wait_core_clear(uint32_t reg, uint32_t mask, uint32_t timeout_us) noexcept {
    for (uint32_t i = 0; i < timeout_us; ++i) {
        if ((g.core0.rd32(reg) & mask) == 0u) return true;
        udelay(1u);
    }
    return false;
}

bool mmu_flush_all() noexcept {
    g.hub.wr32(kMmucControl, kMmucFlush | kMmucEnable);
    if (!wait_hub_clear(kMmucControl, kMmucFlushing, 50000u)) {
        klog("[RAVYN-V3D] MMUC flush timeout (ctrl=0x%08x)\n", g.hub.rd32(kMmucControl));
        return false;
    }
    const uint32_t ctl = g.hub.rd32(kMmuCtl);
    g.hub.wr32(kMmuCtl, ctl | kMmuCtlTlbClear);
    if (!wait_hub_clear(kMmuCtl, kMmuCtlTlbClearing, 50000u)) {
        klog("[RAVYN-V3D] MMU TLB clear timeout (ctl=0x%08x)\n", g.hub.rd32(kMmuCtl));
        return false;
    }
    return true;
}

void invalidate_gpu_caches() noexcept {
    g.core0.wr32(kCtlL2tcaCtl, (1u << 0));
    g.core0.wr32(kCtlSlcaCtl, (0xfu << 24) | (0xfu << 16) | (0xfu << 8) | 0xfu);
}

void clean_gpu_caches() noexcept {
    g.core0.wr32(kCtlL2tcaCtl, (1u << 8));
    wait_core_clear(kCtlL2tcaCtl, (1u << 8), 50000u);
    g.core0.wr32(kCtlL2tcaCtl, (1u << 0) | (2u << 1));
    wait_core_clear(kCtlL2tcaCtl, (1u << 0), 50000u);
}

/* Program the hub/core interrupt state and the GPU MMU. The page table itself lives in RAM
 * and survives a V3D reset, so this is all that recovery needs to redo. */
bool program_mmu_and_irqs() noexcept {
    g.core0.wr32(kCtlL2tFlSta, 0u);
    g.core0.wr32(kCtlL2tFlEnd, 0xffffffffu);
    g.hub.wr32(kHubIntMskClr, 0xffffffffu);
    g.core0.wr32(kCtlIntMskClr, 0xffffffffu);
    g.hub.wr32(kHubIntClr, 0xffffffffu);
    g.core0.wr32(kCtlIntClr, 0xffffffffu);

    g.hub.wr32(kMmuPtPaBase, static_cast<uint32_t>(kV3dPtPhys >> 12));
    g.hub.wr32(kMmuCtl, kMmuCtlEnable | kMmuCtlPtiEnable | kMmuCtlPtiAbort | kMmuCtlPtiInt | kMmuCtlWrvAbort |
                            kMmuCtlWrvInt | kMmuCtlCapAbort | kMmuCtlCapInt);
    g.hub.wr32(kMmuIllegalAddr, static_cast<uint32_t>(kV3dScratchPhys >> 12) | kMmuIllegalEnable);
    g.hub.wr32(kMmucControl, kMmucEnable);
    return mmu_flush_all();
}

/* Reset the V3D core through the SMS after a faulted or timed-out job so no control list is
 * still reading or writing memory that the caller is about to free. */
bool reset_after_fault_locked() noexcept {
    g.sms.wr32(kSmsReeCs, 0x4u);
    bool settled = false;
    for (uint32_t i = 0; i < 100000u; ++i) {
        const uint32_t st = g.sms.rd32(kSmsReeCs) & kSmsStateMask;
        if (st != kSmsIsolatingReset && st != kSmsResetting) {
            settled = true;
            break;
        }
        udelay(1u);
    }
    const bool ok = settled && program_mmu_and_irqs();
    klog("[RAVYN-V3D] reset after fault: %s\n", ok ? "ok" : "FAILED");
    return ok;
}

BoEntry *find_bo_locked(uint32_t handle) noexcept {
    if (!handle || !g.bos) return nullptr;
    for (uint32_t i = 0; i < kMaxBos; ++i) {
        if (g.bos[i].used && g.bos[i].handle == handle) return &g.bos[i];
    }
    return nullptr;
}

uint32_t alloc_va_pages_locked(uint32_t pages_4k, uint32_t *out_alloc_pages) noexcept {
    /* Round up to 16-page (64 KiB) granularity + 4-page guard band so every GPU VA is 64 KiB aligned */
    const uint32_t need = (pages_4k + 15u) & ~15u;
    if (g.free_spans) {
        for (uint32_t i = 0; i < g.free_span_count; ++i) {
            if (g.free_spans[i].page_count >= need) {
                const uint32_t start = g.free_spans[i].start_page;
                if (g.free_spans[i].page_count == need) {
                    g.free_spans[i] = g.free_spans[--g.free_span_count];
                } else {
                    g.free_spans[i].start_page += need;
                    g.free_spans[i].page_count -= need;
                }
                if (out_alloc_pages) *out_alloc_pages = need;
                return start;
            }
        }
    }
    const uint32_t start_page = (g.next_va_page + 15u) & ~15u;
    if (start_page + need >= kV3dPtEntries - 16u) return 0u;
    g.next_va_page = start_page + need;
    if (out_alloc_pages) *out_alloc_pages = need;
    return start_page;
}

void free_va_pages_locked(uint32_t start_page, uint32_t alloc_pages) noexcept {
    if (!g.free_spans || start_page == 0u || alloc_pages == 0u) return;
    /* Coalesce with any immediately adjacent free span */
    for (uint32_t i = 0; i < g.free_span_count; ++i) {
        if (g.free_spans[i].start_page + g.free_spans[i].page_count == start_page) {
            g.free_spans[i].page_count += alloc_pages;
            return;
        }
        if (start_page + alloc_pages == g.free_spans[i].start_page) {
            g.free_spans[i].start_page = start_page;
            g.free_spans[i].page_count += alloc_pages;
            return;
        }
    }
    if (g.free_span_count < kMaxFreeSpans) {
        g.free_spans[g.free_span_count++] = VaSpan{start_page, alloc_pages};
    }
}

int alloc_bo_slot_locked() noexcept {
    if (!g.bos) return -1;
    for (uint32_t i = 0; i < kMaxBos; ++i) {
        if (!g.bos[i].used) return static_cast<int>(i);
    }
    return -1;
}

BoEntry *create_bo_locked(size_t req_size) noexcept {
    if (!g.online || !g.bos || req_size == 0u || req_size > (256u * 1024u * 1024u)) {
        return nullptr;
    }
    const size_t size = (req_size + kHostPageSize - 1u) & ~(kHostPageSize - 1u);
    const uint32_t pages_4k = static_cast<uint32_t>(size >> 12);

    const int slot = alloc_bo_slot_locked();
    if (slot < 0) return nullptr;

    uint32_t va_alloc = 0u;
    const uint32_t start_page = alloc_va_pages_locked(pages_4k, &va_alloc);
    if (start_page == 0u) return nullptr;

    auto *mem = kpi_IOBufferMemoryDescriptor_withOptions(
        kIOMemoryKernelUserShared | kIODirectionInOut, size, kHostPageSize);
    if (!mem) {
        free_va_pages_locked(start_page, va_alloc);
        return nullptr;
    }

    auto *md = reinterpret_cast<IOMemoryDescriptor *>(mem);
    if (kpi_IOGeneralMemoryDescriptor_prepare(md, kIODirectionInOut) != kIOReturnSuccess) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(mem));
        free_va_pages_locked(start_page, va_alloc);
        return nullptr;
    }
    void *kv = kpi_IOBufferMemoryDescriptor_getBytesNoCopy(mem);
    if (!kv) {
        kpi_IOGeneralMemoryDescriptor_complete(md, kIODirectionInOut);
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(mem));
        free_va_pages_locked(start_page, va_alloc);
        return nullptr;
    }
    mem_zero(kv, size);
    cpu_cache_clean_inv(kv, size);

    uint32_t cur_page = start_page;
    IOByteCount offset = 0;
    while (offset < size) {
        IOByteCount seg_len = 0;
        const addr64_t pa = kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(md, offset, &seg_len, 0u);
        if (pa == 0u || seg_len == 0u) {
            for (uint32_t p = start_page; p < cur_page; ++p) g.pt[p] = 0u;
            kpi_IOGeneralMemoryDescriptor_complete(md, kIODirectionInOut);
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(mem));
            free_va_pages_locked(start_page, va_alloc);
            return nullptr;
        }
        const uint32_t seg_pages = static_cast<uint32_t>(seg_len >> 12);
        const uint32_t pfn = static_cast<uint32_t>(pa >> 12);
        for (uint32_t k = 0; k < seg_pages && cur_page < start_page + pages_4k; ++k) {
            g.pt[cur_page++] = kPteValid | kPteWriteable | (pfn + k);
        }
        offset += seg_len;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    mmu_flush_all();

    BoEntry &bo = g.bos[slot];
    mem_zero(&bo, sizeof(BoEntry));
    bo.used = true;
    bo.kind = kBoKindAlloc;
    bo.prepared = true;
    bo.handle = g.next_handle++;
    bo.gpu_va = start_page << 12;
    bo.num_pages_4k = pages_4k;
    bo.va_alloc_pages = va_alloc;
    bo.size_bytes = size;
    bo.mem = mem;
    bo.kvaddr = kv;
    return &bo;
}

IOSurfaceRoot *get_surface_root_locked() noexcept {
    if (g.surface_root) return g.surface_root;
    OSDictionary *match = kpi_IOService_serviceMatching("IOSurfaceRoot", nullptr);
    if (!match) return nullptr;
    IOService *svc = kpi_IOService_copyMatchingService(match);
    kpi_OSObject_release(reinterpret_cast<const OSObject *>(match));
    if (svc) g.surface_root = reinterpret_cast<IOSurfaceRoot *>(svc);
    return g.surface_root;
}

BoEntry *import_iosurface_locked(uint32_t surface_id, task_t task) noexcept {
    if (!g.online || !g.bos || !surface_id) return nullptr;
    IOSurfaceRoot *root = get_surface_root_locked();
    if (!root) return nullptr;

    IOSurface *surf = kpi_IOSurfaceRoot_lookupSurface(root, surface_id, task);
    if (!surf) return nullptr;

    IOMemoryDescriptor *md = kpi_IOSurface_getMemoryDescriptor(surf);
    if (!md) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(surf));
        return nullptr;
    }

    const size_t raw_len = static_cast<size_t>(kpi_IOMemoryDescriptor_getLength(md));
    if (raw_len == 0u || raw_len > (256u * 1024u * 1024u)) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(surf));
        return nullptr;
    }
    const size_t size = (raw_len + 4095u) & ~4095u;
    const uint32_t pages_4k = static_cast<uint32_t>(size >> 12);

    const int slot = alloc_bo_slot_locked();
    if (slot < 0) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(surf));
        return nullptr;
    }

    uint32_t va_alloc = 0u;
    const uint32_t start_page = alloc_va_pages_locked(pages_4k, &va_alloc);
    if (start_page == 0u) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(surf));
        return nullptr;
    }

    const bool did_prep = (kpi_IOGeneralMemoryDescriptor_prepare(md, kIODirectionInOut) == kIOReturnSuccess);
    uint32_t cur_page = start_page;
    IOByteCount offset = 0;
    while (offset < raw_len && cur_page < start_page + pages_4k) {
        IOByteCount seg_len = 0;
        const addr64_t pa = kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(md, offset, &seg_len, 0u);
        if (pa == 0u || seg_len == 0u) {
            for (uint32_t p = start_page; p < cur_page; ++p) g.pt[p] = 0u;
            if (did_prep) kpi_IOGeneralMemoryDescriptor_complete(md, kIODirectionInOut);
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(surf));
            free_va_pages_locked(start_page, va_alloc);
            return nullptr;
        }
        const uint32_t seg_pages = static_cast<uint32_t>((seg_len + 4095u) >> 12);
        const uint32_t pfn = static_cast<uint32_t>(pa >> 12);
        for (uint32_t k = 0; k < seg_pages && cur_page < start_page + pages_4k; ++k) {
            g.pt[cur_page++] = kPteValid | kPteWriteable | (pfn + k);
        }
        offset += seg_len;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    mmu_flush_all();

    IOMemoryMap *iomap = kpi_IOMemoryDescriptor_map(md, 0u);
    void *kv = iomap ? reinterpret_cast<void *>(kpi_IOMemoryMap_getVirtualAddress(iomap)) : nullptr;
    if (kv) cpu_cache_clean_inv(kv, raw_len);

    BoEntry &bo = g.bos[slot];
    mem_zero(&bo, sizeof(BoEntry));
    bo.used = true;
    bo.kind = kBoKindIOSurface;
    bo.prepared = did_prep;
    bo.handle = g.next_handle++;
    bo.gpu_va = start_page << 12;
    bo.num_pages_4k = pages_4k;
    bo.va_alloc_pages = va_alloc;
    bo.size_bytes = raw_len;
    bo.iosurf = surf;
    bo.ext_md = md;
    bo.iomap = iomap;
    bo.kvaddr = kv;
    return &bo;
}

BoEntry *map_phys_bo_locked(uint64_t phys_addr, size_t size_bytes) noexcept {
    if (!g.online || !g.bos || phys_addr == 0u || size_bytes == 0u) return nullptr;
    const size_t size = (size_bytes + 4095u) & ~4095u;
    const uint32_t pages_4k = static_cast<uint32_t>(size >> 12);
    const int slot = alloc_bo_slot_locked();
    if (slot < 0) return nullptr;
    uint32_t va_alloc = 0u;
    const uint32_t start_page = alloc_va_pages_locked(pages_4k, &va_alloc);
    if (start_page == 0u) return nullptr;

    const uint32_t base_pfn = static_cast<uint32_t>(phys_addr >> 12);
    for (uint32_t k = 0; k < pages_4k; ++k) {
        g.pt[start_page + k] = kPteValid | kPteWriteable | (base_pfn + k);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    mmu_flush_all();

    BoEntry &bo = g.bos[slot];
    mem_zero(&bo, sizeof(BoEntry));
    bo.used = true;
    bo.kind = kBoKindPhys;
    bo.handle = g.next_handle++;
    bo.gpu_va = start_page << 12;
    bo.num_pages_4k = pages_4k;
    bo.va_alloc_pages = va_alloc;
    bo.size_bytes = size;
    return &bo;
}

bool destroy_bo_locked(uint32_t handle) noexcept {
    BoEntry *bo = find_bo_locked(handle);
    if (!bo) return false;

    const uint32_t start_page = bo->gpu_va >> 12;
    const uint32_t va_alloc = bo->va_alloc_pages ? bo->va_alloc_pages : bo->num_pages_4k;
    for (uint32_t i = 0; i < bo->num_pages_4k; ++i) g.pt[start_page + i] = 0u;
    __asm__ volatile("dsb sy" ::: "memory");
    mmu_flush_all();
    free_va_pages_locked(start_page, va_alloc);

    if (bo->kind == kBoKindAlloc) {
        if (bo->mem) {
            auto *md = reinterpret_cast<IOMemoryDescriptor *>(bo->mem);
            if (bo->prepared) kpi_IOGeneralMemoryDescriptor_complete(md, kIODirectionInOut);
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(bo->mem));
        }
    } else if (bo->kind == kBoKindIOSurface) {
        if (bo->iomap) kpi_OSObject_release(reinterpret_cast<const OSObject *>(bo->iomap));
        if (bo->prepared && bo->ext_md) {
            kpi_IOGeneralMemoryDescriptor_complete(bo->ext_md, kIODirectionInOut);
        }
        if (bo->iosurf) kpi_OSObject_release(reinterpret_cast<const OSObject *>(bo->iosurf));
    }
    mem_zero(bo, sizeof(BoEntry));
    return true;
}

bool submit_tfu_locked(const TfuJobReq &req, uint64_t *elapsed_us) noexcept {
    if (!g.online) return false;
    g.hub.wr32(kHubIntClr, kHubIntTfuC | kHubIntMmuErr);

    const uint64_t t0 = now_usec();
    g.hub.wr32(kTfuIia, req.iia);
    g.hub.wr32(kTfuIis, req.iis);
    g.hub.wr32(kTfuIca, req.ica);
    g.hub.wr32(kTfuIua, req.iua);
    g.hub.wr32(kTfuIoa, req.ioa);
    g.hub.wr32(kTfuIoc, req.ioc);
    g.hub.wr32(kTfuIos, req.ios);
    g.hub.wr32(kTfuCoef0, req.coef[0]);
    g.hub.wr32(kTfuCoef1, req.coef[1]);
    g.hub.wr32(kTfuCoef2, req.coef[2]);
    g.hub.wr32(kTfuCoef3, req.coef[3]);
    g.hub.wr32(kTfuIcfg, req.icfg | kTfuIcfgIoc);

    bool done = false;
    uint32_t sts = 0;
    for (uint32_t i = 0; i < 200000u; ++i) {
        sts = g.hub.rd32(kHubIntSts);
        if ((sts & (kHubIntTfuC | kHubIntMmuErr)) != 0u) {
            done = true;
            break;
        }
        udelay(1u);
    }
    const uint64_t dt = now_usec() - t0;
    g.hub.wr32(kHubIntClr, sts);

    if (!done || (sts & kHubIntMmuErr) != 0u) {
        klog("[RAVYN-V3D] TFU FAIL done=%d sts=0x%08x vio=0x%08x cs=0x%08x\n",
                  done ? 1 : 0, sts, g.hub.rd32(kMmuVioAddr), g.hub.rd32(kTfuCs));
        return false;
    }
    g.tfu_jobs++;
    if (elapsed_us) *elapsed_us = dt;
    return true;
}

bool submit_csd_locked(const CsdJobReq &req, uint64_t *elapsed_us) noexcept {
    if (!g.online) return false;
    invalidate_gpu_caches();
    g.core0.wr32(kCtlIntClr, kIntCsdDoneV7);
    g.hub.wr32(kHubIntClr, kHubIntMmuErr);

    const uint64_t t0 = now_usec();
    for (uint32_t i = 1u; i <= 6u; ++i) {
        g.core0.wr32(kCsdQueuedCfg0 + 4u * i, req.cfg[i]);
    }
    g.core0.wr32(kCsdQueuedCfg7, req.cfg7);
    g.core0.wr32(kCsdQueuedCfg0, req.cfg[0]);

    bool done = false;
    uint32_t csts = 0, hsts = 0;
    for (uint32_t i = 0; i < 500000u; ++i) {
        csts = g.core0.rd32(kCtlIntSts);
        hsts = g.hub.rd32(kHubIntSts);
        if ((csts & kIntCsdDoneV7) != 0u || (hsts & kHubIntMmuErr) != 0u) {
            done = true;
            break;
        }
        udelay(1u);
    }
    clean_gpu_caches();
    const uint64_t dt = now_usec() - t0;
    g.core0.wr32(kCtlIntClr, csts);
    g.hub.wr32(kHubIntClr, hsts);

    if (!done || (csts & kIntCsdDoneV7) == 0u || (hsts & kHubIntMmuErr) != 0u) {
        klog("[RAVYN-V3D] CSD FAIL done=%d csts=0x%08x hsts=0x%08x vio=0x%08x csd=0x%08x\n",
                  done ? 1 : 0, csts, hsts, g.hub.rd32(kMmuVioAddr), g.core0.rd32(kCsdStatus));
        /* The failed job may still be running with its BOs mapped; reset before the caller
         * frees them, or a later job sees the stale fault and a freed page can be written. */
        reset_after_fault_locked();
        return false;
    }
    g.csd_jobs++;
    if (elapsed_us) *elapsed_us = dt;
    return true;
}

bool submit_cl_locked(const ClJobReq &req, uint64_t *elapsed_us) noexcept {
    if (!g.online) return false;
    const uint64_t t0 = now_usec();

    uint32_t oom_handles[4] = {};
    uint32_t oom_count = 0;
    bool used_persistent_oom = false;
    bool ok = true;

    if (req.bcl_start && req.bcl_end > req.bcl_start) {
        g.core0.wr32(kPtbBpos, 0u);
        invalidate_gpu_caches();
        g.core0.wr32(kCtlIntClr, kIntFlDone | kIntOutOMem);
        g.hub.wr32(kHubIntClr, kHubIntMmuErr);
        if (req.qma) {
            g.core0.wr32(kCleCt0Qma, req.qma);
            g.core0.wr32(kCleCt0Qms, req.qms);
        }
        if (req.qts) {
            g.core0.wr32(kCleCt0Qts, (1u << 1) | req.qts);
        }
        g.core0.wr32(kCleCt0Qba, req.bcl_start);
        g.core0.wr32(kCleCt0Qea, req.bcl_end);

        bool bdone = false;
        for (uint32_t i = 0; i < 500000u; ++i) {
            const uint32_t hsts = g.hub.rd32(kHubIntSts);
            if ((hsts & kHubIntMmuErr) != 0u) {
                g.hub.wr32(kHubIntClr, hsts);
                klog("[RAVYN-V3D] BCL MMU FAULT hsts=0x%08x vio=0x%08x ct0cs=0x%08x\n",
                     hsts, g.hub.rd32(kMmuVioAddr), g.core0.rd32(kCleCt0Cs));
                ok = false;
                break;
            }
            const uint32_t csts = g.core0.rd32(kCtlIntSts);
            if ((csts & kIntOutOMem) != 0u) {
                g.core0.wr32(kCtlIntClr, kIntOutOMem);
                if (!used_persistent_oom && g.oom_bo_va != 0u && g.oom_bo_size != 0u) {
                    used_persistent_oom = true;
                    g.core0.wr32(kPtbBpoa, g.oom_bo_va);
                    g.core0.wr32(kPtbBpos, g.oom_bo_size);
                } else {
                    BoEntry *oom_bo = (oom_count < 4u) ? create_bo_locked(512u * 1024u) : nullptr;
                    if (!oom_bo) {
                        /* The binner is stalled until it gets memory; waiting out the
                         * timeout would only hide that. */
                        klog("[RAVYN-V3D] BCL out of overflow memory (oom_count=%u)\n", oom_count);
                        ok = false;
                        break;
                    }
                    oom_handles[oom_count++] = oom_bo->handle;
                    g.core0.wr32(kPtbBpoa, oom_bo->gpu_va);
                    g.core0.wr32(kPtbBpos, static_cast<uint32_t>(oom_bo->size_bytes));
                }
            }
            if ((csts & kIntFlDone) != 0u) {
                g.core0.wr32(kCtlIntClr, kIntFlDone);
                bdone = true;
                break;
            }
            udelay(1u);
        }
        if (ok && !bdone) {
            klog("[RAVYN-V3D] BCL timeout ct0cs=0x%08x sts=0x%08x\n",
                      g.core0.rd32(kCleCt0Cs), g.core0.rd32(kCtlIntSts));
            ok = false;
        }
    }

    if (ok && req.rcl_start && req.rcl_end > req.rcl_start) {
        invalidate_gpu_caches();
        g.core0.wr32(kCtlIntClr, kIntFrDone);
        g.hub.wr32(kHubIntClr, kHubIntMmuErr);
        g.core0.wr32(kCleCt1Qba, req.rcl_start);
        g.core0.wr32(kCleCt1Qea, req.rcl_end);

        bool rdone = false;
        for (uint32_t i = 0; i < 500000u; ++i) {
            const uint32_t hsts = g.hub.rd32(kHubIntSts);
            if ((hsts & kHubIntMmuErr) != 0u) {
                g.hub.wr32(kHubIntClr, hsts);
                klog("[RAVYN-V3D] RCL MMU FAULT hsts=0x%08x vio=0x%08x ct1cs=0x%08x\n",
                     hsts, g.hub.rd32(kMmuVioAddr), g.core0.rd32(kCleCt1Cs));
                ok = false;
                break;
            }
            const uint32_t csts = g.core0.rd32(kCtlIntSts);
            if ((csts & kIntFrDone) != 0u) {
                g.core0.wr32(kCtlIntClr, kIntFrDone);
                rdone = true;
                break;
            }
            udelay(1u);
        }
        clean_gpu_caches();
        if (ok && !rdone) {
            klog("[RAVYN-V3D] RCL timeout ct1cs=0x%08x sts=0x%08x\n",
                      g.core0.rd32(kCleCt1Cs), g.core0.rd32(kCtlIntSts));
            ok = false;
        }
    }

    /* After a fault or timeout the CLE may still be running and using the overflow BOs:
     * reset the core first, and leak them rather than free memory the GPU may still write. */
    const bool idle = ok || reset_after_fault_locked();
    if (idle) {
        for (uint32_t k = 0; k < oom_count; ++k)
            destroy_bo_locked(oom_handles[k]);
    } else if (oom_count) {
        klog("[RAVYN-V3D] leaking %u overflow BO(s): V3D did not reset\n", oom_count);
    }
    if (!ok) return false;

    const uint64_t dt = now_usec() - t0;
    g.cl_jobs++;
    if (elapsed_us) *elapsed_us = dt;
    return true;
}

void run_boot_selftests_locked() noexcept {
    /* 1. Hardware TFU 1024x768 BGRA8888 (3 MiB) RASTER->RASTER blit self-test */
    constexpr uint32_t kW = 1024u;
    constexpr uint32_t kH = 768u;
    constexpr uint32_t kBytes = kW * kH * 4u;

    BoEntry *src = create_bo_locked(kBytes);
    BoEntry *dst = create_bo_locked(kBytes);
    if (src && dst) {
        auto *sp = static_cast<uint32_t *>(src->kvaddr);
        auto *dp = static_cast<uint32_t *>(dst->kvaddr);
        for (uint32_t i = 0; i < kW * kH; ++i) {
            sp[i] = 0xFF000000u ^ (i * 2654435761u);
            dp[i] = 0xDEADBEEFu;
        }
        cpu_cache_clean_inv(sp, kBytes);
        cpu_cache_clean_inv(dp, kBytes);

        TfuJobReq job{};
        job.iia  = src->gpu_va;
        job.iis  = kW;
        job.ioa  = dst->gpu_va;
        job.ios  = (kH << 16) | kW;
        job.ioc  = (kW << 16);
        job.icfg = (101u << 16);  /* RASTER RGBA8UI */

        uint64_t dt_us = 0;
        bool ok = submit_tfu_locked(job, &dt_us);
        if (ok) {
            const uint64_t t0 = now_usec();
            for (int r = 0; r < 8; ++r) ok = ok && submit_tfu_locked(job, nullptr);
            const uint64_t dt8 = now_usec() - t0;

            cpu_cache_clean_inv(dp, kBytes);
            uint32_t mismatches = 0;
            for (uint32_t i = 0; i < kW * kH; ++i) {
                if (dp[i] != sp[i]) mismatches++;
            }
            const uint32_t mbps = (dt8 > 0u) ? static_cast<uint32_t>((8ULL * kBytes * 2ULL) / dt8) : 0u;
            g.self_test_pass = (ok && mismatches == 0u) ? 1u : 0u;
            g.self_test_mbps = mbps;
            klog("[RAVYN-V3D] TFU 1024x768 BGRA8 HW BLIT %s! err=%u 1f=%lluus 8f=%lluus (~%u MB/s)\n",
                      g.self_test_pass ? "PASS" : "FAIL", mismatches,
                      static_cast<unsigned long long>(dt_us),
                      static_cast<unsigned long long>(dt8), mbps);
        }
    }
    if (src) destroy_bo_locked(src->handle);
    if (dst) destroy_bo_locked(dst->handle);

    /* 2. Hardware V3D 7.1 QPU SIMD16 FP32 Compute Shader (CSD) GFLOPS self-test */
    constexpr uint32_t kFmaInsns = 512u;
    constexpr uint32_t kNumWgs = 1024u;
    constexpr uint32_t kBatchesPerWg = 16u;
    constexpr uint32_t kTotalBatches = kNumWgs * kBatchesPerWg;

    BoEntry *sh = create_bo_locked(16384u);
    BoEntry *un = create_bo_locked(4096u);
    if (sh && un) {
        auto *code = static_cast<uint64_t *>(sh->kvaddr);
        uint32_t n = 0;
        for (uint32_t i = 0; i < kFmaInsns; ++i) {
            const uint64_t b = (i & 3u) * 4u;
            const uint64_t ra = b, rb = b + 1u, rc = b + 2u, rd = b + 3u;
            code[n++] = (21ULL << 58) | (rc << 38) | (ra << 32) | (5ULL << 24) |
                        (rc << 18) | (rd << 12) | (ra << 6) | rb;
        }
        constexpr uint64_t kQpuNop   = 0x38000000bb03f000ULL;
        constexpr uint64_t kQpuThrsw = 0x38200000bb03f000ULL;
        code[n++] = kQpuThrsw;
        code[n++] = kQpuThrsw;
        code[n++] = kQpuNop;
        code[n++] = kQpuNop;
        code[n++] = kQpuNop;
        code[n++] = kQpuNop;
        cpu_cache_clean_inv(code, n * sizeof(uint64_t));

        CsdJobReq csd{};
        csd.cfg[0] = (kNumWgs << 16);
        csd.cfg[1] = (1u << 16);
        csd.cfg[2] = (1u << 16);
        csd.cfg[3] = (1u << 26) | (15u << 20) | ((kBatchesPerWg - 1u) << 12) | (1u << 8);
        csd.cfg[4] = (g.iprev >= 6u) ? kTotalBatches : (kTotalBatches - 1u);
        csd.cfg[5] = sh->gpu_va | 0x6u;
        csd.cfg[6] = un->gpu_va;
        csd.cfg7   = 0u;

        uint64_t dt_us = 0;
        bool ok = submit_csd_locked(csd, &dt_us);
        if (ok && dt_us > 0u) {
            const uint64_t t0 = now_usec();
            for (int r = 0; r < 8; ++r) ok = ok && submit_csd_locked(csd, nullptr);
            const uint64_t dt8 = now_usec() - t0;
            /* Each instruction is a dual-issue FADD + FMUL (V3D has no FMA): 2 FLOPs per lane.
             * A 16-lane batch runs on a 4-wide ALU over 4 cycles, so the ceiling is
             * total_qpus * 4 lanes * 2 FLOPs * clock. A figure above it means the job did
             * less work than counted (e.g. batches skipped), so it is reported, not trusted. */
            const uint64_t flops = 8ULL * kTotalBatches * 16ULL * kFmaInsns * 2ULL;
            const uint32_t gflops_x10 = (dt8 > 0u) ? static_cast<uint32_t>(flops / (dt8 * 100ULL)) : 0u;
            mbox::Telemetry tel{};
            mbox::query_telemetry(tel);
            const uint64_t peak_x10 =
                static_cast<uint64_t>(g.total_qpus) * 4ULL * 2ULL * (tel.v3d_cur_hz / 1000000ULL) / 100ULL;
            const bool plausible = peak_x10 == 0u || gflops_x10 <= peak_x10;
            g.csd_self_test_pass = (ok && plausible) ? 1u : 0u;
            g.csd_gflops_x10 = plausible ? gflops_x10 : 0u;
            klog("[RAVYN-V3D] CSD QPU FP32 self-test %s: 1d=%lluus 8d=%lluus %u.%u GFLOPS "
                 "(peak %llu.%llu @ %u MHz)%s\n",
                 g.csd_self_test_pass ? "PASS" : "FAIL", static_cast<unsigned long long>(dt_us),
                 static_cast<unsigned long long>(dt8), gflops_x10 / 10u, gflops_x10 % 10u,
                 static_cast<unsigned long long>(peak_x10 / 10u),
                 static_cast<unsigned long long>(peak_x10 % 10u), tel.v3d_cur_hz / 1000000u,
                 plausible ? "" : " ABOVE PEAK: work accounting wrong, not reporting it");
        }
    }
    if (sh) destroy_bo_locked(sh->handle);
    if (un) destroy_bo_locked(un->handle);
}

}  // namespace

bool init() noexcept {
    if (g.online) return true;

    g.lock = kpi_IOLockAlloc();
    g.bos = static_cast<BoEntry *>(kpi_IOMallocData(sizeof(BoEntry) * kMaxBos));
    g.free_spans = static_cast<VaSpan *>(kpi_IOMallocData(sizeof(VaSpan) * kMaxFreeSpans));
    if (!g.lock || !g.bos || !g.free_spans) return false;
    mem_zero(g.bos, sizeof(BoEntry) * kMaxBos);
    mem_zero(g.free_spans, sizeof(VaSpan) * kMaxFreeSpans);
    g.free_span_count = 0u;
    g.next_va_page = 0x01000000u >> 12;
    g.next_handle = 1u;

    /* 1. Power & clock V3D via VideoCore Mailbox */
    mbox::set_clock_state(mbox::kClkV3d, 1u);
    uint32_t v3d_actual = 0;
    if (mbox::v3d_target_hz() != 0u) {
        mbox::set_clock_rate(mbox::kClkV3d, mbox::v3d_target_hz(), 0u, &v3d_actual);
    }
    udelay(2000u);

    /* 2. Deassert PM_V3DRSTN */
    if (g.pm.map(kPmBasePhys, 0x1000u)) {
        const uint32_t old = g.pm.rd32(kPmGrafx2712);
        if ((old & kPmV3dRstn) == 0u) {
            udelay(5u);
            g.pm.wr32(kPmGrafx2712, kPmPassword | old | kPmV3dRstn);
            udelay(10u);
        }
    }

    /* 3. Power up & reset V3D 7.1 SMS */
    if (!g.sms.map(kV3dSmsPhys, 0x1000u)) return false;
    g.sms.wr32(kSmsTeeCs, kSmsClearPowerOff);
    bool sms_up = false;
    for (uint32_t i = 0; i < 100000u; ++i) {
        if ((g.sms.rd32(kSmsTeeCs) & kSmsStateMask) == kSmsIdle) {
            sms_up = true;
            break;
        }
        udelay(1u);
    }
    g.sms.wr32(kSmsReeCs, 0x4u);
    for (uint32_t i = 0; i < 100000u; ++i) {
        const uint32_t st = g.sms.rd32(kSmsReeCs) & kSmsStateMask;
        if (st != kSmsIsolatingReset && st != kSmsResetting) break;
        udelay(1u);
    }
    if (!sms_up) {
        klog("[RAVYN-V3D] SMS power-on timeout\n");
        return false;
    }

    /* 4. Map HUB & CORE0 and identify silicon */
    if (!g.hub.map(kV3dHubPhys, 0x4000u) || !g.core0.map(kV3dCore0Phys, 0x6000u)) {
        klog("[RAVYN-V3D] failed to map HUB/CORE0\n");
        return false;
    }
    g.hub_ident0  = g.hub.rd32(kHubIdent0);
    g.hub_ident1  = g.hub.rd32(kHubIdent1);
    g.hub_ident2  = g.hub.rd32(kHubIdent2);
    g.hub_ident3  = g.hub.rd32(kHubIdent3);
    g.core_ident0 = g.core0.rd32(kCtlIdent0);
    g.core_ident1 = g.core0.rd32(kCtlIdent1);
    g.core_ident2 = g.core0.rd32(kCtlIdent2);
    g.mmu_debug   = g.hub.rd32(kMmuDebugInfo);

    const uint32_t tver = g.hub_ident1 & 0xfu;
    const uint32_t rev  = (g.hub_ident1 >> 4) & 0xfu;
    g.ver        = tver * 10u + rev;
    g.iprev      = (g.hub_ident3 >> 8) & 0xffu;
    g.ncores     = (g.hub_ident1 >> 8) & 0xfu;
    g.nslc       = (g.core_ident1 >> 4) & 0xfu;
    g.qups       = (g.core_ident1 >> 8) & 0xfu;
    g.total_qpus = g.nslc * g.qups;
    g.va_width   = 30u + ((g.mmu_debug >> 4) & 0xfu);
    g.pa_width   = 30u + ((g.mmu_debug >> 8) & 0xfu);

    klog("[RAVYN-V3D] SILICON ONLINE! HUB_ID0=0x%08x (V3D %u.%u.%u) cores=%u slices=%u "
              "qpus=%u (SIMD16=%u) VA=%ub PA=%ub clk=%uMHz\n",
              g.hub_ident0, tver, rev, g.iprev, g.ncores, g.nslc, g.total_qpus,
              g.total_qpus * 16u, g.va_width, g.pa_width, v3d_actual / 1000000u);

    if (g.hub_ident0 != 0x33443356u && g.ver < 41u) return false;

    /* 5. Map 4 MiB flat 1-level MMU page table + 4 KiB scratch page */
    if (!g.pt_map.map(kV3dPtPhys, kV3dPtBytes) || !g.scratch_map.map(kV3dScratchPhys, 0x1000u)) {
        klog("[RAVYN-V3D] failed to map MMU page table / scratch\n");
        return false;
    }
    g.pt = reinterpret_cast<volatile uint32_t *>(g.pt_map.raw());
    for (uint32_t i = 0; i < kV3dPtEntries; ++i) g.pt[i] = 0u;
    __asm__ volatile("dsb sy" ::: "memory");

    if (!program_mmu_and_irqs()) return false;

    g.online = true;
    klog("[RAVYN-V3D] 4 MiB MMU active (pt=0x%llx scratch=0x%llx)\n",
              static_cast<unsigned long long>(kV3dPtPhys),
              static_cast<unsigned long long>(kV3dScratchPhys));

    kpi_IOLockLock(g.lock);
    /* Pre-allocate a persistent 2 MiB OOM overflow BO for complex 3D binning lists */
    if (BoEntry *oom = create_bo_locked(2u * 1024u * 1024u)) {
        g.oom_bo_handle = oom->handle;
        g.oom_bo_va = oom->gpu_va;
        g.oom_bo_size = static_cast<uint32_t>(oom->size_bytes);
    }
    run_boot_selftests_locked();
    kpi_IOLockUnlock(g.lock);
    return true;
}

bool is_online() noexcept { return g.online; }

void query_info(DeviceInfo &out) noexcept {
    mem_zero(&out, sizeof(out));
    out.hub_ident0 = g.hub_ident0;
    out.hub_ident1 = g.hub_ident1;
    out.hub_ident2 = g.hub_ident2;
    out.hub_ident3 = g.hub_ident3;
    out.core_ident0 = g.core_ident0;
    out.core_ident1 = g.core_ident1;
    out.core_ident2 = g.core_ident2;
    out.ver = g.ver;
    out.iprev = g.iprev;
    out.total_qpus = g.total_qpus;
    out.va_width = g.va_width;
    out.pa_width = g.pa_width;
    out.self_test_pass = g.self_test_pass;
    out.self_test_mbps = g.self_test_mbps;
    out.csd_self_test_pass = g.csd_self_test_pass;
    out.csd_gflops_x10 = g.csd_gflops_x10;
    out.tfu_jobs = g.tfu_jobs;
    out.cl_jobs = g.cl_jobs;
    out.csd_jobs = g.csd_jobs;

    mbox::Telemetry tel{};
    mbox::query_telemetry(tel);
    out.board_rev = tel.board_rev;
    out.arm_cur_hz = tel.arm_cur_hz;
    out.arm_meas_hz = tel.arm_meas_hz;
    out.arm_max_hz = tel.arm_max_hz;
    out.v3d_cur_hz = tel.v3d_cur_hz;
    out.v3d_meas_hz = tel.v3d_meas_hz;
    out.v3d_max_hz = tel.v3d_max_hz;
    out.temp_millic = tel.temp_millic;
    out.throttled = tel.throttled;
}

bool create_bo(size_t req_size, uintptr_t owner, BoCreateResult &out) noexcept {
    if (!g.online || owner == kKernelOwner) return false;
    kpi_IOLockLock(g.lock);
    BoEntry *bo = create_bo_locked(req_size);
    const bool ok = (bo != nullptr);
    if (ok) {
        bo->owner = owner;
        out.handle = bo->handle;
        out.gpu_va = bo->gpu_va;
        out.aligned_size = bo->size_bytes;
    }
    kpi_IOLockUnlock(g.lock);
    return ok;
}

bool import_iosurface(uint32_t surface_id, task_t task, uintptr_t owner, BoCreateResult &out) noexcept {
    if (!g.online || owner == kKernelOwner) return false;
    kpi_IOLockLock(g.lock);
    BoEntry *bo = import_iosurface_locked(surface_id, task);
    const bool ok = (bo != nullptr);
    if (ok) {
        bo->owner = owner;
        out.handle = bo->handle;
        out.gpu_va = bo->gpu_va;
        out.aligned_size = bo->size_bytes;
    }
    kpi_IOLockUnlock(g.lock);
    return ok;
}

bool get_or_map_fb_gpu_va(uint64_t phys_addr, size_t size_bytes, BoCreateResult &out) noexcept {
    if (!g.online || phys_addr == 0u || size_bytes == 0u) return false;
    kpi_IOLockLock(g.lock);
    if (g.fb_bo_handle && g.fb_bo_phys == phys_addr && g.fb_bo_size >= size_bytes) {
        out.handle = g.fb_bo_handle;
        out.gpu_va = g.fb_bo_va;
        out.aligned_size = g.fb_bo_size;
        kpi_IOLockUnlock(g.lock);
        return true;
    }
    BoEntry *bo = map_phys_bo_locked(phys_addr, size_bytes);
    const bool ok = (bo != nullptr);
    if (ok) {
        g.fb_bo_handle = bo->handle;
        g.fb_bo_va = bo->gpu_va;
        g.fb_bo_phys = phys_addr;
        g.fb_bo_size = bo->size_bytes;
        out.handle = bo->handle;
        out.gpu_va = bo->gpu_va;
        out.aligned_size = bo->size_bytes;
    }
    kpi_IOLockUnlock(g.lock);
    return ok;
}

bool destroy_bo(uint32_t handle, uintptr_t owner) noexcept {
    if (!g.online || owner == kKernelOwner) return false;
    kpi_IOLockLock(g.lock);
    /* Only the creating client may free a BO; kernel BOs (OOM overflow, FB) never. */
    BoEntry *bo = find_bo_locked(handle);
    const bool ok = bo && bo->owner == owner && destroy_bo_locked(handle);
    kpi_IOLockUnlock(g.lock);
    return ok;
}

uint32_t release_owner(uintptr_t owner) noexcept {
    if (!g.online || owner == kKernelOwner) return 0u;
    uint32_t freed = 0u;
    kpi_IOLockLock(g.lock);
    for (uint32_t i = 0; i < kMaxBos; ++i) {
        if (g.bos[i].used && g.bos[i].owner == owner && destroy_bo_locked(g.bos[i].handle)) ++freed;
    }
    kpi_IOLockUnlock(g.lock);
    return freed;
}

IOMemoryDescriptor *retain_bo_memory(uint32_t handle, uintptr_t owner) noexcept {
    if (!g.online) return nullptr;
    kpi_IOLockLock(g.lock);
    BoEntry *bo = find_bo_locked(handle);
    if (bo && bo->owner != owner) bo = nullptr;
    IOMemoryDescriptor *md = nullptr;
    if (bo) {
        md = (bo->kind == kBoKindAlloc)
                 ? reinterpret_cast<IOMemoryDescriptor *>(bo->mem)
                 : bo->ext_md;
    }
    if (md) kpi_OSObject_retain(reinterpret_cast<const OSObject *>(md));
    kpi_IOLockUnlock(g.lock);
    return md;
}

bool cache_sync_bo(uint32_t handle, uintptr_t owner) noexcept {
    if (!g.online) return false;
    kpi_IOLockLock(g.lock);
    BoEntry *bo = find_bo_locked(handle);
    const bool ok = (bo != nullptr && bo->owner == owner && bo->kvaddr != nullptr);
    if (ok) cpu_cache_clean_inv(bo->kvaddr, bo->size_bytes);
    kpi_IOLockUnlock(g.lock);
    return ok;
}

namespace {

bool owner_can_reference_bo_locked(const BoEntry &bo, uintptr_t owner, bool allow_fb) noexcept {
    if (!bo.used) return false;
    if (owner == kKernelOwner) return true;
    if (bo.owner == owner) return true;
    /* Only the shared scanout FB BO (never internal OOM overflow pool BOs!) may be referenced. */
    return allow_fb && g.fb_bo_handle != 0u && bo.handle == g.fb_bo_handle;
}

bool validate_gpu_va_span_locked(uint64_t start_va, uint64_t len_bytes, uintptr_t owner,
                                 bool allow_fb) noexcept {
    uint64_t end_va = 0ULL;
    if (start_va < 0x1000ULL || len_bytes == 0ULL ||
        !platform::checked_add_u64(start_va, len_bytes, end_va) || end_va > 0x100000000ULL) {
        return false;
    }
    for (uint32_t i = 0; i < kMaxBos; ++i) {
        const BoEntry &bo = g.bos[i];
        if (!owner_can_reference_bo_locked(bo, owner, allow_fb)) continue;
        const uint64_t bo_start = bo.gpu_va;
        uint64_t bo_end = 0ULL;
        if (!platform::checked_add_u64(bo_start, bo.size_bytes, bo_end)) continue;
        if (start_va >= bo_start && end_va <= bo_end) return true;
    }
    return false;
}

bool validate_cl_job_locked(const ClJobReq &req, uintptr_t owner) noexcept {
    const bool has_bcl = (req.bcl_start != req.bcl_end);
    const bool has_rcl = (req.rcl_start != req.rcl_end);
    if (!has_bcl && !has_rcl) return false;
    if (has_bcl) {
        if (req.bcl_end < req.bcl_start) return false;
        if (!validate_gpu_va_span_locked(req.bcl_start, static_cast<uint64_t>(req.bcl_end) - req.bcl_start,
                                         owner, false)) {
            return false;
        }
        if (req.qms > 0u && !validate_gpu_va_span_locked(req.qma, req.qms, owner, false)) {
            return false;
        }
    }
    if (has_rcl) {
        if (req.rcl_end < req.rcl_start) return false;
        if (!validate_gpu_va_span_locked(req.rcl_start, static_cast<uint64_t>(req.rcl_end) - req.rcl_start,
                                         owner, false)) {
            return false;
        }
    }
    return true;
}

} // namespace

bool submit_tfu(const TfuJobReq &req, uintptr_t owner, uint64_t *elapsed_us) noexcept {
    if (!g.online) return false;
    kpi_IOLockLock(g.lock);
    const bool ok = validate_gpu_va_span_locked(req.iia, 16ULL, owner, true) &&
                    validate_gpu_va_span_locked(req.ioa, 16ULL, owner, true) &&
                    submit_tfu_locked(req, elapsed_us);
    kpi_IOLockUnlock(g.lock);
    return ok;
}

bool submit_cl(const ClJobReq &req, uintptr_t owner, uint64_t *elapsed_us) noexcept {
    if (!g.online) return false;
    kpi_IOLockLock(g.lock);
    const bool ok = validate_cl_job_locked(req, owner) && submit_cl_locked(req, elapsed_us);
    kpi_IOLockUnlock(g.lock);
    return ok;
}

bool submit_cl_batch(const ClBatchReq &req, uintptr_t owner, uint64_t *elapsed_us) noexcept {
    if (!g.online || req.pre_sync_count > 32u || req.post_sync_count > 4u) return false;
    kpi_IOLockLock(g.lock);
    if (!validate_cl_job_locked(req.cl, owner)) {
        kpi_IOLockUnlock(g.lock);
        return false;
    }
    for (uint32_t i = 0; i < req.pre_sync_count; ++i) {
        BoEntry *bo = find_bo_locked(req.pre_sync_handles[i]);
        if (!bo || !owner_can_reference_bo_locked(*bo, owner, true)) {
            kpi_IOLockUnlock(g.lock);
            return false;
        }
        if (bo->kvaddr) cpu_cache_clean_inv(bo->kvaddr, bo->size_bytes);
    }
    for (uint32_t i = 0; i < req.post_sync_count; ++i) {
        BoEntry *bo = find_bo_locked(req.post_sync_handles[i]);
        if (!bo || !owner_can_reference_bo_locked(*bo, owner, true)) {
            kpi_IOLockUnlock(g.lock);
            return false;
        }
    }
    const bool ok = submit_cl_locked(req.cl, elapsed_us);
    if (ok) {
        for (uint32_t i = 0; i < req.post_sync_count; ++i) {
            BoEntry *bo = find_bo_locked(req.post_sync_handles[i]);
            if (bo && bo->kvaddr) cpu_cache_clean_inv(bo->kvaddr, bo->size_bytes);
        }
    }
    kpi_IOLockUnlock(g.lock);
    return ok;
}

bool submit_csd(const CsdJobReq &req, uintptr_t owner, uint64_t *elapsed_us) noexcept {
    if (!g.online) return false;
    kpi_IOLockLock(g.lock);
    const uint64_t code_va = static_cast<uint64_t>(req.cfg[5]) & ~0x7ULL;
    const uint64_t unif_va = static_cast<uint64_t>(req.cfg[6]);
    bool ok = validate_gpu_va_span_locked(code_va, 8ULL, owner, false);
    if (ok && unif_va != 0ULL) ok = validate_gpu_va_span_locked(unif_va, 4ULL, owner, false);
    if (ok) ok = submit_csd_locked(req, elapsed_us);
    kpi_IOLockUnlock(g.lock);
    return ok;
}

}  // namespace ravyn::v3d
