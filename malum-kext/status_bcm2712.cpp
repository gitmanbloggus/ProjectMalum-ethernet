/* One named IOService under IOResources. It needs no custom methods or user client. */
#include "status_bcm2712.hpp"
#include "led_bcm2712.hpp"
#include "vma2_kpi.hpp"

namespace ravyn::status {

namespace {

IOService *g_service = nullptr;

/* Only the watchdog writes these. Retry a failed property allocation next poll.
 * Use 64-bit OSNumbers because ioreg sign-extends 32-bit clocks above INT32_MAX. */
struct Property {
    const char *key;
    board::Reading last{};
    void set(IOService *svc, uint32_t value) noexcept {
        if (last.changed(value) && kpi_IORegistryEntry_setPropU64(svc, key, value, 64u)) last = {value, true};
    }
};

struct Clock {
    Property rate, measured, target;
    bool sample(IOService *svc, uint32_t id, uint32_t target_hz) noexcept {
        target.set(svc, target_hz);
        uint32_t hz;
        const bool ok = mbox::get_clock_rate(id, &hz);
        if (ok) rate.set(svc, hz);
        const bool measured_ok = mbox::get_clock_measured(id, &hz);
        if (measured_ok) measured.set(svc, hz);
        return ok && measured_ok;
    }
};

} // namespace

bool publish(const Stages &s) noexcept {
    auto *provider = kpi_IOService_getResourceService();
    if (!provider) return false;
    auto *svc = kpi_IOService_alloc(&kpi_gMetaClass_IOService);
    if (!svc) return false;
    if (!kpi_IOService_init(svc, nullptr)) {
        kpi_OSObject_release(reinterpret_cast<OSObject *>(svc));
        return false;
    }
    kpi_IORegistryEntry_setName(svc, "RavynPi5Status", nullptr);
    auto put = [svc](const char *key, uint32_t value) {
        if (!kpi_IORegistryEntry_setPropU64(svc, key, value, 64u))
            klog("[RAVYN-STATUS] could not publish %s\n", key);
    };
    put("Mailbox", s.mailbox);
    put("RTC", s.rtc);
    put("SD", s.sd);
    put("LED", s.led);
    put("NVMe", s.nvme);
    put("V3D", s.v3d);
    put("Accelerator", s.accelerator);
    put("Display", s.display);
    put("Ethernet", s.ethernet);
    put("Fan", s.fan);
    put("AppleUSBSelected", s.apple_usb);
    if (!s.apple_usb) put("USB", s.usb);
    put("WiFi", s.wifi);
    put("PowerButton", s.power_button);
    uint32_t fw;
    if (mbox::firmware_revision(fw)) put("FirmwareRevision", fw);
    if (mbox::board_revision()) put("BoardRevision", mbox::board_revision());

    if (!kpi_IOService_attach(svc, provider)) {
        kpi_OSObject_release(reinterpret_cast<OSObject *>(svc));
        return false;
    }
    kpi_IOService_registerService(svc, 0u);
    /* Keep the allocation reference for the lifetime of the watchdog. */
    __atomic_store_n(&g_service, svc, __ATOMIC_RELEASE);
    return true;
}

void update(bool temp_ok, uint32_t millic, bool throttle_ok, const board::Throttle &throttle, bool thermal,
            const fan::Sample &fan) noexcept {
    auto *svc = __atomic_load_n(&g_service, __ATOMIC_ACQUIRE);
    if (!svc) return;

    static Property temp{"DieTemperatureMilliC"}, temp_valid{"TemperatureValid"};
    static Property duty{"FanDuty"}, rpm{"FanRPM"}, stalled{"FanStalled"};
    static Property raw{"ThrottleFlags"}, sticky{"ThrottleStickyFlags"}, valid{"ThrottleValid"};
    static Property safe{"ThermalThrottled"}, clocks_valid{"ClocksValid"};
    static Clock arm{{"ArmClockHz"}, {"ArmMeasuredHz"}, {"ArmTargetHz"}};
    static Clock v3d{{"V3dClockHz"}, {"V3dMeasuredHz"}, {"V3dTargetHz"}};

    static Property pulses{"LedPulses"};
    pulses.set(svc, led::pulses());
    if (temp_ok) temp.set(svc, millic);
    temp_valid.set(svc, temp_ok);
    if (fan.ready) {
        duty.set(svc, fan.duty);
        rpm.set(svc, fan.rpm);
        stalled.set(svc, fan.stalled);
    }
    if (throttle_ok) {
        raw.set(svc, throttle.raw);
        sticky.set(svc, throttle.sticky);
    }
    valid.set(svc, throttle_ok);
    safe.set(svc, thermal);
    const bool arm_ok = arm.sample(svc, mbox::kClkArm, mbox::arm_target_hz());
    const bool v3d_ok = v3d.sample(svc, mbox::kClkV3d, mbox::v3d_target_hz());
    clocks_valid.set(svc, arm_ok && v3d_ok);
}

} // namespace ravyn::status
