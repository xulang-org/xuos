#!/usr/bin/env python3
"""End-to-end QEMU verification script for XuOS release build (KERNEL_DIAG=false)."""

import os
import shutil
import sys
import tempfile

from verify_qemu import QemuSession, must_contain


def main() -> int:
    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    build_dir = os.path.join(root_dir, "build")
    kernel = os.path.join(build_dir, "os_release.elf")
    symmap = os.path.join(build_dir, "kernel_xu_release.symmap")
    src_disk = os.path.join(build_dir, "disk.img")
    src_nvme = os.path.join(build_dir, "nvme.img")
    src_sata = os.path.join(build_dir, "sata.img")
    for p in (kernel, symmap, src_disk, src_nvme, src_sata):
        if not os.path.exists(p):
            print(f"Required release build artifact not found: {p}", file=sys.stderr)
            return 1

    with open(symmap, "r", encoding="utf-8", errors="replace") as sf:
        sym_txt = sf.read()
    forbidden = (
        "surfaces_",
        "xuv57_self_test",
        "sim_fixture_ensure",
        "harden_umip_pku_self_test",
        "cmd_selftest",
    )
    leaked = [tok for tok in forbidden if tok in sym_txt]
    if leaked:
        raise AssertionError(f"[release_symmap] Stripped symbols leaked into {symmap}: {leaked}")

    with tempfile.TemporaryDirectory(prefix="xuos_verify_release_") as tmp_rt:
        disk = os.path.join(tmp_rt, "disk.img")
        nvme_img = os.path.join(tmp_rt, "nvme.img")
        sata_img = os.path.join(tmp_rt, "sata.img")
        shutil.copyfile(src_disk, disk)
        shutil.copyfile(src_nvme, nvme_img)
        shutil.copyfile(src_sata, sata_img)

        hostshare_dir = os.path.join(tmp_rt, "hostshare")
        os.makedirs(hostshare_dir, exist_ok=True)
        with open(os.path.join(hostshare_dir, "hello_host.txt"), "wb") as sf:
            sf.write(b"XUOS-9P2000L-HOST-SEED!\n")
        pipe_base = os.path.join(tmp_rt, "tcpecho")

        sess = QemuSession(kernel, disk, nvme_img, sata_img, hostshare_dir, pipe_base, timeout=60.0)
        try:
            boot_out = sess.read_until("xu-os> ")
            must_contain(boot_out, "[BOOT] VirtIO-Blk PCI driver ready", "release_boot")
            must_contain(boot_out, "[BOOT] XuFS mounted", "release_boot")
            if "Cooperative #core/task.switch_context" in boot_out:
                raise AssertionError(f"[release_boot] Unexpected cooperative selftest in boot:\n{boot_out}")
            if "[SIM]" in boot_out:
                raise AssertionError(f"[release_boot] Unexpected '[SIM]' in boot:\n{boot_out}")

            out_help = sess.send_cmd("help")
            must_contain(out_help, "poweroff", "release_help")
            if "xuv57test" in out_help:
                raise AssertionError(f"[release_help] Diagnostic command 'xuv57test' leaked into help:\n{out_help}")

            out_self = sess.send_cmd("selftest")
            must_contain(out_self, "[DIAG] command unavailable in release build", "release_selftest")

            out_surf = sess.send_cmd("surfinfo")
            must_contain(out_surf, "[DIAG] command unavailable in release build", "release_surfinfo")

            out_ls = sess.send_cmd("ls")
            must_contain(out_ls, "/etc/motd", "release_ls")

            out_cat = sess.send_cmd("cat")
            must_contain(out_cat, "Welcome to Xu OS", "release_cat")

            rc = sess.send_poweroff()
            if rc != 0:
                raise AssertionError(f"[release_poweroff] Expected QEMU exit code 0, got {rc}")

            print("RELEASE VERIFICATION PASSED")
            return 0
        finally:
            sess.close()


if __name__ == "__main__":
    sys.exit(main())
