#!/usr/bin/env python3
"""End-to-end QEMU AArch64 verification script for XuOS ARM64 release build (KERNEL_DIAG=false)."""

import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile

from verify_helpers import must_match_regex, must_parse_int


QEMU_AARCH64 = os.environ.get("QEMU_AARCH64", "qemu-system-aarch64")


def qemu_accel_args() -> list[str]:
    if platform.system() == "Darwin" and platform.machine().lower() in ("arm64", "aarch64"):
        return ["-accel", "hvf", "-cpu", "host"]
    return ["-accel", "tcg,thread=multi", "-cpu", "max"]


def main() -> int:
    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    build_dir = os.path.join(root_dir, "build", "arm64")
    elf = os.path.join(build_dir, "arm64_release.elf")
    kimg = os.path.join(build_dir, "arm64_release.img")
    symmap = os.path.join(build_dir, "arm64_release.symmap")
    src_disk = os.path.join(build_dir, "disk.img")
    src_nvme = os.path.join(root_dir, "build", "nvme.img")
    src_sata = os.path.join(root_dir, "build", "sata.img")
    for p in (elf, kimg, symmap, src_disk, src_nvme, src_sata):
        if not os.path.exists(p):
            print(f"Required ARM64 release artifact not found: {p}", file=sys.stderr)
            return 1

    with open(symmap, "r", encoding="utf-8", errors="replace") as sf:
        sym_txt = sf.read()
    forbidden_syms = (
        "surfaces_",
        "arm64_sim_fixture_ensure",
        "arm64_run_full_os_selftests",
        "xex_arm64_verify_and_exec",
        "embedded_boot_self_test",
    )
    leaked = [tok for tok in forbidden_syms if tok in sym_txt]
    if leaked:
        raise AssertionError(f"[arm64_release_symmap] Stripped symbols leaked into {symmap}: {leaked}")

    with tempfile.TemporaryDirectory(prefix="xuos_verify_arm64_release_") as tmp_rt:
        disk = os.path.join(tmp_rt, "disk.img")
        nvme_img = os.path.join(tmp_rt, "nvme.img")
        sata_img = os.path.join(tmp_rt, "sata.img")
        shutil.copyfile(src_disk, disk)
        shutil.copyfile(src_nvme, nvme_img)
        shutil.copyfile(src_sata, sata_img)

        # Boot WITHOUT `-append shell`: release image should skip selftests and drop straight into shell.
        cmd = [
            QEMU_AARCH64,
            *qemu_accel_args(),
            "-M",
            "virt",
            "-global",
            "virtio-mmio.force-legacy=false",
            "-m",
            "512M",
            "-smp",
            "2",
            "-display",
            "none",
            "-serial",
            "stdio",
            "-monitor",
            "none",
            "-kernel",
            kimg,
            "-drive",
            f"file={disk},if=none,format=raw,id=hd0",
            "-device",
            "virtio-blk-device,drive=hd0",
            "-drive",
            f"file={nvme_img},if=none,format=raw,id=hd1",
            "-device",
            "virtio-blk-device,drive=hd1",
            "-drive",
            f"file={sata_img},if=none,format=raw,id=hd2",
            "-device",
            "virtio-blk-device,drive=hd2",
            "-device",
            "virtio-rng-device",
        ]
        proc = subprocess.run(
            cmd,
            input=b"help\nuname\ndrvinfo\ndrvctl hosts\nsurfinfo\nls\nmount\npoweroff\n",
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=30,
        )
        out = proc.stdout.decode("utf-8", errors="replace")
        if proc.returncode != 0:
            raise AssertionError(f"[arm64_release] Expected QEMU exit code 0, got {proc.returncode}:\n{out}")

        for bad in (
            "XKERNEL+SCHED: PASS",
            "SMP2: PASS",
            "COW+XEX: PASS",
            "[SIM]",
            "host-vblk0",
            "xuv57test",
            "  surfinfo",
            "  drvctl",
        ):
            if bad in out:
                raise AssertionError(f"[arm64_release] Unexpected token {bad!r} in release output:\n{out}")

        must_parse_int(out, r"XUOS-ARM64\s+BOOT:\s+EL(\d+)", "arm64_release_boot", eq_val=1)
        must_match_regex(out, r"xuos-arm64>", "arm64_release_prompt")
        must_parse_int(out, r"\[DRV-MGR\][^\r\n]*\bhosts=(\d+)", "arm64_release_hosts", eq_val=0)
        ls_paths = set(re.findall(r"(?m)^\s*\d+\s+\d+\s+\d+\s+0x[0-9A-Fa-f]+\s+(/\S+)", out))
        if "/etc/motd" not in ls_paths:
            raise AssertionError(f"[arm64_release] Missing '/etc/motd' in parsed listing {sorted(ls_paths)}:\n{out}")
        must_match_regex(out, r"/dev/vda\s+on\s+/", "arm64_release_mount")

        diag_denies = len(re.findall(r"\[DIAG\]\s+command\s+unavailable\s+in\s+release\s+build", out))
        if diag_denies < 2:
            raise AssertionError(f"[arm64_release] Expected >= 2 '[DIAG]' denial replies, got {diag_denies}:\n{out}")

        print("ARM64 RELEASE VERIFICATION PASSED")
        return 0


if __name__ == "__main__":
    sys.exit(main())
