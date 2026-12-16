#pragma once
/* Clean-room BCM2712 VideoCore Property Mailbox driver (clocks, thermal, board info). */

#include <stdint.h>

namespace ravyn::fan {
/* Pi 5 fan header: RP1 PWM1 channel 3 on GPIO45 (needs RP1 BAR1, i.e. after Ethernet). Picks the
 * mode from the malum_fan= boot-arg (frosty|quiet|pios|max), else frosty when overclocked, else pios. */
bool init() noexcept;
struct Sample {
    bool ready;
    uint32_t duty, rpm;
    bool stalled;
};
/* Called by the thermal watchdog every fanctl::kPollMs; temp_ok is false when the read failed. */
Sample update(bool temp_ok, uint32_t temp_millic, uint32_t now_ms, bool throttled) noexcept;
} // namespace ravyn::fan

namespace ravyn::mbox {

/* Clock IDs defined by Raspberry Pi firmware Property Mailbox protocol */
inline constexpr uint32_t kClkArm   = 3u;
inline constexpr uint32_t kClkCore  = 4u;
inline constexpr uint32_t kClkV3d   = 5u;
inline constexpr uint32_t kClkEmmc2 = 12u;

/* Raspberry Pi 5 DA9091 PMIC RTC register IDs (drivers/rtc/rtc-rpi.c) */
inline constexpr uint32_t kRtcRegTime = 0u;
inline constexpr uint32_t kRtcRegAlarm = 1u;
inline constexpr uint32_t kRtcRegAlarmPending = 2u;
inline constexpr uint32_t kRtcRegAlarmEnable = 3u;
inline constexpr uint32_t kRtcRegBbatChgVolts = 4u;
inline constexpr uint32_t kRtcRegBbatChgVoltsMin = 5u;
inline constexpr uint32_t kRtcRegBbatChgVoltsMax = 6u;
inline constexpr uint32_t kRtcRegBbatVolts = 7u;

struct Telemetry {
    uint32_t board_rev;
    uint32_t arm_cur_hz;
    uint32_t arm_meas_hz;
    uint32_t arm_max_hz;
    uint32_t v3d_cur_hz;
    uint32_t v3d_meas_hz;
    uint32_t v3d_max_hz;
    uint32_t temp_millic;
    uint32_t throttled;
};

struct FramebufferInfo {
    uint64_t phys_addr;
    uint32_t size;
    uint32_t width;
    uint32_t height;
    uint32_t virtual_height;
    uint32_t pitch;
    uint32_t depth;
};

struct EdidMode {
    bool valid;
    char manufacturer[4];
    char monitor_name[14];
    uint32_t width;
    uint32_t height;
    uint32_t refresh_mhz;
    uint32_t width_cm;
    uint32_t height_cm;
    bool interlaced;
};

bool init() noexcept;
bool is_ready() noexcept;
uint32_t board_revision() noexcept;
bool firmware_revision(uint32_t &out) noexcept;
bool alloc_framebuffer(uint32_t width, uint32_t height, uint32_t depth, FramebufferInfo &out,
                       bool double_buffer = true) noexcept;
bool set_virtual_offset(uint32_t x, uint32_t y) noexcept;
bool wait_vsync() noexcept;
bool blank_screen(bool blank) noexcept;
uint32_t get_num_displays() noexcept;
bool set_display_num(uint32_t display_id) noexcept;
bool get_edid_block(uint32_t block_num, uint8_t out_block[128]) noexcept;
/* Firmware display id the EDID came from via the per-display tag, or 0xffffffff (legacy tag / none). */
uint32_t edid_display_id() noexcept;
bool parse_edid_preferred_mode(const uint8_t edid[128], EdidMode &out) noexcept;

bool set_clock_state(uint32_t clk_id, uint32_t state) noexcept;
bool set_clock_rate(uint32_t clk_id, uint32_t rate_hz, uint32_t skip_turbo,
                    uint32_t *actual_hz = nullptr) noexcept;
bool get_clock_rate(uint32_t clk_id, uint32_t *out_hz) noexcept;
bool get_clock_measured(uint32_t clk_id, uint32_t *out_hz) noexcept;
bool get_temperature(uint32_t *out_millic) noexcept;
bool get_rtc_reg(uint32_t reg_id, uint32_t *out_val) noexcept;
bool set_rtc_reg(uint32_t reg_id, uint32_t val) noexcept;
/* GET_BOARD_MAC_ADDRESS (0x00010003): the board's base (Ethernet) MAC from OTP. */
bool get_board_mac(uint8_t out_mac[6]) noexcept;
bool get_board_serial(char (&out)[17]) noexcept;

uint32_t v3d_target_hz() noexcept;
uint32_t arm_target_hz() noexcept;
void query_telemetry(Telemetry &out) noexcept;
void set_target_clocks(uint32_t arm_mhz, uint32_t v3d_mhz,
                       uint32_t *actual_arm_mhz, uint32_t *actual_v3d_mhz) noexcept;

}  // namespace ravyn::mbox
