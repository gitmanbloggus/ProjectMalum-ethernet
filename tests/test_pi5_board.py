"""Run the Pi 5 board policy against synthetic firmware and I/O samples."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

TESTS = Path(__file__).resolve().parent


class TestPi5Board(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cxx = shutil.which("clang++") or shutil.which("g++")
        if not cxx:
            raise unittest.SkipTest("no host C++ compiler")
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.exe = Path(tmp.name) / "pi5_board_driver"
        subprocess.run(
            [
                cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I", TESTS.parent / "malum-kext", TESTS / "pi5_board_driver.cpp",
                "-o", cls.exe,
            ],
            check=True,
        )

    def run_case(self, name):
        subprocess.run([self.exe, name], check=True)

    def test_serial_words(self):
        self.run_case("serial_words")

    def test_tag_reply(self):
        self.run_case("tag_reply")

    def test_measured_reply(self):
        self.run_case("measured_reply")

    def test_throttle_transitions(self):
        self.run_case("throttle_transitions")

    def test_throttle_history(self):
        self.run_case("throttle_history")

    def test_fan_rpm(self):
        self.run_case("fan_rpm")

    def test_fan_stall_status(self):
        self.run_case("fan_stall_status")

    def test_status_cache(self):
        self.run_case("status_cache")

    def test_led_modes(self):
        self.run_case("led_modes")

    def test_led_mux(self):
        self.run_case("led_mux")

    def test_led_pulses(self):
        self.run_case("led_pulses")

    def test_led_wrap(self):
        self.run_case("led_wrap")

    def test_rtc_reply(self):
        self.run_case("rtc_reply")

    def test_charge_opt_in(self):
        self.run_case("charge_opt_in")

    def test_charge_invalid(self):
        self.run_case("charge_invalid")

    def test_charge_clamp(self):
        self.run_case("charge_clamp")

    def test_charge_no_write(self):
        self.run_case("charge_no_write")

    def test_battery_low(self):
        self.run_case("battery_low")

    def test_battery_unread(self):
        self.run_case("battery_unread")
