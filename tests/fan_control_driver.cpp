// Host test driver for malum-kext/fan_control.hpp: `fan_control_driver <case>` runs one case,
// prints PASS/FAIL lines and exits non-zero on failure. Driven by tests/test_fan_control.py.
#include "fan_control.hpp"

#include <cstdio>
#include <cstring>

using namespace ravyn::fanctl;

namespace {

const char *g_case = "";
int g_fails = 0;

#define CHECK(cond, ...)                                                                                     \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            std::printf("FAIL %s (line %d): ", g_case, __LINE__);                                            \
            std::printf(__VA_ARGS__);                                                                        \
            std::printf("\n");                                                                               \
            ++g_fails;                                                                                       \
        }                                                                                                    \
    } while (0)

constexpr uint32_t kOcHz = 3100000000u;
constexpr uint32_t kStockHz = 2400000000u;
constexpr uint32_t kSpinning = 5000u;

// First-order thermal model: T += (Tamb + P/G - T) / tau, G = 0.08 + 0.42 * duty/255 W/C.
struct Model {
    double t = 25.0;
    void advance(uint32_t duty, double watts) {
        const double g = 0.08 + 0.42 * duty / 255.0;
        t += (25.0 + watts / g - t) / 8.0;
    }
    uint32_t millic() const { return static_cast<uint32_t>(t * 1000.0); }
};

uint32_t tach_for(uint32_t duty) {
    return duty >= 30u ? 4000u + 4u * duty : 0u;
}

// Closed loop: controller reads the model, the model heats or cools under the chosen duty.
struct Sim {
    Controller c;
    Model m;
    uint32_t now = 0;
    uint32_t duty = 255;
    Outputs out{};
    void start(Mode mode, bool oc, double t0) {
        m.t = t0;
        now = 0;
        duty = 255;
        c.reset(mode, oc, 0);
    }
    Outputs tick(double watts) {
        out = c.step({now, true, m.millic(), tach_for(duty)});
        duty = out.duty;
        m.advance(duty, watts);
        now += 1000u;
        return out;
    }
};

// Sim whose sensor reads like the Pi's: +-0.5 C of deterministic jitter, quantized to the ~0.54 C steps the
// VideoCore reports (seen on hardware: 42.7, 43.3, 44.4, 44.9, 45.5 C).
struct NoisySim : Sim {
    uint32_t lcg = 12345u;
    int32_t jitter() {
        lcg = lcg * 1103515245u + 12345u;
        return static_cast<int32_t>((lcg >> 16) % 1001u) - 500;
    }
    Outputs tick(double watts) {
        const int32_t raw = static_cast<int32_t>(m.millic()) + jitter();
        const uint32_t q = static_cast<uint32_t>(raw < 0 ? 0 : raw) / 538u * 538u;
        out = c.step({now, true, q, tach_for(duty)});
        duty = out.duty;
        m.advance(duty, watts);
        now += 1000u;
        return out;
    }
    // Duty and die range over the last `tail` of `n` one-second steps at `watts`.
    void run(int n, int tail, double watts, uint32_t &lo_d, uint32_t &hi_d, uint32_t &lo_t, uint32_t &hi_t) {
        lo_d = 255u, hi_d = 0u, lo_t = 0xffffffffu, hi_t = 0u;
        for (int i = 0; i < n; ++i) {
            tick(watts);
            if (i < n - tail) continue;
            const uint32_t t = m.millic();
            lo_t = t < lo_t ? t : lo_t;
            hi_t = t > hi_t ? t : hi_t;
            lo_d = duty < lo_d ? duty : lo_d;
            hi_d = duty > hi_d ? duty : hi_d;
        }
    }
};

// Open loop: run steps 0, 1000, ... up to `until_ms` with a fixed temperature and tach.
Outputs run_fixed(Controller &c, uint32_t from_ms, uint32_t until_ms, uint32_t temp, uint32_t tach) {
    Outputs o{};
    for (uint32_t t = from_ms; t <= until_ms; t += 1000u)
        o = c.step({t, true, temp, tach});
    return o;
}

void select_explicit_modes() {
    const char *names[] = {"frosty", "quiet", "pios", "max"};
    const Mode modes[] = {Mode::Frosty, Mode::Quiet, Mode::Pios, Mode::Max};
    for (int i = 0; i < 4; ++i) {
        const uint32_t clocks[] = {kStockHz, kOcHz};
        for (uint32_t hz : clocks) {
            const ModeChoice m = select_mode(names[i], hz);
            CHECK(m.mode == modes[i] && m.from_arg && !m.unknown_arg, "%s at %u Hz", names[i], hz);
        }
    }
}

void select_default_by_clock() {
    ModeChoice m = select_mode(nullptr, kOcHz);
    CHECK(m.mode == Mode::Frosty && !m.from_arg && !m.unknown_arg, "default at 3.1 GHz should be frosty");
    m = select_mode(nullptr, kStockHz);
    CHECK(m.mode == Mode::Pios && !m.from_arg, "exactly 2.4 GHz is stock -> pios");
}

void select_unknown_value_falls_back() {
    ModeChoice m = select_mode("frost", kOcHz);
    CHECK(m.mode == Mode::Frosty && m.unknown_arg && !m.from_arg,
          "typo at 3.1 GHz -> frosty, flagged unknown");
    m = select_mode("", kStockHz);
    CHECK(m.mode == Mode::Pios && m.unknown_arg, "empty at 2.4 GHz -> pios, flagged unknown");
    m = select_mode("FROSTY", kStockHz);
    CHECK(m.mode == Mode::Pios && m.unknown_arg, "names are lowercase only");
    m = select_mode("maxx", kStockHz);
    CHECK(m.mode == Mode::Pios && m.unknown_arg, "prefix match is not a match");
}

void pios_curve_steps() {
    const uint32_t t[] = {49999, 50000, 60000, 67500, 75000, 90000};
    const uint32_t want[] = {0, 75, 125, 175, 250, 250};
    for (int i = 0; i < 6; ++i)
        CHECK(pios_level(t[i], 0) == want[i], "pios_level(%u, 0) = %u, want %u", t[i], pios_level(t[i], 0),
              want[i]);
}

void pios_curve_hysteresis() {
    CHECK(pios_level(46000, 75) == 75, "46.0 C holding 75 -> %u", pios_level(46000, 75));
    CHECK(pios_level(44999, 75) == 0, "44.999 C holding 75 -> %u", pios_level(44999, 75));
    CHECK(pios_level(56000, 125) == 125, "56.0 C holding 125 -> %u", pios_level(56000, 125));
    CHECK(pios_level(54999, 125) == 75, "54.999 C holding 125 -> %u", pios_level(54999, 125));
}

void spin_up_4s() {
    Controller c;
    c.reset(Mode::Frosty, true, 0);
    for (uint32_t t = 0; t <= 3000u; t += 1000u) {
        const Outputs o = c.step({t, true, 40000, kSpinning});
        CHECK(o.duty == 255u && (o.flags & kFlagSpinUp), "t=%u duty=%u flags=%u", t, o.duty, o.flags);
    }
    const Outputs o = c.step({4000, true, 40000, kSpinning});
    CHECK(!(o.flags & kFlagSpinUp), "spin-up still flagged at 4 s");
}

void max_mode_always_255() {
    Controller c;
    c.reset(Mode::Max, false, 0);
    for (uint32_t t = 0; t < 20000u; t += 1000u) {
        const Outputs o = c.step({t, true, 30000, kSpinning});
        CHECK(o.duty == 255u, "t=%u duty=%u", t, o.duty);
    }
}

void frosty_idle_sits_at_floor() {
    Sim s;
    s.start(Mode::Frosty, true, 40.0);
    uint32_t hottest = 0;
    for (int i = 0; i < 600; ++i) {
        s.tick(3.0);
        if (i > 4 && s.m.millic() > hottest) hottest = s.m.millic();
    }
    CHECK(s.duty == 102u, "idle duty %u, want the 102 floor", s.duty);
    CHECK(hottest < 45000u, "idle die reached %u mC", hottest);
}

void frosty_load_step_reaches_full_fast() {
    Sim s;
    s.start(Mode::Frosty, true, 40.0);
    for (int i = 0; i < 300; ++i)
        s.tick(3.0);
    int steps = 0;
    while (steps < 30 && s.tick(12.0).duty != 255u)
        ++steps;
    CHECK(steps < 5, "took %d steps after the load step to reach 255 (die %u mC)", steps + 1, s.m.millic());
}

void quiet_settles_near_target() {
    Sim s;
    s.start(Mode::Quiet, false, 40.0);
    uint32_t lo_t = 0xffffffffu, hi_t = 0, lo_d = 255, hi_d = 0;
    for (int i = 0; i < 900; ++i) {
        s.tick(8.0);
        if (i >= 780) {
            const uint32_t t = s.m.millic();
            lo_t = t < lo_t ? t : lo_t;
            hi_t = t > hi_t ? t : hi_t;
            lo_d = s.duty < lo_d ? s.duty : lo_d;
            hi_d = s.duty > hi_d ? s.duty : hi_d;
        }
    }
    CHECK(lo_t >= 58000u && hi_t <= 62000u, "die %u..%u mC over the last 120 s", lo_t, hi_t);
    CHECK(hi_d - lo_d <= 20u && hi_d < 255u, "duty %u..%u over the last 120 s", lo_d, hi_d);
}

constexpr uint32_t kNoiseSeeds[] = {12345u, 777u, 31337u};

void quiet_tolerates_sensor_noise() {
    for (uint32_t seed : kNoiseSeeds) {
        NoisySim s;
        s.lcg = seed;
        s.start(Mode::Quiet, false, 40.0);
        uint32_t lo_d, hi_d, lo_t, hi_t;
        s.run(900, 120, 8.0, lo_d, hi_d, lo_t, hi_t);
        CHECK(lo_t >= 57500u && hi_t <= 62500u, "seed %u: die %u..%u mC over the last 120 s", seed, lo_t,
              hi_t);
        CHECK(hi_d - lo_d <= 30u, "seed %u: sensor noise swings quiet's duty %u..%u", seed, lo_d, hi_d);
    }
}

void frosty_tolerates_sensor_noise() {
    // 5.5 W: the floor alone would settle near 47 C, so frosty regulates at 45 C like the desktop at idle.
    for (uint32_t seed : kNoiseSeeds) {
        NoisySim s;
        s.lcg = seed;
        s.start(Mode::Frosty, true, 40.0);
        uint32_t lo_d, hi_d, lo_t, hi_t;
        s.run(900, 120, 5.5, lo_d, hi_d, lo_t, hi_t);
        CHECK(lo_t >= 43500u && hi_t <= 46500u, "seed %u: die %u..%u mC over the last 120 s", seed, lo_t,
              hi_t);
        CHECK(hi_d - lo_d <= 40u, "seed %u: sensor noise swings frosty's duty %u..%u", seed, lo_d, hi_d);
    }
}

void anti_windup_recovers() {
    Sim s;
    s.start(Mode::Frosty, true, 40.0);
    for (int i = 0; i < 600; ++i)
        s.tick(12.0);
    CHECK(s.duty == 255u, "12 W should pin frosty at 255, got %u", s.duty);
    int steps = 0;
    while (steps < 60 && s.tick(3.0).duty == 255u)
        ++steps;
    CHECK(steps < 15, "duty stayed at 255 for %d s after the load dropped", steps + 1);
}

void safeguard_latch_68_60() {
    Controller c;
    c.reset(Mode::Pios, true, 0);
    run_fixed(c, 0, 4000, 40000, kSpinning);
    Outputs o = c.step({5000, true, 67900, kSpinning});
    CHECK(!(o.flags & kFlagSafeguard) && o.duty == 175u, "67.9 C: duty %u flags %u", o.duty, o.flags);
    o = c.step({6000, true, 68000, kSpinning});
    CHECK((o.flags & kFlagSafeguard) && o.duty == 255u, "68.0 C: duty %u flags %u", o.duty, o.flags);
    CHECK(o.log_now, "safeguard engage should log now");
    o = c.step({7000, true, 61000, kSpinning});
    CHECK((o.flags & kFlagSafeguard) && o.duty == 255u, "61.0 C: still latched? duty %u flags %u", o.duty,
          o.flags);
    o = c.step({8000, true, 60000, kSpinning});
    CHECK(!(o.flags & kFlagSafeguard) && o.duty == 125u, "60.0 C: duty %u flags %u", o.duty, o.flags);
    CHECK(o.log_now, "safeguard release should log now");
}

void safeguard_off_when_not_overclocked() {
    Controller c;
    c.reset(Mode::Pios, false, 0);
    run_fixed(c, 0, 4000, 40000, kSpinning);
    const Outputs o = c.step({5000, true, 70000, kSpinning});
    CHECK(o.duty == 175u && !(o.flags & kFlagSafeguard), "70 C stock: duty %u flags %u", o.duty, o.flags);
}

void safeguard_follows_runtime_overclock() {
    Controller c;
    c.reset(Mode::Pios, false, 0);
    run_fixed(c, 0, 4000, 40000, kSpinning);
    Outputs o = c.step({5000, true, 70000, kSpinning});
    CHECK(!(o.flags & kFlagSafeguard), "stock boot latched at 70 C");
    c.set_overclocked(true); /* clocks raised at runtime through the V3D service */
    o = c.step({6000, true, 70000, kSpinning});
    CHECK((o.flags & kFlagSafeguard) && o.duty == 255u, "runtime OC at 70 C: duty %u flags %u", o.duty,
          o.flags);
    c.set_overclocked(false);
    o = c.step({7000, true, 70000, kSpinning});
    CHECK(!(o.flags & kFlagSafeguard) && o.duty == 175u, "back to stock: duty %u flags %u", o.duty, o.flags);
}

void stall_detected_after_6s() {
    Controller c;
    c.reset(Mode::Quiet, false, 0);
    for (uint32_t t = 0; t <= 5000u; t += 1000u) {
        const Outputs o = c.step({t, true, 66000, 0});
        CHECK(!(o.flags & kFlagStalled), "stalled too early at t=%u", t);
    }
    Outputs o = c.step({6000, true, 66000, 0});
    CHECK((o.flags & kFlagStalled) && o.duty == 255u && o.log_now, "6 s: duty %u flags %u log %d", o.duty,
          o.flags, o.log_now);
    o = c.step({7000, true, 66000, kSpinning});
    CHECK(!(o.flags & kFlagStalled) && o.log_now, "recovery: flags %u log %d", o.flags, o.log_now);
}

void stall_not_detected_at_low_duty() {
    Controller c;
    c.reset(Mode::Pios, false, 0);
    for (uint32_t t = 0; t <= 30000u; t += 1000u) {
        const Outputs o = c.step({t, true, 40000, 0});
        CHECK(!(o.flags & kFlagStalled), "flagged a stall at duty %u, t=%u", o.duty, t);
    }
}

void stall_latch_overrides_curve() {
    Controller c;
    c.reset(Mode::Pios, false, 0);
    Outputs o = run_fixed(c, 0, 6000, 66000, 0);
    CHECK(o.flags & kFlagStalled, "not stalled after 6 s");
    o = run_fixed(c, 7000, 15000, 40000, 0);
    CHECK((o.flags & kFlagStalled) && o.duty == 255u, "cool die dropped the stall: duty %u flags %u", o.duty,
          o.flags);
}

void temp_fail_after_3() {
    Controller c;
    c.reset(Mode::Quiet, false, 0);
    const uint32_t d = run_fixed(c, 0, 10000, 66000, kSpinning).duty;
    Outputs o = c.step({11000, false, 0, kSpinning});
    CHECK(o.duty == d && !(o.flags & kFlagTempFail), "1st fail: duty %u (was %u) flags %u", o.duty, d,
          o.flags);
    o = c.step({12000, false, 0, kSpinning});
    CHECK(o.duty == d && !(o.flags & kFlagTempFail), "2nd fail: duty %u (was %u) flags %u", o.duty, d,
          o.flags);
    o = c.step({13000, false, 0, kSpinning});
    CHECK(o.duty == 255u && (o.flags & kFlagTempFail) && o.log_now, "3rd fail: duty %u flags %u", o.duty,
          o.flags);
    o = c.step({14000, true, 66000, kSpinning});
    CHECK(!(o.flags & kFlagTempFail), "good read should clear: flags %u", o.flags);
}

void temp_fail_keeps_safeguard() {
    Controller c;
    c.reset(Mode::Pios, true, 0);
    run_fixed(c, 0, 4000, 40000, kSpinning);
    c.step({5000, true, 70000, kSpinning});
    const Outputs o = c.step({6000, false, 0, kSpinning});
    CHECK(o.duty == 255u && (o.flags & kFlagSafeguard), "failed read dropped the latch: duty %u flags %u",
          o.duty, o.flags);
}

void log_rate_limit() {
    Controller c;
    c.reset(Mode::Quiet, false, 0);
    run_fixed(c, 0, 4000, 63000, kSpinning);
    int logs = 0;
    for (uint32_t t = 5000; t < 35000u; t += 1000u) {
        const uint32_t temp = ((t / 1000u) & 1u) ? 61000u : 65000u;
        if (c.step({t, true, temp, kSpinning}).log_now) ++logs;
    }
    CHECK(logs >= 2 && logs <= 4, "%d duty log lines in 30 s", logs);
}

void timers_survive_ms_wrap() {
    const uint32_t base = 0xFFFFF000u;
    Controller c;
    c.reset(Mode::Quiet, false, base);
    Outputs o{};
    for (uint32_t k = 0; k <= 5u; ++k) {
        o = c.step({base + k * 1000u, true, 66000, 0});
        CHECK(!(o.flags & kFlagStalled), "stalled early at step %u", k);
    }
    o = c.step({base + 6000u, true, 66000, 0});
    CHECK(o.flags & kFlagStalled, "stall timer broke across the ms wrap");
}

struct Case {
    const char *name;
    void (*fn)();
};

const Case kCases[] = {
    {"select_explicit_modes", select_explicit_modes},
    {"select_default_by_clock", select_default_by_clock},
    {"select_unknown_value_falls_back", select_unknown_value_falls_back},
    {"pios_curve_steps", pios_curve_steps},
    {"pios_curve_hysteresis", pios_curve_hysteresis},
    {"spin_up_4s", spin_up_4s},
    {"max_mode_always_255", max_mode_always_255},
    {"frosty_idle_sits_at_floor", frosty_idle_sits_at_floor},
    {"frosty_load_step_reaches_full_fast", frosty_load_step_reaches_full_fast},
    {"quiet_settles_near_target", quiet_settles_near_target},
    {"quiet_tolerates_sensor_noise", quiet_tolerates_sensor_noise},
    {"frosty_tolerates_sensor_noise", frosty_tolerates_sensor_noise},
    {"anti_windup_recovers", anti_windup_recovers},
    {"safeguard_latch_68_60", safeguard_latch_68_60},
    {"safeguard_off_when_not_overclocked", safeguard_off_when_not_overclocked},
    {"safeguard_follows_runtime_overclock", safeguard_follows_runtime_overclock},
    {"stall_detected_after_6s", stall_detected_after_6s},
    {"stall_not_detected_at_low_duty", stall_not_detected_at_low_duty},
    {"stall_latch_overrides_curve", stall_latch_overrides_curve},
    {"temp_fail_after_3", temp_fail_after_3},
    {"temp_fail_keeps_safeguard", temp_fail_keeps_safeguard},
    {"log_rate_limit", log_rate_limit},
    {"timers_survive_ms_wrap", timers_survive_ms_wrap},
};

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        for (const Case &k : kCases)
            std::printf("%s\n", k.name);
        return 2;
    }
    for (const Case &k : kCases) {
        if (std::strcmp(k.name, argv[1]) != 0) continue;
        g_case = k.name;
        k.fn();
        if (g_fails == 0) std::printf("PASS %s\n", k.name);
        return g_fails ? 1 : 0;
    }
    std::printf("unknown case %s\n", argv[1]);
    return 2;
}
