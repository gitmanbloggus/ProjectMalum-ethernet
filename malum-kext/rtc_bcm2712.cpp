/*
 * Project Malum — Raspberry Pi 5 DA9091 PMIC Hardware RTC Driver (IORTC)
 *
 * Bridges XNU's native IORTC subsystem (`AppleVirtualPlatformARMPE` -> `PEGetGMTTimeOfDay` /
 * `PESetGMTTimeOfDay`) to the Raspberry Pi 5 DA9091 PMIC RTC exposed via VideoCore Property
 * Mailbox tags `0x00030087` (GET_RTC_REG) and `0x00038087` (SET_RTC_REG).
 */

#include "rtc_bcm2712.hpp"
#include "rtc_policy.hpp"
#include "vc_mailbox.hpp"
#include "vma2_kpi.hpp"

namespace ravyn::rtc {

namespace {

inline constexpr uint32_t kRtcInstanceSize = 0x200u;
/* kIOServiceRequired: terminate even if the virtual RTC is held open. Asynchronous on purpose: a
 * synchronous terminate could block early boot until every client of the old RTC closes it. */
inline constexpr IOOptionBits kTerminateRequired = 0x1u;

CustomMetaClass g_rtc_meta{};
uint64_t *g_rtc_vptr = nullptr;
IOService *g_rtc_svc = nullptr;
IOService *g_retired_rtcs[8] = {};
uint32_t g_retired_rtc_count = 0u;
bool g_ready = false;
bool g_logged_read = false;

/* Battery-less boards: the DA9091 counts from power-on and holds no date, so RTC_TIME reads 1970
 * plus uptime (seen on a Pi 5 without the RTC cell by the DarwinTV bench under Linux rpi-rtc).
 * Publishing that would start macOS in 1970: certificate checks fail until timed fixes the clock.
 * Below this floor (2026-12-01 00:00 UTC, before any Malum build) we report the floor instead, so
 * the calendar starts close and timed/NTP corrects it; RTCPlausible=0 in the registry says which. */
inline constexpr uint32_t kRtcFloorEpoch = 1796083200u;
/* Voltage is a boot snapshot. A later calendar correction can change plausibility. */
uint32_t g_bbat_uv = 0, g_min_uv = 0;
bool g_bbat_ok = false;

Battery publish_epoch(IOService *svc, uint32_t epoch) noexcept {
    const bool plausible = epoch >= kRtcFloorEpoch;
    const Battery battery = battery_state(plausible, g_bbat_uv, g_min_uv, g_bbat_ok);
    kpi_IORegistryEntry_setPropU64(svc, "RTCEpochSeconds", epoch, 64u);
    kpi_IORegistryEntry_setPropU64(svc, "RTCPlausible", plausible, 32u);
    kpi_IORegistryEntry_setPropU64(svc, "RTCBatteryLowValid", battery != Battery::Unknown, 32u);
    if (battery != Battery::Unknown)
        kpi_IORegistryEntry_setPropU64(svc, "RTCBatteryLow", battery == Battery::Low, 32u);
    return battery;
}

/* Linux drivers/rtc/rtc-rpi.c clears pending by writing 1. Preserve the
 * wake evidence separately from the post-clear reading. Only called at init. */
void clear_pending(IOService *svc) noexcept {
    uint32_t pending;
    if (!mbox::get_rtc_reg(mbox::kRtcRegAlarmPending, &pending)) {
        klog("[PI5-RTC] alarm pending unreadable, skipping clear\n");
        return;
    }
    kpi_IORegistryEntry_setPropU64(svc, "RTCAlarmPendingAtBoot", pending, 32u);
    const bool ok = mbox::set_rtc_reg(mbox::kRtcRegAlarmPending, 1u);
    uint32_t after;
    if (!mbox::get_rtc_reg(mbox::kRtcRegAlarmPending, &after)) {
        klog("[PI5-RTC] alarm pending=%u clear=%s readback failed\n", pending, ok ? "sent" : "failed");
        return;
    }
    kpi_IORegistryEntry_setPropU64(svc, "RTCAlarmPending", after, 32u);
    klog("[PI5-RTC] alarm pending=%u clear=%s readback=%u\n", pending, ok && !after ? "ok" : "failed", after);
}

const OSMetaClass *rtc_getMetaClass(const void *) noexcept {
    return g_rtc_meta.as_meta();
}
OSObject *rtc_alloc(const OSMetaClass *) noexcept {
    return nullptr;
}
void rtc_dtor_noop(void *) noexcept {}

long rtc_getGMTTimeOfDay(void *) noexcept {
    uint32_t epoch = 0u;
    if (!read_epoch(epoch)) return 0L;
    return static_cast<long>(epoch);
}

void rtc_setGMTTimeOfDay(void *, long secs) noexcept {
    if (secs < 0L || static_cast<uint64_t>(secs) > 0xFFFFFFFFULL) return;
    const uint32_t epoch = static_cast<uint32_t>(secs);
    const bool ok = write_epoch(epoch);
    klog("[PI5-RTC] setGMTTimeOfDay(%u) -> %s\n", epoch, ok ? "OK" : "FAIL");
}

void rtc_getUTCTimeOfDay(void *, unsigned long *secs, unsigned int *microsecs) noexcept {
    uint32_t epoch = 0u;
    const bool ok = read_epoch(epoch);
    if (!ok) epoch = 0u;
    if (secs) *secs = static_cast<unsigned long>(epoch);
    if (microsecs) *microsecs = 0u;
    if (!g_logged_read) {
        g_logged_read = true;
        klog("[PI5-RTC] getUTCTimeOfDay() -> epoch=%u (%s)\n", epoch, ok ? "OK" : "FAIL");
    }
}

void rtc_setUTCTimeOfDay(void *, unsigned long secs, unsigned int) noexcept {
    if (static_cast<uint64_t>(secs) > 0xFFFFFFFFULL) return;
    const uint32_t epoch = static_cast<uint32_t>(secs);
    const bool ok = write_epoch(epoch);
    klog("[PI5-RTC] setUTCTimeOfDay(%u) -> %s\n", epoch, ok ? "OK" : "FAIL");
}

/* Linux drivers/rtc/rtc-rpi.c: SET_RTC_REG {4, microvolts}, limits in 5 and 6.
 * Never retry a write. Publish only the effective setting read from firmware. */
bool configure_charge(uint32_t min_uv, uint32_t &actual_uv) noexcept {
    const auto request = charge_request(kpi_PE_boot_args());
    uint32_t target = 0;
    if (request.mode == Charge::Invalid) {
        klog("[PI5-RTC] invalid malum_rtc_charge, no write\n");
    } else if (request.mode != Charge::Absent) {
        uint32_t max_uv = 0;
        if (mbox::get_rtc_reg(mbox::kRtcRegBbatChgVoltsMax, &max_uv)) target = request.clamp(min_uv, max_uv);
        if (!target) klog("[PI5-RTC] invalid charge range %u..%u uV, no write\n", min_uv, max_uv);
    }

    const bool wrote = target && mbox::set_rtc_reg(mbox::kRtcRegBbatChgVolts, target);
    const bool read = mbox::get_rtc_reg(mbox::kRtcRegBbatChgVolts, &actual_uv);
    if (target) {
        klog("[PI5-RTC] charge set=%u uV write=%s readback=%u uV (%s)\n", target, wrote ? "ok" : "failed",
             actual_uv,
             !read                 ? "read failed"
             : actual_uv == target ? "match"
                                   : "mismatch");
    } else {
        klog("[PI5-RTC] charge unchanged (no write) readback=%u uV (%s)\n", actual_uv,
             read ? "ok" : "read failed");
    }
    return read;
}

void rtc_setAlarmEnable(void *, uint32_t enable) noexcept {
    (void)mbox::set_rtc_reg(mbox::kRtcRegAlarmEnable, enable ? 1u : 0u);
}

// Retire any preexisting virtual IORTC instance (such as ApplePL031RTC matched
// from QEMU's vma2 ADT pl031-rtc node) so AppleVirtualPlatformARMPE resolves
// waitForService("IORTC") exclusively to the physical DA9091 PMIC RTC.
void retire_virtual_rtcs() noexcept {
    for (uint32_t i = 0u; i < 8u; ++i) {
        OSDictionary *match = kpi_IOService_serviceMatching("IORTC", nullptr);
        if (!match) break;
        IOService *existing = kpi_IOService_copyMatchingService(match);
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(match));
        if (!existing) break;
        if (existing == g_rtc_svc) {
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(existing));
            break;
        }
        klog("[PI5-RTC] Retiring preexisting virtual IORTC %p\n", existing);
        const bool ok = kpi_IOService_terminate(existing, kTerminateRequired);
        // Intentionally retain the terminated virtual RTC (ApplePL031RTC does not
        // unregister its kern.monotonicclock_{secs,usecs} sysctls in stop(), so
        // freeing the object causes a UAF when clock_initialize_calendar or sysctl runs).
        if (g_retired_rtc_count < 8u) {
            g_retired_rtcs[g_retired_rtc_count++] = existing;
        } else {
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(existing));
        }
        if (!ok) break;
    }
}

} // namespace

bool read_epoch(uint32_t &out_epoch) noexcept {
    uint32_t raw = 0u;
    if (!mbox::get_rtc_reg(mbox::kRtcRegTime, &raw)) return false;
    const bool plausible = raw >= kRtcFloorEpoch;
    out_epoch = plausible ? raw : kRtcFloorEpoch;
    if (g_rtc_svc) publish_epoch(g_rtc_svc, raw);
    return true;
}

bool write_epoch(uint32_t epoch) noexcept {
    if (!mbox::set_rtc_reg(mbox::kRtcRegTime, epoch)) return false;
    if (g_rtc_svc) publish_epoch(g_rtc_svc, epoch);
    return true;
}

bool register_rtc() noexcept {
    if (g_ready) return true;
    if (!mbox::is_ready()) return false;

    uint32_t epoch = 0u;
    if (!mbox::get_rtc_reg(mbox::kRtcRegTime, &epoch)) {
        klog("[PI5-RTC] VideoCore firmware RTC mailbox tag unsupported\n");
        return false;
    }

    uint32_t chg_uv = 0u, alarm_en = 0u;
    g_bbat_ok = mbox::get_rtc_reg(mbox::kRtcRegBbatVolts, &g_bbat_uv);
    (void)mbox::get_rtc_reg(mbox::kRtcRegBbatChgVoltsMin, &g_min_uv);
    const bool charge_ok = configure_charge(g_min_uv, chg_uv);
    const bool alarm_ok = mbox::get_rtc_reg(mbox::kRtcRegAlarmEnable, &alarm_en);

    retire_virtual_rtcs();

    void *mod = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    const bool meta_ok = g_rtc_meta.init("RavynPi5RTC", &kpi_gMetaClass_IORTC, kRtcInstanceSize, rtc_alloc);
    if (mod) kpi_OSMetaClass_postModLoad(mod);
    if (!meta_ok) return false;

    g_rtc_vptr = clone_vtable(kpi_vtable_IORTC, kpi::kVtableSlotsIORTC);
    if (!g_rtc_vptr) return false;
    set_vslot(g_rtc_vptr, kpi::kSlotDtorD1, rtc_dtor_noop);
    set_vslot(g_rtc_vptr, kpi::kSlotDtorD0, rtc_dtor_noop);
    set_vslot(g_rtc_vptr, kpi::kSlotGetMetaClass, rtc_getMetaClass);
    set_vslot(g_rtc_vptr, kpi::kSlotRtcGetGMTTimeOfDay, rtc_getGMTTimeOfDay);
    set_vslot(g_rtc_vptr, kpi::kSlotRtcSetGMTTimeOfDay, rtc_setGMTTimeOfDay);
    set_vslot(g_rtc_vptr, kpi::kSlotRtcGetUTCTimeOfDay, rtc_getUTCTimeOfDay);
    set_vslot(g_rtc_vptr, kpi::kSlotRtcSetUTCTimeOfDay, rtc_setUTCTimeOfDay);
    set_vslot(g_rtc_vptr, kpi::kSlotRtcSetAlarmEnable, rtc_setAlarmEnable);

    void *obj = kpi_IOMallocData(kRtcInstanceSize);
    if (!obj) return false;
    mem_zero(obj, kRtcInstanceSize);
    auto *svc = static_cast<IOService *>(obj);
    kpi_IORTC_ctor(svc, g_rtc_meta.as_meta());
    install_vptr(svc, g_rtc_vptr);
    kpi_OSMetaClass_instanceConstructed(g_rtc_meta.as_meta());

    IOService *resources = kpi_IOService_getResourceService();
    if (!kpi_IOService_init(svc, nullptr) || !resources || !kpi_IOService_attach(svc, resources)) {
        kpi_IOFreeData(obj, kRtcInstanceSize);
        return false;
    }

    kpi_IORegistryEntry_setName(svc, "RavynPi5RTC", nullptr);
    kpi_IORegistryEntry_setPropStr(svc, "IOClass", "RavynPi5RTC");
    clear_pending(svc);
    if (publish_epoch(svc, epoch) == Battery::Low)
        klog("[PI5-RTC] battery missing or low (bbat=%u uV%s min=%u uV plausible=%u)\n", g_bbat_uv,
             g_bbat_ok ? "" : " unread", g_min_uv, epoch >= kRtcFloorEpoch);
    if (g_bbat_ok) kpi_IORegistryEntry_setPropU64(svc, "RTCBatteryMicrovolts", g_bbat_uv, 32u);
    if (g_min_uv) kpi_IORegistryEntry_setPropU64(svc, "RTCChargeMinMicrovolts", g_min_uv, 32u);
    if (charge_ok) kpi_IORegistryEntry_setPropU64(svc, "RTCChargeMicrovolts", chg_uv, 32u);
    if (alarm_ok) kpi_IORegistryEntry_setPropU64(svc, "RTCAlarmEnabled", alarm_en & 1u, 32u);

    kpi_IOService_start(svc, resources);
    kpi_IOService_registerService(svc, 0u);
    kpi_IOService_publishResource("IORTC", reinterpret_cast<OSObject *>(svc));

    g_rtc_svc = svc;
    g_ready = true;

    // Re-run XNU calendar initialization so wall-clock, boottime, and commpage
    // immediately sync from the physical DA9091 PMIC RTC before launchd starts.
    kpi_clock_initialize_calendar();
    klog("[PI5-RTC] ONLINE! DA9091 PMIC IORTC epoch=%u%s bbat=%u uV%s chg=%u uV%s alarm=%u%s\n", epoch,
         epoch >= kRtcFloorEpoch ? "" : " (using build floor)", g_bbat_uv, g_bbat_ok ? "" : " (unread)",
         chg_uv, charge_ok ? "" : " (unread)", alarm_en & 1u, alarm_ok ? "" : " (unread)");
    return true;
}

} // namespace ravyn::rtc
