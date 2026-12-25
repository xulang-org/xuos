#!/usr/bin/env python3
"""End-to-end QEMU AArch64 verification script for XuOS ARM64 mobile release build (`--cfg=release --cfg=profile_mobile`)."""

import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile

from verify_helpers import must_match_regex, must_parse_int, must_parse_kv, parse_kv_tokens, scaled_timeout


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
        "arm64_run_sysd_suite",
        "arm64_run_p104_suite",
        "arm64_run_smp_user_test",
        "arm64_run_live_clusters_suite",
        "arm64_input_session_live_test",
        "arm64_audio_daemon_live_test",
        "arm64_p13_scale_test",
        "arm64_pid1_full_live_test",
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
            "-device",
            "virtio-tablet-device",
        ]
        proc = subprocess.run(
            cmd,
            input=b"uname\ndrvinfo\ndrvhost virtio-mmio-rng\ndrvhost virtio-mmio-blk1\ndrvhost virtio-mmio-touch\nrun /apps/XuDesktop.xapp\nrun /bin/linux_arm64_app\nrun /apps/XuMobile.xapp\nrun /apps/XuDisplayD.xapp\nrun /apps/XuEmbedded.xapp\nrun /apps/XuNative.xapp\nrun /apps/XuHerald.xapp\nrun /apps/XuLifecycleD.xapp\nrun /apps/XuPowerD.xapp\nrun /apps/XuPortalD.xapp\nrun /apps/XuXunpD.xapp\npoweroff\n",
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=scaled_timeout(45),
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
            eq={"ABI": "xuos", "wire": "OK", "snap_crc": "OK", "tamper_reject": "OK", "master": "OK", "fence": "OK", "vmo_blit": "OK"},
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
        must_parse_kv(out, "HERALD", "arm64_mobile_herald", eq={"ABI": "xuos", "profile": "mobile", "cycle_reject": "OK", "backoff": "100/200/400", "budget_stop": "OK", "wire": "OK"}, eq_ints={"proto": 1, "started": 5, "skipped": 2})
        must_parse_kv(out, "LIFECYCLED", "arm64_mobile_lifecycled", eq={"ABI": "xuos", "profile": "mobile", "mode": "freeze_jetsam", "pinned_safe": "OK", "audio_kept": "OK", "emb_static": "OK"}, min_ints={"frozen": 1, "evicted": 1, "xapps": 10, "free_kib": 1})
        must_parse_kv(out, "POWERD", "arm64_mobile_powerd", eq={"ABI": "xuos", "profile": "mobile", "cap_power": "OK", "wl_block": "OK", "sleep": "s2idle", "emb_sleep": "wfi_retention"}, eq_ints={"opp_nom": 2400, "opp_therm": 900})
        must_parse_kv(out, "PORTALD", "arm64_mobile_portald", eq={"ABI": "xuos", "profile": "mobile", "grant": "once", "vnode_ro_read": "OK", "write_deny": "OK", "re_dup_deny": "OK", "etc_rw_deny": "OK", "chan_xfer": "OK", "bg_cam_deny": "OK", "emb_static": "OK"})
        dh_rows = {}
        for mh in re.finditer(r"(?m)^\[A64-DRVHOST\]\s+([^\r\n]+)\r?$", out):
            kv = parse_kv_tokens(mh.group(1))
            if "dev" in kv:
                dh_rows[kv["dev"]] = kv
        for rdev in ("virtio-mmio-rng", "virtio-mmio-blk1", "virtio-mmio-touch"):
            row = dh_rows.get(rdev)
            if not row or row.get("el") != "0" or row.get("iommu") != "smmuv3" or row.get("proxy") != "OK" or row.get("reclaim") != "OK" or row.get("leak") != "0":
                raise AssertionError(f"[arm64_mobile_drvhost] Invalid row for {rdev!r}: {row}\n{out}")
            if rdev == "virtio-mmio-touch" and int(row.get("abs_max", "0"), 10) < 1:
                raise AssertionError(f"[arm64_mobile_drvhost] Expected abs_max>=1 for touch: {row}")
        must_parse_kv(
            out,
            "XUNPD",
            "arm64_mobile_xunpd",
            eq={
                "ABI": "xuos",
                "profile": "mobile",
                "wire_crc16": "OK",
                "tamper_reject": "OK",
                "deny_raw_blk": "OK",
                "net_offload": "OK",
                "input_fwd": "OK",
                "strip_dma": "OK",
                "strip_cap_reject": "OK",
                "continuity": "OK",
            },
            eq_ints={"proto": 1, "attached": 3},
        )
        exits = [int(x) for x in re.findall(r"(?m)^exit=(\d+)\r?$", out)]
        if len(exits) < 9 or exits[-9:] != [0, 0, 0, 0, 0, 0, 0, 0, 0]:
            raise AssertionError(f"[arm64_mobile] Expected 0 exit codes for 9 allowed runs, got {exits}:\n{out}")

        print("ARM64 MOBILE RELEASE VERIFICATION PASSED")
        return 0


if __name__ == "__main__":
    sys.exit(main())
