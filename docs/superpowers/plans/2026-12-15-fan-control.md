# Fan Control Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the kext's hardcoded 4-step fan curve with boot-selectable modes (frosty, quiet, pios, max), a target-temperature controller, an overclock fan lock at 68 °C, and stall and temperature-failure handling.

**Architecture:** All decisions live in a new header of pure integer functions, `malum-kext/fan_control.hpp`. It has no MMIO and no kernel calls, so the same code builds freestanding in the kext and on the host for unit tests. `vc_mailbox.cpp` keeps the hardware: it reads the temperature, tach and boot-arg, calls `Controller::step` once a second, writes the duty and prints the log lines the controller asks for.

**Tech Stack:** C++20, freestanding (`-ffreestanding -nostdlib -mgeneral-regs-only -fno-builtin -Werror`), so **no floating point anywhere in the header**. Host tests use Python `unittest`, which compiles a C++ driver with clang++ (g++ as fallback).

**Spec:** `docs/superpowers/specs/2026-12-15-fan-control-design.md`

## Global Constraints

- Duty is 0..255, where 255 = 100%. There is no "110%": 255 is the hardware maximum.
- Overclocked means Arm target clock > 2,400,000,000 Hz (`kThermalSafeArmHz`).
- frosty: target 45 °C, floor 40% = 102. quiet: target 60 °C, floor 55 (the existing `kMinLevel`, the gentle minimum spin).
- pios: 50 / 60 / 67.5 / 75 °C → 75 / 125 / 175 / 250, 5 °C hysteresis, 0 below the first step.
- max: 255 always.
- Default with no or unknown `malum_fan`: overclocked → frosty, else pios. An unknown value is logged.
- Safeguard, overclocked boots only, all modes: ≥ 68.0 °C → 255, latched until ≤ 60.0 °C.
- Clock drop stays exactly as it is: 82 °C → 2.4 GHz / 800 MHz, restored at 72 °C. Do not change these constants.
- Stall: duty ≥ 77 (30%) for 6 s with tach "stopped" → 255. Log once per stall and once on recovery.
- Temperature failure: 3 consecutive failed reads → 255 until a read succeeds.
- Spin-up: 255 for the first 4 s after init, as today.
- Poll period 1 s (was 2 s). Duty log lines at most once per 10 s, but immediate on safeguard, stall, temperature-failure and clock-drop transitions.
- Commit as cam396 <cam396@users.noreply.github.com>. No trailers. **No push.**
- Integer math only in `fan_control.hpp`: temperatures in milli-°C, time in ms.

## Review Focus

1. **A boot-arg typo such as `malum_fan=frost`** should log as unknown and fall back to the clock-based default, never to "fan off". Task 1 adds `select_unknown_value_falls_back`.
2. **A temperature dropping below the pios first step while a stall is latched**: duty 0 must not count as a stall, and the latched 255 must not be lost to the curve. Task 1 adds `stall_not_detected_at_low_duty` and `stall_latch_overrides_curve`.
3. **The `now_ms` clock wraps or jumps** (uint32 ms wraps after 49 days). Elapsed time must use unsigned subtraction so stall and log timers keep working. Task 1 adds `timers_survive_ms_wrap`.
4. **A temperature read that fails while the safeguard is latched** must keep 255. Clearing the latch on failure would be wrong. Task 1 adds `temp_fail_keeps_safeguard`.
5. **A stock-clock boot (Jeff's)** must never latch the 68 °C lock or change the default away from pios. Task 1 adds `safeguard_off_when_not_overclocked`.

---

### Task 1: Pure fan logic header and host tests

**Files:**
- Create: `malum-kext/fan_control.hpp`
- Create: `tests/fan_control_driver.cpp`: one test case per `argv[1]`, which prints `FAIL <case>: <detail>` and exits 1 on failure, or prints `PASS <case>` and exits 0.
- Create: `tests/test_fan_control.py`
  - In `setUpClass`, compile the driver once into a temp dir with `[cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I", REPO_ROOT/"malum-kext", driver, "-o", exe]`, where `cxx = shutil.which("clang++") or shutil.which("g++")`. If neither exists, `skipTest`.
  - Add one `test_<case>` method per driver case, which runs `[exe, case]` and asserts returncode 0 with stdout in the message.
  - Also compile the header freestanding once (`test_header_is_freestanding`). Use `-ffreestanding -nostdlib -fno-builtin -fno-exceptions -fno-rtti -fsyntax-only -x c++` on a one-line TU, `#include "fan_control.hpp"`. With clang, also pass `--target=aarch64-none-elf -mgeneral-regs-only`, which proves there is no FP. If only g++ is available, skip the target flags.

**Interfaces:**
- Produces, in `namespace ravyn::fanctl`, header-only and every function `constexpr`/`inline noexcept`:
  - `enum class Mode : uint8_t { Frosty, Quiet, Pios, Max };`
  - `struct ModeChoice { Mode mode; bool from_arg; bool unknown_arg; };`
  - `ModeChoice select_mode(const char *arg, uint32_t arm_target_hz) noexcept;`
    - `arg` is nullptr when the boot-arg is absent.
    - It compares exact lowercase "frosty", "quiet", "pios" and "max" with its own string compare, because there is no libc.
  - `const char *mode_name(Mode) noexcept;`
  - `uint32_t pios_level(uint32_t temp_millic, uint32_t prev_level) noexcept;` gives the curve with hysteresis. In `step`, `prev_level` is the last *curve* level, not a latched 255, so a released latch lands on the curve.
  - `struct Inputs { uint32_t now_ms; bool temp_ok; uint32_t temp_millic; uint32_t tach; };`
  - Flag bits `kFlagSpinUp = 1, kFlagSafeguard = 2, kFlagStalled = 4, kFlagTempFail = 8`.
  - `struct Outputs { uint32_t duty; uint32_t flags; bool log_now; };`
    - `log_now` = the caller should print a duty line now: on a flag transition, or when the duty changed and ≥ 10,000 ms have passed since the last logged line.
  - `class Controller`:
    - `void reset(Mode mode, bool overclocked, uint32_t now_ms) noexcept;`
    - `Outputs step(const Inputs &in) noexcept;`
    - `uint32_t target_millic() const noexcept;` returns 0 for pios and max.
    - `uint32_t floor_level() const noexcept;`
  - Constants used by Task 2: `kPollMs = 1000`, `kOverclockArmHz = 2400000000u`.

Each `step` follows this precedence:
1. During spin-up, return 255.
2. Update the temperature-failure count. On failure there is no new temperature, so hold the last duty, or 255 once the count reaches 3.
3. Apply the safeguard latch: if overclocked and T ≥ 68000 → latched; if T ≤ 60000 → released.
4. Compute the base duty for the mode (PI+D controller, pios curve, or 255).
5. Run the stall detector, using the duty that was actually applied in the previous step.
6. Output = 255 if any of spin-up, temperature failure, safeguard or stall is active, else the base duty.

The controller's integral does not grow while the output is held at 255 by a latch.

- [ ] **Step 1: Write the failing tests.** Write `tests/fan_control_driver.cpp` and `tests/test_fan_control.py` with these cases. All numbers below are the assertions.
  - `select_explicit_modes`: "frosty"/"quiet"/"pios"/"max" give that mode with `from_arg=true`, both at 2.4 GHz and at 3.1 GHz.
  - `select_default_by_clock`: nullptr at 3,100,000,000 → Frosty. nullptr at 2,400,000,000 → Pios (exactly 2.4 GHz is not overclocked).
  - `select_unknown_value_falls_back`: "frost" at 3.1 GHz → Frosty with `unknown_arg=true`. "" at 2.4 GHz → Pios with `unknown_arg=true`.
  - `pios_curve_steps`: `pios_level(49999, 0)=0`, `(50000,0)=75`, `(60000,0)=125`, `(67500,0)=175`, `(75000,0)=250`, `(90000,0)=250`.
  - `pios_curve_hysteresis`: `pios_level(46000, 75)=75`, `(44999, 75)=0`, `(56000, 125)=125`, `(54999, 125)=75`.
  - `spin_up_4s`: after `reset(Frosty, true, 0)`, steps at now = 0, 1000, 2000 and 3000 give 255 with `kFlagSpinUp`. The step at 4000 does not have `kFlagSpinUp`.
  - `max_mode_always_255`: Max at 30 °C over 20 steps gives 255 every time.
  - `frosty_idle_sits_at_floor`: the thermal model (below) at idle 3 W, 600 s → duty == 102 at the end and the die stays < 45000.
  - `frosty_load_step_reaches_full_fast`: settle idle 300 s, then 12 W → duty == 255 within 5 steps (5 s) of the step.
  - `quiet_settles_near_target`: Quiet at 8 W for 900 s. Over the last 120 s the die is within 60000 ± 2000 and the duty stays inside one band ≤ 20 wide that does not touch 255.
  - `anti_windup_recovers`: Frosty at 12 W for 600 s (pinned at 255), then 3 W → duty < 255 within 15 s of the drop.
  - `safeguard_latch_68_60`: Pios overclocked.
    - T=67900 → no `kFlagSafeguard`.
    - T=68000 → 255 + flag.
    - T=61000 → still flagged.
    - T=60000 → released, and duty back on the curve (`pios_level(60000, ·)`).
  - `safeguard_off_when_not_overclocked`: Pios with `overclocked=false`, T=70000 → duty 175 and no flag.
  - `stall_detected_after_6s`: `reset(Quiet, false, 0)`, T=66000 (the duty sits well above 77), tach 0 every step. The stall timer runs during spin-up too, since a fan that never starts is a stall.
    - No `kFlagStalled` at now ≤ 5000.
    - Flag + 255 at now = 6000.
    - Then tach 5000 → flag cleared within 1 step.
    - `log_now` true on both transitions.
  - `stall_not_detected_at_low_duty`: Pios at 40000 (duty 0) with tach 0 for 30 s → never flagged.
  - `stall_latch_overrides_curve`: while stalled, drop T to 40000 with tach still 0 → duty stays 255.
  - `temp_fail_after_3`: 2 failed reads → duty unchanged and no flag. 3rd → 255 + `kFlagTempFail`. A good read → flag cleared.
  - `temp_fail_keeps_safeguard`: latch the safeguard at 70000, then 1 failed read → still 255 + `kFlagSafeguard`.
  - `log_rate_limit`: in Quiet, starting after spin-up has ended, with the duty moving on every step for 30 s and no flag transitions, `log_now` is true at most 4 times (the first step plus ≤ 1 per 10 s).
  - `timers_survive_ms_wrap`: reset at now = 0xFFFFF000. A stall started just before the wrap is still flagged 6 s later, after the wrap.
  - `header_is_freestanding`: done in Python as described above.

  The thermal model goes in the driver only, with plain doubles, since this is host code. Each 1 s step:
  - `T += (Tamb + P / G − T) / tau`
  - `G = 0.08 + 0.42 · duty / 255` (W/°C)
  - `Tamb = 25 °C`, `tau = 8 s`
  - The controller sees `T` converted to milli-°C and `tach = duty ≥ 30 ? 4000 + 4 · duty : 0`.

- [ ] **Step 2: Run the tests and watch them fail.**
  Run: `cd /mnt/build/ProjectMalum/wt-fanctl && python3 -m unittest tests.test_fan_control -v`
  Expected: the compile fails in `setUpClass` with `fan_control.hpp: No such file`, which shows as an error.

- [ ] **Step 3: Implement `malum-kext/fan_control.hpp` to the interfaces above.**
  - The only include is `<stdint.h>`.
  - Controller, in integer math:
    - `e = T − target` (m°C);
    - `d` = (T − T_prev) per step, in m°C/s;
    - `duty = floor + e·Kp/1000 + I/1000 + d·Kd/1000`, clamped to [floor, 255];
    - `I += e·Ki` only when the unclamped output is inside the range (anti-windup);
    - use `int64_t` for intermediates.
  - Choose Kp, Ki and Kd so the frosty, quiet and anti-windup cases pass. Start around Kp = 20, Ki = 1 and Kd = 30 (duty per °C, per °C·s and per °C/s). Write the chosen values with a one-line comment giving the response they produce.
  - Stopped tach threshold: `tach < 64` counts as stopped.

- [ ] **Step 4: Run the tests and see them pass.**
  Run: `python3 -m unittest tests.test_fan_control -v`
  Expected: every `test_*` passes, with none skipped on this box (clang++ is installed).

- [ ] **Step 5: Lint and commit.**
  - Run `ruff check tests` and `git clang-format --diff`. Expected: clean.
  - Commit with `git add -- malum-kext/fan_control.hpp tests/fan_control_driver.cpp tests/test_fan_control.py && git commit -m "kext: pure fan control logic (modes, PI controller, OC safeguard, stall) with host tests" -- malum-kext/fan_control.hpp tests/fan_control_driver.cpp tests/test_fan_control.py`

### Task 2: Wire the controller into the kext

**Files:**
- Modify: `malum-kext/vc_mailbox.cpp`
  - `thermal_watchdog_thread` (~L138);
  - the fan namespace (~L515–631): drop `kCurve`, `kHystMilliC`, `kMinLevel`, the stale "from config.txt" comment and the curve loop in `update`.
- Modify: `malum-kext/vc_mailbox.hpp`: the `ravyn::fan` declarations.
- Modify: `README.md`: the Fan Control row (L142) and the architecture line (L124), which describe the old 4-step curve and 2 s poll.

**Interfaces:**
- Consumes from Task 1: `ravyn::fanctl::select_mode`, `mode_name`, `Controller::reset` / `step` / `target_millic` / `floor_level`, `Inputs`, `Outputs`, the flag bits, `kPollMs` and `kOverclockArmHz`.
- Produces: `bool ravyn::fan::init(uint32_t arm_target_hz) noexcept` and `void ravyn::fan::update(bool temp_ok, uint32_t temp_millic, uint32_t now_ms, bool throttled) noexcept`.
  - Find the one current caller of `fan::init()` with `grep -rn "fan::init" malum-kext` and pass `ravyn::mbox`'s Arm target. Add a small accessor `uint32_t ravyn::mbox::arm_target_hz() noexcept` if `g` is not reachable from that caller.
  - The fan inits after Ethernet, which is after the mailbox has set `g.arm_target_hz`. Confirm that ordering with the same grep.

- [ ] **Step 1: Edit `init`.**
  - Read `malum_fan` with `char v[16] = {}; kpi_PE_parse_boot_argn("malum_fan", v, sizeof(v) - 1)`, following `apple_usb.cpp:352`. Pass `nullptr` to `select_mode` when it returns false.
  - Call `reset(mode, arm_target_hz > kOverclockArmHz, now_ms)`.
  - Keep the existing RP1 register log, and log one mode line:
    `[RAVYN-FAN] mode=<name> target=<t> C floor=<f>/255 (<boot-arg|default: arm N MHz>)`
  - If `unknown_arg` is set, also log `[RAVYN-FAN] unknown malum_fan='<v>', using <name>`.

- [ ] **Step 2: Edit `update`.**
  - Read the tach.
  - Call `step({now_ms, temp_ok, temp_millic, tach})`.
  - If the duty changed, `set_level(out.duty)`.
  - If `out.log_now`, or `throttled` changed since the last call, log
    `[RAVYN-FAN] die=<T> C -> fan <d>/255 tach=<n> [spinup][safeguard][stalled][tempfail][throttled]`.
  - On the transition into `kFlagStalled`, log `[RAVYN-FAN] stalled: duty>=30% with tach 0 for 6 s -> 100%`. On the transition out, log `[RAVYN-FAN] tach recovered`.

- [ ] **Step 3: Edit `thermal_watchdog_thread`.**
  - Sleep `fanctl::kPollMs` instead of 2000.
  - Keep a local ms counter advanced by `kPollMs` each loop. There is no clock KPI in this file; check `vma2_kpi.hpp` and use a monotonic one if it exists.
  - Call `fan::update(ok, temp, now_ms, g.thermal_throttled)` **before** the `if (!ok) continue;`, so failed reads reach the controller.
  - The 82000/72000 branch stays byte-for-byte the same apart from now running every 1 s.

- [ ] **Step 4: Update the README** so the Fan Control row and the architecture line describe the four modes, the default, the 68 °C OC lock and the 1 s poll. Use the same terse style as the row today.

- [ ] **Step 5: Check the kext builds.**
  Run: `python3 malum-kext/build_malum_kext.py --compile-only --synthetic-kpi`
  Expected: exit 0 with no warnings (`-Werror`). If `--synthetic-kpi` is not accepted with `--compile-only`, run whatever combination `scripts/check.sh` uses for its kext compile step.

- [ ] **Step 6: Run the full check.**
  Run: `bash scripts/check.sh`
  Expected: all 8 stages pass, `test_fan_control` included.

- [ ] **Step 7: Commit.**
  `git commit -m "kext: drive the fan from fan_control (malum_fan= modes, 1 s poll, OC lock at 68 C)" -- malum-kext/vc_mailbox.cpp malum-kext/vc_mailbox.hpp README.md`
  Add any other file Step 2's grep forced you to touch.

### Task 3: One bench boot on our Pi

The rig is the Argon THRML 60 mm on the fan header at 3.1 GHz, with no boot-arg, so the default should select frosty.

**Files:** none in the repo. The runner and hook go in `work_rwa/`, derived from `pi_s23_run.ps1` / `pi_s23_hook.sh`, named `pi_fan1_run.ps1` / `pi_fan1_hook.sh`.

- [ ] **Step 1: Build the boot image.**
  - Build a `kernel_2712.img` with this branch's kext, using the same `build_malum_kext.py` inputs (`--kc-ref` / `--kc-in`) and the same image packing as the current baseline kernel (`e797b4ba…`). The provenance is in the `feat/desk` notes and `malum-plugin-deploy` memory.
  - Stage it as the runner's TFTP override. The runner must restore and re-verify the baseline config (`384247864d08…`) and kernel (`e797b4ba…`) sha256 at the end, like the s23 runner.

- [ ] **Step 2: Boot and load.**
  - The hook waits for the desktop.
  - Then it runs 4× `yes > /dev/null` for 180 s, then stops them and idles 120 s.
  - It captures the UART log.

- [ ] **Step 3: Check the log.** Pass means all of these hold:
  - `[RAVYN-FAN] mode=frosty target=45 C floor=102/255 (default: arm 3100 MHz)` appears once;
  - `spinup` is flagged for 4 s and then cleared;
  - the duty climbs to 255 within ~5 s of the load starting and returns toward 102 after it stops;
  - the die peak under load is logged;
  - there is no `stalled`, `tempfail` or `safeguard` (if `safeguard` shows up, the cooler cannot hold 3.1 GHz under this load, which is a finding to report, not a test failure);
  - there is no `[RAVYN-THERMAL]` clock drop;
  - the runner prints both baseline hashes intact.

- [ ] **Step 4: Report** the mode line, the peak and idle temperatures and the duty trace to Cam. **Do not push.**
