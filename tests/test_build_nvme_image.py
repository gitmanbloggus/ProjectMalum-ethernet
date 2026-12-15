#!/usr/bin/env python3
"""Tests for build_nvme_image.provision_data (the headless Data-volume setup)."""
from __future__ import annotations

import ipaddress
import os
import plistlib
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "malum-xlate"))

import build_nvme_image as bni  # noqa: E402

KEY = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAITestKey jeff@macmini"


@unittest.skipUnless(os.geteuid() == 0, "chowns to root")
class TestProvisionData(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.data = Path(self.tmp.name)

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def disabled(self) -> dict:
        return plistlib.loads((self.data / "private/var/db/com.apple.xpc.launchd/disabled.plist").read_bytes())

    def test_ssh_and_static_ip(self) -> None:
        bni.provision_data(self.data, KEY, ipaddress.IPv4Interface("10.0.2.250/24"), "malum", "America/Chicago")
        self.assertEqual(self.disabled(), {"com.apple.WindowServer": True, "com.apple.DumpPanic": True,
                                           "com.openssh.sshd": False})
        keys = self.data / "private/var/root/.ssh/authorized_keys"
        self.assertEqual(keys.read_text(), KEY + "\n")
        self.assertEqual(keys.stat().st_mode & 0o777, 0o600)
        self.assertEqual(keys.parent.stat().st_mode & 0o777, 0o700)
        self.assertEqual((self.data / "private/etc/ssh/sshd_config.d/000-malum.conf").read_text(), "UsePAM no\n")
        daemon = plistlib.loads((self.data / "Library/LaunchDaemons/local.malum.en0.plist").read_bytes())
        self.assertEqual(daemon["ProgramArguments"],
                         ["/sbin/ifconfig", "en0", "inet", "10.0.2.250", "netmask", "255.255.255.0", "alias"])
        self.assertTrue(daemon["RunAtLoad"])
        netsetup = plistlib.loads((self.data / "Library/LaunchDaemons/local.malum.netsetup.plist").read_bytes())
        self.assertEqual(netsetup["ProgramArguments"], ["/bin/sh", "-c",
                         "/usr/sbin/networksetup -detectnewhardware; /usr/sbin/scutil --set ComputerName malum; "
                         "/usr/sbin/scutil --set LocalHostName malum; /usr/sbin/scutil --set HostName malum; "
                         "/usr/sbin/systemsetup -settimezone America/Chicago"])

    def test_keeps_existing_overrides_and_skips_optional_parts(self) -> None:
        path = self.data / "private/var/db/com.apple.xpc.launchd/disabled.plist"
        path.parent.mkdir(parents=True)
        path.write_bytes(plistlib.dumps({"com.apple.ftpd": True}))
        bni.provision_data(self.data, None, None)
        self.assertEqual(self.disabled(), {"com.apple.ftpd": True, "com.apple.WindowServer": True,
                                           "com.apple.DumpPanic": True})
        self.assertFalse((self.data / "private/var/root/.ssh").exists())
        self.assertEqual([f.name for f in (self.data / "Library/LaunchDaemons").iterdir()],
                         ["local.malum.netsetup.plist"])


if __name__ == "__main__":
    unittest.main()
