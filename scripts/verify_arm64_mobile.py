#!/usr/bin/env python3
"""End-to-end QEMU AArch64 verification script for XuOS ARM64 mobile release build (`--cfg=release --cfg=profile_mobile`)."""

import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile

from verify_helpers import must_match_regex, must_parse_int, must_parse_kv


QEMU_AARCH64 = os.environ.get("QEMU_AARCH64", "qemu-system-aarch64")


def qemu_accel_args() -> list[str]:
    if platform.system() == "Darwin" and platform.machine().lower() in ("arm64", "aarch64"):
        return ["-accel", "hvf", "-cpu", "host"]
    return ["-accel", "tcg,thread=multi", "-cpu", "max"]


def main() -> int:
    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    build_dir = os.path.join(root_dir, "build", "arm64")
    elf = os.path.join(build_dir, "arm64_mobile_release.elf")
    kimg = os.path.join(build_dir, "arm64_mobile_release.img")
    symmap = os.path.join(build_dir, "arm64_mobile_release.symmap")
    src_disk = os.path.join(build_dir, "disk.img")
    src_nvme = os.path.join(root_dir, "build", "nvme.img")
    src_sata = os.path.join(root_dir, "build", "sata.img")
    for p in (elf, kimg, symmap, src_disk, src_nvme, src_sata):
        if not os.path.exists(p):
            print(f"Required ARM64 mobile release artifact not found: {p}", file=sys.stderr)
            return 1

    with open(symmap, "r", encoding="utf-8", errors="replace") as sf:
        sym_txt = sf.read()
    forbidden_syms = (
        "surfaces_",
        "arm64_sim_fixture_ensure",
        "arm64_run_full_os_selftests",
        "xex_arm64_verify_and_exec",
        "embedded_boot_self_test",
        "a64_linux_app_self_test",
        "a64_macos_app_self_test",
        "a64_windows_app_self_test",
        "a64_load_linux",
        "a64_load_macho",
        "a64_load_pe",
    )
    leaked = [tok for tok in forbidden_syms if tok in sym_txt]
    if leaked:
        raise AssertionError(f"[arm64_mobile_symmap] Stripped symbols leaked into {symmap}: {leaked}")

    with tempfile.TemporaryDirectory(prefix="xuos_verify_arm64_mobile_") as tmp_rt:
        disk = os.path.join(tmp_rt, "disk.img")
        nvme_img = os.path.join(tmp_rt, "nvme.img")
        sata_img = os.path.join(tmp_rt, "sata.img")
        shutil.copyfile(src_disk, disk)
        shutil.copyfile(src_nvme, nvme_img)
        shutil.copyfile(src_sata, sata_img)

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
            input=b"uname\ndrvinfo\nrun /apps/XuDesktop.xapp\nrun /bin/linux_arm64_app\nrun /apps/XuMobile.xapp\nrun /apps/XuDisplayD.xapp\nrun /apps/XuEmbedded.xapp\nrun /apps/XuNative.xapp\npoweroff\n",
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=30,
        )
        out = proc.stdout.decode("utf-8", errors="replace")
        if proc.returncode != 0:
            raise AssertionError(f"[arm64_mobile] Expected QEMU exit code 0, got {proc.returncode}:\n{out}")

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
                raise AssertionError(f"[arm64_mobile] Unexpected token {bad!r} in mobile release output:\n{out}")

        must_parse_int(out, r"XUOS-ARM64\s+BOOT:\s+EL(\d+)", "arm64_mobile_boot", eq_val=1)
        must_match_regex(out, r"xuos-arm64>", "arm64_mobile_prompt")
        must_match_regex(out, r"XUOS\s+v\d+\.\d+\.\d+\s+aarch64[^\r\n]*\bprofile=mobile\b", "arm64_mobile_uname")
        must_parse_kv(out, "DRV-MGR", "arm64_mobile_drvinfo", min_ints={"tree_nodes": 6, "drivers": 5}, eq_ints={"hosts": 0})
        must_parse_kv(out, "XAPP", "arm64_mobile_deny_desktop", eq={"launch": "denied", "profile": "mobile"})
        must_parse_kv(out, "PROFILE", "arm64_mobile_deny_foreign", eq={"foreign_guest": "denied", "profile": "mobile"})
        must_parse_kv(
            out,
            "MOBILE-SHELL",
            "arm64_mobile_shell",
            eq={
                "ABI": "xuos",
                "profile": "mobile",
                "work_area": "1080x2322",
                "ime_area": "1080x1680",
                "gesture": "OK",
                "split": "OK",
                "pip": "OK",
                "lock_redact": "OK",
                "continuity": "OK",
            },
            eq_ints={"zcfb": 1},
            min_ints={"h1": 1, "h2": 1},
        )
        must_parse_kv(
            out,
            "DISPLAYD",
            "arm64_mobile_displayd",
            eq={"ABI": "xuos", "wire": "OK", "snap_crc": "OK", "tamper_reject": "OK"},
            eq_ints={"proto": 1, "surfaces": 3, "hit_id": 3, "zcfb": 1},
            min_ints={"dirty_px": 1, "h1": 1, "h2": 1},
        )
        must_parse_kv(
            out,
            "EMBEDDED-HMI",
            "arm64_mobile_embedded_hmi",
            eq={"ABI": "xuos", "scanout": "strip_dma", "panel": "480x320", "focus_wrap": "OK", "modal_trap": "OK"},
            eq_ints={"strip_rows": 32, "sram_kib": 60, "zcfb": 1},
            min_ints={"strips": 20, "h1": 1, "h2": 1},
        )
        must_parse_int(out, r"run\s+/apps/XuNative\.xapp\s*[\r\n]+exit=(\d+)", "arm64_mobile_native_xapp", eq_val=0)
        exits = [int(x) for x in re.findall(r"(?m)^exit=(\d+)\r?$", out)]
        if len(exits) < 6 or exits[-4:] != [0, 0, 0, 0]:
            raise AssertionError(f"[arm64_mobile] Expected 0 exit codes for MobileShell/DisplayD/EmbeddedHMI/Native, got {exits}:\n{out}")

        print("ARM64 MOBILE RELEASE VERIFICATION PASSED")
        return 0


if __name__ == "__main__":
    sys.exit(main())
