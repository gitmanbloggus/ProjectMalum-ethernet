# Fan control: target-temperature controller with an overclock safeguard

Date: 2026-12-15. Status: approved 2026-12-15 (clock-drop change declined).

## Why

Malum's standing bench configuration runs the Arm cores at 3.1 GHz (higher is wanted). At that clock the
limit is cooling, not silicon: above roughly 70 °C the overclocked SoC starts producing unexplained bit
flips. The fan is the lever we control. Today the kext drives one hardcoded curve, and its only thermal
protection drops the clock at 82 °C, which is well past the point where corruption starts.

Our own setup (Argon THRML 60 mm cooler on the Pi 5 fan header, 3.1 GHz) must stay as cold as the cooler
allows, however loud. Stock-clock users such as Jeff want the Raspberry Pi OS behaviour.

## Goals

- An automatic mode that finds the fan speed the cooler needs, with two goals: **frosty** (as cold as
  possible) and **quiet** (slowest fan that stays safely below the instability point).
- The Raspberry Pi OS curve as a preset, plus a fixed **max**.
- A safeguard that locks the fan at 100% once the die nears the instability point.
- Robust failure handling: stalled or missing fan, failed temperature reads.
- Defaults that do the right thing without configuration: overclocked → frosty, stock → Pi OS.

## Non-goals

- Per-cooler tuning tables. The controller adapts to the cooler, so profiles for coolers we do not own
  would be guesses (we have only the Argon THRML 60 mm to try).
- Argon ONE cases, whose fan is driven by the case's own controller over I2C, not the fan header.
- Runtime switching from macOS (sysctl or a settings UI). The mode is chosen at boot.
- Saving a learned curve across boots.

## Anti-goals

- Anything that lets an overclocked Pi sit above the safeguard temperature with the fan below 100%.
- A mode that can leave the fan stopped while the die is warm.

## Approaches considered

- **A. Preset curves only.** Simple and predictable, but "auto" would be a guess, and so would curves for
  coolers we cannot try.
- **B. Target-temperature controller (chosen).** A PI controller with a rate-of-rise term holds a target
  die temperature. Frosty and quiet are two targets and floors. The Pi OS curve stays as a plain preset.
  It adapts to any cooler and load without calibration.
- **C. Calibration sweeps stored in NVRAM.** The most literally "learned", but it needs a load generator,
  persistent storage and a calibration step: a lot of moving parts for little over B.

## Design

**Modes**, from boot-arg `malum_fan=frosty|quiet|pios|max`:

| Mode | Behaviour |
|------|-----------|
| frosty | Target 45 °C, fan floor 40%. Runs the fan hard to keep maximum headroom. |
| quiet | Target 60 °C, fan floor = the cooler's minimum spin speed. |
| pios | Raspberry Pi OS curve: 50 / 60 / 67.5 / 75 °C → 75 / 125 / 175 / 250 of 255, 5 °C hysteresis. |
| max | 100% always. |

With no boot-arg (or an unknown value, which is logged): an Arm target clock above 2.4 GHz selects
**frosty**, otherwise **pios**. Our bench therefore gets frosty with no configuration.

**Controller (frosty, quiet).** Runs on the existing thermal watchdog thread, every 1 s (today 2 s).
Duty = feed-forward + Kp·(T − target) + Ki·∫(T − target) + Kd·dT/dt, clamped to [floor, 255], with
anti-windup (the integral stops growing while the output is clamped). The rate-of-rise term catches
overclock load spikes before the average temperature moves. Gains are chosen so that a step from idle to
full load moves the fan to 100% within a few seconds. They are tuned on host against a simple thermal
model, then checked once on our bench.

**Safeguard (overclock only, all modes).** When the Arm target clock is above 2.4 GHz:

- At or above **68 °C** the fan is locked at 100%, latched until the die is back at or below **60 °C**.
  It engages 2 °C before the reported ~70 °C onset.
- The existing clock drop (2.4 GHz at 82 °C, restored at 72 °C) is unchanged in every mode. Lowering it
  to 75 °C for overclocked boots was considered and declined: most of the bit flips seen above 70 °C
  correct themselves, and the fan lock comes first.

**Failure handling.**

- *Stalled or missing fan:* duty at or above 30% for 6 s with the tach reading 0 → force 100% and log
  `[RAVYN-FAN] stalled` (once per stall, and again when the tach recovers). The 82 °C clock drop remains
  the backstop.
- *Temperature read failure:* 3 consecutive failures → 100% until reads succeed again.
- *Boot:* the existing 4 s spin-up kick at 100% stays.

**Logging.** One line on mode selection (mode, target, floor, why). Duty changes are logged at most once
every 10 s, or immediately on safeguard, stall or clock-drop transitions.

**Structure.** The controller, curve, safeguard and stall logic are a small header of pure functions:
inputs (temperature, tach, time, mode, clock) and outputs (duty, flags). No MMIO or kernel calls, so it
compiles and is unit-tested on host. `vc_mailbox.cpp` keeps the hardware: PWM, tach and the mailbox
temperature and clock calls. The stale comment claiming the curve comes from config.txt goes away.

## Testing

- Host unit tests of the pure logic, covering:
  - mode selection and defaults;
  - the Pi OS curve with hysteresis;
  - the PI controller settling on a thermal model, and anti-windup;
  - the safeguard latching at 68 °C and releasing at 60 °C;
  - stall detection;
  - temperature-read failure.
- One bench boot on our Pi (Argon THRML 60 mm, 3.1 GHz), checking:
  - the mode line;
  - the fan responding to a CPU load;
  - the temperatures held.

  No other coolers are tested.

## Left to the builder

- Exact PI gains, within the stated response.
- Where the host test lives in the existing `tests/` setup.
- The tach threshold that counts as "0": the register reads 0 at rest and thousands when spinning.
