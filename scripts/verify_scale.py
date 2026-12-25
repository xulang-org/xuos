#!/usr/bin/env python3
"""End-to-end hardware scale-up verification across x86_64, ARM64, and RISC-V 64.

Validates on each architecture with `-smp 8 -m 6G` and an attached 8 TiB sparse disk:
  1. 8-core SMP bring-up, broadcast barrier, atomic sum, IPI, and TLB shootdown.
  2. > 4 GiB / > 0x6000_0000 ZONE_HIGH PMM, 32 GiB lazy user VMAR, and 256 MiB Tier-2 Radix VMO.
  3. 8 TiB sparse disk formatted & mounted as XuFS v4 (cluster_shift=11), > 4 GiB file (5 GiB offset),
     sparse hole zero-read, and > 4 TiB physical LBA read/write round-trip.
  4. Native 4K (3840x2160) VirtIO-GPU SG scanout, double-buffered page-flip, cursorq, and
     16-bit Z-buffer depth occlusion with zero PMM leaks.
"""

from __future__ import annotations

import os
import platform
import select
import shutil
import subprocess
import sys
import tempfile
import time

from verify_helpers import must_parse_kv, scaled_timeout

EIGHT_TIB_BYTES = 8 * (1024 ** 4)
EIGHT_TIB_SECTORS = EIGHT_TIB_BYTES // 512
FIVE_GIB_PLUS_4K = 5 * (1024 ** 3) + 4096
VMAR_32G_BYTES = 32 * (1024 ** 3)


class SerialQemu:
    def __init__(self, cmd: list[str], prompt: str, timeout: float = 120.0):
        self.prompt = prompt
        self.timeout = scaled_timeout(timeout)
        self.buf = ""
        self.proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            bufsize=0,
        )

    def read_until(self, marker: str, timeout: float | None = None) -> str:
        deadline = time.monotonic() + scaled_timeout(timeout if timeout is not None else self.timeout)
        assert self.proc.stdout is not None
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
                raise TimeoutError(f"Timed out waiting for prompt {marker!r}:\n{self.buf}")
            rlist, _, _ = select.select([fd], [], [], min(0.1, rem))
            if rlist:
                data = os.read(fd, 4096)
                if not data:
                    raise EOFError(f"QEMU exited early waiting for {marker!r}:\n{self.buf}")
                self.buf += data.decode("utf-8", errors="replace")

    def run_cmd(self, line: str, timeout: float = 180.0) -> str:
        assert self.proc.stdin is not None
        self.proc.stdin.write((line + "\n").encode("ascii"))
        self.proc.stdin.flush()
        return self.read_until(self.prompt, timeout=timeout)

    def poweroff(self, timeout: float = 20.0) -> int:
        assert self.proc.stdin is not None
        self.proc.stdin.write(b"poweroff\n")
        self.proc.stdin.flush()
        deadline = time.monotonic() + scaled_timeout(timeout)
        assert self.proc.stdout is not None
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


def verify_scale_output(out: str, arch_tag: str) -> None:
    must_parse_kv(
        out,
        "SCALE-SMP",
        f"scale_{arch_tag}_smp",
        eq_ints={"ipi_ok": 1, "tlb_ok": 1, "smp_ok": 1},
        min_ints={"cpus": 8, "atomic_sum": 28},
    )
    must_parse_kv(
        out,
        "SCALE-MEM",
        f"scale_{arch_tag}_mem",
        eq_ints={
            "vmar_bytes": VMAR_32G_BYTES,
            "high_pa_ok": 1,
            "xuring_high_ok": 1,
            "vmo_pages": 65536,
            "vmo_ok": 1,
            "mem_leak": 0,
        },
        min_ints={"ram_mb": 6000, "highmem_frames": 500000},
    )
    must_parse_kv(
        out,
        "SCALE-DISK",
        f"scale_{arch_tag}_disk",
        eq_ints={
            "disk_sectors": EIGHT_TIB_SECTORS,
            "cluster_shift": 11,
            "file_size": FIVE_GIB_PLUS_4K,
            "sparse_zero_ok": 1,
            "high_lba_ok": 1,
            "write_ex_ok": 1,
            "trunc64_ok": 1,
            "disk_ok": 1,
        },
        min_ints={"max_inodes": 4096},
    )
    must_parse_kv(
        out,
        "SCALE-GPU",
        f"scale_{arch_tag}_gpu",
        eq_ints={
            "gpu_w": 3840,
            "gpu_h": 2160,
            "pageflip": 1,
            "cursorq": 1,
            "z_front_wins": 1,
            "gpu_leak": 0,
            "gpu_ok": 1,
        },
    )
    must_parse_kv(
        out,
        "SCALE-E2E",
        f"scale_{arch_tag}_e2e",
        eq={"arch": arch_tag, "status": "PASS"},
        eq_ints={
            "vmar_bytes": VMAR_32G_BYTES,
            "vmo_pages": 65536,
            "disk_sectors": EIGHT_TIB_SECTORS,
            "file_size": FIVE_GIB_PLUS_4K,
            "gpu_w": 3840,
            "gpu_h": 2160,
            "pageflip": 1,
            "cursorq": 1,
            "z_front_wins": 1,
            "leak": 0,
        },
        min_ints={"cpus": 8, "highmem_frames": 500000},
    )


def run_x64_scale(root_dir: str, tmp_rt: str, sparse_8t: str) -> None:
    kernel = os.path.join(root_dir, "build", "os.elf")
    src_disk = os.path.join(root_dir, "build", "disk.img")
    disk = os.path.join(tmp_rt, "x64_disk.img")
    shutil.copyfile(src_disk, disk)

    cmd = [
        os.environ.get("QEMU", "qemu-system-x86_64"),
        "-accel", "tcg,thread=multi",
        "-m", "6G",
        "-cpu", "max",
        "-smp", "8",
        "-kernel", kernel,
        "-drive", f"file={disk},if=none,format=raw,id=hd0",
        "-device", "virtio-blk-pci,drive=hd0",
        "-drive", f"file={sparse_8t},if=none,format=raw,id=nvme0",
        "-device", "nvme,serial=xuos0,drive=nvme0",
        "-device", "virtio-rng-pci",
        "-device", "virtio-gpu-pci",
        "-serial", "stdio",
        "-display", "none",
        "-monitor", "none",
        "-no-reboot",
    ]
    sess = SerialQemu(cmd, "xu-os> ", timeout=120.0)
    try:
        sess.read_until("xu-os> ", timeout=120.0)
        out = sess.run_cmd("scaletest", timeout=180.0)
        verify_scale_output(out, "x64")
        sess.poweroff()
        print("SCALE VERIFY x86_64 PASSED")
    finally:
        sess.close()


def run_arm64_scale(root_dir: str, tmp_rt: str, sparse_8t: str) -> None:
    kimg = os.path.join(root_dir, "build", "arm64", "arm64.img")
    src_disk = os.path.join(root_dir, "build", "arm64", "disk.img")
    disk = os.path.join(tmp_rt, "arm64_disk.img")
    shutil.copyfile(src_disk, disk)

    if platform.system() == "Darwin" and platform.machine().lower() in ("arm64", "aarch64"):
        accel = ["-accel", "hvf", "-cpu", "host"]
    else:
        accel = ["-accel", "tcg,thread=multi", "-cpu", "max"]

    cmd = [
        os.environ.get("QEMU_AARCH64", "qemu-system-aarch64"),
        *accel,
        "-M", "virt,highmem=on",
        "-global", "virtio-mmio.force-legacy=false",
        "-m", "6G",
        "-smp", "8",
        "-kernel", kimg,
        "-append", "shell",
        "-drive", f"file={disk},if=none,format=raw,id=hd0",
        "-device", "virtio-blk-device,drive=hd0",
        "-drive", f"file={sparse_8t},if=none,format=raw,id=hd1",
        "-device", "virtio-blk-device,drive=hd1",
        "-device", "virtio-gpu-device,xres=1280,yres=800",
        "-device", "virtio-rng-device",
        "-serial", "stdio",
        "-display", "none",
        "-monitor", "none",
        "-no-reboot",
    ]
    sess = SerialQemu(cmd, "xuos-arm64> ", timeout=120.0)
    try:
        sess.read_until("xuos-arm64> ", timeout=120.0)
        out = sess.run_cmd("scaletest", timeout=180.0)
        verify_scale_output(out, "arm64")
        sess.poweroff()
        print("SCALE VERIFY arm64 PASSED")
    finally:
        sess.close()


def run_rv64_scale(root_dir: str, tmp_rt: str, sparse_8t: str) -> None:
    elf = os.path.join(root_dir, "build", "riscv64", "riscv64.elf")
    src_disk = os.path.join(root_dir, "build", "riscv64", "disk.img")
    disk = os.path.join(tmp_rt, "rv64_disk.img")
    shutil.copyfile(src_disk, disk)

    cmd = [
        os.environ.get("QEMU_RISCV64", "qemu-system-riscv64"),
        "-M", "virt",
        "-global", "virtio-mmio.force-legacy=false",
        "-bios", "default",
        "-m", "6G",
        "-smp", "8",
        "-kernel", elf,
        "-append", "shell",
        "-drive", f"file={disk},if=none,format=raw,id=hd0",
        "-device", "virtio-blk-device,drive=hd0",
        "-drive", f"file={sparse_8t},if=none,format=raw,id=hd1",
        "-device", "virtio-blk-device,drive=hd1",
        "-device", "virtio-gpu-device,xres=1280,yres=800",
        "-device", "virtio-rng-device",
        "-serial", "stdio",
        "-display", "none",
        "-monitor", "none",
        "-no-reboot",
    ]
    sess = SerialQemu(cmd, "xuos-rv64> ", timeout=120.0)
    try:
        sess.read_until("xuos-rv64> ", timeout=120.0)
        out = sess.run_cmd("scaletest", timeout=180.0)
        verify_scale_output(out, "riscv64")
        sess.poweroff()
        print("SCALE VERIFY riscv64 PASSED")
    finally:
        sess.close()


def main() -> int:
    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    only = set(sys.argv[1:])
    with tempfile.TemporaryDirectory(prefix="xuos_verify_scale_") as tmp_rt:
        sparse_8t = os.path.join(tmp_rt, "disk_8t.img")
        with open(sparse_8t, "wb") as sf:
            os.truncate(sf.fileno(), EIGHT_TIB_BYTES)
        if not only or "x64" in only:
            run_x64_scale(root_dir, tmp_rt, sparse_8t)
        if not only or "arm64" in only:
            run_arm64_scale(root_dir, tmp_rt, sparse_8t)
        if not only or "riscv64" in only:
            run_rv64_scale(root_dir, tmp_rt, sparse_8t)
    print("ALL SCALE VERIFICATIONS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
