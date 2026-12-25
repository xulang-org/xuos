#!/usr/bin/env python3
"""End-to-end QEMU verification script for XuOS RISC-V 64 release build (`cfg(release)`)."""

from __future__ import annotations

import os
import re
import shutil
import sys
import tempfile

from verify_helpers import must_match_regex, must_parse_kv
from verify_riscv64 import Rv64QemuSession


def main() -> int:
    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    elf = os.path.join(root_dir, "build", "riscv64", "riscv64_release.elf")
    symmap = os.path.join(root_dir, "build", "riscv64", "riscv64_release.symmap")
    src_disk = os.path.join(root_dir, "build", "riscv64", "disk.img")
    src_nvme = os.path.join(root_dir, "build", "nvme.img")
    src_sata = os.path.join(root_dir, "build", "sata.img")
    for p in (elf, symmap, src_disk, src_nvme, src_sata):
        if not os.path.exists(p):
            print(f"Required RISC-V 64 release artifact not found: {p}", file=sys.stderr)
            return 1

    with open(symmap, "r", encoding="utf-8", errors="replace") as sf:
        sym_txt = sf.read()
    forbidden_syms = (
        "surfaces_",
        "rv64_run_full_os_selftests",
        "rv64_umode_cap_cow_fault_test",
        "rv64_p13_scale_test",
        "rv64_sec_harden_test",
        "embedded_boot_self_test",
    )
    leaked = [tok for tok in forbidden_syms if tok in sym_txt]
    if leaked:
        raise AssertionError(f"[rv64_release_symmap] Stripped symbols leaked into {symmap}: {leaked}")

    with tempfile.TemporaryDirectory(prefix="xuos_verify_rv64_rel_") as tmp_rt:
        disk = os.path.join(tmp_rt, "disk.img")
        nvme = os.path.join(tmp_rt, "nvme.img")
        sata = os.path.join(tmp_rt, "sata.img")
        shutil.copyfile(src_disk, disk)
        shutil.copyfile(src_nvme, nvme)
        shutil.copyfile(src_sata, sata)

        sess = Rv64QemuSession(elf, disk, nvme, sata, timeout=45.0)
        try:
            boot_out = sess.read_until("xuos-rv64> ", timeout=45.0)
            must_match_regex(boot_out, r"XUOS-RV64\s+BOOT:\s+S-mode\s+Sv39", "rv64_rel_boot")
            must_match_regex(boot_out, r"\[BOOT\]\s+XuFS\s+mounted\s+\(\d+\s+files\)", "rv64_rel_xufs")
            if re.search(r"XUOS-RV64\s+VERIFY\s+PASS", boot_out):
                raise AssertionError(f"[rv64_rel_boot] Selftest unexpectedly ran in release build:\n{boot_out}")

            out_uname = sess.send_cmd("uname")
            must_match_regex(out_uname, r"XUOS\s+v\d+\.\d+\.\d+\s+riscv64", "rv64_rel_uname")

            out_ps = sess.send_cmd("ps")
            must_match_regex(out_ps, r"TID\s+HART\s+STATE", "rv64_rel_ps")
            must_match_regex(out_ps, r"kernel-bsp", "rv64_rel_ps_bsp")

            out_exec = sess.send_cmd("exec /bin/linux_app_rv64")
            must_match_regex(out_exec, r"\[GUEST-LINUX\]\s+fs_rw=OK\s+container=/linux/riscv64", "rv64_rel_guest_fs")
            must_parse_kv(
                out_exec,
                "GUEST-LINUX",
                "rv64_rel_guest_exec",
                eq={"abi": "1"},
                eq_ints={"sum": 89440, "map": 600},
            )
            must_match_regex(out_exec, r"exit=0\s+syscalls=\d+", "rv64_rel_guest_exit")

            out_ls = sess.send_cmd("ls")
            must_match_regex(out_ls, r"\betc\b", "rv64_rel_ls")

            out_ifc = sess.send_cmd("ifconfig")
            must_match_regex(out_ifc, r"en0:\s+UP\s+drv=virtio-net-mmio", "rv64_rel_ifconfig")

            out_ag = sess.send_cmd("appguard status")
            must_match_regex(out_ag, r"EXEC-GUARD\s+enabled=1", "rv64_rel_ag")

            out_pm = sess.send_cmd("perm status")
            must_match_regex(out_pm, r"PERM-MGR\s+policies=\d+", "rv64_rel_pm")

            rc = sess.send_poweroff()
            if rc != 0:
                raise AssertionError(f"[rv64_rel_poweroff] Expected exit 0, got {rc}")
            print("RISCV64 RELEASE VERIFICATION PASSED")
            return 0
        finally:
            sess.close()


if __name__ == "__main__":
    sys.exit(main())
