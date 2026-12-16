/* Pi 5 power button (J2 / on-board) as a HID Consumer Control "Power" key. macOS handles it like a
 * keyboard power key: holding it ~2 s shows the shut-down dialog; a short tap does nothing.
 *
 * Pin: bcm2712-rpi-5-b.dts `pwr_button` = gio (0x10_7d50_8500) bank 0 pin 20, GPIO_ACTIVE_LOW,
 * pinctrl bias-pull-up, 50 ms debounce. The PMIC's long-press hard power-off does not involve
 * this pin and is unaffected. gio's interrupt is not used: it is shared through main_irq, which
 * nothing here owns, so the pin is polled.
 */

#include "pwrbtn_bcm2712.hpp"
#include "vc_mailbox.hpp"
#include "vma2_kpi.hpp"

namespace ravyn::pwrbtn {

namespace {

inline constexpr uint64_t kPinctrlPhys = 0x107d504100ULL;
inline constexpr uint64_t kGioPhys = 0x107d508500ULL;

/* gpio-brcmstb.c bank 0; IODIR 1 = input */
inline constexpr uint32_t kGioData = 0x04u;
inline constexpr uint32_t kGioIoDir = 0x08u;
inline constexpr uint32_t kPwrBit = (1u << 20);

/* pinctrl-bcm2712.c GPIO_REGS(20, mux_reg, mux_field, pad_reg, pad_field); fsel 0 = GPIO, pull 2 = up */
struct PinRegs {
    uint32_t mux_reg, mux_field, pad_reg, pad_field;
};
inline constexpr PinRegs kGpio20C0{2u, 4u, 8u, 12u};
inline constexpr PinRegs kGpio20D0{1u, 4u, 5u, 2u};
inline constexpr uint32_t kPullUp = 2u;

inline constexpr uint32_t kPollMs = 10u;
inline constexpr uint32_t kDebounceSamples = 5u; /* 50 ms, matching the DTS debounce-interval */

inline constexpr uint32_t kInstanceSz = 0x400u; /* same IOHIDDevice instance size as xhci_rp1.cpp */
inline constexpr uint32_t kProviderSz = 0x180u;

/* Consumer Control application collection with one bit: Power (0x0C/0x30), 7 bits padding */
inline constexpr uint8_t kReportDesc[] = {
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95,
    0x01, 0x09, 0x30, 0x81, 0x02, 0x75, 0x07, 0x95, 0x01, 0x81, 0x01, 0xC0,
};

struct State {
    MmioRegion gio;
    CustomMetaClass prov_meta;
    CustomMetaClass hid_meta;
    IOBufferMemoryDescriptor *report_md;
    uint8_t *report;
    void *hid_obj;
};

State *g_st = nullptr;

const OSMetaClass *prov_getMetaClass(const void *) noexcept {
    return g_st->prov_meta.as_meta();
}
const OSMetaClass *hid_getMetaClass(const void *) noexcept {
    return g_st->hid_meta.as_meta();
}
OSObject *alloc_null(const OSMetaClass *) noexcept {
    return nullptr;
}
void dtor_noop(void *) noexcept {}

OSObject *hid_newTransportString(const void *) noexcept {
    return kpi_OSString_withCString("Built-In");
}
OSObject *hid_newManufacturerString(const void *) noexcept {
    return kpi_OSString_withCString("Raspberry Pi");
}
OSObject *hid_newProductString(const void *) noexcept {
    return kpi_OSString_withCString("Pi 5 Power Button");
}
OSObject *hid_newVendorIDNumber(const void *) noexcept {
    return kpi_OSNumber_withNumber(0u, 32u);
}
OSObject *hid_newProductIDNumber(const void *) noexcept {
    return kpi_OSNumber_withNumber(0u, 32u);
}
OSObject *hid_newPrimaryUsagePageNumber(const void *) noexcept {
    return kpi_OSNumber_withNumber(0x0Cu, 32u);
}
OSObject *hid_newPrimaryUsageNumber(const void *) noexcept {
    return kpi_OSNumber_withNumber(0x01u, 32u);
}

IOReturn hid_newReportDescriptor(const void *, IOMemoryDescriptor **out_desc) noexcept {
    if (!out_desc) return kIOReturnBadArgument;
    IOBufferMemoryDescriptor *bmd =
        kpi_IOBufferMemoryDescriptor_withOptions(kIODirectionInOut, sizeof(kReportDesc), 1u);
    if (!bmd) return kIOReturnNoMemory;
    void *dst = kpi_IOBufferMemoryDescriptor_getBytesNoCopy(bmd);
    if (!dst) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(bmd));
        return kIOReturnNoMemory;
    }
    mem_copy(dst, kReportDesc, sizeof(kReportDesc));
    *out_desc = reinterpret_cast<IOMemoryDescriptor *>(bmd);
    return kIOReturnSuccess;
}

void configure_pin() noexcept {
    MmioRegion pinctrl;
    if (pinctrl.map(kPinctrlPhys, 0x1000u)) {
        /* Board revision low nibble: 0 = C0, >= 1 = D0 (same test as sdio_bcm2712.cpp) */
        mbox::Telemetry tel{};
        mbox::query_telemetry(tel);
        const PinRegs &r = ((tel.board_rev & 0xFu) >= 1u) ? kGpio20D0 : kGpio20C0;
        const uint32_t mux_off = r.mux_reg * 4u, mux_sh = r.mux_field * 4u;
        pinctrl.wr32(mux_off, pinctrl.rd32(mux_off) & ~(0xFu << mux_sh));
        const uint32_t pad_off = r.pad_reg * 4u, pad_sh = r.pad_field * 2u;
        pinctrl.wr32(pad_off, (pinctrl.rd32(pad_off) & ~(0x3u << pad_sh)) | (kPullUp << pad_sh));
    } else {
        klog("[RAVYN-PWRBTN] warning: pinctrl map failed, relying on firmware pull-up\n");
    }
    /* Runs after sdio's boot-time gio writes; nothing writes gio bank 0 afterwards */
    g_st->gio.wr32(kGioIoDir, g_st->gio.rd32(kGioIoDir) | kPwrBit);
}

bool publish_hid() noexcept {
    IOService *resources = kpi_IOService_getResourceService();
    if (!resources) return false;

    void *mod = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    const bool ok1 =
        g_st->prov_meta.init("RavynPi5PowerButtonHost", &kpi_gMetaClass_IOService, kProviderSz, alloc_null);
    const bool ok2 =
        g_st->hid_meta.init("RavynPi5PowerButton", &kpi_gMetaClass_IOHIDDevice, kInstanceSz, alloc_null);
    if (mod) kpi_OSMetaClass_postModLoad(mod);
    if (!ok1 || !ok2) return false;

    uint64_t *prov_vptr = clone_vtable(kpi_vtable_IOService, kpi::kVtableSlotsIOService);
    uint64_t *hid_vptr = clone_vtable(kpi_vtable_IOHIDDevice, kpi::kVtableSlotsIOHIDDevice);
    void *prov_mem = kpi_IOMallocData(kProviderSz);
    void *obj = kpi_IOMallocData(kInstanceSz);
    if (!prov_vptr || !hid_vptr || !prov_mem || !obj) return false;

    mem_zero(prov_mem, kProviderSz);
    set_vslot(prov_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(prov_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(prov_vptr, kpi::kSlotGetMetaClass, prov_getMetaClass);
    auto *prov = static_cast<IOService *>(prov_mem);
    kpi_IOService_ctor(prov, g_st->prov_meta.as_meta());
    install_vptr(prov, prov_vptr);
    kpi_OSMetaClass_instanceConstructed(g_st->prov_meta.as_meta());
    if (!kpi_IOService_init(prov, nullptr)) return false;
    kpi_IORegistryEntry_setName(prov, "RavynPi5PowerButtonHost", nullptr);
    kpi_IORegistryEntry_setPropStr(prov, "IOClass", "RavynPi5PowerButtonHost");
    if (!kpi_IOService_attach(prov, resources)) return false;
    kpi_IOService_start(prov, resources);
    kpi_IOService_registerService(prov, 0u);

    set_vslot(hid_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(hid_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(hid_vptr, kpi::kSlotGetMetaClass, hid_getMetaClass);
    set_vslot(hid_vptr, kpi::kSlotHidNewTransportString, hid_newTransportString);
    set_vslot(hid_vptr, kpi::kSlotHidNewManufacturerString, hid_newManufacturerString);
    set_vslot(hid_vptr, kpi::kSlotHidNewProductString, hid_newProductString);
    set_vslot(hid_vptr, kpi::kSlotHidNewVendorIDNumber, hid_newVendorIDNumber);
    set_vslot(hid_vptr, kpi::kSlotHidNewProductIDNumber, hid_newProductIDNumber);
    set_vslot(hid_vptr, kpi::kSlotHidNewPrimaryUsageNumber, hid_newPrimaryUsageNumber);
    set_vslot(hid_vptr, kpi::kSlotHidNewPrimaryUsagePageNumber, hid_newPrimaryUsagePageNumber);
    set_vslot(hid_vptr, kpi::kSlotHidNewReportDescriptor, hid_newReportDescriptor);

    mem_zero(obj, kInstanceSz);
    kpi_IOHIDDevice_ctor(obj, g_st->hid_meta.as_meta());
    install_vptr(obj, hid_vptr);
    kpi_OSMetaClass_instanceConstructed(g_st->hid_meta.as_meta());
    if (!kpi_IOHIDDevice_init(obj, nullptr)) return false;
    auto *svc = static_cast<IOService *>(obj);
    kpi_IORegistryEntry_setName(svc, "RavynPi5PowerButton", nullptr);
    kpi_IORegistryEntry_setPropStr(svc, "IOClass", "RavynPi5PowerButton");
    kpi_IORegistryEntry_setPropU64(svc, "PrimaryUsagePage", 0x0Cu, 32u);
    kpi_IORegistryEntry_setPropU64(svc, "PrimaryUsage", 0x01u, 32u);
    /* Matches what the USB keyboards publish; HID event driver personalities key on it */
    kpi_IORegistryEntry_setPropStr(svc, "HIDDefaultBehavior", "");
    if (!kpi_IOService_attach(svc, prov)) return false;
    if (!kpi_IOHIDDevice_start(obj, prov)) return false;
    kpi_IOService_registerService(svc, 0u);
    g_st->hid_obj = obj;
    return true;
}

void send(bool pressed) noexcept {
    *g_st->report = pressed ? 1u : 0u;
    __asm__ volatile("dmb ish" ::: "memory");
    const IOReturn ret = kpi_IOHIDDevice_handleReport(
        g_st->hid_obj, reinterpret_cast<IOMemoryDescriptor *>(g_st->report_md), 0u, 0u);
    klog("[RAVYN-PWRBTN] %s (handleReport=0x%x)\n", pressed ? "pressed" : "released", ret);
}

void poll_thread(void *) noexcept {
    bool reported = false; /* last state sent to HID; starts released */
    uint32_t stable = 0u;
    for (;;) {
        kpi_IOSleep(kPollMs);
        const bool pressed = (g_st->gio.rd32(kGioData) & kPwrBit) == 0u;
        if (pressed == reported) {
            stable = 0u;
            continue;
        }
        if (++stable < kDebounceSamples) continue;
        stable = 0u;
        reported = pressed;
        send(pressed);
    }
}

} // namespace

bool register_power_button() noexcept {
    g_st = static_cast<State *>(kpi_IOMallocData(sizeof(State)));
    if (!g_st) return false;
    mem_zero(g_st, sizeof(State));
    if (!g_st->gio.map(kGioPhys, 0x40u)) {
        klog("[RAVYN-PWRBTN] failed to map gio @ 0x%llx\n", kGioPhys);
        return false;
    }
    configure_pin();
    const bool level = (g_st->gio.rd32(kGioData) & kPwrBit) != 0u;
    klog("[RAVYN-PWRBTN] gpio20 level at init=%u (1 = released)\n", level ? 1u : 0u);

    g_st->report_md = kpi_IOBufferMemoryDescriptor_withOptions(kIODirectionInOut, 1u, 1u);
    if (!g_st->report_md) return false;
    g_st->report = static_cast<uint8_t *>(kpi_IOBufferMemoryDescriptor_getBytesNoCopy(g_st->report_md));
    if (!g_st->report) return false;
    *g_st->report = 0u;

    if (!publish_hid()) {
        klog("[RAVYN-PWRBTN] IOHIDDevice publish failed\n");
        return false;
    }
    kpi_IOCreateThread(poll_thread, nullptr);
    klog("[RAVYN-PWRBTN] Published Consumer Control power key (gio bank 0 pin 20, active-low)\n");
    return true;
}

} // namespace ravyn::pwrbtn
