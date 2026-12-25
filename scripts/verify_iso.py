#!/usr/bin/env python3
"""Verify Multiboot RAM-disk and hybrid BIOS/UEFI ISO booting in QEMU."""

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

sys.path.insert(0, str(Path(__file__).resolve().parent))
from verify_helpers import must_match_regex, must_parse_int, scaled_timeout

ANSI_CSI_RE = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")


def strip_ansi(text: str) -> str:
    return ANSI_CSI_RE.sub("", text)


class QemuIsoSession:
    def __init__(self, cmd: list[str], timeout: float = 20.0):
        self.timeout = scaled_timeout(timeout)
        self.proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            bufsize=0,
        )
        self.buf = ""
        self.full_log = ""

    def read_until_regex(self, pattern: str, timeout: float | None = None) -> tuple[str, re.Match[str]]:
        deadline = time.monotonic() + scaled_timeout(timeout if timeout is not None else self.timeout)
        fd = self.proc.stdout.fileno()
        compiled = re.compile(pattern)
        while True:
            clean = strip_ansi(self.buf)
            m = compiled.search(clean)
            if m:
                chunk = clean[: m.end()]
                self.buf = clean[m.end() :]
                return chunk, m

            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(
                    f"Timed out waiting for regex {pattern!r}.\n--- Captured output ---\n{strip_ansi(self.full_log)}"
                )

            rlist, _, _ = select.select([fd], [], [], min(0.1, remaining))
            if rlist:
                data = os.read(fd, 4096)
                if not data:
                    clean = strip_ansi(self.buf)
                    m = compiled.search(clean)
                    if m:
                        chunk = clean[: m.end()]
                        self.buf = clean[m.end() :]
                        return chunk, m
                    raise EOFError(
                        f"QEMU exited early while waiting for regex {pattern!r}.\n--- Captured output ---\n{strip_ansi(self.full_log)}"
                    )
                text = data.decode("utf-8", errors="replace")
                self.buf += text
                self.full_log += text

    def send_raw(self, raw_bytes: bytes) -> None:
        assert self.proc.stdin is not None
        self.proc.stdin.write(raw_bytes)
        self.proc.stdin.flush()

    def send_cmd(self, cmd: str) -> None:
        self.send_raw((cmd + "\n").encode("utf-8"))

    def drain_until_exit(self, timeout: float = 10.0) -> int:
        deadline = time.monotonic() + scaled_timeout(timeout)
        fd = self.proc.stdout.fileno()
        while True:
            rc = self.proc.poll()
            remaining = deadline - time.monotonic()
            rlist, _, _ = select.select([fd], [], [], 0.05 if rc is None else 0.01)
            if rlist:
                data = os.read(fd, 4096)
                if data:
                    text = data.decode("utf-8", errors="replace")
                    self.buf += text
                    self.full_log += text
                    continue
            if rc is not None:
                return rc
            if remaining <= 0:
                self.proc.kill()
                raise TimeoutError(
                    f"QEMU did not exit within {timeout}s.\n--- Captured output ---\n{strip_ansi(self.full_log)}"
                )

    def terminate_cleanly(self) -> None:
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()


def verify_shell_ramdisk_output(sess: QemuIsoSession, ctx: str) -> None:
    boot_log, _ = sess.read_until_regex(r"xu-os>\s*$", timeout=25.0)
    must_match_regex(
        boot_log,
        r"XuFS mounted on Multiboot RAM-disk \(\d+ files, \d+ sectors\)",
        ctx,
    )
    must_parse_int(
        boot_log,
        r"XuFS mounted on Multiboot RAM-disk \((\d+) files, \d+ sectors\)",
        f"{ctx}:files",
        min_val=40,
    )
    must_parse_int(
        boot_log,
        r"XuFS mounted on Multiboot RAM-disk \(\d+ files, (\d+) sectors\)",
        f"{ctx}:sectors",
        min_val=131072,
    )

    sess.send_cmd("ls")
    ls_out, _ = sess.read_until_regex(r"xu-os>\s*$", timeout=10.0)
    must_match_regex(ls_out, r"XuDesktop\.xapp", f"{ctx}:ls")

    sess.send_cmd("cat")
    cat_out, _ = sess.read_until_regex(r"xu-os>\s*$", timeout=10.0)
    must_match_regex(cat_out, r"Welcome to Xu OS", f"{ctx}:cat")

    sess.send_cmd("info")
    info_out, _ = sess.read_until_regex(r"xu-os>\s*$", timeout=10.0)
    must_match_regex(info_out, r"BootInfo magic", f"{ctx}:info")

    sess.send_cmd("poweroff")
    rc = sess.drain_until_exit(timeout=10.0)
    if rc != 0:
        raise AssertionError(f"[{ctx}] Expected QEMU exit 0 on poweroff, got {rc}")


def run_initrd_checks(build_dir: Path) -> None:
    os_elf = build_dir / "os.elf"
    os_rel = build_dir / "os_release.elf"
    disk_img = build_dir / "disk.img"
    for p in (os_elf, os_rel, disk_img):
        if not p.is_file():
            raise FileNotFoundError(f"missing build artifact: {p}")

    cases = [
        ("initrd-512M", os_elf, "512M"),
        ("initrd-1024M", os_elf, "1024M"),
        ("initrd-release-512M", os_rel, "512M"),
    ]
    for label, kernel, mem in cases:
        cmd = [
            "qemu-system-x86_64",
            "-m",
            mem,
            "-cpu",
            "max",
            "-smp",
            "2",
            "-kernel",
            str(kernel),
            "-initrd",
            str(disk_img),
            "-serial",
            "stdio",
            "-display",
            "none",
            "-no-reboot",
        ]
        sess = QemuIsoSession(cmd, timeout=25.0)
        try:
            verify_shell_ramdisk_output(sess, label)
        finally:
            sess.terminate_cleanly()
        print(f"[VERIFY-INITRD] {label}: OK")


def find_ovmf_firmware() -> tuple[str, list[str]] | None:
    split_pairs = [
        ("/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd"),
        ("/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"),
        ("/usr/share/edk2/ovmf/OVMF_CODE.fd", "/usr/share/edk2/ovmf/OVMF_VARS.fd"),
    ]
    for code, vars_tmpl in split_pairs:
        if os.path.isfile(code) and os.path.isfile(vars_tmpl):
            return ("split", [code, vars_tmpl])
    unified = [
        "/usr/share/ovmf/OVMF.fd",
        "/usr/share/OVMF/OVMF.fd",
        "/usr/share/qemu/OVMF.fd",
    ]
    for path in unified:
        if os.path.isfile(path):
            return ("bios", [path])
    for path in (
        "/opt/homebrew/share/qemu/edk2-x86_64-code.fd",
        "/usr/local/share/qemu/edk2-x86_64-code.fd",
    ):
        if os.path.isfile(path):
            return ("pflash_ro", [path])
    return None


def _iso_is_pure_uefi(iso_path: Path) -> bool:
    with iso_path.open("rb") as fh:
        fh.seek(17 * 2048)
        sec17 = fh.read(2048)
        if len(sec17) < 75 or sec17[0] != 0 or sec17[1:6] != b"CD001":
            return False
        cat_lba = struct.unpack_from("<I", sec17, 71)[0]
        if cat_lba == 0:
            return False
        fh.seek(cat_lba * 2048)
        cat = fh.read(64)
        return len(cat) >= 34 and cat[0] == 0x01 and cat[1] == 0xEF


def select_grub_serial_console(sess: QemuIsoSession, ctx: str) -> None:
    sess.read_until_regex(r"XUOS Serial Console", timeout=30.0)
    # Wait briefly for GRUB menu initialization to settle, then move down once to entry 1 and press Enter.
    time.sleep(0.2)
    sess.send_raw(b"\x1b[B\r")
    _ = ctx


def run_iso_checks(iso_path: Path, require_uefi: bool) -> None:
    if not iso_path.is_file() or iso_path.stat().st_size <= 1024 * 1024:
        raise FileNotFoundError(f"missing or invalid ISO image: {iso_path}")

    pure_uefi = _iso_is_pure_uefi(iso_path)
    if not pure_uefi:
        # 1. BIOS CD-ROM serial shell + XuFS RAM-disk verification (zero -kernel / zero -drive)
        cmd_bios_shell = [
            "qemu-system-x86_64",
            "-m",
            "512M",
            "-cpu",
            "max",
            "-smp",
            "2",
            "-cdrom",
            str(iso_path),
            "-boot",
            "d",
            "-serial",
            "stdio",
            "-display",
            "none",
            "-no-reboot",
        ]
        sess = QemuIsoSession(cmd_bios_shell, timeout=30.0)
        try:
            select_grub_serial_console(sess, "iso-bios-shell")
            verify_shell_ramdisk_output(sess, "iso-bios-shell")
        finally:
            sess.terminate_cleanly()
        print("[VERIFY-ISO] BIOS CD-ROM Serial Shell + Multiboot RAM-disk: OK")

        # 2. BIOS CD-ROM default graphical entry on VMware SVGA II + 1024M RAM (verifies Multiboot LFB fallback + refcnt relocation)
        cmd_bios_gui = [
            "qemu-system-x86_64",
            "-m",
            "1024M",
            "-cpu",
            "max",
            "-smp",
            "2",
            "-vga",
            "vmware",
            "-cdrom",
            str(iso_path),
            "-boot",
            "d",
            "-serial",
            "stdio",
            "-display",
            "none",
            "-no-reboot",
        ]
        sess_gui = QemuIsoSession(cmd_bios_gui, timeout=30.0)
        try:
            sess_gui.read_until_regex(r"XUOS Desktop", timeout=30.0)
            time.sleep(0.2)
            sess_gui.send_raw(b"\r")
            gui_log, _ = sess_gui.read_until_regex(r"\[UI\] Launching Ring3", timeout=30.0)
            must_parse_int(
                gui_log,
                r"Framebuffer (\d+)x\d+x32 \(Multiboot LFB\)",
                "iso-bios-vmware-gui:fb_w",
                min_val=640,
            )
            must_parse_int(
                gui_log,
                r"Framebuffer \d+x(\d+)x32 \(Multiboot LFB\)",
                "iso-bios-vmware-gui:fb_h",
                min_val=480,
            )
            must_parse_int(
                gui_log,
                r"XuFS mounted on Multiboot RAM-disk \((\d+) files, \d+ sectors\)",
                "iso-bios-vmware-gui:files",
                min_val=40,
            )
        finally:
            sess_gui.terminate_cleanly()
        print("[VERIFY-ISO] BIOS CD-ROM Default Desktop (VMware LFB + 1024M RAM-disk): OK")
    else:
        print("[VERIFY-ISO] Pure-UEFI El Torito ISO detected; running UEFI OVMF checks.")

    # 3. UEFI OVMF CD-ROM boot check
    ovmf = find_ovmf_firmware()
    if ovmf is None:
        if require_uefi or pure_uefi:
            raise FileNotFoundError("OVMF UEFI firmware not found for --require-uefi check")
        print("[VERIFY-ISO] OVMF firmware not present; skipping UEFI CD-ROM boot check.")
        return

    kind, paths = ovmf
    with tempfile.TemporaryDirectory(prefix="xuos-ovmf-") as tmpdir:
        fw_args: list[str]
        if kind == "split":
            vars_copy = Path(tmpdir) / "OVMF_VARS.fd"
            shutil.copy2(paths[1], vars_copy)
            fw_args = [
                "-drive",
                f"if=pflash,format=raw,readonly=on,file={paths[0]}",
                "-drive",
                f"if=pflash,format=raw,file={vars_copy}",
            ]
        elif kind == "pflash_ro":
            fw_args = [
                "-drive",
                f"if=pflash,format=raw,readonly=on,file={paths[0]}",
            ]
        else:
            fw_args = ["-bios", paths[0]]

        cmd_uefi = [
            "qemu-system-x86_64",
            "-m",
            "512M",
            "-cpu",
            "max",
            "-smp",
            "2",
            *fw_args,
            "-cdrom",
            str(iso_path),
            "-boot",
            "d",
            "-serial",
            "stdio",
            "-display",
            "none",
            "-no-reboot",
        ]
        sess_uefi = QemuIsoSession(cmd_uefi, timeout=35.0)
        try:
            if pure_uefi:
                sess_uefi.read_until_regex(r"Press 1-4[^:]*:\s*", timeout=35.0)
                time.sleep(0.15)
                sess_uefi.send_raw(b"2")
            else:
                select_grub_serial_console(sess_uefi, "iso-uefi-shell")
            verify_shell_ramdisk_output(sess_uefi, "iso-uefi-shell")
        finally:
            sess_uefi.terminate_cleanly()
        print("[VERIFY-ISO] UEFI OVMF CD-ROM Serial Shell + Multiboot RAM-disk: OK")

        if pure_uefi:
            cmd_uefi_gui = [
                "qemu-system-x86_64",
                "-m",
                "1024M",
                "-cpu",
                "max",
                "-smp",
                "2",
                *fw_args,
                "-vga",
                "std",
                "-cdrom",
                str(iso_path),
                "-boot",
                "d",
                "-serial",
                "stdio",
                "-display",
                "none",
                "-no-reboot",
            ]
            sess_uefi_gui = QemuIsoSession(cmd_uefi_gui, timeout=35.0)
            try:
                sess_uefi_gui.read_until_regex(r"Press 1-4[^:]*:\s*", timeout=35.0)
                time.sleep(0.15)
                sess_uefi_gui.send_raw(b"1")
                ugui_log, _ = sess_uefi_gui.read_until_regex(r"\[UI\] Launching Ring3", timeout=35.0)
                must_parse_int(
                    ugui_log,
                    r"Framebuffer (\d+)x\d+x32",
                    "iso-uefi-gui:fb_w",
                    min_val=640,
                )
                must_parse_int(
                    ugui_log,
                    r"Framebuffer \d+x(\d+)x32",
                    "iso-uefi-gui:fb_h",
                    min_val=480,
                )
                must_parse_int(
                    ugui_log,
                    r"XuFS mounted on (?:Multiboot|UEFI) RAM-disk \((\d+) files, \d+ sectors\)",
                    "iso-uefi-gui:files",
                    min_val=40,
                )
            finally:
                sess_uefi_gui.terminate_cleanly()
            print("[VERIFY-ISO] UEFI OVMF CD-ROM Default Desktop + RAM-disk: OK")


def find_aavmf_firmware() -> tuple[str, list[str]] | None:
    split_pairs = [
        ("/usr/share/AAVMF/AAVMF_CODE.fd", "/usr/share/AAVMF/AAVMF_VARS.fd"),
    ]
    for code, vars_tmpl in split_pairs:
        if os.path.isfile(code) and os.path.isfile(vars_tmpl):
            return ("split", [code, vars_tmpl])
    unified = [
        "/opt/homebrew/share/qemu/edk2-aarch64-code.fd",
        "/usr/share/qemu-efi-aarch64/QEMU_EFI.fd",
        "/usr/share/AAVMF/AAVMF_CODE.fd",
    ]
    for path in unified:
        if os.path.isfile(path):
            return ("bios", [path])
    for path in (
        "/opt/homebrew/share/qemu/edk2-x86_64-code.fd",
        "/usr/local/share/qemu/edk2-x86_64-code.fd",
    ):
        if os.path.isfile(path):
            return ("pflash_ro", [path])
    return None


def _iso_is_pure_uefi(iso_path: Path) -> bool:
    with iso_path.open("rb") as fh:
        fh.seek(17 * 2048)
        sec17 = fh.read(2048)
        if len(sec17) < 75 or sec17[0] != 0 or sec17[1:6] != b"CD001":
            return False
        cat_lba = struct.unpack_from("<I", sec17, 71)[0]
        if cat_lba == 0:
            return False
        fh.seek(cat_lba * 2048)
        cat = fh.read(64)
        return len(cat) >= 34 and cat[0] == 0x01 and cat[1] == 0xEF


def verify_arm64_shell_session(
    sess: QemuIsoSession,
    ctx: str,
    *,
    expect_reloc_acpi_gic: int | None = None,
    extra_cmd: tuple[str, str, str] | None = None,
) -> None:
    boot_log, _ = sess.read_until_regex(r"xuos-arm64>\s*$", timeout=35.0)
    must_match_regex(boot_log, r"XUOS-ARM64 BOOT: EL1", f"{ctx}:boot")
    if expect_reloc_acpi_gic is not None:
        m_ram = must_match_regex(boot_log, r"\[UEFI\] Platform: phys_ram=0x([0-9A-Fa-f]+)", f"{ctx}:phys_ram")
        if int(m_ram.group(1), 16) < 0x80000000:
            raise AssertionError(f"[{ctx}] Expected relocated phys_ram >= 0x80000000, got 0x{m_ram.group(1)}")
        must_parse_int(boot_log, r"\[UEFI\] Platform: [^\n]*acpi=(\d+)", f"{ctx}:acpi", eq_val=1)
        must_parse_int(boot_log, r"\[UEFI\] Platform: [^\n]*gic=v(\d+)", f"{ctx}:gic", eq_val=expect_reloc_acpi_gic)
    must_match_regex(
        boot_log,
        r"XuFS mounted on UEFI RAM-disk \(\d+ files, \d+ sectors\)",
        ctx,
    )
    must_parse_int(
        boot_log,
        r"XuFS mounted on UEFI RAM-disk \((\d+) files, \d+ sectors\)",
        f"{ctx}:files",
        min_val=40,
    )
    must_parse_int(
        boot_log,
        r"XuFS mounted on UEFI RAM-disk \(\d+ files, (\d+) sectors\)",
        f"{ctx}:sectors",
        min_val=131072,
    )

    sess.send_cmd("ls")
    ls_out, _ = sess.read_until_regex(r"xuos-arm64>\s*$", timeout=10.0)
    must_match_regex(ls_out, r"XuDesktop\.xapp", f"{ctx}:ls")

    sess.send_cmd("uname")
    uname_out, _ = sess.read_until_regex(r"xuos-arm64>\s*$", timeout=10.0)
    must_match_regex(uname_out, r"XUOS v\d+\.\d+\.\d+ aarch64", f"{ctx}:uname")

    sess.send_cmd("free")
    free_out, _ = sess.read_until_regex(r"xuos-arm64>\s*$", timeout=10.0)
    must_match_regex(free_out, r"PMM free frames", f"{ctx}:free")

    if extra_cmd is not None:
        cmd_s, pat_s, tag_s = extra_cmd
        sess.send_cmd(cmd_s)
        ex_out, _ = sess.read_until_regex(r"xuos-arm64>\s*$", timeout=10.0)
        must_match_regex(ex_out, pat_s, f"{ctx}:{tag_s}")

    sess.send_cmd("poweroff")
    rc = sess.drain_until_exit(timeout=10.0)
    if rc != 0:
        raise AssertionError(f"[{ctx}] Expected QEMU exit 0 on poweroff, got {rc}")


def run_arm64_iso_checks(iso_path: Path, require_uefi: bool) -> None:
    if not iso_path.is_file() or iso_path.stat().st_size <= 1024 * 1024:
        raise FileNotFoundError(f"missing or invalid ARM64 ISO image: {iso_path}")

    aavmf = find_aavmf_firmware()
    if aavmf is None:
        if require_uefi:
            raise FileNotFoundError("AAVMF/EDK2 AArch64 UEFI firmware not found for --require-uefi check")
        print("[VERIFY-ARM64-ISO] AArch64 UEFI firmware not present; skipping.")
        return

    kind, paths = aavmf
    with tempfile.TemporaryDirectory(prefix="xuos-aavmf-") as tmpdir:
        fw_args: list[str]
        if kind == "split":
            vars_copy = Path(tmpdir) / "AAVMF_VARS.fd"
            shutil.copy2(paths[1], vars_copy)
            fw_args = [
                "-drive",
                f"if=pflash,format=raw,readonly=on,file={paths[0]}",
                "-drive",
                f"if=pflash,format=raw,file={vars_copy}",
            ]
        else:
            fw_args = ["-bios", paths[0]]

        def make_cmd(smp: str, extra: list[str]) -> list[str]:
            return [
                "qemu-system-aarch64",
                "-M",
                "virt",
                "-cpu",
                "max",
                "-m",
                "512M",
                "-smp",
                smp,
                *fw_args,
                *extra,
                "-device",
                "virtio-scsi-pci",
                "-device",
                "scsi-cd,drive=cd0",
                "-drive",
                f"if=none,id=cd0,media=cdrom,readonly=on,file={iso_path}",
                "-serial",
                "stdio",
                "-display",
                "none",
                "-no-reboot",
            ]

        # 1. ARM64 UEFI CD-ROM Serial Shell + RAM-disk (SMP=2)
        sess_sh = QemuIsoSession(make_cmd("2", []), timeout=40.0)
        try:
            sess_sh.read_until_regex(r"XUOS AArch64 UEFI Bootloader", timeout=35.0)
            time.sleep(0.2)
            sess_sh.send_raw(b"2")
            verify_arm64_shell_session(sess_sh, "arm64-iso-shell")
        finally:
            sess_sh.terminate_cleanly()
        print("[VERIFY-ARM64-ISO] UEFI CD-ROM Serial Shell + RAM-disk (SMP=2): OK")

        # 2. ARM64 UEFI CD-ROM Desktop GUI + ramfb UEFI GOP LFB
        sess_gui = QemuIsoSession(make_cmd("2", ["-device", "ramfb"]), timeout=40.0)
        try:
            sess_gui.read_until_regex(r"XUOS AArch64 UEFI Bootloader", timeout=35.0)
            time.sleep(0.2)
            sess_gui.send_raw(b"1")
            gui_log, _ = sess_gui.read_until_regex(r"\[UI\] Launching EL0 Desktop", timeout=35.0)
            must_parse_int(
                gui_log,
                r"Framebuffer (\d+)x\d+x32 \(UEFI GOP LFB\) ready",
                "arm64-iso-gui:fb_w",
                min_val=640,
            )
            must_parse_int(
                gui_log,
                r"Framebuffer \d+x(\d+)x32 \(UEFI GOP LFB\) ready",
                "arm64-iso-gui:fb_h",
                min_val=480,
            )
            must_parse_int(
                gui_log,
                r"XuFS mounted on UEFI RAM-disk \((\d+) files, \d+ sectors\)",
                "arm64-iso-gui:files",
                min_val=40,
            )
        finally:
            sess_gui.terminate_cleanly()
        print("[VERIFY-ARM64-ISO] UEFI CD-ROM Default Desktop (ramfb GOP LFB + RAM-disk): OK")

        # 3. ARM64 UEFI CD-ROM Release Console (SMP=1)
        sess_rel = QemuIsoSession(make_cmd("1", []), timeout=40.0)
        try:
            sess_rel.read_until_regex(r"XUOS AArch64 UEFI Bootloader", timeout=35.0)
            time.sleep(0.2)
            sess_rel.send_raw(b"3")
            verify_arm64_shell_session(sess_rel, "arm64-iso-release-smp1")
        finally:
            sess_rel.terminate_cleanly()
        print("[VERIFY-ARM64-ISO] UEFI CD-ROM Release Console (SMP=1 + RAM-disk): OK")


def run_arm64_acpi_reloc_checks(iso_path: Path, require_uefi: bool) -> None:
    if not iso_path.is_file() or iso_path.stat().st_size <= 1024 * 1024:
        raise FileNotFoundError(f"missing or invalid ARM64 ISO image: {iso_path}")

    aavmf = find_aavmf_firmware()
    if aavmf is None:
        if require_uefi:
            raise FileNotFoundError("AAVMF/EDK2 AArch64 UEFI firmware not found for --require-uefi check")
        print("[VERIFY-ARM64-ACPI-RELOC] AArch64 UEFI firmware not present; skipping.")
        return

    kind, paths = aavmf
    with tempfile.TemporaryDirectory(prefix="xuos-aavmf-reloc-") as tmpdir:
        tmp_dir = Path(tmpdir)
        nvme_img = tmp_dir / "nvme.img"
        with open(nvme_img, "wb") as f:
            f.truncate(64 * 1024 * 1024)

        fw_args: list[str]
        if kind == "split":
            vars_copy = tmp_dir / "AAVMF_VARS.fd"
            shutil.copy2(paths[1], vars_copy)
            fw_args = [
                "-drive",
                f"if=pflash,format=raw,readonly=on,file={paths[0]}",
                "-drive",
                f"if=pflash,format=raw,file={vars_copy}",
            ]
        else:
            fw_args = ["-bios", paths[0]]

        def make_cmd(smp: str, extra: list[str]) -> list[str]:
            return [
                "qemu-system-aarch64",
                "-M",
                "virt,gic-version=3,acpi=on",
                "-cpu",
                "max",
                "-m",
                "2G",
                "-smp",
                smp,
                *fw_args,
                *extra,
                "-device",
                "virtio-scsi-pci",
                "-device",
                "scsi-cd,drive=cd0",
                "-drive",
                f"if=none,id=cd0,media=cdrom,readonly=on,file={iso_path}",
                "-device",
                "nvme,drive=nvme0,serial=xuos0",
                "-drive",
                f"if=none,id=nvme0,format=raw,file={nvme_img}",
                "-device",
                "qemu-xhci",
                "-device",
                "usb-kbd",
                "-device",
                "usb-tablet",
                "-serial",
                "stdio",
                "-display",
                "none",
                "-no-reboot",
            ]

        # 1. Relocated ACPI+GICv3 Console (`'c'`) + NVMe + xHCI + SMP=2
        sess_sh = QemuIsoSession(make_cmd("2", []), timeout=45.0)
        try:
            sess_sh.read_until_regex(r"XUOS AArch64 UEFI Bootloader", timeout=35.0)
            time.sleep(0.2)
            sess_sh.send_raw(b"c")
            verify_arm64_shell_session(
                sess_sh,
                "arm64-acpi-reloc-shell",
                expect_reloc_acpi_gic=3,
                extra_cmd=("lsblk", r"nvme\d+n\d+", "nvme_lsblk"),
            )
        finally:
            sess_sh.terminate_cleanly()
        print("[VERIFY-ARM64-ACPI-RELOC] Relocated GICv3+ACPI+NVMe+xHCI Console (SMP=2): OK")

        # 2. Relocated ACPI+GICv3 Desktop GUI (`'r'`) + ramfb GOP LFB + xHCI
        sess_gui = QemuIsoSession(make_cmd("2", ["-device", "ramfb"]), timeout=45.0)
        try:
            sess_gui.read_until_regex(r"XUOS AArch64 UEFI Bootloader", timeout=35.0)
            time.sleep(0.2)
            sess_gui.send_raw(b"r")
            gui_log, _ = sess_gui.read_until_regex(r"\[UI\] Launching EL0 Desktop", timeout=35.0)
            m_ram = must_match_regex(gui_log, r"\[UEFI\] Platform: phys_ram=0x([0-9A-Fa-f]+)", "arm64-acpi-reloc-gui:phys_ram")
            if int(m_ram.group(1), 16) < 0x80000000:
                raise AssertionError(f"[arm64-acpi-reloc-gui] Expected relocated phys_ram >= 0x80000000, got 0x{m_ram.group(1)}")
            must_parse_int(gui_log, r"\[UEFI\] Platform: [^\n]*acpi=(\d+)", "arm64-acpi-reloc-gui:acpi", eq_val=1)
            must_parse_int(gui_log, r"\[UEFI\] Platform: [^\n]*gic=v(\d+)", "arm64-acpi-reloc-gui:gic", eq_val=3)
            must_parse_int(
                gui_log,
                r"Framebuffer (\d+)x\d+x32 \(UEFI GOP LFB\) ready",
                "arm64-acpi-reloc-gui:fb_w",
                min_val=640,
            )
            must_parse_int(
                gui_log,
                r"Framebuffer \d+x(\d+)x32 \(UEFI GOP LFB\) ready",
                "arm64-acpi-reloc-gui:fb_h",
                min_val=480,
            )
            must_parse_int(
                gui_log,
                r"XuFS mounted on UEFI RAM-disk \((\d+) files, \d+ sectors\)",
                "arm64-acpi-reloc-gui:files",
                min_val=40,
            )
            post_buf = bytearray()
            fd = sess_gui.proc.stdout.fileno() if sess_gui.proc.stdout is not None else -1
            deadline = time.monotonic() + 3.0
            while time.monotonic() < deadline:
                if fd >= 0 and select.select([fd], [], [], 0.2)[0]:
                    chunk = os.read(fd, 4096)
                    if not chunk:
                        break
                    post_buf.extend(chunk)
            post_text = strip_ansi(post_buf.decode("utf-8", errors="replace"))
            if re.search(r"Contained\s+(?:Trap|Data Abort)", post_text) or re.search(r"xuos-arm64>", post_text):
                raise AssertionError(f"[arm64-acpi-reloc-gui] Desktop crashed back to trap/shell:\n{post_text}")
            if sess_gui.proc.poll() is not None:
                raise AssertionError(f"[arm64-acpi-reloc-gui] QEMU exited unexpectedly with rc={sess_gui.proc.returncode}:\n{post_text}")
        finally:
            sess_gui.terminate_cleanly()
        print("[VERIFY-ARM64-ACPI-RELOC] Relocated GICv3+ACPI+GOP+xHCI Desktop (SMP=2): OK")


def main() -> int:
    ap = argparse.ArgumentParser(description="Verify Multiboot RAM-disk and ISO booting.")
    ap.add_argument("--mode", required=True, choices=("initrd", "iso", "arm64-iso", "arm64-acpi-reloc"))
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("--iso", default="")
    ap.add_argument("--require-uefi", action="store_true")
    args = ap.parse_args()

    if args.mode == "initrd":
        run_initrd_checks(Path(args.build_dir).resolve())
    elif args.mode == "iso":
        if not args.iso:
            raise ValueError("--iso is required when --mode iso")
        run_iso_checks(Path(args.iso).resolve(), args.require_uefi)
    elif args.mode == "arm64-acpi-reloc":
        if not args.iso:
            raise ValueError("--iso is required when --mode arm64-acpi-reloc")
        run_arm64_acpi_reloc_checks(Path(args.iso).resolve(), args.require_uefi)
    else:
        if not args.iso:
            raise ValueError("--iso is required when --mode arm64-iso")
        run_arm64_iso_checks(Path(args.iso).resolve(), args.require_uefi)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
