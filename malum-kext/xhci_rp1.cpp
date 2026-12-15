/* Clean-room RP1 Synopsys DWC3 / USB 3.0 xHCI Host Controller & Native IOHIDDevice
 * USB Keyboard/Mouse Driver for Project Malum (macOS 27.2.1 on Raspberry Pi 5).
 *
 * Architecture:
 *   - Probes & initializes BOTH RP1 Synopsys DWC3 xHCI 1.1 host controllers:
 *       * xHCI0 @ RP1 BAR1 + 0x200000 (USB 3.0 + USB 2.0 ports)
 *       * xHCI1 @ RP1 BAR1 + 0x300000 (USB 3.0 + USB 2.0 ports)
 *   - Uses BCM2712 PCIe2 hole-free 64 GiB inbound DMA window (0x10_0000_0000 -> Host 0x0)
 *   - Uncached ml_io_map() DMA rings (DCBAA, Command Ring, Event Ring, Transfer Rings,
 *     Device Contexts, Scratchpad Array) -> zero ARM64 64B cache-line false sharing
 *   - Hot-plug enumerates USB HID keyboards, mice, and combo receivers (class 3)
 *   - Publishes native macOS IOHIDDevice subclasses (`RavynUSBHIDDevice`) feeding raw USB
 *     HID Interrupt-IN reports directly into stock Apple IOHIDEventDriver -> WindowServer!
 */

#include "xhci_rp1.hpp"
#include "eth_rp1_macb.hpp"
#include "malum_platform.hpp"
#include "usb_protocol.hpp"
#include "usb_storage_rp1.hpp"
#include "vma2_kpi.hpp"

namespace ravyn::xhci {

namespace {

inline constexpr uint64_t kRp1DmaHiMask   = 0x1000000000ULL; /* RC_BAR4 64 GiB @ 0x10_0000_0000 */
inline constexpr uint32_t kNumControllers = 2u;
inline constexpr uint32_t kMaxSlotsPerHc  = 16u;
inline constexpr uint32_t kMaxHidDevs = 16u;
inline constexpr uint32_t kRingTrbs       = 64u;
inline constexpr uint32_t kHidInstanceSz  = 0x400u;
inline constexpr uint32_t kHidStateOff    = 0x380u;

/* Synopsys DWC3 global registers (relative to controller base) */
inline constexpr uint32_t kDwc3Gsbuscfg0  = 0xC100u;
inline constexpr uint32_t kDwc3Gsbuscfg1  = 0xC104u;
inline constexpr uint32_t kDwc3Gctl       = 0xC110u;
inline constexpr uint32_t kDwc3Gsnpsid    = 0xC120u;

/* xHCI Capability registers */
inline constexpr uint32_t kCapLength      = 0x00u;
inline constexpr uint32_t kCapHcsParams1  = 0x04u;
inline constexpr uint32_t kCapHcsParams2  = 0x08u;
inline constexpr uint32_t kCapHccParams1  = 0x10u;
inline constexpr uint32_t kCapDboff       = 0x14u;
inline constexpr uint32_t kCapRtsoff      = 0x18u;

/* xHCI Operational registers (relative to op_base) */
inline constexpr uint32_t kOpUsbCmd       = 0x00u;
inline constexpr uint32_t kOpUsbSts       = 0x04u;
inline constexpr uint32_t kOpCrcrLo       = 0x18u;
inline constexpr uint32_t kOpCrcrHi       = 0x1Cu;
inline constexpr uint32_t kOpDcbaapLo     = 0x30u;
inline constexpr uint32_t kOpDcbaapHi     = 0x34u;
inline constexpr uint32_t kOpConfig       = 0x38u;
inline constexpr uint32_t kOpPortScBase   = 0x400u;

/* xHCI Interrupter 0 registers (relative to rt_base + 0x20) */
inline constexpr uint32_t kIrIman         = 0x00u;
inline constexpr uint32_t kIrImod         = 0x04u;
inline constexpr uint32_t kIrErstSz       = 0x08u;
inline constexpr uint32_t kIrErstBaLo     = 0x10u;
inline constexpr uint32_t kIrErstBaHi     = 0x14u;
inline constexpr uint32_t kIrErdpLo       = 0x18u;
inline constexpr uint32_t kIrErdpHi       = 0x1Cu;

/* xHCI TRB types */
inline constexpr uint32_t kTrbNormal      = 1u;
inline constexpr uint32_t kTrbSetup       = 2u;
inline constexpr uint32_t kTrbData        = 3u;
inline constexpr uint32_t kTrbStatus      = 4u;
inline constexpr uint32_t kTrbLink        = 6u;
inline constexpr uint32_t kTrbEnableSlot  = 9u;
inline constexpr uint32_t kTrbAddrDev     = 11u;
inline constexpr uint32_t kTrbConfigEp    = 12u;
inline constexpr uint32_t kTrbXferEvt     = 32u;
inline constexpr uint32_t kTrbCmdCompEvt  = 33u;

struct alignas(16) Trb {
    volatile uint32_t p0;
    volatile uint32_t p1;
    volatile uint32_t status;
    volatile uint32_t ctrl;
};
static_assert(sizeof(Trb) == 16u, "xHCI TRB must be 16 bytes");

struct alignas(16) ErstEntry {
    volatile uint32_t base_lo;
    volatile uint32_t base_hi;
    volatile uint32_t size;
    volatile uint32_t rsvd;
};

struct DmaPage {
    IOBufferMemoryDescriptor *md;
    IOMemoryMap *nc_map; /* uncached alias of md; released before md so the page is unmapped when freed */
    uint8_t *nc_va;
    uint64_t pa;
};

struct HidDeviceCtx {
    bool active;
    uint8_t hc_idx;
    uint8_t port_num;
    uint8_t slot_id;
    uint8_t ep_dci;
    uint16_t vid;
    uint16_t pid;
    uint16_t ep_mps;
    uint16_t report_desc_len;
    uint8_t proto; /* 1=keyboard, 2=mouse, 0=generic HID */
    uint8_t tr_pcs;
    uint8_t ep_addr;
    uint8_t if_num;
    uint8_t out_report_id;
    uint8_t out_len;
    uint8_t out_report[8];
    volatile bool out_pending; /* set by setReport, sent by the worker loop (SET_REPORT on EP0) */
    uint8_t err_logs;
    uint8_t reset_cc;   /* completion code that halted the endpoint */
    uint8_t fail_count; /* consecutive recoveries without a good report */
    bool needs_reset;
    bool got_report;
    bool pending_report; /* transfer completed; deliver handleReport outside hc.lock, then re-arm */
    uint32_t tr_enq;
    DmaPage ep_ring;
    DmaPage report_buf;
    IOMemoryDescriptor *report_md;
    void *iohid_obj;
    uint8_t report_desc[512];
};

struct XhciController {
    bool online;
    uint8_t idx;
    MmioRegion mmio;
    uint32_t op_off;
    uint32_t db_off;
    uint32_t rt_off;
    uint32_t max_slots;
    uint32_t max_ports;
    uint32_t ctx_size; /* 32 or 64 bytes */
    uint32_t cmd_enq;
    uint8_t cmd_pcs;
    uint32_t evt_deq;
    uint8_t evt_ccs;
    IOLock *lock;
    uint8_t port_enumerated[16];
    uint8_t port_slot[16];
    uint32_t last_portsc[16];
    uint8_t slot_parent[kMaxSlotsPerHc + 1u]; /* hub slot a device hangs off (0 = root port) */
    uint8_t slot_live[kMaxSlotsPerHc + 1u];

    DmaPage dcbaa;
    DmaPage cmd_ring;
    DmaPage evt_ring;
    DmaPage erst;
    DmaPage scratch_arr;
    DmaPage scratch_bufs[8];
    DmaPage in_ctx;
    DmaPage ctrl_buf;
    DmaPage dev_ctx[kMaxSlotsPerHc + 1u];
    DmaPage ep0_ring[kMaxSlotsPerHc + 1u];
    uint32_t ep0_enq[kMaxSlotsPerHc + 1u];
    uint8_t ep0_pcs[kMaxSlotsPerHc + 1u];
};

inline constexpr uint32_t kMaxBulkDevs = 4u;
inline constexpr uint32_t kMaxBulkXferBytes = 262144u; /* 256 KiB cacheable contiguous DMA buffer */
inline constexpr uint32_t kXhciTrbBoundary = 65536u;   /* xHCI 1.1 §4.11.2.1 64 KiB TRB boundary */

struct DmaBuffer {
    IOBufferMemoryDescriptor *md;
    uint8_t *va;
    uint64_t pa;
    uint32_t size;
};

struct BulkTransportCtx {
    bool active;
    uint8_t hc_idx;
    uint8_t slot_id;
    uint8_t in_dci;
    uint8_t out_dci;
    uint8_t in_ep_addr;
    uint8_t out_ep_addr;
    uint8_t in_pcs;
    uint8_t out_pcs;
    uint16_t in_mps;
    uint16_t out_mps;
    uint32_t in_enq;
    uint32_t out_enq;
    DmaPage in_ring;
    DmaPage out_ring;
    DmaBuffer xfer_buf;
};

struct PendingHidCleanup {
    void *iohid_obj;
    IOMemoryDescriptor *report_md;
    DmaPage ep_ring;
    DmaPage report_buf;
};

inline constexpr uint32_t kMaxPendingHidCleanup = 32u;

struct UsbDriverState {
    XhciController hc[kNumControllers];
    HidDeviceCtx hid[kMaxHidDevs];
    BulkTransportCtx bulk[kMaxBulkDevs];
    IOService *usb_provider;
    CustomMetaClass prov_meta;
    CustomMetaClass hid_meta;
    uint64_t *prov_vptr;
    uint64_t *hid_vptr;
    bool hid_class_ready;
    PendingHidCleanup pending_hid[kMaxPendingHidCleanup];
    uint32_t pending_hid_count;
};

UsbDriverState *g_usb = nullptr;

inline uint64_t to_rp1_dma(uint64_t host_pa) noexcept {
    return host_pa | kRp1DmaHiMask;
}

bool alloc_dma_page(DmaPage &pg) noexcept {
    pg.md = kpi_IOBufferMemoryDescriptor_withOptions(kIODirectionInOut, kHostPageSize, kHostPageSize);
    if (!pg.md) return false;
    auto *md = reinterpret_cast<IOMemoryDescriptor *>(pg.md);
    if (kpi_IOGeneralMemoryDescriptor_prepare(md, kIODirectionInOut) != kIOReturnSuccess) return false;
    IOByteCount seg_len = 0;
    const uint64_t pa = kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(md, 0u, &seg_len, 0u);
    if (!pa || seg_len < kHostPageSize) return false;
    void *cached = kpi_IOBufferMemoryDescriptor_getBytesNoCopy(pg.md);
    if (!cached) return false;
    mem_zero(cached, kHostPageSize);
    cpu_cache_clean_inv(cached, kHostPageSize);
    constexpr uint32_t kIOMapInhibitCache = 0x100u;
    pg.nc_map = kpi_IOMemoryDescriptor_map(md, kIOMapInhibitCache);
    if (!pg.nc_map) return false;
    const uintptr_t nc = kpi_IOMemoryMap_getVirtualAddress(pg.nc_map);
    if (!nc) return false;
    pg.pa = pa;
    pg.nc_va = reinterpret_cast<uint8_t *>(nc);
    return true;
}

void free_dma_page(DmaPage &pg) noexcept {
    if (pg.nc_map) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(pg.nc_map));
        pg.nc_map = nullptr;
    }
    if (pg.md) {
        auto *md = reinterpret_cast<IOMemoryDescriptor *>(pg.md);
        kpi_IOGeneralMemoryDescriptor_complete(md, kIODirectionInOut);
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(pg.md));
        pg.md = nullptr;
    }
    pg.pa = 0ULL;
    pg.nc_va = nullptr;
}

void free_dma_buffer(DmaBuffer &buf) noexcept {
    if (buf.md) {
        auto *md = reinterpret_cast<IOMemoryDescriptor *>(buf.md);
        kpi_IOGeneralMemoryDescriptor_complete(md, kIODirectionInOut);
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(buf.md));
        buf.md = nullptr;
    }
    buf.va = nullptr;
    buf.pa = 0ULL;
    buf.size = 0u;
}

bool alloc_dma_buffer(DmaBuffer &buf, uint32_t want_bytes) noexcept {
    free_dma_buffer(buf);
    static constexpr uint32_t kTrySizes[] = {262144u, 131072u, 65536u, 16384u};
    for (uint32_t sz : kTrySizes) {
        if (sz > want_bytes) continue;
        const size_t align = (sz >= kXhciTrbBoundary) ? kXhciTrbBoundary : kHostPageSize;
        IOBufferMemoryDescriptor *bmd = kpi_IOBufferMemoryDescriptor_withOptions(
            kIODirectionInOut | 0x00000010u /* kIOMemoryPhysicallyContiguous */, sz, align);
        if (!bmd) continue;
        auto *md = reinterpret_cast<IOMemoryDescriptor *>(bmd);
        if (kpi_IOGeneralMemoryDescriptor_prepare(md, kIODirectionInOut) != kIOReturnSuccess) {
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(bmd));
            continue;
        }
        IOByteCount seg_len = 0;
        const uint64_t pa = kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(md, 0u, &seg_len, 0u);
        void *va = kpi_IOBufferMemoryDescriptor_getBytesNoCopy(bmd);
        if (!pa || seg_len < sz || !va) {
            kpi_IOGeneralMemoryDescriptor_complete(md, kIODirectionInOut);
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(bmd));
            continue;
        }
        mem_zero(va, sz);
        cpu_cache_clean_inv(va, sz);
        buf.md = bmd;
        buf.va = static_cast<uint8_t *>(va);
        buf.pa = pa;
        buf.size = sz;
        return true;
    }
    return false;
}

/* =========================================================================
 * Native macOS IOHIDDevice Subclass (`RavynUSBHIDDevice`)
 * ========================================================================= */
const OSMetaClass *usb_prov_getMetaClass(const void *) noexcept { return g_usb->prov_meta.as_meta(); }
const OSMetaClass *usb_hid_getMetaClass(const void *) noexcept { return g_usb->hid_meta.as_meta(); }
OSObject *alloc_null(const OSMetaClass *) noexcept { return nullptr; }
void dtor_noop(void *) noexcept {}

inline HidDeviceCtx *hid_ctx_of(const void *self) noexcept {
    return *reinterpret_cast<HidDeviceCtx *const *>(
        static_cast<const uint8_t *>(self) + kHidStateOff);
}

OSObject *hid_newTransportString(const void *) noexcept {
    return kpi_OSString_withCString("USB");
}

OSObject *hid_newManufacturerString(const void *) noexcept {
    return kpi_OSString_withCString("Project Malum RP1 USB");
}

OSObject *hid_newProductString(const void *self) noexcept {
    const HidDeviceCtx *ctx = hid_ctx_of(self);
    if (!ctx) return kpi_OSString_withCString("USB HID Device");
    if (ctx->proto == 1u) return kpi_OSString_withCString("RP1 USB Keyboard");
    if (ctx->proto == 2u) return kpi_OSString_withCString("RP1 USB Mouse");
    return kpi_OSString_withCString("RP1 USB HID Device");
}

OSObject *hid_newVendorIDNumber(const void *self) noexcept {
    const HidDeviceCtx *ctx = hid_ctx_of(self);
    return kpi_OSNumber_withNumber(ctx ? ctx->vid : 0x05ACu, 32u);
}

OSObject *hid_newProductIDNumber(const void *self) noexcept {
    const HidDeviceCtx *ctx = hid_ctx_of(self);
    return kpi_OSNumber_withNumber(ctx ? ctx->pid : 0x024Fu, 32u);
}

OSObject *hid_newPrimaryUsagePageNumber(const void *) noexcept {
    return kpi_OSNumber_withNumber(0x01u /* Generic Desktop */, 32u);
}

OSObject *hid_newPrimaryUsageNumber(const void *self) noexcept {
    const HidDeviceCtx *ctx = hid_ctx_of(self);
    const uint64_t usage = (ctx && ctx->proto == 2u) ? 0x02u /* Mouse */ : 0x06u /* Keyboard */;
    return kpi_OSNumber_withNumber(usage, 32u);
}

IOReturn hid_newReportDescriptor(const void *self, IOMemoryDescriptor **out_desc) noexcept {
    const HidDeviceCtx *ctx = hid_ctx_of(self);
    if (!ctx || !out_desc || ctx->report_desc_len == 0u) return kIOReturnError;
    IOBufferMemoryDescriptor *bmd =
        kpi_IOBufferMemoryDescriptor_withOptions(kIODirectionInOut, ctx->report_desc_len, 1u);
    if (!bmd) return kIOReturnNoMemory;
    void *dst = kpi_IOBufferMemoryDescriptor_getBytesNoCopy(bmd);
    if (!dst) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(bmd));
        return kIOReturnNoMemory;
    }
    mem_copy(dst, ctx->report_desc, ctx->report_desc_len);
    *out_desc = reinterpret_cast<IOMemoryDescriptor *>(bmd);
    return kIOReturnSuccess;
}

/* Output reports (keyboard LEDs): latch the newest one; the worker loop sends it, so this never takes hc.lock. */
IOReturn hid_setReport(void *self, IOMemoryDescriptor *report, uint32_t type, uint32_t options) noexcept {
    HidDeviceCtx *ctx = hid_ctx_of(self);
    if (!ctx || !report) return kIOReturnBadArgument;
    if (type != 1u /* kIOHIDReportTypeOutput */) return kIOReturnUnsupported;
    const IOByteCount len = kpi_IOMemoryDescriptor_getLength(report);
    if (len == 0u || len > sizeof(ctx->out_report)) return kIOReturnBadArgument;
    ctx->out_len = static_cast<uint8_t>(kpi_IOMemoryDescriptor_readBytes(report, 0u, ctx->out_report, len));
    ctx->out_report_id = static_cast<uint8_t>(options & 0xFFu);
    __asm__ volatile("dmb ish" ::: "memory");
    ctx->out_pending = true;
    return kIOReturnSuccess;
}

struct IOHIDCompletion {
    void *target;
    void (*action)(void *target, void *parameter, IOReturn status, uint32_t buffer_size_remaining);
    void *parameter;
};

IOReturn hid_setReportAsync(void *self, IOMemoryDescriptor *report, uint32_t type, uint32_t options, uint32_t,
                            IOHIDCompletion *completion) noexcept {
    const IOReturn ret = hid_setReport(self, report, type, options);
    if (completion && completion->action) {
        completion->action(completion->target, completion->parameter, ret, 0u);
    }
    return ret;
}

bool ensure_hid_classes() noexcept {
    if (g_usb->hid_class_ready) return true;
    IOService *resources = kpi_IOService_getResourceService();
    if (!resources) return false;

    void *mod = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    const bool ok1 = g_usb->prov_meta.init("RavynRP1USBHost", &kpi_gMetaClass_IOService, 0x180u, alloc_null);
    const bool ok2 = g_usb->hid_meta.init("RavynUSBHIDDevice", &kpi_gMetaClass_IOHIDDevice, kHidInstanceSz, alloc_null);
    if (mod) kpi_OSMetaClass_postModLoad(mod);
    if (!ok1 || !ok2) return false;

    g_usb->prov_vptr = clone_vtable(kpi_vtable_IOService, kpi::kVtableSlotsIOService);
    g_usb->hid_vptr = clone_vtable(kpi_vtable_IOHIDDevice, kpi::kVtableSlotsIOHIDDevice);
    void *prov_mem = kpi_IOMallocData(0x180u);
    if (!g_usb->prov_vptr || !g_usb->hid_vptr || !prov_mem) return false;

    mem_zero(prov_mem, 0x180u);
    set_vslot(g_usb->prov_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(g_usb->prov_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(g_usb->prov_vptr, kpi::kSlotGetMetaClass, usb_prov_getMetaClass);

    auto *prov = static_cast<IOService *>(prov_mem);
    kpi_IOService_ctor(prov, g_usb->prov_meta.as_meta());
    install_vptr(prov, g_usb->prov_vptr);
    kpi_OSMetaClass_instanceConstructed(g_usb->prov_meta.as_meta());
    if (!kpi_IOService_init(prov, nullptr)) return false;
    kpi_IORegistryEntry_setName(prov, "RavynRP1USBHost", nullptr);
    kpi_IORegistryEntry_setPropStr(prov, "IOClass", "RavynRP1USBHost");
    if (!kpi_IOService_attach(prov, resources)) return false;
    kpi_IOService_start(prov, resources);
    kpi_IOService_registerService(prov, 0u);
    g_usb->usb_provider = prov;

    set_vslot(g_usb->hid_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(g_usb->hid_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(g_usb->hid_vptr, kpi::kSlotGetMetaClass, usb_hid_getMetaClass);
    set_vslot(g_usb->hid_vptr, kpi::kSlotHidNewTransportString, hid_newTransportString);
    set_vslot(g_usb->hid_vptr, kpi::kSlotHidNewManufacturerString, hid_newManufacturerString);
    set_vslot(g_usb->hid_vptr, kpi::kSlotHidNewProductString, hid_newProductString);
    set_vslot(g_usb->hid_vptr, kpi::kSlotHidNewVendorIDNumber, hid_newVendorIDNumber);
    set_vslot(g_usb->hid_vptr, kpi::kSlotHidNewProductIDNumber, hid_newProductIDNumber);
    set_vslot(g_usb->hid_vptr, kpi::kSlotHidNewPrimaryUsageNumber, hid_newPrimaryUsageNumber);
    set_vslot(g_usb->hid_vptr, kpi::kSlotHidNewPrimaryUsagePageNumber, hid_newPrimaryUsagePageNumber);
    set_vslot(g_usb->hid_vptr, kpi::kSlotHidNewReportDescriptor, hid_newReportDescriptor);
    set_vslot(g_usb->hid_vptr, kpi::kSlotHidSetReport, hid_setReport);
    set_vslot(g_usb->hid_vptr, kpi::kSlotHidSetReportAsync, hid_setReportAsync);

    g_usb->hid_class_ready = true;
    return true;
}

bool publish_iohid_device(HidDeviceCtx &ctx) noexcept {
    if (!ensure_hid_classes() || !g_usb->usb_provider) return false;
    void *obj = kpi_IOMallocData(kHidInstanceSz);
    if (!obj) return false;
    mem_zero(obj, kHidInstanceSz);
    *reinterpret_cast<HidDeviceCtx **>(static_cast<uint8_t *>(obj) + kHidStateOff) = &ctx;

    kpi_IOHIDDevice_ctor(obj, g_usb->hid_meta.as_meta());
    install_vptr(obj, g_usb->hid_vptr);
    kpi_OSMetaClass_instanceConstructed(g_usb->hid_meta.as_meta());
    if (!kpi_IOHIDDevice_init(obj, nullptr)) return false;

    auto *svc = static_cast<IOService *>(obj);
    kpi_IORegistryEntry_setName(svc, ctx.proto == 2u ? "RavynUSBMouse" : "RavynUSBKeyboard", nullptr);
    kpi_IORegistryEntry_setPropStr(svc, "IOClass", "RavynUSBHIDDevice");
    kpi_IORegistryEntry_setPropStr(svc, "Transport", "USB");
    kpi_IORegistryEntry_setPropU64(svc, "VendorID", ctx.vid, 32u);
    kpi_IORegistryEntry_setPropU64(svc, "ProductID", ctx.pid, 32u);
    kpi_IORegistryEntry_setPropU64(svc, "PrimaryUsagePage", 0x01u, 32u);
    kpi_IORegistryEntry_setPropU64(svc, "PrimaryUsage", ctx.proto == 2u ? 0x02u : 0x06u, 32u);
    /* Keyboard driver personalities only match interfaces that carry HIDDefaultBehavior */
    kpi_IORegistryEntry_setPropStr(svc, "HIDDefaultBehavior", "");
    if (!kpi_IOService_attach(svc, g_usb->usb_provider)) return false;
    if (!kpi_IOHIDDevice_start(obj, g_usb->usb_provider)) return false;
    kpi_IOService_registerService(svc, 0u);
    ctx.iohid_obj = obj;
    klog("[RAVYN-USB] Published native IOHIDDevice (%s vid=0x%04x pid=0x%04x repDesc=%uB) -> WindowServer!\n",
         ctx.proto == 2u ? "Mouse" : (ctx.proto == 1u ? "Keyboard" : "HID"),
         ctx.vid, ctx.pid, ctx.report_desc_len);
    return true;
}

/* =========================================================================
 * xHCI Ring, Command, Control Transfer, and Interrupt-IN Helpers
 * ========================================================================= */
inline uint32_t op_rd32(const XhciController &hc, uint32_t off) noexcept {
    return hc.mmio.rd32(hc.op_off + off);
}
inline void op_wr32(const XhciController &hc, uint32_t off, uint32_t v) noexcept {
    hc.mmio.wr32(hc.op_off + off, v);
}
inline void ir_wr32(const XhciController &hc, uint32_t off, uint32_t v) noexcept {
    hc.mmio.wr32(hc.rt_off + 0x20u + off, v);
}
inline void ring_db(const XhciController &hc, uint32_t slot, uint32_t target) noexcept {
    hc.mmio.wr32(hc.db_off + slot * 4u, target);
}

/* Writes a Link TRB back to the ring start and wraps. Its Chain bit is clear, so it must never fall
 * inside a multi-TRB TD (xHCI 1.1 §4.11.5.1): callers building chained TDs use ring_reserve. */
void ring_wrap(Trb *ring, uint64_t ring_dma, uint32_t &enq, uint8_t &pcs) noexcept {
    /* The Link TRB goes at the enqueue slot, not the last one: on an early wrap the slots after
     * enq still hold last lap's TRBs, whose stale cycle bit would stop the controller. */
    Trb &lnk = ring[enq];
    lnk.p0 = static_cast<uint32_t>(ring_dma & 0xFFFFFFFFULL);
    lnk.p1 = static_cast<uint32_t>(ring_dma >> 32);
    lnk.status = 0u;
    __asm__ volatile("dsb st" ::: "memory");
    lnk.ctrl = (kTrbLink << 10) | (1u << 1) /* Toggle Cycle */ | (pcs & 1u);
    enq = 0u;
    pcs ^= 1u;
}

/* Wraps early when the next `trbs` TRBs would not fit before the Link TRB, so a chained TD is
 * always contiguous. */
void ring_reserve(Trb *ring, uint64_t ring_dma, uint32_t &enq, uint8_t &pcs, uint32_t trbs) noexcept {
    if (enq + trbs > kRingTrbs - 1u) ring_wrap(ring, ring_dma, enq, pcs);
}

uint64_t ring_push(Trb *ring, uint64_t ring_dma, uint32_t &enq, uint8_t &pcs, uint32_t p0, uint32_t p1,
                   uint32_t status, uint32_t ctrl) noexcept {
    if (enq >= kRingTrbs - 1u) ring_wrap(ring, ring_dma, enq, pcs);
    const uint32_t idx = enq++;
    Trb &t = ring[idx];
    t.p0 = p0;
    t.p1 = p1;
    t.status = status;
    __asm__ volatile("dsb st" ::: "memory");
    t.ctrl = (ctrl & ~1u) | (pcs & 1u);
    __asm__ volatile("dsb st" ::: "memory");
    return ring_dma + static_cast<uint64_t>(idx) * sizeof(Trb);
}

bool poll_event(XhciController &hc, Trb &out_evt) noexcept {
    auto *ring = reinterpret_cast<Trb *>(hc.evt_ring.nc_va);
    __asm__ volatile("dsb ld" ::: "memory");
    Trb &e = ring[hc.evt_deq];
    const uint32_t ctrl = e.ctrl;
    if ((ctrl & 1u) != hc.evt_ccs) return false;
    __asm__ volatile("dsb ld" ::: "memory");
    out_evt.p0 = e.p0;
    out_evt.p1 = e.p1;
    out_evt.status = e.status;
    out_evt.ctrl = ctrl;

    hc.evt_deq++;
    if (hc.evt_deq >= kRingTrbs) {
        hc.evt_deq = 0u;
        hc.evt_ccs ^= 1u;
    }
    const uint64_t erdp = to_rp1_dma(hc.evt_ring.pa + static_cast<uint64_t>(hc.evt_deq) * sizeof(Trb));
    ir_wr32(hc, kIrErdpLo, static_cast<uint32_t>(erdp & 0xFFFFFFFFULL) | (1u << 3) /* EHB */);
    ir_wr32(hc, kIrErdpHi, static_cast<uint32_t>(erdp >> 32));
    return true;
}

void arm_hid_intr_in(XhciController &hc, HidDeviceCtx &h) noexcept;
void reset_halted_ep_locked(XhciController &hc, uint8_t slot_id, uint8_t dci, uint64_t ring_pa, uint32_t enq,
                            uint8_t pcs) noexcept;

void dispatch_hid_xfer_event_locked(XhciController &hc, const Trb &ev) noexcept {
    const uint8_t slot_id = static_cast<uint8_t>((ev.ctrl >> 24) & 0xFFu);
    const uint8_t ep_id = static_cast<uint8_t>((ev.ctrl >> 16) & 0x1Fu);
    const uint32_t cc = (ev.status >> 24) & 0xFFu;
    for (uint32_t i = 0; i < kMaxHidDevs; ++i) {
        HidDeviceCtx &h = g_usb->hid[i];
        if (h.active && h.hc_idx == hc.idx && h.slot_id == slot_id && h.ep_dci == ep_id) {
            if (cc == usb::kCompSuccess || cc == usb::kCompShortPkt) {
                h.fail_count = 0u;
                if (!h.got_report) {
                    h.got_report = true;
                    klog("[RAVYN-USB] xHCI%u slot=%u ep=%u: first HID report\n", hc.idx, slot_id, ep_id);
                }
                if (h.iohid_obj && h.report_md) {
                    /* handleReport enters IOHIDEventDriver callbacks; deliver it from the worker
                     * loop after hc.lock is dropped, then re-arm the endpoint there. */
                    h.pending_report = true;
                    return;
                }
            } else {
                if (h.err_logs < 8u) {
                    ++h.err_logs;
                    klog("[RAVYN-USB] xHCI%u slot=%u ep=%u: HID xfer cc=%u\n", hc.idx, slot_id, ep_id, cc);
                }
                /* Recovery runs from the worker loop so command waits never nest */
                h.reset_cc = static_cast<uint8_t>(cc);
                h.needs_reset = true;
                return;
            }
            arm_hid_intr_in(hc, h);
            return;
        }
    }
}

bool usb_control_xfer(XhciController &hc, uint8_t slot_id, uint8_t bmReq, uint8_t bReq, uint16_t wVal,
                      uint16_t wIdx, uint16_t wLen, uint8_t *out_data, uint32_t *out_got) noexcept;

inline constexpr uint8_t kMaxHidRecoveries = 5u;

/* Reset halted HID interrupt endpoints; a STALL (cc=6) also needs CLEAR_FEATURE(ENDPOINT_HALT). */
void recover_hid_eps_locked(XhciController &hc) noexcept {
    for (uint32_t i = 0; i < kMaxHidDevs; ++i) {
        HidDeviceCtx &h = g_usb->hid[i];
        if (!h.active || h.hc_idx != hc.idx || !h.needs_reset) continue;
        h.needs_reset = false;
        if (++h.fail_count > kMaxHidRecoveries) {
            klog("[RAVYN-USB] xHCI%u slot=%u ep=%u: giving up after %u failed recoveries\n", hc.idx,
                 h.slot_id, h.ep_dci, kMaxHidRecoveries);
            continue;
        }
        reset_halted_ep_locked(hc, h.slot_id, h.ep_dci, h.ep_ring.pa, h.tr_enq, h.tr_pcs);
        if (h.reset_cc == usb::kCompStall) {
            (void)usb_control_xfer(hc, h.slot_id, 0x02u, 1u /* CLEAR_FEATURE */, 0u /* ENDPOINT_HALT */,
                                   h.ep_addr, 0u, nullptr, nullptr);
        }
        arm_hid_intr_in(hc, h);
    }
}

/* SET_REPORT(Output) for reports latched by hid_setReport. */
void send_hid_output_reports_locked(XhciController &hc) noexcept {
    for (uint32_t i = 0; i < kMaxHidDevs; ++i) {
        HidDeviceCtx &h = g_usb->hid[i];
        if (!h.active || h.hc_idx != hc.idx || !h.out_pending) continue;
        h.out_pending = false;
        __asm__ volatile("dmb ish" ::: "memory");
        uint8_t buf[sizeof(h.out_report)];
        mem_copy(buf, h.out_report, h.out_len);
        (void)usb_control_xfer(hc, h.slot_id, 0x21u, 0x09u, static_cast<uint16_t>(0x0200u | h.out_report_id),
                               h.if_num, h.out_len, buf, nullptr);
    }
}

bool wait_event_type(XhciController &hc, uint32_t want_type, uint32_t timeout_ms, Trb &out_evt,
                     uint8_t match_slot = 0u, uint8_t match_ep = 0u) noexcept {
    const uint64_t start = now_usec();
    const uint64_t deadline = start + static_cast<uint64_t>(timeout_ms) * 1000ULL;
    for (;;) {
        const uint64_t now = now_usec();
        if (now >= deadline) break;
        Trb ev{};
        if (poll_event(hc, ev)) {
            const uint32_t etype = (ev.ctrl >> 10) & 0x3Fu;
            if (etype == want_type) {
                const uint8_t ev_slot = static_cast<uint8_t>((ev.ctrl >> 24) & 0xFFu);
                const uint8_t ev_ep = static_cast<uint8_t>((ev.ctrl >> 16) & 0x1Fu);
                if ((match_slot == 0u || ev_slot == match_slot) && (match_ep == 0u || ev_ep == match_ep)) {
                    out_evt = ev;
                    return true;
                }
            }
            if (etype == kTrbXferEvt) dispatch_hid_xfer_event_locked(hc, ev);
        } else {
            const uint64_t elapsed = now - start;
            if (elapsed < 250ULL) {
                __asm__ volatile("yield" ::: "memory");
            } else if (elapsed < 2000ULL) {
                udelay(5u);
            } else {
                udelay(50u);
            }
        }
    }
    return false;
}

bool submit_cmd(XhciController &hc, uint32_t p0, uint32_t p1, uint32_t status, uint32_t ctrl,
                Trb &out_comp) noexcept {
    auto *ring = reinterpret_cast<Trb *>(hc.cmd_ring.nc_va);
    ring_push(ring, to_rp1_dma(hc.cmd_ring.pa), hc.cmd_enq, hc.cmd_pcs, p0, p1, status, ctrl);
    ring_db(hc, 0u, 0u);
    if (!wait_event_type(hc, kTrbCmdCompEvt, 250u, out_comp)) return false;
    const uint32_t cc = (out_comp.status >> 24) & 0xFFu;
    return cc == 1u; /* Success */
}

/* Halted endpoint -> Stopped, and skip to our enqueue pointer (xHCI 4.6.8, 4.6.10). */
void reset_halted_ep_locked(XhciController &hc, uint8_t slot_id, uint8_t dci, uint64_t ring_pa, uint32_t enq,
                            uint8_t pcs) noexcept {
    const uint32_t ep_slot = (static_cast<uint32_t>(dci) << 16) | (static_cast<uint32_t>(slot_id) << 24);
    Trb comp{};
    (void)submit_cmd(hc, 0u, 0u, 0u, (usb::kTrbResetEp << 10) | ep_slot, comp);
    const uint64_t deq = (to_rp1_dma(ring_pa) + static_cast<uint64_t>(enq) * 16u) | (pcs ? 1ULL : 0ULL);
    (void)submit_cmd(hc, static_cast<uint32_t>(deq & 0xFFFFFFFFULL), static_cast<uint32_t>(deq >> 32), 0u,
                     (usb::kTrbSetTrDeq << 10) | ep_slot, comp);
}

uint32_t g_last_ctrl_cc = 0u;

bool usb_control_xfer(XhciController &hc, uint8_t slot_id,
                      uint8_t bmReq, uint8_t bReq, uint16_t wVal, uint16_t wIdx,
                      uint16_t wLen, uint8_t *out_data, uint32_t *out_got) noexcept {
    auto *ring = reinterpret_cast<Trb *>(hc.ep0_ring[slot_id].nc_va);
    const uint64_t ring_dma = to_rp1_dma(hc.ep0_ring[slot_id].pa);
    const uint32_t setup_lo = static_cast<uint32_t>(bmReq) | (static_cast<uint32_t>(bReq) << 8) |
                              (static_cast<uint32_t>(wVal) << 16);
    const uint32_t setup_hi = static_cast<uint32_t>(wIdx) | (static_cast<uint32_t>(wLen) << 16);
    const bool dir_in = ((bmReq & 0x80u) != 0u);
    const uint32_t trt = (wLen == 0u) ? 0u : (dir_in ? 3u : 2u);

    ring_push(ring, ring_dma, hc.ep0_enq[slot_id], hc.ep0_pcs[slot_id],
              setup_lo, setup_hi, 8u, (kTrbSetup << 10) | (1u << 6) /* IDT */ | (trt << 16));

    if (wLen > 0u) {
        const uint64_t buf_dma = to_rp1_dma(hc.ctrl_buf.pa);
        if (!dir_in && out_data) {
            mem_copy(hc.ctrl_buf.nc_va, out_data, wLen);
            __asm__ volatile("dsb st" ::: "memory");
        }
        ring_push(ring, ring_dma, hc.ep0_enq[slot_id], hc.ep0_pcs[slot_id],
                  static_cast<uint32_t>(buf_dma & 0xFFFFFFFFULL),
                  static_cast<uint32_t>(buf_dma >> 32),
                  wLen, (kTrbData << 10) | (dir_in ? (1u << 16) : 0u));
    }

    const uint32_t status_dir = (wLen > 0u && dir_in) ? 0u : (1u << 16);
    ring_push(ring, ring_dma, hc.ep0_enq[slot_id], hc.ep0_pcs[slot_id],
              0u, 0u, 0u, (kTrbStatus << 10) | (1u << 5) /* IOC */ | status_dir);
    ring_db(hc, slot_id, 1u); /* EP0 DCI = 1 */

    Trb ev{};
    if (!wait_event_type(hc, kTrbXferEvt, 300u, ev, slot_id, 1u)) {
        g_last_ctrl_cc = 0xFFFFu; /* timeout */
        return false;
    }
    const uint32_t cc = (ev.status >> 24) & 0xFFu;
    if (cc != 1u && cc != 13u /* Short Packet */) {
        g_last_ctrl_cc = cc;
        /* A STALL (e.g. a mouse rejecting SET_IDLE) halts EP0 until reset */
        reset_halted_ep_locked(hc, slot_id, 1u, hc.ep0_ring[slot_id].pa, hc.ep0_enq[slot_id],
                               hc.ep0_pcs[slot_id]);
        return false;
    }
    if (wLen > 0u && dir_in && out_data) {
        __asm__ volatile("dsb ld" ::: "memory");
        const uint32_t rem = ev.status & 0xFFFFFFu;
        const uint32_t got = (rem <= wLen) ? (wLen - rem) : wLen;
        mem_copy(out_data, hc.ctrl_buf.nc_va, got);
        if (out_got) *out_got = got;
    } else if (out_got) {
        *out_got = wLen;
    }
    return true;
}

void arm_hid_intr_in(XhciController &hc, HidDeviceCtx &h) noexcept {
    auto *ring = reinterpret_cast<Trb *>(h.ep_ring.nc_va);
    const uint64_t buf_dma = to_rp1_dma(h.report_buf.pa);
    const uint32_t xfer_len = (h.ep_mps >= 4u && h.ep_mps <= 64u) ? h.ep_mps : 8u;
    ring_push(ring, to_rp1_dma(h.ep_ring.pa), h.tr_enq, h.tr_pcs,
              static_cast<uint32_t>(buf_dma & 0xFFFFFFFFULL),
              static_cast<uint32_t>(buf_dma >> 32),
              xfer_len, (kTrbNormal << 10) | (1u << 5) /* IOC */ | (1u << 2) /* ISP */);
    ring_db(hc, h.slot_id, h.ep_dci);
}

/* Bring a bulk endpoint back to a known state and skip any abandoned TRBs:
 *   Stop Endpoint  - Running -> Stopped (fails harmlessly if the endpoint is Halted/Stopped)
 *   Reset Endpoint - Halted  -> Stopped (fails harmlessly if it was not Halted)
 *   Set TR Dequeue - point the controller at our enqueue pointer.
 * Returns true if the endpoint had been Halted, i.e. the device-side halt must be cleared too
 * (only then, since Reset Endpoint is what resets the host-side data toggle). */
bool resync_bulk_ep_locked(XhciController &hc, BulkTransportCtx &b, bool dir_in) noexcept {
    const uint8_t dci = dir_in ? b.in_dci : b.out_dci;
    DmaPage &ring_pg = dir_in ? b.in_ring : b.out_ring;
    const uint32_t enq = dir_in ? b.in_enq : b.out_enq;
    const uint8_t pcs = dir_in ? b.in_pcs : b.out_pcs;
    const uint32_t ep_slot = (static_cast<uint32_t>(dci) << 16) | (static_cast<uint32_t>(b.slot_id) << 24);
    Trb comp{};
    (void)submit_cmd(hc, 0u, 0u, 0u, (usb::kTrbStopEp << 10) | ep_slot, comp);
    const bool was_halted = submit_cmd(hc, 0u, 0u, 0u, (usb::kTrbResetEp << 10) | ep_slot, comp);
    const uint64_t deq = (to_rp1_dma(ring_pg.pa) + static_cast<uint64_t>(enq) * 16u) | (pcs ? 1ULL : 0ULL);
    (void)submit_cmd(hc, static_cast<uint32_t>(deq & 0xFFFFFFFFULL), static_cast<uint32_t>(deq >> 32), 0u,
                     (usb::kTrbSetTrDeq << 10) | ep_slot, comp);
    return was_halted;
}

bool xhci_bulk_xfer(void *raw_ctx, bool dir_in, void *buf, uint32_t len, uint32_t *got_out) noexcept {
    auto *b = static_cast<BulkTransportCtx *>(raw_ctx);
    if (!b || !b->active || !g_usb || !b->xfer_buf.va || len > b->xfer_buf.size) return false;
    XhciController &hc = g_usb->hc[b->hc_idx];
    if (!hc.online) return false;
    platform::ScopedIoLock guard(hc.lock);
    if (!b->active || !b->xfer_buf.va) return false;

    DmaPage &ring_pg = dir_in ? b->in_ring : b->out_ring;
    uint32_t &enq = dir_in ? b->in_enq : b->out_enq;
    uint8_t &pcs = dir_in ? b->in_pcs : b->out_pcs;
    const uint8_t dci = dir_in ? b->in_dci : b->out_dci;
    const uint32_t mps = dir_in ? (b->in_mps ? b->in_mps : 512u) : (b->out_mps ? b->out_mps : 512u);

    if (len > 0u) {
        if (!dir_in && buf) mem_copy(b->xfer_buf.va, buf, len);
        /* Clean (TX) or clean+invalidate (RX, preventing dirty writeback over incoming DMA). */
        cpu_cache_clean_inv(b->xfer_buf.va, len);
    }

    /* Build a multi-TRB chained TD honoring xHCI 1.1 §4.11.2.1 (never cross a 64 KiB boundary). */
    static constexpr uint32_t kMaxTdTrbs = 8u;
    uint64_t trb_dma[kMaxTdTrbs]{};
    uint32_t trb_len[kMaxTdTrbs]{};
    uint32_t trb_cnt = 0u;
    auto *ring = reinterpret_cast<Trb *>(ring_pg.nc_va);
    const uint64_t ring_dma = to_rp1_dma(ring_pg.pa);
    const uint64_t base_dma = to_rp1_dma(b->xfer_buf.pa);

    if (len == 0u) {
        trb_dma[0] = ring_push(ring, ring_dma, enq, pcs, static_cast<uint32_t>(base_dma & 0xFFFFFFFFULL),
                               static_cast<uint32_t>(base_dma >> 32), 0u,
                               (kTrbNormal << 10) | (1u << 5) /* IOC */ | (1u << 2) /* ISP */);
        trb_len[0] = 0u;
        trb_cnt = 1u;
    } else {
        uint32_t need = 0u;
        for (uint32_t o = 0u; o < len; ++need) {
            const uint32_t to_64k =
                kXhciTrbBoundary - static_cast<uint32_t>((base_dma + o) & (kXhciTrbBoundary - 1u));
            o += (len - o < to_64k) ? (len - o) : to_64k;
        }
        if (need > kMaxTdTrbs) return false;
        ring_reserve(ring, ring_dma, enq, pcs, need);
        uint32_t off = 0u;
        while (off < len && trb_cnt < kMaxTdTrbs) {
            const uint64_t cur_dma = base_dma + off;
            const uint32_t to_64k =
                kXhciTrbBoundary - static_cast<uint32_t>(cur_dma & (kXhciTrbBoundary - 1u));
            const uint32_t rem_all = len - off;
            const uint32_t chunk = (rem_all < to_64k) ? rem_all : to_64k;
            const bool is_last = (off + chunk >= len);
            uint32_t td_size = 0u;
            if (!is_last) {
                const uint32_t rem_after = len - (off + chunk);
                const uint32_t rem_pkts = (rem_after + mps - 1u) / mps;
                td_size = (rem_pkts > 31u) ? 31u : rem_pkts;
            }
            const uint32_t status = (td_size << 17) | chunk;
            const uint32_t ctrl = (kTrbNormal << 10) | (1u << 2) /* ISP */ |
                                  (is_last ? (1u << 5) /* IOC */ : (1u << 4) /* CH */);
            trb_dma[trb_cnt] =
                ring_push(ring, ring_dma, enq, pcs, static_cast<uint32_t>(cur_dma & 0xFFFFFFFFULL),
                          static_cast<uint32_t>(cur_dma >> 32), status, ctrl);
            trb_len[trb_cnt] = chunk;
            ++trb_cnt;
            off += chunk;
        }
        if (off < len) {
            (void)resync_bulk_ep_locked(hc, *b, dir_in);
            return false;
        }
    }

    ring_db(hc, b->slot_id, dci);

    Trb ev{};
    if (!wait_event_type(hc, kTrbXferEvt, 5000u, ev, b->slot_id, dci)) {
        /* Timed out: the TD is still owned by the controller. Stop the endpoint and move the
         * dequeue pointer past it before xfer_buf is reused for the next transfer. */
        (void)resync_bulk_ep_locked(hc, *b, dir_in);
        return false;
    }
    const uint32_t cc = (ev.status >> 24) & 0xFFu;
    if (cc != usb::kCompSuccess && cc != usb::kCompShortPkt) return false;

    const uint64_t ev_dma = (static_cast<uint64_t>(ev.p1) << 32) | ev.p0;
    const uint32_t rem = ev.status & 0xFFFFFFu;
    uint32_t got = 0u;
    uint32_t match_idx = trb_cnt - 1u;
    bool matched = false;
    for (uint32_t i = 0u; i < trb_cnt; ++i) {
        if (trb_dma[i] == ev_dma) {
            match_idx = i;
            matched = true;
            break;
        }
        got += trb_len[i];
    }
    if (matched) {
        got += (rem <= trb_len[match_idx]) ? (trb_len[match_idx] - rem) : 0u;
    } else {
        got = (rem <= len) ? (len - rem) : len;
    }

    /* Per xHCI 1.1 §4.10.1.1: a mid-TD Short Packet with ISP=1 emits a second Transfer Event when
     * the controller skips to the final IOC=1 TRB. Drain it so no stale event remains on the ring. */
    if (cc == usb::kCompShortPkt && matched && match_idx + 1u < trb_cnt) {
        Trb ev_tail{};
        if (!wait_event_type(hc, kTrbXferEvt, 500u, ev_tail, b->slot_id, dci)) {
            (void)resync_bulk_ep_locked(hc, *b, dir_in);
        }
    }

    if (dir_in && got > 0u && buf) {
        cpu_cache_clean_inv(b->xfer_buf.va, got);
        mem_copy(buf, b->xfer_buf.va, got);
    }
    if (got_out) *got_out = got;
    return true;
}

bool xhci_recover_bulk_stall(void *raw_ctx, bool dir_in) noexcept {
    auto *b = static_cast<BulkTransportCtx *>(raw_ctx);
    if (!b || !b->active || !g_usb) return false;
    XhciController &hc = g_usb->hc[b->hc_idx];
    platform::ScopedIoLock guard(hc.lock);
    if (!b->active) return false;
    const uint8_t ep_addr = dir_in ? b->in_ep_addr : b->out_ep_addr;
    if (!resync_bulk_ep_locked(hc, *b, dir_in)) return true; /* not halted: nothing to clear */
    /* CLEAR_FEATURE(ENDPOINT_HALT) */
    return usb_control_xfer(hc, b->slot_id, 0x02u, 0x01u, 0u, ep_addr, 0u, nullptr, nullptr);
}

void enumerate_device_locked(XhciController &hc, uint32_t root_port_idx, uint32_t speed, uint32_t route_str,
                             uint8_t parent_hub_slot, uint8_t parent_hub_port) noexcept;

void configure_and_scan_hub_locked(XhciController &hc, uint8_t hub_slot, uint32_t root_port_idx,
                                   uint32_t speed, uint32_t parent_route) noexcept {
    uint8_t hd[16]{};
    uint32_t got = 0u;
    const uint16_t desc_val = (speed >= 4u) ? 0x2A00u : 0x2900u;
    if (!usb_control_xfer(hc, hub_slot, 0xA0u, 6u, desc_val, 0u, 9u, hd, &got) || got < 7u) return;
    const uint8_t nports = hd[2] > 15u ? 15u : hd[2];
    const uint32_t pwr_ms = static_cast<uint32_t>(hd[5]) * 2u + 20u;

    /* Mark slot as a Hub via CONFIGURE_ENDPOINT; xHCI 1.1 EVALUATE_CONTEXT ignores Hub/NumPorts/TTT */
    const uint32_t cs = hc.ctx_size;
    mem_zero(hc.in_ctx.nc_va, 512u);
    auto *icc = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + 0u * cs);
    auto *slot = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + 1u * cs);
    icc[1] = 0x01u; /* Evaluate Slot Context */
    slot[0] = (1u << 27) | (1u << 26) /* Hub=1 */ | (speed << 20) | (parent_route & 0xFFFFFu);
    slot[1] = ((root_port_idx + 1u) << 16) | (static_cast<uint32_t>(nports) << 24);
    slot[2] = (speed == 3u) ? ((static_cast<uint32_t>(hd[3] >> 5) & 0x3u) << 16) : 0u; /* TT Think Time */
    __asm__ volatile("dsb st" ::: "memory");
    Trb comp{};
    const uint64_t in_dma = to_rp1_dma(hc.in_ctx.pa);
    if (!submit_cmd(hc, static_cast<uint32_t>(in_dma & 0xFFFFFFFFULL), static_cast<uint32_t>(in_dma >> 32),
                    0u, (kTrbConfigEp << 10) | (static_cast<uint32_t>(hub_slot) << 24), comp)) {
        klog("[RAVYN-USB] Hub xHCI%u slot=%u: CONFIGURE_ENDPOINT failed cc=%u\n", hc.idx, hub_slot,
             (comp.status >> 24) & 0xFFu);
    }

    for (uint8_t p = 1u; p <= nports; ++p) {
        (void)usb_control_xfer(hc, hub_slot, 0x23u, 3u, usb::kHubFeatPortPower, p, 0u, nullptr, nullptr);
    }
    udelay(pwr_ms * 1000u);

    uint32_t enumerated = 0u;
    for (uint8_t p = 1u; p <= nports; ++p) {
        uint8_t pst[4]{};
        if (!usb_control_xfer(hc, hub_slot, 0xA3u, 0u, 0u, p, 4u, pst, &got) || got < 4u) continue;
        uint16_t st = static_cast<uint16_t>(pst[0] | (pst[1] << 8));
        if ((st & usb::kHubPortStatConn) == 0u) continue;

        /* Reset downstream hub port and enumerate attached device (tier 1 behind root hub) */
        (void)usb_control_xfer(hc, hub_slot, 0x23u, 3u, usb::kHubFeatPortReset, p, 0u, nullptr, nullptr);
        udelay(60000u);
        (void)usb_control_xfer(hc, hub_slot, 0x23u, 1u, usb::kHubFeatCPortReset, p, 0u, nullptr, nullptr);
        (void)usb_control_xfer(hc, hub_slot, 0x23u, 1u, usb::kHubFeatCPortConn, p, 0u, nullptr, nullptr);
        if (!usb_control_xfer(hc, hub_slot, 0xA3u, 0u, 0u, p, 4u, pst, &got) || got < 4u) continue;
        st = static_cast<uint16_t>(pst[0] | (pst[1] << 8));
        if ((st & usb::kHubPortStatEnable) == 0u) continue;

        uint32_t dev_speed = 1u; /* Full Speed */
        if (speed >= 4u) {
            dev_speed = 4u; /* SuperSpeed */
        } else if (st & usb::kHubPortStatLowSpeed) {
            dev_speed = 2u; /* Low Speed */
        } else if (st & usb::kHubPortStatHighSpeed) {
            dev_speed = 3u; /* High Speed */
        }
        if (parent_route == 0u && p <= 15u) {
            enumerate_device_locked(hc, root_port_idx, dev_speed, static_cast<uint32_t>(p), hub_slot, p);
            ++enumerated;
        }
    }
    klog("[RAVYN-USB] Hub xHCI%u slot=%u: %u downstream port(s), %u device(s) enumerated\n", hc.idx, hub_slot,
         nports, enumerated);
}

void teardown_slot_locked(XhciController &hc, uint8_t slot_id, uint32_t depth = 0u) noexcept {
    if (slot_id == 0u || slot_id > kMaxSlotsPerHc || !hc.slot_live[slot_id]) return;
    hc.slot_live[slot_id] = 0u;
    /* Devices behind a hub have their own slots: tear those down first (max 5 hub tiers). */
    if (depth < 5u) {
        for (uint32_t s = 1u; s <= kMaxSlotsPerHc; ++s) {
            if (hc.slot_live[s] && hc.slot_parent[s] == slot_id) {
                teardown_slot_locked(hc, static_cast<uint8_t>(s), depth + 1u);
            }
        }
    }
    hc.slot_parent[slot_id] = 0u;

    /* Stop the controller using this slot's rings before any of them is freed: until Disable Slot completes it
     * may still DMA into the endpoint rings and report buffers. */
    Trb comp{};
    (void)submit_cmd(hc, 0u, 0u, 0u, (usb::kTrbDisableSlot << 10) | (static_cast<uint32_t>(slot_id) << 24),
                     comp);
    auto *dcbaa = reinterpret_cast<volatile uint64_t *>(hc.dcbaa.nc_va);
    dcbaa[slot_id] = 0ULL;
    __asm__ volatile("dsb st" ::: "memory");

    usb_stor::detach_slot(hc.idx, slot_id);
    for (uint32_t i = 0; i < kMaxHidDevs; ++i) {
        HidDeviceCtx &h = g_usb->hid[i];
        if (h.active && h.hc_idx == hc.idx && h.slot_id == slot_id) {
            h.active = false;
            h.pending_report = false;
            h.needs_reset = false;
            h.out_pending = false;
            if (g_usb->pending_hid_count < kMaxPendingHidCleanup) {
                PendingHidCleanup &pending = g_usb->pending_hid[g_usb->pending_hid_count++];
                pending.iohid_obj = h.iohid_obj;
                pending.report_md = h.report_md;
                pending.ep_ring = h.ep_ring;
                pending.report_buf = h.report_buf;
                h.iohid_obj = nullptr;
                h.report_md = nullptr;
                mem_zero(&h.ep_ring, sizeof(h.ep_ring));
                mem_zero(&h.report_buf, sizeof(h.report_buf));
            } else {
                klog("[RAVYN-USB] pending HID cleanup queue full\n");
                if (h.iohid_obj) {
                    kpi_IOService_terminate(static_cast<IOService *>(h.iohid_obj), 0u);
                    h.iohid_obj = nullptr;
                }
                if (h.report_md) {
                    kpi_OSObject_release(reinterpret_cast<const OSObject *>(h.report_md));
                    h.report_md = nullptr;
                }
                free_dma_page(h.ep_ring);
                free_dma_page(h.report_buf);
            }
        }
    }
    for (uint32_t i = 0; i < kMaxBulkDevs; ++i) {
        BulkTransportCtx &b = g_usb->bulk[i];
        if (b.active && b.hc_idx == hc.idx && b.slot_id == slot_id) {
            b.active = false;
            free_dma_page(b.in_ring);
            free_dma_page(b.out_ring);
            free_dma_buffer(b.xfer_buf);
        }
    }
    free_dma_page(hc.dev_ctx[slot_id]);
    free_dma_page(hc.ep0_ring[slot_id]);
}

void teardown_port_slot_locked(XhciController &hc, uint32_t port_idx) noexcept {
    const uint8_t slot_id = hc.port_slot[port_idx];
    hc.port_slot[port_idx] = 0u;
    teardown_slot_locked(hc, slot_id);
}

void enumerate_port_locked(XhciController &hc, uint32_t port_idx) noexcept {
    const uint32_t p_off = kOpPortScBase + port_idx * 0x10u;
    uint32_t psc = op_rd32(hc, p_off);
    klog("[RAVYN-USB] xHCI%u port %u enumerate psc=%08x\n", hc.idx, port_idx + 1u, psc);
    if ((psc & 1u) == 0u) return;

    if ((psc & 2u) == 0u) {
        op_wr32(hc, p_off, (psc & 0x0E01C3E0u) | (1u << 4) | (1u << 9));
        for (uint32_t i = 0; i < 200u; ++i) {
            udelay(1000u);
            psc = op_rd32(hc, p_off);
            if ((psc & (1u << 21)) != 0u || (psc & 2u) != 0u) break;
        }
        op_wr32(hc, p_off, (psc & 0x0E01C3E0u) | (1u << 21) | (1u << 17) | (1u << 9));
        udelay(15000u);
        psc = op_rd32(hc, p_off);
    }
    if ((psc & 2u) == 0u) {
        klog("[RAVYN-USB] xHCI%u port %u connected but not enabled after reset (PORTSC=0x%08x)\n", hc.idx,
             port_idx + 1u, psc);
        return;
    }
    const uint32_t speed = (psc >> 10) & 0xFu;
    enumerate_device_locked(hc, port_idx, speed, 0u, 0u, 0u);
}

void enumerate_device_locked(XhciController &hc, uint32_t port_idx, uint32_t speed, uint32_t route_str,
                             uint8_t parent_hub_slot, uint8_t parent_hub_port) noexcept {

    const uint32_t ep0_mps = (speed >= 4u) ? 512u : ((speed == 3u) ? 64u : 8u);

    /* 1. Enable Slot */
    Trb comp{};
    if (!submit_cmd(hc, 0u, 0u, 0u, (kTrbEnableSlot << 10), comp)) return;
    const uint8_t slot_id = static_cast<uint8_t>((comp.ctrl >> 24) & 0xFFu);
    if (slot_id == 0u || slot_id > kMaxSlotsPerHc) return;
    /* Track the slot now, so unplug tears it down (Disable Slot + free pages) even if
     * enumeration fails part-way. */
    hc.slot_live[slot_id] = 1u;
    hc.slot_parent[slot_id] = parent_hub_slot;
    if (route_str == 0u) hc.port_slot[port_idx] = slot_id;
    const uint32_t tt_word =
        (parent_hub_slot != 0u && speed < 3u)
            ? (static_cast<uint32_t>(parent_hub_slot) | (static_cast<uint32_t>(parent_hub_port) << 8))
            : 0u;

    if (!alloc_dma_page(hc.dev_ctx[slot_id]) || !alloc_dma_page(hc.ep0_ring[slot_id])) return;
    hc.ep0_enq[slot_id] = 0u;
    hc.ep0_pcs[slot_id] = 1u;

    /* Program DCBAA[slot_id] */
    auto *dcbaa = reinterpret_cast<volatile uint64_t *>(hc.dcbaa.nc_va);
    dcbaa[slot_id] = to_rp1_dma(hc.dev_ctx[slot_id].pa);
    __asm__ volatile("dsb st" ::: "memory");

    /* 2. Build Input Context & Address Device */
    mem_zero(hc.in_ctx.nc_va, 512u);
    const uint32_t cs = hc.ctx_size;
    auto *icc  = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + 0u * cs);
    auto *slot = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + 1u * cs);
    auto *ep0  = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + 2u * cs);
    icc[1]  = 0x03u; /* Add Slot + EP0 */
    slot[0] = (1u << 27) /* Context Entries=1 */ | (speed << 20) | (route_str & 0xFFFFFu);
    slot[1] = ((port_idx + 1u) << 16); /* Root Hub Port Number */
    slot[2] = tt_word; /* USB 2.0 HS hub Transaction Translator for an LS/FS device behind a hub */
    const uint64_t ep0_dma = to_rp1_dma(hc.ep0_ring[slot_id].pa);
    ep0[1]  = (3u << 1) /* CErr=3 */ | (4u << 3) /* Control EP */ | (ep0_mps << 16);
    ep0[2]  = static_cast<uint32_t>(ep0_dma & 0xFFFFFFFFULL) | 1u /* DCS */;
    ep0[3]  = static_cast<uint32_t>(ep0_dma >> 32);
    ep0[4]  = 8u; /* Average TRB length */
    __asm__ volatile("dsb st" ::: "memory");

    const uint64_t in_dma = to_rp1_dma(hc.in_ctx.pa);
    if (!submit_cmd(hc, static_cast<uint32_t>(in_dma & 0xFFFFFFFFULL),
                    static_cast<uint32_t>(in_dma >> 32), 0u,
                    (kTrbAddrDev << 10) | (static_cast<uint32_t>(slot_id) << 24), comp)) {
        klog("[RAVYN-USB] xHCI%u port %u speed=%u: Address Device failed cc=%u\n", hc.idx, port_idx + 1u,
             speed, (comp.status >> 24) & 0xFFu);
        return;
    }

    /* 3. GET_DESCRIPTOR (Device): first 8 bytes for bMaxPacketSize0, fix EP0 if needed, then all 18 */
    uint8_t dev_desc[18];
    mem_zero(dev_desc, sizeof(dev_desc));
    uint32_t got = 0u;
    if (speed < 3u) {
        if (!usb_control_xfer(hc, slot_id, 0x80u, 6u, 0x0100u, 0u, 8u, dev_desc, &got) || got < 8u) {
            klog("[RAVYN-USB] xHCI%u port %u speed=%u: device descriptor (8 B) failed cc=%u\n", hc.idx,
                 port_idx + 1u, speed, g_last_ctrl_cc);
            return;
        }
        const uint32_t mps0 = dev_desc[7];
        if ((mps0 == 8u || mps0 == 16u || mps0 == 32u || mps0 == 64u) && mps0 != ep0_mps) {
            mem_zero(hc.in_ctx.nc_va, 512u);
            icc[1] = 0x02u; /* evaluate EP0 */
            ep0[1] = (3u << 1) | (4u << 3) | (mps0 << 16);
            __asm__ volatile("dsb st" ::: "memory");
            if (!submit_cmd(hc, static_cast<uint32_t>(in_dma & 0xFFFFFFFFULL),
                            static_cast<uint32_t>(in_dma >> 32), 0u,
                            (usb::kTrbEvaluateCtx << 10) | (static_cast<uint32_t>(slot_id) << 24), comp)) {
                klog("[RAVYN-USB] xHCI%u port %u: EP0 max packet %u -> %u failed cc=%u\n", hc.idx,
                     port_idx + 1u, ep0_mps, mps0, (comp.status >> 24) & 0xFFu);
                return;
            }
        }
    }
    if (!usb_control_xfer(hc, slot_id, 0x80u, 6u, 0x0100u, 0u, 18u, dev_desc, &got) || got < 14u) {
        klog("[RAVYN-USB] xHCI%u port %u speed=%u: device descriptor failed cc=%u\n", hc.idx, port_idx + 1u,
             speed, g_last_ctrl_cc);
        return;
    }
    const uint16_t vid = static_cast<uint16_t>(dev_desc[8] | (dev_desc[9] << 8));
    const uint16_t pid = static_cast<uint16_t>(dev_desc[10] | (dev_desc[11] << 8));
    klog("[RAVYN-USB] xHCI%u port %u speed=%u slot=%u VID:PID=%04x:%04x class=%u\n",
         hc.idx, port_idx + 1u, speed, slot_id, vid, pid, dev_desc[4]);

    /* 4. GET_DESCRIPTOR (Configuration) */
    uint8_t cfg[1024];
    mem_zero(cfg, sizeof(cfg));
    if (!usb_control_xfer(hc, slot_id, 0x80u, 6u, 0x0200u, 0u, 9u, cfg, &got) || got < 9u) {
        klog("[RAVYN-USB] slot=%u: configuration descriptor failed cc=%u\n", slot_id, g_last_ctrl_cc);
        return;
    }
    uint16_t total_cfg = static_cast<uint16_t>(cfg[2] | (cfg[3] << 8));
    if (total_cfg > sizeof(cfg)) {
        klog("[RAVYN-USB] slot=%u: configuration is %u B, only the first %u B are parsed\n", slot_id,
             total_cfg, static_cast<unsigned>(sizeof(cfg)));
        total_cfg = sizeof(cfg);
    }
    if (!usb_control_xfer(hc, slot_id, 0x80u, 6u, 0x0200u, 0u, total_cfg, cfg, &got)) {
        klog("[RAVYN-USB] slot=%u: full configuration descriptor failed cc=%u\n", slot_id, g_last_ctrl_cc);
        return;
    }
    const uint8_t cfg_val = cfg[5];

    /* 5. SET_CONFIGURATION */
    if (!usb_control_xfer(hc, slot_id, 0x00u, 9u, cfg_val, 0u, 0u, nullptr, nullptr)) {
        klog("[RAVYN-USB] slot=%u: SET_CONFIGURATION failed cc=%u\n", slot_id, g_last_ctrl_cc);
        return;
    }

    if (dev_desc[4] == usb::kClassHub) {
        configure_and_scan_hub_locked(hc, slot_id, port_idx, speed, route_str);
    }

    /* 6. Parse interfaces: HID (0x03), Mass Storage BOT (0x08), Hub (0x09), and class diagnostics */
    uint32_t pos = 0u;
    bool in_hid_if = false;
    bool in_msc_if = false;
    uint8_t cur_if_num = 0u;
    uint8_t cur_proto = 0u;
    uint16_t cur_rep_len = 0u;
    uint8_t msc_in_ep = 0u, msc_out_ep = 0u;
    uint16_t msc_in_mps = 512u, msc_out_mps = 512u;
    uint8_t msc_in_burst = 0u, msc_out_burst = 0u;
    uint8_t last_msc_dir = 0u; /* 1=IN, 2=OUT (for following SuperSpeed Endpoint Companion 0x30) */
    uint8_t msc_proto = 0u;
    while (pos + 2u <= got) {
        const uint8_t dlen = cfg[pos];
        const uint8_t dtype = cfg[pos + 1u];
        if (dlen < 2u || pos + dlen > got) break;
        if (dtype == 4u && dlen >= 9u) {
            cur_if_num = cfg[pos + 2u];
            const uint8_t if_cls = cfg[pos + 5u];
            const uint8_t if_sub = cfg[pos + 6u];
            cur_proto = cfg[pos + 7u];
            klog("[RAVYN-USB] xHCI%u slot=%u if#%u class=0x%02x(%s) sub=0x%02x proto=0x%02x\n", hc.idx,
                 slot_id, cur_if_num, if_cls, usb::class_name(if_cls), if_sub, cur_proto);
            in_hid_if = (if_cls == usb::kClassHid);
            in_msc_if = (if_cls == usb::kClassMassStorage && if_sub == usb::kMscSubScsi &&
                         cur_proto == usb::kMscProtoBbb && msc_in_ep == 0u);
            if (in_msc_if) msc_proto = cur_proto;
            if (if_cls == usb::kClassHub && dev_desc[4] != usb::kClassHub) {
                configure_and_scan_hub_locked(hc, slot_id, port_idx, speed, route_str);
            }
            cur_rep_len = 64u;
        } else if (dtype == 0x21u && in_hid_if && dlen >= 9u) {
            cur_rep_len = static_cast<uint16_t>(cfg[pos + 7u] | (cfg[pos + 8u] << 8));
        } else if (dtype == 5u && in_hid_if && dlen >= 7u) {
            const uint8_t ep_addr = cfg[pos + 2u];
            const uint8_t ep_attr = cfg[pos + 3u] & 0x3u;
            const uint16_t ep_mps = static_cast<uint16_t>(cfg[pos + 4u] | (cfg[pos + 5u] << 8)) & 0x7FFu;
            const uint8_t ep_ival = cfg[pos + 6u];
            if ((ep_addr & 0x80u) != 0u && ep_attr == 3u /* Interrupt IN */) {
                /* Allocate HidDeviceCtx slot */
                HidDeviceCtx *h = nullptr;
                for (uint32_t i = 0; i < kMaxHidDevs; ++i) {
                    if (!g_usb->hid[i].active) { h = &g_usb->hid[i]; break; }
                }
                if (!h) break;
                mem_zero(h, sizeof(*h));
                h->hc_idx = hc.idx;
                h->port_num = static_cast<uint8_t>(port_idx + 1u);
                h->slot_id = slot_id;
                h->ep_dci = static_cast<uint8_t>(((ep_addr & 0x0Fu) * 2u) + 1u);
                h->ep_addr = ep_addr;
                h->if_num = cur_if_num;
                h->vid = vid;
                h->pid = pid;
                h->ep_mps = ep_mps ? ep_mps : 8u;
                h->proto = cur_proto;
                h->tr_pcs = 1u;

                /* SET_IDLE(0) & fetch real USB HID Report Descriptor */
                (void)usb_control_xfer(hc, slot_id, 0x21u, 0x0Au, 0u, cur_if_num, 0u, nullptr, nullptr);
                uint16_t want_rep = (cur_rep_len > sizeof(h->report_desc)) ? sizeof(h->report_desc) : cur_rep_len;
                uint32_t rep_got = 0u;
                if (usb_control_xfer(hc, slot_id, 0x81u, 6u, 0x2200u, cur_if_num, want_rep, h->report_desc, &rep_got) &&
                    rep_got >= 16u) {
                    h->report_desc_len = static_cast<uint16_t>(rep_got);
                    if (alloc_dma_page(h->ep_ring) && alloc_dma_page(h->report_buf)) {
                        /* Configure Interrupt-IN endpoint in xHCI */
                        mem_zero(hc.in_ctx.nc_va, 1024u);
                        auto *c_icc  = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + 0u * cs);
                        auto *c_slot = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + 1u * cs);
                        auto *c_ep   = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + (1u + h->ep_dci) * cs);
                        c_icc[1] = 1u | (1u << h->ep_dci);
                        c_slot[0] =
                            (static_cast<uint32_t>(h->ep_dci) << 27) | (speed << 20) | (route_str & 0xFFFFFu);
                        c_slot[1] = ((port_idx + 1u) << 16);
                        c_slot[2] = tt_word;
                        uint32_t xhci_ival = 6u;
                        if (speed >= 3u) {
                            xhci_ival = ep_ival ? (ep_ival - 1u) : 6u;
                        } else {
                            const uint32_t frames = ep_ival ? (static_cast<uint32_t>(ep_ival) * 8u) : 64u;
                            xhci_ival = 3u;
                            while (xhci_ival < 10u && (2u << xhci_ival) <= frames)
                                ++xhci_ival;
                        }
                        const uint64_t tr_dma = to_rp1_dma(h->ep_ring.pa);
                        c_ep[0] = (xhci_ival << 16);
                        c_ep[1] = (3u << 1) | (7u << 3) /* Interrupt IN */ | (static_cast<uint32_t>(h->ep_mps) << 16);
                        c_ep[2] = static_cast<uint32_t>(tr_dma & 0xFFFFFFFFULL) | 1u;
                        c_ep[3] = static_cast<uint32_t>(tr_dma >> 32);
                        c_ep[4] = static_cast<uint32_t>(h->ep_mps) | (static_cast<uint32_t>(h->ep_mps) << 16);
                        __asm__ volatile("dsb st" ::: "memory");

                        if (submit_cmd(hc, static_cast<uint32_t>(in_dma & 0xFFFFFFFFULL),
                                       static_cast<uint32_t>(in_dma >> 32), 0u,
                                       (kTrbConfigEp << 10) | (static_cast<uint32_t>(slot_id) << 24), comp)) {
                            h->report_md = kpi_IOMemoryDescriptor_withPhysicalAddress(
                                h->report_buf.pa, h->ep_mps, kIODirectionInOut);
                            if (h->report_md && publish_iohid_device(*h)) {
                                h->active = true;
                                arm_hid_intr_in(hc, *h);
                            }
                        } else {
                            klog("[RAVYN-USB] xHCI%u slot=%u if#%u: HID CONFIGURE_ENDPOINT failed cc=%u\n",
                                 hc.idx, slot_id, cur_if_num, (comp.status >> 24) & 0xFFu);
                        }
                    }
                }
                if (!h->active) {
                    klog("[RAVYN-USB] xHCI%u slot=%u if#%u: HID not published (repDesc=%uB)\n", hc.idx,
                         slot_id, cur_if_num, rep_got);
                }
                in_hid_if = false;
            }
        } else if (dtype == 5u && in_msc_if && dlen >= 7u) {
            const uint8_t ep_addr = cfg[pos + 2u];
            const uint8_t ep_attr = cfg[pos + 3u] & 0x3u;
            const uint16_t ep_mps = static_cast<uint16_t>(cfg[pos + 4u] | (cfg[pos + 5u] << 8)) & 0x7FFu;
            last_msc_dir = 0u;
            if (ep_attr == 2u) {
                if ((ep_addr & 0x80u) != 0u) {
                    msc_in_ep = ep_addr;
                    msc_in_mps = ep_mps ? ep_mps : 512u;
                    last_msc_dir = 1u;
                } else {
                    msc_out_ep = ep_addr;
                    msc_out_mps = ep_mps ? ep_mps : 512u;
                    last_msc_dir = 2u;
                }
            }
        } else if (dtype == 0x30u && in_msc_if && dlen >= 6u && last_msc_dir != 0u) {
            const uint8_t burst = cfg[pos + 2u] & 0x0Fu;
            if (last_msc_dir == 1u)
                msc_in_burst = burst;
            else if (last_msc_dir == 2u)
                msc_out_burst = burst;
            last_msc_dir = 0u;
        }
        pos += dlen;
    }

    if (msc_in_ep != 0u && msc_out_ep != 0u) {
        BulkTransportCtx *b = nullptr;
        for (uint32_t i = 0; i < kMaxBulkDevs; ++i) {
            if (!g_usb->bulk[i].active) {
                b = &g_usb->bulk[i];
                break;
            }
        }
        if (b && alloc_dma_page(b->in_ring) && alloc_dma_page(b->out_ring) &&
            alloc_dma_buffer(b->xfer_buf, kMaxBulkXferBytes)) {
            b->hc_idx = hc.idx;
            b->slot_id = slot_id;
            b->in_ep_addr = msc_in_ep;
            b->out_ep_addr = msc_out_ep;
            b->in_dci = static_cast<uint8_t>(((msc_in_ep & 0x0Fu) * 2u) + 1u);
            b->out_dci = static_cast<uint8_t>((msc_out_ep & 0x0Fu) * 2u);
            b->in_mps = msc_in_mps;
            b->out_mps = msc_out_mps;
            b->in_enq = 0u;
            b->out_enq = 0u;
            b->in_pcs = 1u;
            b->out_pcs = 1u;

            const uint8_t max_dci = (b->in_dci > b->out_dci) ? b->in_dci : b->out_dci;
            mem_zero(hc.in_ctx.nc_va, 2048u);
            auto *c_icc = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + 0u * cs);
            auto *c_slot = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + 1u * cs);
            auto *c_in = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + (1u + b->in_dci) * cs);
            auto *c_out = reinterpret_cast<volatile uint32_t *>(hc.in_ctx.nc_va + (1u + b->out_dci) * cs);
            c_icc[1] = 1u | (1u << b->in_dci) | (1u << b->out_dci);
            c_slot[0] = (static_cast<uint32_t>(max_dci) << 27) | (speed << 20) | (route_str & 0xFFFFFu);
            c_slot[1] = ((port_idx + 1u) << 16);
            c_slot[2] = tt_word;
            const uint64_t in_r = to_rp1_dma(b->in_ring.pa);
            const uint64_t out_r = to_rp1_dma(b->out_ring.pa);
            c_in[1] = (3u << 1) | (6u << 3) | (static_cast<uint32_t>(msc_in_burst) << 8) |
                      (static_cast<uint32_t>(msc_in_mps) << 16);
            c_in[2] = static_cast<uint32_t>(in_r & 0xFFFFFFFFULL) | 1u;
            c_in[3] = static_cast<uint32_t>(in_r >> 32);
            c_in[4] = 3072u; /* xHCI 1.1 §4.14.1.1 recommended Bulk Average TRB Length */
            c_out[1] = (3u << 1) | (2u << 3) | (static_cast<uint32_t>(msc_out_burst) << 8) |
                       (static_cast<uint32_t>(msc_out_mps) << 16);
            c_out[2] = static_cast<uint32_t>(out_r & 0xFFFFFFFFULL) | 1u;
            c_out[3] = static_cast<uint32_t>(out_r >> 32);
            c_out[4] = 3072u;
            __asm__ volatile("dsb st" ::: "memory");

            if (submit_cmd(hc, static_cast<uint32_t>(in_dma & 0xFFFFFFFFULL),
                           static_cast<uint32_t>(in_dma >> 32), 0u,
                           (kTrbConfigEp << 10) | (static_cast<uint32_t>(slot_id) << 24), comp)) {
                b->active = true;
                usb_stor::BulkDeviceConfig scfg{};
                scfg.transport_ctx = b;
                scfg.bulk_xfer = xhci_bulk_xfer;
                scfg.recover_stall = xhci_recover_bulk_stall;
                scfg.vid = vid;
                scfg.pid = pid;
                scfg.max_xfer_bytes = b->xfer_buf.size;
                scfg.hc_idx = hc.idx;
                scfg.slot_id = slot_id;
                scfg.proto = msc_proto;
                scfg.is_superspeed = (speed >= 4u);
                /* Unlock hc.lock across attach_bot_device because SCSI INQUIRY calls xhci_bulk_xfer() */
                kpi_IOLockUnlock(hc.lock);
                const bool attached = usb_stor::attach_bot_device(scfg);
                kpi_IOLockLock(hc.lock);
                if (!attached) {
                    b->active = false;
                    free_dma_page(b->in_ring);
                    free_dma_page(b->out_ring);
                    free_dma_buffer(b->xfer_buf);
                }
            } else {
                free_dma_page(b->in_ring);
                free_dma_page(b->out_ring);
                free_dma_buffer(b->xfer_buf);
            }
        } else if (b) {
            free_dma_page(b->in_ring);
            free_dma_page(b->out_ring);
            free_dma_buffer(b->xfer_buf);
        }
    }
}

void xhci_worker_thread(void *) {
    klog("[RAVYN-USB] worker start hc0=%u hc1=%u\n", g_usb->hc[0].online ? 1u : 0u,
         g_usb->hc[1].online ? 1u : 0u);
    uint32_t tick = 0u;
    for (;;) {
        bool any_event = false;
        for (uint32_t c = 0; c < kNumControllers; ++c) {
            XhciController &hc = g_usb->hc[c];
            if (!hc.online) continue;

            /* 1. Drain events and run endpoint recovery while holding hc.lock. */
            {
                platform::ScopedIoLock guard(hc.lock);
                Trb ev{};
                while (poll_event(hc, ev)) {
                    const uint32_t etype = (ev.ctrl >> 10) & 0x3Fu;
                    if (etype == kTrbXferEvt) {
                        dispatch_hid_xfer_event_locked(hc, ev);
                        any_event = true;
                    }
                }
                recover_hid_eps_locked(hc);
                send_hid_output_reports_locked(hc);
            }

            /* 2. Deliver completed HID reports outside hc.lock, then re-arm under it. */
            for (uint32_t i = 0; i < kMaxHidDevs; ++i) {
                HidDeviceCtx &h = g_usb->hid[i];
                if (!h.pending_report || h.hc_idx != hc.idx) continue;
                h.pending_report = false;
                if (h.active && h.iohid_obj && h.report_md) {
                    __asm__ volatile("dsb ld" ::: "memory");
                    (void)kpi_IOHIDDevice_handleReport(h.iohid_obj, h.report_md, 0u, 0u);
                }
                platform::ScopedIoLock guard(hc.lock);
                if (h.active && h.hc_idx == hc.idx) arm_hid_intr_in(hc, h);
            }

            /* 3. Periodic hot-plug port scan (~250ms). */
            {
                platform::ScopedIoLock guard(hc.lock);
                if ((tick & 63u) == 0u) {
                    for (uint32_t p = 0; p < hc.max_ports && p < 16u; ++p) {
                        const uint32_t psc = op_rd32(hc, kOpPortScBase + p * 0x10u);
                        if (psc != hc.last_portsc[p]) {
                            klog("[RAVYN-USB] xHCI%u port %u PORTSC %08x -> %08x\n", hc.idx, p + 1u,
                                 hc.last_portsc[p], psc);
                            hc.last_portsc[p] = psc;
                        }
                        const bool conn = (psc & 1u) != 0u;
                        if (conn && !hc.port_enumerated[p]) {
                            hc.port_enumerated[p] = 1u;
                            enumerate_port_locked(hc, p);
                        } else if (!conn && hc.port_enumerated[p]) {
                            hc.port_enumerated[p] = 0u;
                            teardown_port_slot_locked(hc, p);
                        }
                    }
                }
            }
        }

        /* 4. Run deferred IOHIDDevice termination and release its DMA resources outside hc.lock. */
        while (g_usb->pending_hid_count > 0u) {
            PendingHidCleanup pending = g_usb->pending_hid[--g_usb->pending_hid_count];
            if (pending.iohid_obj) {
                kpi_IOService_terminate(static_cast<IOService *>(pending.iohid_obj), 0u);
            }
            if (pending.report_md) {
                kpi_OSObject_release(reinterpret_cast<const OSObject *>(pending.report_md));
            }
            free_dma_page(pending.ep_ring);
            free_dma_page(pending.report_buf);
        }

        tick++;
        kpi_IOSleep(any_event ? 1u : 4u);
    }
}

bool init_controller(XhciController &hc, uint8_t idx, uint64_t phys) noexcept {
    hc.idx = idx;
    hc.lock = kpi_IOLockAlloc();
    if (!hc.lock) return false;
    if (!hc.mmio.map(phys, 0x10000u)) return false;

    const uint32_t cap0 = hc.mmio.rd32(kCapLength);
    const uint32_t caplen = cap0 & 0xFFu;
    const uint32_t hciv = (cap0 >> 16) & 0xFFFFu;
    if (caplen < 0x20u || caplen > 0x80u || hciv == 0xFFFFu || hciv == 0u) {
        klog("[RAVYN-USB] xHCI%u @ 0x%llx not responsive (cap0=0x%08x)\n",
             idx, static_cast<unsigned long long>(phys), cap0);
        return false;
    }

    /* Configure Synopsys DWC3 global registers (rp1.dtsi: host mode + axi-pipe-limit=8) */
    const uint32_t snpsid = hc.mmio.rd32(kDwc3Gsnpsid);
    if ((snpsid >> 16) == 0x5533u || (snpsid >> 16) == 0x3331u) {
        uint32_t gctl = hc.mmio.rd32(kDwc3Gctl);
        gctl = (gctl & ~(3u << 12)) | (1u << 12); /* PRTCAPDIR = Host */
        hc.mmio.wr32(kDwc3Gctl, gctl);
        hc.mmio.wr32(kDwc3Gsbuscfg0, (hc.mmio.rd32(kDwc3Gsbuscfg0) & ~0xFFu) | 0x0Eu);
        hc.mmio.wr32(kDwc3Gsbuscfg1, (hc.mmio.rd32(kDwc3Gsbuscfg1) & ~0xF00u) | (8u << 8));
    }

    const uint32_t hcs1 = hc.mmio.rd32(kCapHcsParams1);
    const uint32_t hcs2 = hc.mmio.rd32(kCapHcsParams2);
    const uint32_t hcc1 = hc.mmio.rd32(kCapHccParams1);
    hc.op_off = caplen;
    hc.db_off = hc.mmio.rd32(kCapDboff) & ~3u;
    hc.rt_off = hc.mmio.rd32(kCapRtsoff) & ~0x1Fu;
    hc.max_slots = hcs1 & 0xFFu;
    if (hc.max_slots > kMaxSlotsPerHc) hc.max_slots = kMaxSlotsPerHc;
    hc.max_ports = (hcs1 >> 24) & 0xFFu;
    hc.ctx_size = ((hcc1 & (1u << 2)) != 0u) ? 64u : 32u;
    const uint32_t max_sp = (((hcs2 >> 21) & 0x1Fu) << 5) | ((hcs2 >> 27) & 0x1Fu);

    /* Halt & Reset xHCI cleanly */
    op_wr32(hc, kOpUsbCmd, op_rd32(hc, kOpUsbCmd) & ~1u);
    for (uint32_t i = 0; i < 200u && (op_rd32(hc, kOpUsbSts) & 1u) == 0u; ++i) udelay(100u);
    op_wr32(hc, kOpUsbCmd, 1u << 1 /* HCRST */);
    for (uint32_t i = 0; i < 500u; ++i) {
        if ((op_rd32(hc, kOpUsbCmd) & (1u << 1)) == 0u &&
            (op_rd32(hc, kOpUsbSts) & (1u << 11)) == 0u) break;
        udelay(1000u);
    }

    /* Allocate uncached DMA rings & device tables */
    if (!alloc_dma_page(hc.dcbaa) || !alloc_dma_page(hc.cmd_ring) ||
        !alloc_dma_page(hc.evt_ring) || !alloc_dma_page(hc.erst) ||
        !alloc_dma_page(hc.in_ctx) || !alloc_dma_page(hc.ctrl_buf)) {
        return false;
    }

    /* Allocate xHCI scratchpad buffers if controller requires them */
    if (max_sp > 0u && max_sp <= 8u) {
        if (!alloc_dma_page(hc.scratch_arr)) return false;
        auto *sp_arr = reinterpret_cast<volatile uint64_t *>(hc.scratch_arr.nc_va);
        for (uint32_t i = 0; i < max_sp; ++i) {
            if (!alloc_dma_page(hc.scratch_bufs[i])) return false;
            sp_arr[i] = to_rp1_dma(hc.scratch_bufs[i].pa);
        }
        auto *dcbaa = reinterpret_cast<volatile uint64_t *>(hc.dcbaa.nc_va);
        dcbaa[0] = to_rp1_dma(hc.scratch_arr.pa);
    }

    /* Program CONFIG, DCBAAP, CRCR, ERST, ERDP */
    op_wr32(hc, kOpConfig, hc.max_slots);
    const uint64_t dcbaa_dma = to_rp1_dma(hc.dcbaa.pa);
    op_wr32(hc, kOpDcbaapLo, static_cast<uint32_t>(dcbaa_dma & 0xFFFFFFFFULL));
    op_wr32(hc, kOpDcbaapHi, static_cast<uint32_t>(dcbaa_dma >> 32));

    hc.cmd_enq = 0u;
    hc.cmd_pcs = 1u;
    const uint64_t cmd_dma = to_rp1_dma(hc.cmd_ring.pa);
    op_wr32(hc, kOpCrcrLo, static_cast<uint32_t>(cmd_dma & 0xFFFFFFFFULL) | 1u /* RCS */);
    op_wr32(hc, kOpCrcrHi, static_cast<uint32_t>(cmd_dma >> 32));

    hc.evt_deq = 0u;
    hc.evt_ccs = 1u;
    const uint64_t evt_dma = to_rp1_dma(hc.evt_ring.pa);
    auto *erst = reinterpret_cast<ErstEntry *>(hc.erst.nc_va);
    erst[0].base_lo = static_cast<uint32_t>(evt_dma & 0xFFFFFFFFULL);
    erst[0].base_hi = static_cast<uint32_t>(evt_dma >> 32);
    erst[0].size = kRingTrbs;
    erst[0].rsvd = 0u;
    __asm__ volatile("dsb st" ::: "memory");

    const uint64_t erst_dma = to_rp1_dma(hc.erst.pa);
    ir_wr32(hc, kIrErstSz, 1u);
    ir_wr32(hc, kIrErdpLo, static_cast<uint32_t>(evt_dma & 0xFFFFFFFFULL));
    ir_wr32(hc, kIrErdpHi, static_cast<uint32_t>(evt_dma >> 32));
    ir_wr32(hc, kIrErstBaLo, static_cast<uint32_t>(erst_dma & 0xFFFFFFFFULL));
    ir_wr32(hc, kIrErstBaHi, static_cast<uint32_t>(erst_dma >> 32));
    ir_wr32(hc, kIrImod, 0x000001F4u);
    ir_wr32(hc, kIrIman, 2u /* IE */);

    /* Start xHCI host controller & power on all root-hub ports */
    op_wr32(hc, kOpUsbCmd, 1u /* RS */ | (1u << 2) /* INTE */);
    for (uint32_t i = 0; i < 1000u && (op_rd32(hc, kOpUsbSts) & 1u) != 0u; ++i)
        udelay(100u);

    uint32_t conn_mask = 0u;
    for (uint32_t p = 0; p < hc.max_ports && p < 16u; ++p) {
        uint32_t psc = op_rd32(hc, kOpPortScBase + p * 0x10u);
        if ((psc & (1u << 9)) == 0u) {
            op_wr32(hc, kOpPortScBase + p * 0x10u, (psc & 0x0E01C3E0u) | (1u << 9));
            psc = op_rd32(hc, kOpPortScBase + p * 0x10u);
        }
        hc.last_portsc[p] = psc;
        if ((psc & 1u) != 0u) conn_mask |= (1u << p);
    }

    const uint32_t sts = op_rd32(hc, kOpUsbSts);
    hc.online = ((sts & 1u) == 0u);
    klog("[RAVYN-USB] xHCI%u ONLINE! @ 0x%llx DWC3=0x%08x xHCI=0x%04x ports=%u slots=%u ctx=%uB sp=%u "
         "conn=0x%x online=%u sts=0x%x\n",
         idx, static_cast<unsigned long long>(phys), snpsid, hciv, hc.max_ports, hc.max_slots, hc.ctx_size,
         max_sp, conn_mask, hc.online ? 1u : 0u, sts);
    return hc.online;
}

} // namespace

bool register_usb() noexcept {
    if (g_usb) return true;
    g_usb = static_cast<UsbDriverState *>(kpi_IOMallocData(sizeof(UsbDriverState)));
    if (!g_usb) return false;
    mem_zero(g_usb, sizeof(UsbDriverState));

    const uint64_t rp1_bar1 = ravyn::eth::rp1_bar1_phys();
    const bool ok0 = init_controller(g_usb->hc[0], 0u, rp1_bar1 + 0x200000ULL);
    const bool ok1 = init_controller(g_usb->hc[1], 1u, rp1_bar1 + 0x300000ULL);
    if (!ok0 && !ok1) {
        klog("[RAVYN-USB] No RP1 xHCI controllers active -> skipping\n");
        return false;
    }

    void *worker = kpi_IOCreateThread(xhci_worker_thread, nullptr);
    klog("[RAVYN-USB] worker thread=%p\n", worker);
    return true;
}

}  // namespace ravyn::xhci
