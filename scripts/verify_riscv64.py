#!/usr/bin/env python3
"""End-to-end QEMU verification script for XuOS RISC-V 64 (Sv39 S-mode/U-mode + OpenSBI SMP 2)."""

from __future__ import annotations

import os
import re
import select
import shutil
import subprocess
import sys
import tempfile
import time

from verify_helpers import must_match_regex, must_parse_kv, scaled_timeout


class Rv64QemuSession:
    def __init__(self, elf: str, disk: str, nvme: str, sata: str, *, append: str = "", timeout: float = 60.0):
        self.timeout = scaled_timeout(timeout)
        cmd = [
            "qemu-system-riscv64",
            "-M", "virt",
            "-global", "virtio-mmio.force-legacy=false",
            "-bios", "default",
            "-m", "256M",
            "-smp", "2",
            "-kernel", elf,
            "-drive", f"file={disk},if=none,format=raw,id=hd0",
            "-device", "virtio-blk-device,drive=hd0",
            "-drive", f"file={nvme},if=none,format=raw,id=hd1",
            "-device", "virtio-blk-device,drive=hd1",
            "-drive", f"file={sata},if=none,format=raw,id=hd2",
            "-device", "virtio-blk-device,drive=hd2",
            "-device", "virtio-gpu-device,xres=1280,yres=800",
            "-device", "virtio-rng-device",
            "-netdev", "user,id=n0",
            "-device", "virtio-net-device,netdev=n0",
            "-serial", "stdio",
            "-display", "none",
            "-monitor", "none",
            "-no-reboot",
        ]
        if append:
            cmd += ["-append", append]
        self.proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            bufsize=0,
        )
        self.buf = ""

    def read_until(self, marker: str, timeout: float | None = None) -> str:
        deadline = time.monotonic() + scaled_timeout(timeout if timeout is not None else self.timeout)
        fd = self.proc.stdout.fileno()
        while True:
            idx = self.buf.find(marker)
            if idx >= 0:
                end = idx + len(marker)
                chunk = self.buf[:end]
                self.buf = self.buf[end:]
                return chunk
            rem = deadline - time.monotonic()
            if rem <= 0:
                raise TimeoutError(f"Timed out waiting for {marker!r}:\n{self.buf}")
            rlist, _, _ = select.select([fd], [], [], min(0.1, rem))
            if rlist:
                data = os.read(fd, 4096)
                if not data:
                    raise EOFError(f"QEMU exited early waiting for {marker!r}:\n{self.buf}")
                self.buf += data.decode("utf-8", errors="replace")

    def send_cmd(self, cmd: str, timeout: float = 30.0) -> str:
        assert self.proc.stdin is not None
        self.proc.stdin.write((cmd + "\n").encode("ascii"))
        self.proc.stdin.flush()
        return self.read_until("xuos-rv64> ", timeout=timeout)

    def send_poweroff(self, timeout: float = 15.0) -> int:
        assert self.proc.stdin is not None
        self.proc.stdin.write(b"poweroff\n")
        self.proc.stdin.flush()
        deadline = time.monotonic() + scaled_timeout(timeout)
        fd = self.proc.stdout.fileno()
        while True:
            rc = self.proc.poll()
            if rc is not None:
                return rc
            rem = deadline - time.monotonic()
            if rem <= 0:
                self.proc.kill()
                raise TimeoutError(f"QEMU did not exit on poweroff:\n{self.buf}")
            rlist, _, _ = select.select([fd], [], [], min(0.1, rem))
            if rlist:
                data = os.read(fd, 4096)
                if data:
                    self.buf += data.decode("utf-8", errors="replace")

    def close(self) -> None:
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()


def main() -> int:
    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    elf = os.path.join(root_dir, "build", "riscv64", "riscv64.elf")
    src_disk = os.path.join(root_dir, "build", "riscv64", "disk.img")
    src_nvme = os.path.join(root_dir, "build", "nvme.img")
    src_sata = os.path.join(root_dir, "build", "sata.img")
    for p in (elf, src_disk, src_nvme, src_sata):
        if not os.path.exists(p):
            print(f"Required RISC-V 64 artifact not found: {p}", file=sys.stderr)
            return 1

    with tempfile.TemporaryDirectory(prefix="xuos_verify_rv64_") as tmp_rt:
        disk = os.path.join(tmp_rt, "disk.img")
        nvme = os.path.join(tmp_rt, "nvme.img")
        sata = os.path.join(tmp_rt, "sata.img")
        shutil.copyfile(src_disk, disk)
        shutil.copyfile(src_nvme, nvme)
        shutil.copyfile(src_sata, sata)

        sess = Rv64QemuSession(elf, disk, nvme, sata, timeout=90.0)
        try:
            out = sess.read_until("xuos-rv64> ", timeout=90.0)
            must_parse_kv(
                out,
                "RV64-BOOT",
                "rv64_boot",
                eq={"mode": "S-mode", "mmu": "sv39", "fdt": "OK", "sbi": "OK"},
                eq_ints={"harts": 2},
            )
            must_parse_kv(
                out,
                "RV64-SMP",
                "rv64_smp",
                eq={"harts": "2/2", "ipi": "OK", "tlb_shootdown": "OK", "coop_switch": "OK"},
                eq_ints={"barrier_sum": 2000},
            )
            must_parse_kv(
                out,
                "RV64-SCHED",
                "rv64_sched",
                eq={"sum": "OK"},
                eq_ints={"tasks": 4, "leak": 0},
                min_ints={"hart0_runs": 1, "hart1_runs": 1, "preempts": 2},
            )
            must_parse_kv(
                out,
                "RV64-XEX-PREEMPT",
                "rv64_xex_preempt",
                eq_ints={"arch": 5, "tasks": 4, "exit": 76, "leak": 0},
                min_ints={"preempts": 2},
            )
            must_parse_kv(
                out,
                "RV64-SECHARDEN",
                "rv64_secharden",
                eq={
                    "kwx": "OK",
                    "sum_off": "OK",
                    "ro_lock": "OK",
                    "dma_pin": "OK",
                    "mmio_borrow": "OK",
                    "aspace_iso": "OK",
                    "ubuf_pte": "OK",
                    "l0_batch_64": "OK",
                },
                eq_ints={"leak": 0},
            )
            must_parse_kv(
                out,
                "RV64-P13-SCALE",
                "rv64_p13_scale",
                eq={"cow_split": "OK", "xufs_wal": "OK", "xufs_ind_ext": "OK", "xufs_cow_clone": "OK", "xufs_fscrypt": "OK", "xufs_dir_v4": "OK"},
                eq_ints={
                    "hts": 40,
                    "slots": 48,
                    "vmo_l1_pages": 3072,
                    "vmo_l2_pages": 8200,
                    "xufs_large_bytes": 2621440,
                    "leak": 0,
                },
            )
            must_parse_kv(
                out,
                "RV64-TLS13",
                "rv64_tls13",
                eq={
                    "rfc8446": "OK",
                    "x25519": "OK",
                    "chacha20_poly1305": "OK",
                    "aes_128_gcm": "OK",
                    "x509_san": "OK",
                    "key_update": "OK",
                    "tamper_reject": "OK",
                    "rsa_pss": "OK",
                    "hrr_p256": "OK",
                    "rfc5280_bc": "OK",
                },
                eq_ints={"webpki_roots": 6, "leak": 0},
            )
            must_parse_kv(
                out,
                "TCP-WINDOW",
                "rv64_tcp_window",
                eq={
                    "fast_retx": "OK",
                    "rto_backoff": "OK",
                    "rwnd_flow": "OK",
                    "ooo_4seg": "OK",
                },
                eq_ints={"tx_ring": 8, "leak": 0},
            )
            must_parse_kv(
                out,
                "RV64-XAPP-CLUSTER",
                "rv64_xapp_cluster",
                eq={
                    "xunative": "OK",
                    "herald": "OK",
                    "rpc": "OK",
                    "crash_recover": "OK",
                    "tls13": "OK",
                },
                eq_ints={"daemons": 10, "leak": 0},
            )
            must_parse_kv(
                out,
                "RV64-STORAGE",
                "rv64_storage",
                eq={"xufs": "OK", "fat32": "OK", "ext2": "OK", "rng": "OK", "net_mmio": "OK"},
            )
            must_parse_kv(
                out,
                "RV64-PLIC-NET",
                "rv64_plic_net",
                eq={"dhcp": "OK", "arp_icmp": "OK", "sqpoll_ap": "OK"},
                eq_ints={"sqpoll_cqe": 2, "syscalls": 0, "leak": 0},
                min_ints={"plic_irqs": 1, "virtio_irqs": 1},
            )
            must_parse_kv(
                out,
                "RV64-DRVHOST",
                "rv64_drvhost",
                eq={
                    "cpl": "U",
                    "iommu": "riscv-iopmp",
                    "mmio_magic": "0x74726976",
                    "bad_cap_deny": "OK",
                    "oob_mmio_deny": "OK",
                    "iopmp_xlate": "OK",
                    "iopmp_fault_deny": "OK",
                },
                eq_ints={"leak": 0},
            )
            must_parse_kv(
                out,
                "RV64-UMODE",
                "rv64_umode",
                eq={"cpl": "U", "fault_contained": "OK"},
                eq_ints={"rejected_kptr": 1, "cow_faults": 1, "exit": 42, "leak": 0},
                min_ints={"syscalls": 7},
            )
            must_parse_kv(
                out,
                "RV64-GUEST-ELF",
                "rv64_guest_elf",
                eq={
                    "arch": "EM_RISCV",
                    "abi": "linux-riscv64",
                    "pie_aslr": "OK",
                    "relro": "OK",
                    "wx": "OK",
                    "container": "/linux/riscv64",
                    "exec_guard": "OK",
                    "container_iso": "OK",
                },
                eq_ints={"exit": 0, "leak": 0},
                min_ints={"syscalls": 10},
            )
            must_match_regex(out, r"(?m)^\[PCC-GATE\]\s+PASS\s*$", "rv64_pcc_gate")
            must_match_regex(out, r"(?m)^XUOS-RV64\s+VERIFY\s+PASS\s*$", "rv64_verify_pass")

            out_uname = sess.send_cmd("uname")
            must_match_regex(out_uname, r"XUOS\s+v\d+\.\d+\.\d+\s+riscv64", "rv64_uname")

            out_ls = sess.send_cmd("ls")
            must_match_regex(out_ls, r"\betc\b", "rv64_ls")

            out_cat = sess.send_cmd("cat")
            must_match_regex(out_cat, r"Welcome\s+to\s+Xu\s+OS", "rv64_cat")

            out_blk = sess.send_cmd("lsblk")
            must_match_regex(out_blk, r"blk_devs=\d+\s+fat32=1\s+ext2=1", "rv64_lsblk")

            out_ifc = sess.send_cmd("ifconfig")
            must_match_regex(out_ifc, r"en0:\s+UP\s+drv=virtio-net-mmio", "rv64_ifconfig")

            out_who = sess.send_cmd("whoami")
            must_match_regex(out_who, r"USER\s+uid=\d+\s+role=admin", "rv64_whoami")

            rc = sess.send_poweroff()
            if rc != 0:
                raise AssertionError(f"[rv64_poweroff] Expected exit 0, got {rc}")
            print("RISCV64 VERIFICATION PASSED")
            return 0
        finally:
            sess.close()


if __name__ == "__main__":
    sys.exit(main())
