#!/usr/bin/env python3
"""End-to-end verification for XUOS OS Installer ISOs (GPT partitioning, FAT32/XuFS formatting, install, ISO eject, persistent cold-boot)."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parent))
from verify_helpers import must_match_regex, must_parse_int, must_parse_kv, scaled_timeout
from verify_iso import QemuIsoSession, find_aavmf_firmware, find_ovmf_firmware, strip_ansi


CRC32C_NIB = (
    0x00000000, 0x105EC76F, 0x20BD8EDE, 0x30E349B1,
    0x417B1DBC, 0x5125DAD3, 0x61C69362, 0x7198540D,
    0x82F63B78, 0x92A8FC17, 0xA24BB5A6, 0xB21572C9,
    0xC38D26C4, 0xD3D3E1AB, 0xE330A81A, 0xF36E6F75,
)

ESP_GUID = struct.pack("<IHH8B", 0xC12A7328, 0xF81F, 0x11D2, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B)
XUOS_ROOT_GUID = struct.pack("<IHH8B", 0x58554F53, 0x524F, 0x4F54, 0x50, 0x41, 0x52, 0x54, 0x58, 0x55, 0x46, 0x53)
BIOS_BOOT_GUID = struct.pack("<IHH8B", 0x21686148, 0x6449, 0x6E6F, 0x74, 0x4E, 0x65, 0x65, 0x64, 0x45, 0x46, 0x49)
XUFS_MAGIC = 0x5346555830303430


def xufs_crc32c(data: bytes) -> int:
    if not data:
        return 0
    crc = 0xFFFFFFFF
    for b in data:
        crc = (crc >> 4) ^ CRC32C_NIB[(crc ^ (b & 0x0F)) & 0x0F]
        crc = (crc >> 4) ^ CRC32C_NIB[(crc ^ ((b >> 4) & 0x0F)) & 0x0F]
    return (crc ^ 0xFFFFFFFF) & 0xFFFFFFFF


def find_x86_64_uefi() -> tuple[str, list[str]]:
    fw = find_ovmf_firmware()
    if fw is not None:
        return fw
    for cand in (
        "/opt/homebrew/share/qemu/edk2-x86_64-code.fd",
        "/usr/local/share/qemu/edk2-x86_64-code.fd",
    ):
        if os.path.isfile(cand):
            return ("bios", [cand])
    raise FileNotFoundError("x86_64 UEFI OVMF/EDK2 firmware not found")


def find_arm64_uefi() -> tuple[str, list[str]]:
    fw = find_aavmf_firmware()
    if fw is not None:
        return fw
    raise FileNotFoundError("ARM64 UEFI AAVMF/EDK2 firmware not found")


def build_qemu_cmd(arch: str, fw: tuple[str, list[str]], tmpdir: str, disk_path: Path, iso_path: Path | None) -> list[str]:
    kind, paths = fw
    if kind == "split":
        vars_copy = Path(tmpdir) / f"{arch}_VARS.fd"
        shutil.copy2(paths[1], vars_copy)
        fw_args = [
            "-drive", f"if=pflash,format=raw,readonly=on,file={paths[0]}",
            "-drive", f"if=pflash,format=raw,file={vars_copy}",
        ]
    elif arch == "x86_64":
        fw_args = [
            "-drive", f"if=pflash,format=raw,readonly=on,file={paths[0]}",
        ]
    else:
        fw_args = ["-bios", paths[0]]

    if arch == "x86_64":
        cmd = [
            "qemu-system-x86_64",
            "-m", "512M",
            "-cpu", "max",
            "-smp", "2",
            *fw_args,
            "-drive", f"file={disk_path},if=none,format=raw,id=hd0",
            "-device", "virtio-blk-pci,drive=hd0",
        ]
        if iso_path is not None:
            cmd += ["-cdrom", str(iso_path), "-boot", "d"]
        cmd += ["-serial", "stdio", "-display", "none", "-no-reboot"]
        return cmd

    cmd = [
        "qemu-system-aarch64",
        "-accel", "tcg,thread=multi",
        "-cpu", "max",
        "-M", "virt",
        "-global", "virtio-mmio.force-legacy=false",
        "-m", "512M",
        "-smp", "2",
        *fw_args,
        "-drive", f"file={disk_path},if=none,format=raw,id=hd0",
        "-device", "virtio-blk-device,drive=hd0",
    ]
    if iso_path is not None:
        cmd += ["-cdrom", str(iso_path)]
    cmd += ["-serial", "stdio", "-display", "none", "-monitor", "none", "-no-reboot"]
    return cmd


def build_arm64_pcie_qemu_cmd(
    fw: tuple[str, list[str]],
    tmpdir: str,
    nvme_disk: Path,
    vpci_disk: Path | None,
    iso_path: Path | None,
) -> list[str]:
    kind, paths = fw
    if kind == "split":
        vars_copy = Path(tmpdir) / "arm64_pcie_VARS.fd"
        shutil.copy2(paths[1], vars_copy)
        fw_args = [
            "-drive", f"if=pflash,format=raw,readonly=on,file={paths[0]}",
            "-drive", f"if=pflash,format=raw,file={vars_copy}",
        ]
    else:
        fw_args = ["-bios", paths[0]]

    cmd = [
        "qemu-system-aarch64",
        "-accel", "tcg,thread=multi",
        "-cpu", "max",
        "-M", "virt",
        "-global", "virtio-mmio.force-legacy=false",
        "-m", "512M",
        "-smp", "2",
        *fw_args,
        "-drive", f"file={nvme_disk},if=none,format=raw,id=nv0",
        "-device", "nvme,serial=xuos-a64,drive=nv0",
    ]
    if vpci_disk is not None:
        cmd += [
            "-drive", f"file={vpci_disk},if=none,format=raw,id=vp0",
            "-device", "virtio-blk-pci,drive=vp0",
        ]
    if iso_path is not None:
        cmd += ["-cdrom", str(iso_path)]
    cmd += ["-serial", "stdio", "-display", "none", "-monitor", "none", "-no-reboot"]
    return cmd


def select_live_console_entry(sess: QemuIsoSession, arch: str) -> None:
    log, m = sess.read_until_regex(r"(?:Press 1-4[^:]*:\s*|GNU GRUB[\s\S]*?XUOS Serial Console)", timeout=45.0)
    matched = m.group(0)
    if "Press 1-4" in matched:
        time.sleep(0.15)
        sess.send_raw(b"2")
    else:
        time.sleep(0.2)
        sess.send_raw(b"\x1b[B\r")
    _ = arch


def verify_host_disk_image(disk_path: Path, arch: str, expected_sectors: int = 524288) -> tuple[int, int]:
    data = disk_path.read_bytes()
    assert len(data) == expected_sectors * 512, f"unexpected disk size {len(data)}"

    # 1. Protective MBR (LBA 0)
    assert struct.unpack_from("<H", data, 510)[0] == 0xAA55, "invalid protective MBR signature"
    assert data[450] == 0xEE, f"expected protective MBR type 0xEE, got {hex(data[450])}"

    # 2. Primary & Backup GPT Headers + Arrays
    for is_bak, hdr_lba in ((False, 1), (True, expected_sectors - 1)):
        hoff = hdr_lba * 512
        sig, rev, hsz, hcrc, _rsvd, my_lba, alt_lba, f_u, l_u, _dg, p_lba, n_ent, esz, ecrc = struct.unpack_from(
            "<8sIIIIQQQQ16sQIII", data, hoff
        )
        assert sig == b"EFI PART", f"bad GPT signature at LBA {hdr_lba}"
        assert rev == 0x00010000 and hsz == 92 and esz == 128 and n_ent == 128
        assert my_lba == hdr_lba
        assert alt_lba == (1 if is_bak else expected_sectors - 1)
        assert f_u == 34 and l_u == expected_sectors - 34
        hdr_copy = bytearray(data[hoff : hoff + 92])
        hdr_copy[16:20] = b"\x00\x00\x00\x00"
        assert (zlib.crc32(hdr_copy) & 0xFFFFFFFF) == hcrc, f"GPT header CRC mismatch at LBA {hdr_lba}"
        arr_bytes = data[p_lba * 512 : p_lba * 512 + n_ent * 128]
        assert (zlib.crc32(arr_bytes) & 0xFFFFFFFF) == ecrc, f"GPT partition array CRC mismatch at LBA {hdr_lba}"

    arr = data[2 * 512 : 2 * 512 + 128 * 128]
    t0, _u0, f0, l0 = struct.unpack_from("<16s16sQQ", arr, 0)
    t1, _u1, f1, l1 = struct.unpack_from("<16s16sQQ", arr, 128)
    assert t0 == ESP_GUID, "Partition 1 is not EFI System Partition GUID"
    assert t1 == XUOS_ROOT_GUID, "Partition 2 is not XUOS Root GUID"
    assert f0 == 2048 and l0 > f0 and f1 > l0 and l1 == expected_sectors - 34

    if arch == "x86_64":
        assert any(b != 0 for b in data[0:440]), "missing MBR Stage 1 bootcode in bytes 0..439"
        t2, _u2, f2, l2 = struct.unpack_from("<16s16sQQ", arr, 256)
        assert t2 == BIOS_BOOT_GUID, "Partition 3 is not BIOS_BOOT GUID"
        assert f2 == 34 and l2 == 2047, f"unexpected BIOS_BOOT LBA range {f2}..{l2}"
        assert any(b != 0 for b in data[34 * 512 : 36 * 512]), "missing Legacy BIOS Stage 2 at LBA 34"

    # 3. Verify FAT32 BPB on Partition 1 (clusters >= 65525 for UEFI compliance, shim-only without /boot)
    vbr = data[f0 * 512 : (f0 + 1) * 512]
    assert struct.unpack_from("<H", vbr, 510)[0] == 0xAA55
    bps, spc, rsvd, nfats = struct.unpack_from("<HBHB", vbr, 11)
    fatsz32, root_clus = struct.unpack_from("<II", vbr, 36)[0], struct.unpack_from("<I", vbr, 44)[0]
    p0_secs = l0 - f0 + 1
    data_clus = (p0_secs - rsvd - nfats * fatsz32) // spc
    assert bps == 512 and data_clus >= 65525, f"invalid FAT32 ESP cluster count: {data_clus}"
    esp_root_off = (f0 + rsvd + nfats * fatsz32 + (root_clus - 2) * spc) * 512
    for ei in range(16):
        ent_raw = data[esp_root_off + ei * 32 : esp_root_off + (ei + 1) * 32]
        if ent_raw[0] == 0:
            break
        assert ent_raw[0:11] != b"BOOT       ", "unexpected /boot directory on FAT32 ESP (should be on XuFS root)"

    # 4. Verify XuFS v4 Superblock B + native /boot/{BOOT.CFG,kernel} on Partition 2
    sb_off = (f1 + 4) * 512
    sup = struct.unpack_from("<QQIIIIIIIIIIII", data, sb_off)
    assert sup[0] == XUFS_MAGIC and sup[2] == 4, "Partition 2 invalid XuFS v4 superblock"
    assert sup[3] > 131072, f"expected dynamic >64 MiB XuFS superblock, got {sup[3]} sectors"
    assert xufs_crc32c(data[sb_off : sb_off + 60]) == sup[13], "Partition 2 XuFS superblock CRC32C mismatch"

    ino_start, ino_secs = sup[6], sup[7]
    ino_off = (f1 + ino_start) * 512
    max_inos = ino_secs * 2
    def _ino_hdr(ii: int):
        off = ino_off + ii * 256
        return struct.unpack_from("<IIIIIIIIIHH96s", data, off)
    def _ino_path(ii: int) -> str:
        if ii == 0:
            return "/"
        parts: list[str] = []
        cur = ii
        seen: set[int] = set()
        while cur != 0 and cur != 0xFFFFFFFF and 0 <= cur < max_inos and cur not in seen:
            seen.add(cur)
            used, _fsz, _ss, _sc, _fl, _dc, _ec, _mt, pin, nlen, _res, rnm = _ino_hdr(cur)
            if used != 1:
                break
            parts.append(rnm[: min(nlen, 95)].split(b"\x00", 1)[0].decode("ascii", "ignore"))
            cur = pin
        parts.reverse()
        return "/" + "/".join(parts)
    xufs_files: dict[str, int] = {}
    for ii in range(max_inos):
        used, fsize, _ss, _sc, flags = struct.unpack_from("<IIIII", data, ino_off + ii * 256)
        if used == 1 and (flags & 4) == 0:
            xufs_files[_ino_path(ii)] = fsize
    want_kern = "/boot/OS.ELF" if arch == "x86_64" else "/boot/ARM64.IMG"
    assert xufs_files.get("/boot/BOOT.CFG", 0) > 0, "missing /boot/BOOT.CFG on XuFS root"
    assert xufs_files.get(want_kern, 0) > 512 * 1024, f"missing or tiny kernel {want_kern} on XuFS root"

    print(f"[VERIFY-INSTALLER] Host binary GPT+ShimESP+NativeXuFS verified (arch={arch}, esp_lba={f0}, root_lba={f1}, root_sectors={sup[3]}, files={sup[10]}, kern_bytes={xufs_files[want_kern]}): OK")
    return f0, f1


def verify_installer_e2e(arch: str, iso_path: Path) -> None:
    if not iso_path.is_file() or iso_path.stat().st_size <= 1024 * 1024:
        raise FileNotFoundError(f"missing or invalid installer ISO: {iso_path}")
    if arch == "arm64":
        assert iso_path.stat().st_size <= 36 * 1024 * 1024, f"arm64 ISO unexpectedly large: {iso_path.stat().st_size}"
    fw = find_x86_64_uefi() if arch == "x86_64" else find_arm64_uefi()
    prompt_re = r"xu-os>\s*$" if arch == "x86_64" else r"xuos-arm64>\s*$"

    with tempfile.TemporaryDirectory(prefix=f"xuos-inst-{arch}-") as tmpdir:
        target_disk = Path(tmpdir) / "target.img"
        with target_disk.open("wb") as fh:
            fh.truncate(256 * 1024 * 1024)

        # Phase 1: Boot Installer ISO + Blank 256 MiB Target Disk
        cmd_p1 = build_qemu_cmd(arch, fw, tmpdir, target_disk, iso_path)
        sess = QemuIsoSession(cmd_p1, timeout=60.0)
        try:
            select_live_console_entry(sess, arch)
            boot_out, _ = sess.read_until_regex(prompt_re, timeout=45.0)
            must_match_regex(boot_out, r"RAM-disk \(\d+ files, \d+ sectors\)", f"{arch}:p1-ramdisk")

            sess.send_cmd("lsblk")
            lsblk_out, _ = sess.read_until_regex(prompt_re, timeout=15.0)
            must_parse_int(lsblk_out, r"(\d+)\s+256 MiB", f"{arch}:lsblk-secs", eq_val=524288)

            sess.send_cmd("diskpart 0 custom 36 128")
            dp_out, _ = sess.read_until_regex(prompt_re, timeout=20.0)
            must_parse_int(dp_out, r"parts=(\d+)", f"{arch}:dp-parts", eq_val=3)

            sess.send_cmd("mkfs.fat32 0 1")
            f32_out, _ = sess.read_until_regex(prompt_re, timeout=20.0)
            must_parse_int(f32_out, r"clusters=(\d+)", f"{arch}:mkfs-fat32-clus", min_val=65525)
            must_match_regex(f32_out, r"verify=OK", f"{arch}:mkfs-fat32-ok")

            sess.send_cmd("mkfs.xufs 0 2")
            xufs_out, _ = sess.read_until_regex(prompt_re, timeout=20.0)
            must_parse_int(xufs_out, r"total_sectors=(\d+)", f"{arch}:mkfs-xufs-secs", eq_val=262144)
            must_parse_int(xufs_out, r"bitmap_sectors=(\d+)", f"{arch}:mkfs-xufs-bmap", eq_val=64)
            must_parse_int(xufs_out, r"max_inodes=(\d+)", f"{arch}:mkfs-xufs-inos", eq_val=1024)

            sess.send_cmd("installer auto 0 console")
            inst_out, _ = sess.read_until_regex(prompt_re, timeout=90.0)
            kv = must_parse_kv(
                inst_out,
                "XUINSTALLER",
                f"{arch}:ring3-auto-install",
                eq={"mode": "console"},
                eq_ints={
                    "disk": 0,
                    "esp_lba": 2048,
                    "root_lba": 75776,
                    "rc": 0,
                    "bios": 1 if arch == "x86_64" else 0,
                },
                min_ints={"files": 40},
            )
            root_lba = int(kv["root_lba"])
            must_match_regex(inst_out, r"\[XUINSTALLER\]\s+AUTO-INSTALL[^\n]*\bOK\b", f"{arch}:ring3-auto-ok")

            sess.send_cmd("poweroff")
            sess.drain_until_exit(timeout=15.0)
        finally:
            sess.terminate_cleanly()
        print(f"[VERIFY-INSTALLER] {arch} Phase 1 (ISO partition + mkfs + Ring-3 XuInstaller auto-install): OK")

        # Phase 2: Host-side binary verification of GPT + FAT32 ESP + XuFS root (+ BIOS_BOOT/MBR on x86_64)
        _esp_lba, verified_root_lba = verify_host_disk_image(target_disk, arch=arch, expected_sectors=524288)
        assert verified_root_lba == root_lba

        # Phase 3: Eject ISO completely (-cdrom omitted) and cold-boot from installed target.img
        nonce_val = (0x58550000 ^ (len(arch) * 7919) ^ verified_root_lba) & 0xFFFFFFFF
        nonce_token = f"XUOS-PERSIST-{nonce_val:08X}"

        cmd_p3 = build_qemu_cmd(arch, fw, tmpdir, target_disk, None)
        sess3 = QemuIsoSession(cmd_p3, timeout=45.0)
        try:
            boot3, _ = sess3.read_until_regex(prompt_re, timeout=45.0)
            must_match_regex(boot3, r"\[UEFI\]\s+Boot source:\s+Native XuFS v4", f"{arch}:p3-native-xufs")
            must_parse_int(boot3, r"XuFS mounted on GPT partition \(lba=(\d+),", f"{arch}:p3-gpt-lba", eq_val=verified_root_lba)
            must_parse_int(boot3, r"(\d+) MiB\)\.", f"{arch}:p3-gpt-mib", min_val=210)

            sess3.send_cmd(f"write /tmp/persist_check.txt {nonce_token}")
            sess3.read_until_regex(prompt_re, timeout=15.0)
            sess3.send_cmd("sync")
            sess3.read_until_regex(prompt_re, timeout=15.0)
            sess3.send_cmd("poweroff")
            sess3.drain_until_exit(timeout=15.0)
        finally:
            sess3.terminate_cleanly()
        print(f"[VERIFY-INSTALLER] {arch} Phase 3 (Eject ISO -> GPT cold-boot + write): OK")

        # Phase 4: Second cold-boot from target.img alone, verify file persisted across power cycle
        cmd_p4 = build_qemu_cmd(arch, fw, tmpdir, target_disk, None)
        sess4 = QemuIsoSession(cmd_p4, timeout=45.0)
        try:
            sess4.read_until_regex(prompt_re, timeout=45.0)
            sess4.send_cmd("cat /tmp/persist_check.txt")
            cat4, _ = sess4.read_until_regex(prompt_re, timeout=15.0)
            must_match_regex(cat4, re.escape(nonce_token), f"{arch}:p4-persist-nonce")

            sess4.send_cmd("df")
            df4, _ = sess4.read_until_regex(prompt_re, timeout=15.0)
            must_parse_int(df4, r"part_lba=(\d+)", f"{arch}:p4-df-lba", eq_val=verified_root_lba)

            sess4.send_cmd("poweroff")
            sess4.drain_until_exit(timeout=15.0)
        finally:
            sess4.terminate_cleanly()
        print(f"[VERIFY-INSTALLER] {arch} Phase 4 (Second cold-boot persistence check): OK")

        if arch == "x86_64":
            # Phase 5 (x86_64): Legacy BIOS (SeaBIOS, no OVMF) cold-boot from the same GPT target disk
            cmd_bios = [
                "qemu-system-x86_64",
                "-M", "pc",
                "-m", "512M",
                "-cpu", "max",
                "-smp", "2",
                "-drive", f"file={target_disk},if=none,format=raw,id=hd0",
                "-device", "virtio-blk-pci,drive=hd0,bootindex=1",
                "-serial", "stdio",
                "-display", "none",
                "-monitor", "none",
                "-no-reboot",
            ]
            sess_bios = QemuIsoSession(cmd_bios, timeout=60.0)
            try:
                boot_bios, _ = sess_bios.read_until_regex(prompt_re, timeout=60.0)
                must_match_regex(boot_bios, r"\[BIOS\]\s+XUOS Legacy BIOS GPT Stage2", "x86_64:p5-bios-stage2")
                must_match_regex(boot_bios, r"\[BIOS\]\s+Mounted XuFS v4 root lba=\d+", "x86_64:p5-bios-xufs")
                must_match_regex(boot_bios, r"\[BIOS\]\s+Booting kernel entry=0x[0-9a-fA-F]+", "x86_64:p5-bios-entry")
                must_parse_int(boot_bios, r"XuFS mounted on GPT partition \(lba=(\d+),", "x86_64:p5-bios-gpt-lba", eq_val=verified_root_lba)

                sess_bios.send_cmd("cat /tmp/persist_check.txt")
                cat_bios, _ = sess_bios.read_until_regex(prompt_re, timeout=15.0)
                must_match_regex(cat_bios, re.escape(nonce_token), "x86_64:p5-bios-persist-nonce")

                sess_bios.send_cmd("poweroff")
                sess_bios.drain_until_exit(timeout=15.0)
            finally:
                sess_bios.terminate_cleanly()
            print("[VERIFY-INSTALLER] x86_64 Phase 5 (Legacy BIOS SeaBIOS cold-boot + persistence): OK")
        else:
            # Phase 5 (arm64): PCIe ECAM NVMe + VirtIO-Blk-PCI discovery, install to NVMe, UEFI cold-boot from NVMe
            nvme_disk = Path(tmpdir) / "nvme_target.img"
            vpci_disk = Path(tmpdir) / "vpci_extra.img"
            with nvme_disk.open("wb") as fh:
                fh.truncate(256 * 1024 * 1024)
            with vpci_disk.open("wb") as fh:
                fh.truncate(128 * 1024 * 1024)

            cmd_pcie_inst = build_arm64_pcie_qemu_cmd(fw, tmpdir, nvme_disk, vpci_disk, iso_path)
            sess_pcie = QemuIsoSession(cmd_pcie_inst, timeout=90.0)
            try:
                select_live_console_entry(sess_pcie, arch)
                sess_pcie.read_until_regex(prompt_re, timeout=45.0)

                sess_pcie.send_cmd("lsblk")
                lsblk_pcie, _ = sess_pcie.read_until_regex(prompt_re, timeout=15.0)
                nvme_idx = must_parse_int(lsblk_pcie, r"(\d+)\s+nvme\s+524288\s+256 MiB", "arm64:p5-nvme-lsblk")
                must_parse_int(lsblk_pcie, r"(\d+)\s+virtio-blk\s+262144\s+128 MiB", "arm64:p5-vpci-lsblk")

                sess_pcie.send_cmd(f"xuinstall {nvme_idx} --yes --console")
                inst_nvme, _ = sess_pcie.read_until_regex(prompt_re, timeout=90.0)
                must_parse_int(inst_nvme, r"esp_lba=(\d+)", "arm64:p5-nvme-esp", eq_val=2048)
                nvme_root_lba = must_parse_int(inst_nvme, r"root_lba=(\d+)", "arm64:p5-nvme-root", eq_val=75776)
                must_parse_int(inst_nvme, r"files=(\d+)", "arm64:p5-nvme-files", min_val=40)
                must_match_regex(inst_nvme, r"verify=OK", "arm64:p5-nvme-ok")

                sess_pcie.send_cmd("poweroff")
                sess_pcie.drain_until_exit(timeout=15.0)
            finally:
                sess_pcie.terminate_cleanly()

            verify_host_disk_image(nvme_disk, arch="arm64", expected_sectors=524288)
            nvme_nonce = f"XUOS-NVME-{((0xA6400000 ^ nvme_root_lba) & 0xFFFFFFFF):08X}"

            # Cold-boot ARM64 UEFI from installed PCIe NVMe disk alone
            cmd_nvme_boot1 = build_arm64_pcie_qemu_cmd(fw, tmpdir, nvme_disk, None, None)
            sess_nv1 = QemuIsoSession(cmd_nvme_boot1, timeout=60.0)
            try:
                boot_nv1, _ = sess_nv1.read_until_regex(prompt_re, timeout=60.0)
                must_parse_int(boot_nv1, r"XuFS mounted on GPT partition \(lba=(\d+),", "arm64:p5-nvme-boot1-lba", eq_val=nvme_root_lba)

                sess_nv1.send_cmd(f"write /tmp/nvme_persist.txt {nvme_nonce}")
                sess_nv1.read_until_regex(prompt_re, timeout=15.0)
                sess_nv1.send_cmd("sync")
                sess_nv1.read_until_regex(prompt_re, timeout=15.0)
                sess_nv1.send_cmd("poweroff")
                sess_nv1.drain_until_exit(timeout=15.0)
            finally:
                sess_nv1.terminate_cleanly()

            cmd_nvme_boot2 = build_arm64_pcie_qemu_cmd(fw, tmpdir, nvme_disk, None, None)
            sess_nv2 = QemuIsoSession(cmd_nvme_boot2, timeout=60.0)
            try:
                sess_nv2.read_until_regex(prompt_re, timeout=60.0)
                sess_nv2.send_cmd("cat /tmp/nvme_persist.txt")
                cat_nv2, _ = sess_nv2.read_until_regex(prompt_re, timeout=15.0)
                must_match_regex(cat_nv2, re.escape(nvme_nonce), "arm64:p5-nvme-persist-nonce")

                sess_nv2.send_cmd("poweroff")
                sess_nv2.drain_until_exit(timeout=15.0)
            finally:
                sess_nv2.terminate_cleanly()
            print("[VERIFY-INSTALLER] arm64 Phase 5 (PCIe NVMe + VirtIO-Blk-PCI install & NVMe UEFI cold-boot): OK")


def verify_large_disk_install_e2e(arch: str, iso_path: Path) -> None:
    """Phase 6: Install onto a 6 GiB sparse GPT disk (cluster_shift=3), cold-boot UEFI, write & persist."""
    fw = find_x86_64_uefi() if arch == "x86_64" else find_arm64_uefi()
    prompt_re = r"xu-os>\s*$" if arch == "x86_64" else r"xuos-arm64>\s*$"
    six_gib_bytes = 6 * (1024 ** 3)
    six_gib_secs = six_gib_bytes // 512

    with tempfile.TemporaryDirectory(prefix=f"xuos-inst6g-{arch}-") as tmpdir:
        target_disk = Path(tmpdir) / "target_6g.img"
        with target_disk.open("wb") as fh:
            fh.truncate(six_gib_bytes)

        cmd_p1 = build_qemu_cmd(arch, fw, tmpdir, target_disk, iso_path)
        sess = QemuIsoSession(cmd_p1, timeout=60.0)
        try:
            select_live_console_entry(sess, arch)
            sess.read_until_regex(prompt_re, timeout=45.0)
            sess.send_cmd("installer auto 0 console")
            inst_out, _ = sess.read_until_regex(prompt_re, timeout=120.0)
            kv = must_parse_kv(
                inst_out,
                "XUINSTALLER",
                f"{arch}:p6-6g-auto-install",
                eq={"mode": "console"},
                eq_ints={
                    "disk": 0,
                    "esp_lba": 2048,
                    "rc": 0,
                    "bios": 1 if arch == "x86_64" else 0,
                },
                min_ints={"files": 40},
            )
            root_lba = int(kv["root_lba"])
            sess.send_cmd("poweroff")
            sess.drain_until_exit(timeout=15.0)
        finally:
            sess.terminate_cleanly()

        # Sparse-safe host verification using seek+read (never read_bytes on 6 GiB disk)
        with target_disk.open("rb") as fh:
            fh.seek(1 * 512)
            gpt_hdr = fh.read(92)
            assert gpt_hdr[0:8] == b"EFI PART", "6 GiB disk missing GPT header"
            fh.seek((root_lba + 4) * 512)
            sb = fh.read(128)
            sup_magic, _gen, sup_ver = struct.unpack_from("<QQI", sb, 0)
            ext_magic, ext_tot64 = struct.unpack_from("<QQ", sb, 64)
            ext_cshift = sb[92]
            ext_crc = struct.unpack_from("<I", sb, 124)[0]
            assert sup_magic == XUFS_MAGIC and sup_ver == 4
            assert ext_magic == 0x3034303058534658, f"missing XuFsSuperExt XFSX0040, got {hex(ext_magic)}"
            assert ext_cshift == 3, f"expected cluster_shift=3 for 6 GiB root, got {ext_cshift}"
            assert ext_tot64 > 8388608 and ext_tot64 < six_gib_secs
            assert xufs_crc32c(sb[64:124]) == ext_crc, "XuFsSuperExt CRC32C mismatch"

        nonce_6g = f"XUOS-6G-{((0x66000000 ^ (len(arch) * 4099) ^ root_lba) & 0xFFFFFFFF):08X}"
        cmd_b1 = build_qemu_cmd(arch, fw, tmpdir, target_disk, None)
        sess1 = QemuIsoSession(cmd_b1, timeout=60.0)
        try:
            boot1, _ = sess1.read_until_regex(prompt_re, timeout=60.0)
            must_match_regex(boot1, r"\[UEFI\]\s+Boot source:\s+Native XuFS v4", f"{arch}:p6-native-xufs")
            must_parse_int(boot1, r"XuFS mounted on GPT partition \(lba=(\d+),", f"{arch}:p6-gpt-lba", eq_val=root_lba)
            sess1.send_cmd(f"write /tmp/persist_6g.txt {nonce_6g}")
            sess1.read_until_regex(prompt_re, timeout=15.0)
            sess1.send_cmd("sync")
            sess1.read_until_regex(prompt_re, timeout=15.0)
            sess1.send_cmd("poweroff")
            sess1.drain_until_exit(timeout=15.0)
        finally:
            sess1.terminate_cleanly()

        cmd_b2 = build_qemu_cmd(arch, fw, tmpdir, target_disk, None)
        sess2 = QemuIsoSession(cmd_b2, timeout=60.0)
        try:
            sess2.read_until_regex(prompt_re, timeout=60.0)
            sess2.send_cmd("cat /tmp/persist_6g.txt")
            cat2, _ = sess2.read_until_regex(prompt_re, timeout=15.0)
            must_match_regex(cat2, re.escape(nonce_6g), f"{arch}:p6-persist-nonce")
            sess2.send_cmd("poweroff")
            sess2.drain_until_exit(timeout=15.0)
        finally:
            sess2.terminate_cleanly()
        print(f"[VERIFY-INSTALLER] {arch} Phase 6 (6 GiB cluster_shift=3 install + UEFI cold-boot + persist): OK")


def main() -> int:
    ap = argparse.ArgumentParser(description="Verify XUOS OS Installer ISO end-to-end in QEMU.")
    ap.add_argument("--arch", required=True, choices=("x86_64", "arm64"))
    ap.add_argument("--iso", required=True)
    args = ap.parse_args()
    verify_installer_e2e(args.arch, Path(args.iso))
    verify_large_disk_install_e2e(args.arch, Path(args.iso))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
