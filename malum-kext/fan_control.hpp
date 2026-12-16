#pragma once
/* Pi 5 fan policy: mode selection, Raspberry Pi OS curve, target-temperature controller, overclock
 * safeguard, stall and temperature-failure handling. Pure integer logic with no MMIO or kernel calls, so
 * the kext (freestanding, no FP) and the host unit tests (tests/test_fan_control.py) share it.
 * Temperatures are milli-degrees C, times are milliseconds (uint32, wrap-safe), duty is 0..255. */

#include <stdint.h>

namespace ravyn::fanctl {

enum class Mode : uint8_t { Frosty, Quiet, Pios, Max };

struct ModeChoice {
    Mode mode;
    bool from_arg;    /* the boot-arg named a mode */
    bool unknown_arg; /* the boot-arg was present but not a mode name */
};

struct Inputs {
    uint32_t now_ms;
    bool temp_ok; /* false when the mailbox temperature read failed */
    uint32_t temp_millic;
    uint32_t tach; /* RP1 PWM1 tach register; 0 when the fan is not turning */
};

inline constexpr uint32_t kFlagSpinUp = 1u;
inline constexpr uint32_t kFlagSafeguard = 2u;
inline constexpr uint32_t kFlagStalled = 4u;
inline constexpr uint32_t kFlagTempFail = 8u;

/* bcm2712-rpi-5-b.dts rpm-regmap points at PWM1 + 0x3c. With that
 * binding Linux drivers/hwmon/pwm-fan.c reports the word directly as RPM. */
constexpr uint32_t tach_rpm(uint32_t tach) noexcept {
    return tach;
}
constexpr bool stalled(uint32_t flags) noexcept {
    return (flags & kFlagStalled) != 0;
}

struct Outputs {
    uint32_t duty;  /* 0..255 */
    uint32_t flags; /* kFlag* */
    bool log_now;   /* a flag changed, or the duty changed and the last duty line is >= 10 s old */
};

inline constexpr uint32_t kPollMs = 1000u;
inline constexpr uint32_t kOverclockArmHz = 2400000000u; /* above this the boot is overclocked */

inline constexpr uint32_t kFull = 255u;
inline constexpr uint32_t kFrostyTarget = 45000u;
inline constexpr uint32_t kFrostyFloor = 102u; /* 40% */
inline constexpr uint32_t kQuietTarget = 60000u;
inline constexpr uint32_t kQuietFloor = 55u; /* gentle minimum spin */
inline constexpr uint32_t kSafeOnMilliC = 68000u;
inline constexpr uint32_t kSafeOffMilliC = 60000u;
inline constexpr uint32_t kSpinUpMs = 4000u;
inline constexpr uint32_t kStallDuty = 77u; /* 30% */
inline constexpr uint32_t kStallMs = 6000u;
inline constexpr uint32_t kTachStopped = 64u; /* the register reads 0 at rest and thousands when turning */
inline constexpr uint32_t kTempFailLimit = 3u;
inline constexpr uint32_t kLogEveryMs = 10000u;
/* The smoothed temperature stays within this of the raw read (about the sensor's noise envelope). */
inline constexpr int64_t kFiltLagMilliC = 1000;

/* Controller gains in duty per degree C, per degree C * s and per degree C/s (inputs are milli-C).
 * On the host thermal model they take frosty from idle to 255 within 5 s of a full-load step and settle
 * quiet within +-2 C of target without hunting. The rate term is rise-only and kept small: a larger one
 * (or one that also acts on cooling) makes quiet hunt between its floor and ~180. */
inline constexpr int64_t kKp = 50;
inline constexpr int64_t kKi = 2;
inline constexpr int64_t kKd = 5;

namespace detail {
constexpr bool streq(const char *a, const char *b) noexcept {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}
} // namespace detail

constexpr const char *mode_name(Mode m) noexcept {
    switch (m) {
    case Mode::Frosty:
        return "frosty";
    case Mode::Quiet:
        return "quiet";
    case Mode::Pios:
        return "pios";
    case Mode::Max:
        return "max";
    }
    return "?";
}

/* arg is the malum_fan boot-arg, or nullptr when absent. */
constexpr ModeChoice select_mode(const char *arg, uint32_t arm_target_hz) noexcept {
    const Mode dflt = arm_target_hz > kOverclockArmHz ? Mode::Frosty : Mode::Pios;
    if (arg == nullptr) return {dflt, false, false};
    constexpr Mode kModes[] = {Mode::Frosty, Mode::Quiet, Mode::Pios, Mode::Max};
    for (Mode m : kModes)
        if (detail::streq(arg, mode_name(m))) return {m, true, false};
    return {dflt, false, true};
}

/* Raspberry Pi OS curve: 50 / 60 / 67.5 / 75 C -> 75 / 125 / 175 / 250, 5 C hysteresis on the way down. */
constexpr uint32_t pios_level(uint32_t temp_millic, uint32_t prev_level) noexcept {
    constexpr uint32_t kTemp[] = {50000u, 60000u, 67500u, 75000u};
    constexpr uint32_t kLevel[] = {75u, 125u, 175u, 250u};
    constexpr uint32_t kHyst = 5000u;
    uint32_t want = 0;
    for (int i = 0; i < 4; ++i) {
        if (temp_millic >= kTemp[i] || (prev_level >= kLevel[i] && temp_millic + kHyst >= kTemp[i]))
            want = kLevel[i];
    }
    return want;
}

class Controller {
  public:
    constexpr void reset(Mode mode, bool overclocked, uint32_t now_ms) noexcept {
        *this = Controller{};
        mode_ = mode;
        oc_ = overclocked;
        start_ms_ = now_ms;
        last_log_ms_ = now_ms;
    }

    /* The Arm target can change after boot (V3D service clock call): the safeguard follows it. */
    constexpr void set_overclocked(bool overclocked) noexcept {
        oc_ = overclocked;
        if (!oc_) safe_ = false;
    }

    constexpr uint32_t target_millic() const noexcept {
        return mode_ == Mode::Frosty ? kFrostyTarget : mode_ == Mode::Quiet ? kQuietTarget : 0u;
    }
    constexpr uint32_t floor_level() const noexcept {
        return mode_ == Mode::Frosty ? kFrostyFloor : mode_ == Mode::Quiet ? kQuietFloor : 0u;
    }

    constexpr Outputs step(const Inputs &in) noexcept {
        const bool spin_up = in.now_ms - start_ms_ < kSpinUpMs;

        if (in.temp_ok)
            fails_ = 0;
        else if (fails_ < kTempFailLimit)
            ++fails_;
        const bool temp_fail = fails_ >= kTempFailLimit;

        if (in.temp_ok && oc_) {
            if (in.temp_millic >= kSafeOnMilliC)
                safe_ = true;
            else if (in.temp_millic <= kSafeOffMilliC)
                safe_ = false;
        }

        const bool held = spin_up || safe_ || stalled_;
        if (in.temp_ok) base_ = base_duty(in.temp_millic, in.now_ms, held); /* else hold the last base */

        /* Stall: the duty applied last step should have the fan turning. */
        const bool stopped = in.tach < kTachStopped;
        if (applied_ >= kStallDuty && stopped) {
            if (!stall_timing_) {
                stall_timing_ = true;
                stall_since_ms_ = in.now_ms;
            }
            if (in.now_ms - stall_since_ms_ >= kStallMs) stalled_ = true;
        } else {
            stall_timing_ = false;
            if (!stopped) stalled_ = false;
        }

        const uint32_t flags = (spin_up ? kFlagSpinUp : 0u) | (safe_ ? kFlagSafeguard : 0u) |
                               (stalled_ ? kFlagStalled : 0u) | (temp_fail ? kFlagTempFail : 0u);
        const uint32_t duty = flags ? kFull : base_;
        applied_ = duty;

        bool log = first_ || flags != last_flags_;
        if (!log && duty != last_logged_duty_ && in.now_ms - last_log_ms_ >= kLogEveryMs) log = true;
        if (log) {
            last_log_ms_ = in.now_ms;
            last_logged_duty_ = duty;
        }
        first_ = false;
        last_flags_ = flags;
        return {duty, flags, log};
    }

  private:
    /* The duty the mode wants for this temperature; `held` freezes the integral while a latch forces 255. */
    constexpr uint32_t base_duty(uint32_t temp, uint32_t now_ms, bool held) noexcept {
        if (mode_ == Mode::Max) return kFull;
        if (mode_ == Mode::Pios) {
            pios_prev_ = pios_level(temp, pios_prev_);
            return pios_prev_;
        }
        /* The sensor jitters by a 0.54 C step or two from one read to the next; at Kp that alone swings the
         * duty by ~50. Regulate on a 1/8-weight moving average (seeded by the first read) instead, never more
         * than kFiltLagMilliC behind the raw reading so a real load step still reaches the loop at once. The
         * safeguard keeps the raw reading. */
        const int64_t raw = temp;
        filt_ = have_prev_ ? filt_ + (raw - filt_) / 8 : raw;
        if (filt_ < raw - kFiltLagMilliC) filt_ = raw - kFiltLagMilliC;
        if (filt_ > raw + kFiltLagMilliC) filt_ = raw + kFiltLagMilliC;
        temp = static_cast<uint32_t>(filt_);
        const int64_t floor = floor_level();
        const int64_t err = static_cast<int64_t>(temp) - static_cast<int64_t>(target_millic());
        int64_t rate = 0; /* milli-C per second */
        if (have_prev_) {
            const uint32_t dt = now_ms - prev_ms_;
            if (dt != 0u) rate = (static_cast<int64_t>(temp) - prev_temp_) * 1000 / dt;
            if (rate < 0) rate = 0; /* rate of rise only: cooling is left to P and I */
        }
        const uint32_t dt_ms = have_prev_ ? now_ms - prev_ms_ : kPollMs;
        have_prev_ = true;
        prev_temp_ = temp;
        prev_ms_ = now_ms;

        int64_t out = floor + (err * kKp + integ_ + rate * kKd) / 1000;
        /* Anti-windup: integrate only while the output is in range, or when the error pulls it back in. */
        if (!held && (out < kFull || err < 0) && (out > floor || err > 0)) {
            integ_ += err * kKi * dt_ms / 1000;
            out = floor + (err * kKp + integ_ + rate * kKd) / 1000;
        }
        if (out < floor) out = floor;
        if (out > kFull) out = kFull;
        return static_cast<uint32_t>(out);
    }

    Mode mode_ = Mode::Pios;
    bool oc_ = false;
    uint32_t start_ms_ = 0;

    uint32_t fails_ = 0;
    bool safe_ = false;

    uint32_t base_ = kFull;
    uint32_t pios_prev_ = 0;
    bool have_prev_ = false;
    int64_t filt_ = 0; /* smoothed temperature, milli-C */
    int64_t prev_temp_ = 0;
    uint32_t prev_ms_ = 0;
    int64_t integ_ = 0; /* duty x1000 */

    uint32_t applied_ = kFull; /* init leaves the fan at 100% for the spin-up kick */
    bool stall_timing_ = false;
    uint32_t stall_since_ms_ = 0;
    bool stalled_ = false;

    bool first_ = true;
    uint32_t last_flags_ = 0;
    uint32_t last_logged_duty_ = kFull;
    uint32_t last_log_ms_ = 0;
};

} // namespace ravyn::fanctl
