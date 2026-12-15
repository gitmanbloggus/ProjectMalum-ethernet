#!/usr/bin/env python3
"""Build a raw macOS 27 disk image for the Pi 5's NVMe SSD (run on a Mac, with sudo).

Layout (GPT): EFI; an APFS container holding the stock System volume copied block-for-block from the
decrypted OS image plus Data (volume-grouped with System), Preboot and VM volumes; and a 2 GiB iSC
container (iSCPreboot, xART, Hardware). Data is seeded from the System volume's Data template and set
up for headless use; the SystemOS and AppOS cryptexes are copied into Preboot/Cryptexes/{OS,App}.
xART's role needs an entitlement the Mac can't honor, so one single-user boot sets it (see README).
Write the result to the SSD from Raspberry Pi OS with dd (see README).
"""
from __future__ import annotations

import argparse
import ipaddress
import os
import plistlib
import re
import subprocess
import sys
from pathlib import Path

import gpt

ROOTFS = Path(os.environ.get("MALUM_ROOTFS_DIR", "build/macos27-rootfs"))
OS_DMG, SYSTEMOS_DMG, APPOS_DMG = "141-12228-174.dmg", "141-12293-176.dmg", "141-12233-179.dmg"
APFS_GROW_SRC = Path(__file__).with_name("apfs_grow.c")
ISC_TYPE = "69646961-6700-11AA-AA11-00306543ECAC"
ISC_BYTES = 2 << 30
ISC_VOLUMES = (("iSCPreboot", "b"), ("xART", None), ("Hardware", "h"))  # xART role 256 needs an entitlement; set on the Pi
XART_ENTITLEMENT = "com.apple.private.apfs.xart"
XART_ROLE = 256
DISABLED_SERVICES = {"com.apple.WindowServer": True, "com.apple.DumpPanic": True}  # crash-loop without the GPU bundle


def run(*cmd: str) -> str:
    print("+", " ".join(cmd), flush=True)
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"{cmd[0]} failed ({r.returncode}):\n{r.stdout}{r.stderr}")
    return r.stdout


def plist(*cmd: str) -> dict:
    return plistlib.loads(subprocess.run(cmd, check=True, capture_output=True).stdout)


def attach(path: Path, *opts: str) -> list[dict]:
    return plist("hdiutil", "attach", "-plist", "-nobrowse", *opts, str(path))["system-entities"]


APFS_CONTAINER_HINT = "EF57347C-0000-11AA-AA11-00306543ECAC"  # synthesized container disks


def whole_disk(entities: list[dict]) -> str:
    """The attached image's own disk, not a partition or the APFS container macOS synthesizes."""
    disks = [e["dev-entry"] for e in entities if e.get("content-hint") != APFS_CONTAINER_HINT]
    return min(disks, key=len)


def apfs_partition(disk: str) -> str:
    info = plist("diskutil", "list", "-plist", disk)["AllDisksAndPartitions"][0]
    if not info.get("Partitions"):
        container_for_store(disk)  # whole-disk APFS physical store, no partition map
        return disk
    parts = ["/dev/" + p["DeviceIdentifier"] for p in info.get("Partitions", []) if p.get("Content") == "Apple_APFS"]
    if len(parts) != 1:
        raise SystemExit(f"expected one Apple_APFS partition on {disk}, got {parts}")
    return parts[0]


def raw(dev: str) -> str:
    return dev.replace("/dev/disk", "/dev/rdisk")


def container_for_store(store: str) -> dict:
    for c in plist("diskutil", "apfs", "list", "-plist")["Containers"]:
        if any("/dev/" + s["DeviceIdentifier"] == store for s in c["PhysicalStores"]):
            return c
    raise SystemExit(f"no APFS container on {store}")


def volume_with_role(container: dict, role: str) -> str | None:
    for v in container["Volumes"]:
        if role in v.get("Roles", []):
            return v["DeviceIdentifier"]
    return None


def mount(dev: str) -> Path:
    run("diskutil", "mount", dev)
    run("diskutil", "enableOwnership", dev)
    return Path(plist("diskutil", "info", "-plist", dev)["MountPoint"])


def build_apfs_grow(out: Path, xart_out: Path) -> None:
    """Ad-hoc signed, so malum_pack.py --extra-bins can put the CDHash in the TrustCache. The second
    copy also claims the xART entitlement, honored because the TrustCache makes it a platform binary."""
    run("clang", "-arch", "arm64", "-O2", "-o", str(out), str(APFS_GROW_SRC))
    run("codesign", "-s", "-", "-f", str(out))
    ents = out.with_suffix(".entitlements")
    ents.write_text('<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" '
                    '"http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n'
                    f'<plist version="1.0"><dict><key>{XART_ENTITLEMENT}</key><true/></dict></plist>\n')
    run("cp", str(out), str(xart_out))
    run("codesign", "-s", "-", "-f", "--entitlements", str(ents), str(xart_out))


def make_isc(disk: str) -> None:
    parts = plist("diskutil", "list", "-plist", disk)["AllDisksAndPartitions"][0]["Partitions"]
    isc = ["/dev/" + p["DeviceIdentifier"] for p in parts if p.get("Content") in ("Apple_APFS_ISC", ISC_TYPE)]
    if len(isc) != 1:
        sys.exit(f"expected one iSC partition on {disk}, got {isc}")
    (name, role), *rest = ISC_VOLUMES
    run("newfs_apfs", "-v", name, "-R", role, isc[0])  # first volume formats the container
    container = "/dev/" + container_for_store(isc[0])["ContainerReference"]
    for name, role in rest:
        run("newfs_apfs", "-A", "-v", name, *(("-R", role) if role else ()), container)


def group_system_data(grow: Path, system: str) -> bool:
    """Volume-group System (index 0) and Data (index 1); False if macOS refuses."""
    roles = []
    for idx in ("0", "1"):
        out = subprocess.run([str(grow), "getrole", system, idx], capture_output=True, text=True).stdout
        roles.append(int(m.group(1)) if (m := re.search(r"old_role=(\d+)", out)) else None)
    if roles != [1, 64]:
        print(f"[NVME-IMG] volume roles {roles}, expected [1, 64] (System, Data): not grouping", flush=True)
        return False
    r = subprocess.run([str(grow), "vgadd", system, "0", "1"], capture_output=True, text=True)
    print(r.stdout, end="", flush=True)
    return r.returncode == 0


def root_file(path: Path, content: bytes, mode: int = 0o644) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(content)
    os.chown(path, 0, 0)
    path.chmod(mode)


def provision_data(data: Path, ssh_key: str | None, ip: ipaddress.IPv4Interface | None,
                   hostname: str | None = None, timezone: str | None = None) -> None:
    disabled_path = data / "private/var/db/com.apple.xpc.launchd/disabled.plist"
    disabled = plistlib.loads(disabled_path.read_bytes()) if disabled_path.exists() else {}
    disabled.update(DISABLED_SERVICES)
    if ssh_key:
        disabled["com.openssh.sshd"] = False
        ssh_dir = data / "private/var/root/.ssh"
        ssh_dir.mkdir(parents=True, exist_ok=True)
        os.chown(ssh_dir, 0, 0)
        ssh_dir.chmod(0o700)
        root_file(ssh_dir / "authorized_keys", f"{ssh_key}\n".encode(), 0o600)
        root_file(data / "private/etc/ssh/sshd_config.d/000-malum.conf", b"UsePAM no\n")
    root_file(disabled_path, plistlib.dumps(disabled))
    # Creates the en0 network service (DHCP) on first boot, as Setup Assistant would; a no-op once it exists
    script = "/usr/sbin/networksetup -detectnewhardware"
    if hostname:
        script += "".join(f"; /usr/sbin/scutil --set {key} {hostname}"
                          for key in ("ComputerName", "LocalHostName", "HostName"))
    if timezone:
        script += f"; /usr/sbin/systemsetup -settimezone {timezone}"
    netsetup = {"Label": "local.malum.netsetup", "RunAtLoad": True, "ProgramArguments": ["/bin/sh", "-c", script]}
    root_file(data / "Library/LaunchDaemons/local.malum.netsetup.plist", plistlib.dumps(netsetup))
    if ip:
        daemon = {"Label": "local.malum.en0", "RunAtLoad": True,
                  "ProgramArguments": ["/sbin/ifconfig", "en0", "inet", str(ip.ip), "netmask", str(ip.netmask), "alias"]}
        root_file(data / "Library/LaunchDaemons/local.malum.en0.plist", plistlib.dumps(daemon))


def copy_cryptex(dmg: Path, dest: Path) -> None:
    ents = attach(dmg, "-readonly")
    try:
        mnt = next(e["mount-point"] for e in ents if "mount-point" in e)
        dest.mkdir(parents=True, exist_ok=True)
        run("ditto", mnt, str(dest))
    finally:
        run("hdiutil", "detach", whole_disk(ents))


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--rootfs-dir", type=Path, default=ROOTFS, help="decrypted images from extract_ipsw.py")
    ap.add_argument("--out", type=Path, default=Path("build/work/malum-nvme.img"))
    ap.add_argument("--size", default="48g", help="image size (mkfile syntax); the SSD can be larger")
    ap.add_argument("--root-ssh-key", type=Path, help="OpenSSH public key for root login (enables sshd)")
    ap.add_argument("--hostname", help="computer, local (Bonjour) and host name, e.g. malum")
    ap.add_argument("--timezone", help="time zone, e.g. America/Chicago (default: Pacific)")
    ap.add_argument("--ip", type=ipaddress.IPv4Interface, help="static en0 address, e.g. 10.0.2.250/24")
    args = ap.parse_args()
    if sys.platform != "darwin" or os.geteuid() != 0:
        sys.exit("run on macOS with sudo")
    ssh_key = args.root_ssh_key.read_text().strip() if args.root_ssh_key else None
    if ssh_key is not None and ("\n" in ssh_key or not ssh_key.startswith(("ssh-", "ecdsa-", "sk-"))):
        sys.exit(f"{args.root_ssh_key} is not a single OpenSSH public key")
    if args.hostname and not re.fullmatch(r"[A-Za-z0-9-]{1,63}", args.hostname):
        sys.exit("--hostname must be letters, digits and hyphens")
    if args.timezone and not re.fullmatch(r"[A-Za-z0-9_+-]+(/[A-Za-z0-9_+-]+)*", args.timezone):
        sys.exit("--timezone must be a zone name like America/Chicago")
    if args.ip and args.ip.network.prefixlen == 32:
        sys.exit("--ip needs a prefix length, e.g. 10.0.2.250/24")
    for name in (OS_DMG, SYSTEMOS_DMG, APPOS_DMG):
        if not (args.rootfs_dir / name).is_file():
            sys.exit(f"missing {args.rootfs_dir / name}: run extract_ipsw.py --images --decrypt first")
    if args.out.exists():
        sys.exit(f"{args.out} exists; remove it first")

    args.out.parent.mkdir(parents=True, exist_ok=True)
    grow = args.out.with_name("apfs_grow")
    grow_xart = args.out.with_name("apfs_grow_xart")
    build_apfs_grow(grow, grow_xart)
    # Block-copy the OS image's container (sealed System volume intact) into an APFS partition of the
    # same size followed by free space, which resizeContainer then grows into.
    os_ents = attach(args.rootfs_dir / OS_DMG, "-readonly", "-nomount")
    try:
        src = apfs_partition(whole_disk(os_ents))
        src_bytes = plist("diskutil", "info", "-plist", src)["TotalSize"]
        part_bytes = ((src_bytes + (1 << 20) - 1) & ~((1 << 20) - 1)) + (1 << 20)  # diskutil may round down
        run("mkfile", "-n", args.size, str(args.out))
        ents = attach(args.out, "-imagekey", "diskimage-class=CRawDiskImage", "-nomount")
        disk = whole_disk(ents)
        run("diskutil", "partitionDisk", disk, "GPT", "APFS", "MalumTmp", f"{part_bytes}B", "Free Space", "Free", "R")
        target = apfs_partition(disk)
        if plist("diskutil", "info", "-plist", target)["TotalSize"] < src_bytes:
            sys.exit(f"partition {target} is smaller than the OS container ({src_bytes} B)")
        run("diskutil", "unmountDisk", "force", disk)
        subprocess.run(["dd", f"if={raw(src)}", f"of={raw(target)}", "bs=4m", "status=progress"], check=True)
    finally:
        run("hdiutil", "detach", whole_disk(os_ents))
    run("hdiutil", "detach", disk)
    with args.out.open("r+b") as f:  # apfs_boot_util aborts mount-phase-1 without an iSC container
        gpt.add_partition(f, ISC_BYTES, ISC_TYPE, "iSC")

    ents = attach(args.out, "-imagekey", "diskimage-class=CRawDiskImage", "-nomount")
    disk = whole_disk(ents)
    store = apfs_partition(disk)
    try:
        run("diskutil", "apfs", "resizeContainer", store, "0")
        make_isc(disk)
        c = container_for_store(store)
        cref = c["ContainerReference"]
        system = volume_with_role(c, "System")
        if not system:
            sys.exit("no System-role volume in the OS image's container")
        # The restore image's System volume isn't in a volume group, so diskutil refuses -groupWith.
        for role, name in (("D", "Data"), ("B", "Preboot"), ("V", "VM")):
            if not volume_with_role(container_for_store(store), name):
                run("diskutil", "apfs", "addVolume", cref, "APFS", name, "-role", role, "-nomount")
        c = container_for_store(store)

        sys_mnt = mount(system)
        data_mnt = mount(volume_with_role(c, "Data"))
        run("ditto", str(sys_mnt / "System/Library/Templates/Data"), str(data_mnt))
        provision_data(data_mnt, ssh_key, args.ip, args.hostname, args.timezone)
        # Malum's PAC rewriting fails cc_fips_test's integrity check, and launchd panics on that.
        run("mount", "-uw", str(sys_mnt))
        fips = sys_mnt / "usr/libexec/cc_fips_test"
        run("mv", str(fips), f"{fips}.orig")
        run("cp", str(sys_mnt / "usr/bin/true"), str(fips))
        run("cp", str(grow), str(sys_mnt / "usr/libexec/apfs_grow"))
        run("cp", str(grow_xart), str(sys_mnt / "usr/libexec/apfs_grow_xart"))
        preboot = mount(volume_with_role(c, "Preboot"))
        copy_cryptex(args.rootfs_dir / SYSTEMOS_DMG, preboot / "Cryptexes/OS")
        copy_cryptex(args.rootfs_dir / APPOS_DMG, preboot / "Cryptexes/App")
        grouped = group_system_data(grow, system)
        print(run("diskutil", "apfs", "list", cref), flush=True)
    finally:
        run("diskutil", "unmountDisk", "force", disk)
        run("hdiutil", "detach", disk)
    if os.environ.get("SUDO_UID"):
        for path in (args.out, grow, grow_xart):
            os.chown(path, int(os.environ["SUDO_UID"]), int(os.environ["SUDO_GID"]))
    print(f"[NVME-IMG] {args.out}, {grow} and {grow_xart} ready")
    print("[NVME-IMG] First boot needs one single-user pass (xART role needs the Pi's kernel); see README:")
    print(f"[NVME-IMG]   apfs_grow_xart setrole <iSC-volume> 1 {XART_ROLE}"
          + ("" if grouped else "; apfs_grow vgadd <System-volume> 0 1"))


if __name__ == "__main__":
    main()
