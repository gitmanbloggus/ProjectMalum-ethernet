#!/usr/bin/env python3
"""Host tests for the kext fan logic (malum-kext/fan_control.hpp), via the C++ driver fan_control_driver.cpp."""
from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
KEXT = REPO_ROOT / "malum-kext"
DRIVER = Path(__file__).resolve().parent / "fan_control_driver.cpp"

CASES = [
    "select_explicit_modes",
    "select_default_by_clock",
    "select_unknown_value_falls_back",
    "pios_curve_steps",
    "pios_curve_hysteresis",
    "spin_up_4s",
    "max_mode_always_255",
    "frosty_idle_sits_at_floor",
    "frosty_load_step_reaches_full_fast",
    "quiet_settles_near_target",
    "quiet_tolerates_sensor_noise",
    "frosty_tolerates_sensor_noise",
    "anti_windup_recovers",
    "safeguard_latch_68_60",
    "safeguard_off_when_not_overclocked",
    "safeguard_follows_runtime_overclock",
    "stall_detected_after_6s",
    "stall_not_detected_at_low_duty",
    "stall_latch_overrides_curve",
    "temp_fail_after_3",
    "temp_fail_keeps_safeguard",
    "log_rate_limit",
    "timers_survive_ms_wrap",
]


def _compiler() -> str | None:
    return shutil.which("clang++") or shutil.which("g++")


class TestFanControl(unittest.TestCase):
    exe: Path
    _tmp: tempfile.TemporaryDirectory[str]

    @classmethod
    def setUpClass(cls) -> None:
        cxx = _compiler()
        if cxx is None:
            raise unittest.SkipTest("no C++ compiler (clang++ or g++)")
        cls._tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls._tmp.name) / "fan_control_driver"
        cmd = [cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(KEXT), str(DRIVER), "-o", str(cls.exe)]
        proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if proc.returncode != 0:
            cls._tmp.cleanup()
            raise AssertionError(f"driver failed to compile:\n{proc.stderr}")

    @classmethod
    def tearDownClass(cls) -> None:
        cls._tmp.cleanup()

    def run_case(self, name: str) -> None:
        proc = subprocess.run([str(self.exe), name], capture_output=True, text=True, check=False)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_driver_lists_exactly_these_cases(self) -> None:
        proc = subprocess.run([str(self.exe)], capture_output=True, text=True, check=False)
        self.assertEqual(proc.stdout.split(), CASES)

    def test_header_is_freestanding(self) -> None:
        cxx = _compiler()
        assert cxx is not None
        flags = ["-std=c++20", "-ffreestanding", "-nostdlib", "-fno-builtin", "-fno-exceptions", "-fno-rtti"]
        flags += ["-Wall", "-Wextra", "-Werror", "-c", "-o", os.devnull, "-x", "c++"]
        if "clang" in Path(cxx).name:
            # The kext builds with -mgeneral-regs-only: any floating point in the header fails here.
            flags += ["--target=aarch64-none-elf", "-mgeneral-regs-only"]
        proc = subprocess.run(
            [cxx, *flags, "-I", str(KEXT), "-"],
            input='#include "fan_control.hpp"\nuint32_t probe(ravyn::fanctl::Controller &c) '
            "{ return c.step({0, true, 50000, 0}).duty; }\n",
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)


def _make_case(name: str):
    def test(self: TestFanControl) -> None:
        self.run_case(name)

    test.__name__ = f"test_{name}"
    return test


for _name in CASES:
    setattr(TestFanControl, f"test_{_name}", _make_case(_name))


if __name__ == "__main__":
    unittest.main()
