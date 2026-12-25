#!/usr/bin/env python3
"""End-to-end QEMU verification script for XuOS release build (KERNEL_DIAG=false)."""

import os
import re
import shutil
import sys
import tempfile

from verify_helpers import must_match_regex, scaled_timeout
from verify_qemu import QemuSession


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
        "sysd_self_test",
        "sim_fixture_ensure",
        "harden_umip_pku_self_test",
        "input_session_self_test",
        "audio_daemon_self_test",
        "p13_scale_self_test",
        "pid1_full_self_test",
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

        sess = QemuSession(kernel, disk, nvme_img, sata_img, hostshare_dir, pipe_base, timeout=scaled_timeout(60.0))
        try:
            boot_out = sess.read_until("xu-os> ")
            must_match_regex(boot_out, r"\[BOOT\]\s+VirtIO-Blk\s+PCI\s+driver\s+ready", "release_boot")
            must_match_regex(boot_out, r"\[BOOT\]\s+XuFS\s+mounted", "release_boot")
            if re.search(r"Cooperative\s+#core/task\.switch_context", boot_out):
                raise AssertionError(f"[release_boot] Unexpected cooperative selftest in boot:\n{boot_out}")
            if "[SIM]" in boot_out:
                raise AssertionError(f"[release_boot] Unexpected '[SIM]' in boot:\n{boot_out}")

            out_help = sess.send_cmd("help")
            help_cmds = set(re.findall(r"(?m)^\s{2}([a-z0-9_]+)\s+-\s+.+$", out_help))
            if "poweroff" not in help_cmds:
                raise AssertionError(f"[release_help] Missing 'poweroff' command in {help_cmds}")
            if "xuv57test" in help_cmds or "xuv57test" in out_help:
                raise AssertionError(f"[release_help] Diagnostic command 'xuv57test' leaked into help:\n{out_help}")

            out_self = sess.send_cmd("selftest")
            must_match_regex(out_self, r"\[DIAG\]\s+command\s+unavailable\s+in\s+release\s+build", "release_selftest")

            out_surf = sess.send_cmd("surfinfo")
            must_match_regex(out_surf, r"\[DIAG\]\s+command\s+unavailable\s+in\s+release\s+build", "release_surfinfo")

            out_ls = sess.send_cmd("ls")
            ls_paths = set(re.findall(r"(?m)^\s*\d+\s+\d+\s+\d+\s+0x[0-9A-Fa-f]+\s+(/\S+)", out_ls))
            if "/etc/motd" not in ls_paths:
                raise AssertionError(f"[release_ls] Expected '/etc/motd' in parsed listing {sorted(ls_paths)}:\n{out_ls}")

            out_cat = sess.send_cmd("cat")
            must_match_regex(out_cat, r"Welcome\s+to\s+Xu\s+OS", "release_cat")

            out_ag = sess.send_cmd("appguard status")
            must_match_regex(out_ag, r"EXEC-GUARD\s+enabled=1\s+", "release_appguard")

            out_pm = sess.send_cmd("perm status")
            must_match_regex(out_pm, r"PERM-MGR\s+policies=\d+\s+", "release_perm")

            out_who = sess.send_cmd("whoami")
            must_match_regex(out_who, r"USER\s+uid=\d+\s+name=\S+\s+role=admin\s+locked=0\s+elevated=\d+", "release_whoami")

            out_au = sess.send_cmd("auth status")
            must_match_regex(out_au, r"AUTH-MGR\s+active=\S+\s+uid=\d+\s+role=admin\s+locked=0\s+elevated=\d+\s+users=\d+", "release_auth_status")

            out_aud = sess.send_cmd("audit status")
            must_match_regex(out_aud, r"AUDIT-LOG\s+total=\d+\s+denied=\d+\s+auth=\d+\s+exec=\d+\s+perm=\d+\s+quota=\d+", "release_audit_status")

            out_exec = sess.send_cmd("exec /bin/hello.elf")
            m_hello = re.search(r"\[RING3-XU\].*data=(\d+)\s+motd_bytes=(\d+)", out_exec)
            m_exec = re.search(r"\[exec\s+exit=(-?\d+)\]", out_exec)
            if not m_hello or int(m_hello.group(2)) <= 0 or not m_exec or int(m_exec.group(1)) != 42:
                raise AssertionError(f"[release_ring3_exec] Expected Ring-3 hello.elf exit=42 with motd_bytes>0:\n{out_exec}")

            rc = sess.send_poweroff()
            if rc != 0:
                raise AssertionError(f"[release_poweroff] Expected QEMU exit code 0, got {rc}")

            print("RELEASE VERIFICATION PASSED")
            return 0
        finally:
            sess.close()


if __name__ == "__main__":
    sys.exit(main())
