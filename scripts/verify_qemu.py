#!/usr/bin/env python3
"""End-to-end QEMU verification script for Xu x86_64 Long Mode microkernel."""

from __future__ import annotations

import os
import re
import select
import subprocess
import sys
import tempfile
import threading
import time

CPU_FLAGS = "max"


class PipeEchoWorker:
    """Sandbox-safe named-FIFO loopback echo worker replacing SLIRP socketpair `-cmd:/bin/cat`."""

    def __init__(self, base_path: str):
        self.in_path = base_path + ".in"
        self.out_path = base_path + ".out"
        os.mkfifo(self.in_path, 0o600)
        os.mkfifo(self.out_path, 0o600)
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)

    def start(self):
        self._thread.start()

    def _run(self):
        fd_r = -1
        fd_w = -1
        try:
            fd_w = os.open(self.in_path, os.O_RDWR)
            fd_r = os.open(self.out_path, os.O_RDWR)
            while not self._stop.is_set():
                rlist, _, _ = select.select([fd_r], [], [], 0.1)
                if not rlist:
                    continue
                data = os.read(fd_r, 4096)
                if not data:
                    break
                view = memoryview(data)
                written = 0
                while written < len(data):
                    written += os.write(fd_w, view[written:])
        except OSError:
            pass
        finally:
            if fd_r >= 0:
                try:
                    os.close(fd_r)
                except OSError:
                    pass
            if fd_w >= 0:
                try:
                    os.close(fd_w)
                except OSError:
                    pass

    def stop(self):
        self._stop.set()


class QemuSession:
    def __init__(
        self,
        kernel_path: str,
        disk_path: str,
        nvme_path: str,
        sata_path: str,
        hostshare_dir: str,
        pipe_base: str,
        timeout: float = 15.0,
    ):
        self.timeout = timeout
        self.pipe_bases = [f"{pipe_base}_{i}" for i in range(4)]
        self.echo_workers = [PipeEchoWorker(pb) for pb in self.pipe_bases]
        netdev_opts = ",".join(
            ["user,id=n0"]
            + [f"guestfwd=tcp:10.0.2.100:{8080 + i}-chardev:tcpecho{i}" for i in range(4)]
        )
        chardev_args = []
        for i, pb in enumerate(self.pipe_bases):
            chardev_args.extend(["-chardev", f"pipe,id=tcpecho{i},path={pb}"])
        self.proc = subprocess.Popen(
            [
                "qemu-system-x86_64",
                "-m",
                "128M",
                "-cpu",
                CPU_FLAGS,
                "-smp",
                "2",
                "-kernel",
                kernel_path,
                "-drive",
                f"file={disk_path},if=none,format=raw,id=hd0",
                "-device",
                "virtio-blk-pci,drive=hd0",
                "-drive",
                f"file={nvme_path},if=none,format=raw,id=nvme0",
                "-device",
                "nvme,serial=xuos0,drive=nvme0",
                "-drive",
                f"file={sata_path},if=none,format=raw,id=sata0",
                "-device",
                "ich9-ahci,id=ahci",
                "-device",
                "ide-hd,drive=sata0,bus=ahci.0",
                "-device",
                "virtio-rng-pci",
                "-device",
                "virtio-gpu-pci",
                "-device",
                "qemu-xhci,id=xhci",
                "-device",
                "usb-kbd,bus=xhci.0",
                "-fsdev",
                f"local,id=fsdev0,path={hostshare_dir},security_model=none",
                "-device",
                "virtio-9p-pci,fsdev=fsdev0,mount_tag=hostshare",
                *chardev_args,
                "-netdev",
                netdev_opts,
                "-device",
                "virtio-net-pci,netdev=n0",
                "-serial",
                "stdio",
                "-display",
                "none",
                "-no-reboot",
            ],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            bufsize=0,
        )
        for w in self.echo_workers:
            w.start()
        self.buf = ""
        self.full_log = ""

    def read_until(self, marker: str, timeout: float | None = None) -> str:
        deadline = time.monotonic() + (timeout if timeout is not None else self.timeout)
        fd = self.proc.stdout.fileno()
        while True:
            idx = self.buf.find(marker)
            if idx != -1:
                end = idx + len(marker)
                chunk = self.buf[:end]
                self.buf = self.buf[end:]
                return chunk

            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(
                    f"Timed out waiting for {marker!r}.\n--- Captured output ---\n{self.full_log}"
                )

            rlist, _, _ = select.select([fd], [], [], min(0.1, remaining))
            if rlist:
                data = os.read(fd, 4096)
                if not data:
                    raise EOFError(
                        f"QEMU exited early while waiting for {marker!r}.\n--- Captured output ---\n{self.full_log}"
                    )
                text = data.decode("utf-8", errors="replace").replace("\r\n", "\n")
                self.buf += text
                self.full_log += text

    def send_cmd(self, cmd: str, timeout: float | None = None) -> str:
        assert self.proc.stdin is not None
        self.proc.stdin.write((cmd + "\n").encode("ascii"))
        self.proc.stdin.flush()
        return self.read_until("xu-os> ", timeout=timeout)

    def send_poweroff(self) -> int:
        assert self.proc.stdin is not None
        self.proc.stdin.write(b"poweroff\n")
        self.proc.stdin.flush()
        deadline = time.monotonic() + self.timeout
        fd = self.proc.stdout.fileno()
        while time.monotonic() < deadline:
            rlist, _, _ = select.select([fd], [], [], 0.1)
            if rlist:
                data = os.read(fd, 4096)
                if data:
                    self.full_log += data.decode("utf-8", errors="replace").replace("\r\n", "\n")
            rc = self.proc.poll()
            if rc is not None:
                return rc
        self.proc.kill()
        raise TimeoutError(f"QEMU did not exit after poweroff.\n--- Captured output ---\n{self.full_log}")

    def close(self):
        for w in self.echo_workers:
            w.stop()
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()


def must_contain(text: str, needle: str, ctx: str):
    if needle not in text:
        raise AssertionError(f"[{ctx}] Expected {needle!r} in output:\n{text}")


def must_parse_int(
    text: str,
    pattern: str,
    ctx: str,
    *,
    min_val: int | None = None,
    max_val: int | None = None,
    eq_val: int | None = None,
) -> int:
    m = re.search(pattern, text)
    if not m:
        raise AssertionError(f"[{ctx}] Pattern {pattern!r} not found in output:\n{text}")
    val = int(m.group(1), 10)
    if eq_val is not None and val != eq_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} == {eq_val}, got {val}:\n{text}")
    if min_val is not None and val < min_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} >= {min_val}, got {val}:\n{text}")
    if max_val is not None and val > max_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} <= {max_val}, got {val}:\n{text}")
    return val


def must_parse_hex(
    text: str,
    pattern: str,
    ctx: str,
    *,
    min_val: int | None = None,
    eq_val: int | None = None,
) -> int:
    m = re.search(pattern, text)
    if not m:
        raise AssertionError(f"[{ctx}] Hex pattern {pattern!r} not found in output:\n{text}")
    val = int(m.group(1), 16)
    if eq_val is not None and val != eq_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} == 0x{eq_val:x}, got 0x{val:x}:\n{text}")
    if min_val is not None and val < min_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} >= 0x{min_val:x}, got 0x{val:x}:\n{text}")
    return val


def main() -> int:
    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    build_dir = os.path.join(root_dir, "build")
    kernel = os.path.join(build_dir, "os.elf")
    hello_elf = os.path.join(build_dir, "hello.elf")
    fault_elf = os.path.join(build_dir, "fault.elf")
    vfs_ipc_elf = os.path.join(build_dir, "vfs_ipc.elf")
    darwin_xnu_elf = os.path.join(build_dir, "darwin_xnu.elf")
    xucore_native_elf = os.path.join(build_dir, "xucore_native.elf")
    xucore_native_xex = os.path.join(build_dir, "xucore_native.xex")
    xuos_hosted_xex = os.path.join(build_dir, "xuos_hosted_app.xex")
    xubrowser_xex = os.path.join(build_dir, "xubrowser.xex")
    xuscope_xex = os.path.join(build_dir, "xuscope.xex")
    xuforge_xex = os.path.join(build_dir, "xuforge.xex")
    xuprompt_xex = os.path.join(build_dir, "xuprompt.xex")
    xufolio_xex = os.path.join(build_dir, "xufolio.xex")
    xuatelier_xex = os.path.join(build_dir, "xuatelier.xex")
    xuhallmark_xex = os.path.join(build_dir, "xuhallmark.xex")
    xudesktop_xex = os.path.join(build_dir, "xudesktop.xex")
    xunative_manifest = os.path.join(root_dir, "apps", "native", "manifest.xun")
    xuhosted_manifest = os.path.join(root_dir, "apps", "hosted", "manifest.xun")
    horizon_root = os.environ.get("HORIZON_ROOT", os.path.join(os.path.dirname(root_dir), "horizon"))
    xubrowser_manifest = os.path.join(horizon_root, "manifest.xun")
    xuscope_manifest = os.path.join(root_dir, "apps", "scope", "manifest.xun")
    xuforge_manifest = os.path.join(root_dir, "apps", "forge", "manifest.xun")
    xuprompt_manifest = os.path.join(root_dir, "apps", "prompt", "manifest.xun")
    xufolio_manifest = os.path.join(root_dir, "apps", "folio", "manifest.xun")
    xuatelier_manifest = os.path.join(root_dir, "apps", "atelier", "manifest.xun")
    xuhallmark_manifest = os.path.join(root_dir, "apps", "hallmark", "manifest.xun")
    xudesktop_manifest = os.path.join(root_dir, "apps", "desktop", "manifest.xun")
    linux_app = os.path.join(build_dir, "linux_app")
    macos_app = os.path.join(build_dir, "macos_app")
    windows_app = os.path.join(build_dir, "windows_app.exe")
    desktop_linux = os.path.join(build_dir, "desktop_linux")
    desktop_macos = os.path.join(build_dir, "desktop_macos")
    font_ttf = os.path.join(root_dir, "assets", "font.ttf")
    mono_ttf = os.path.join(root_dir, "assets", "mono.ttf")
    cjk_ttf = os.path.join(root_dir, "assets", "cjk.ttf")
    icons_ttf = os.path.join(root_dir, "assets", "icons.ttf")
    mkdisk = os.path.join(root_dir, "scripts", "mkdisk.py")
    mkfat32 = os.path.join(root_dir, "scripts", "mkfat32.py")
    mkext2 = os.path.join(root_dir, "scripts", "mkext2.py")
    for p in (
        kernel,
        hello_elf,
        fault_elf,
        vfs_ipc_elf,
        darwin_xnu_elf,
        xucore_native_elf,
        xucore_native_xex,
        xuos_hosted_xex,
        xubrowser_xex,
        xuscope_xex,
        xuforge_xex,
        xuprompt_xex,
        xufolio_xex,
        xuatelier_xex,
        xuhallmark_xex,
        xudesktop_xex,
        xunative_manifest,
        xuhosted_manifest,
        xubrowser_manifest,
        xuscope_manifest,
        xuforge_manifest,
        xuprompt_manifest,
        xufolio_manifest,
        xuatelier_manifest,
        xuhallmark_manifest,
        xudesktop_manifest,
        linux_app,
        macos_app,
        windows_app,
        desktop_linux,
        desktop_macos,
        font_ttf,
        mono_ttf,
        cjk_ttf,
        icons_ttf,
    ):
        if not os.path.exists(p):
            print(f"Required build artifact not found: {p}", file=sys.stderr)
            return 1

    with tempfile.TemporaryDirectory(prefix="xuos_verify_") as tmp_rt:
        disk = os.path.join(tmp_rt, "disk.img")
        nvme_img = os.path.join(tmp_rt, "nvme.img")
        sata_img = os.path.join(tmp_rt, "sata.img")
        subprocess.check_call(
            [
                sys.executable,
                mkdisk,
                disk,
                f"/bin/hello.elf={hello_elf}",
                f"/bin/fault.elf={fault_elf}",
                f"/bin/vfs_ipc.elf={vfs_ipc_elf}",
                f"/bin/darwin_xnu.elf={darwin_xnu_elf}",
                f"/bin/xucore_native.elf={xucore_native_elf}",
                f"/bin/xucore_native.xex={xucore_native_xex}",
                f"/apps/XuNative.xapp/manifest.xun={xunative_manifest}",
                f"/apps/XuNative.xapp/bin/main-x64.xex={xucore_native_xex}",
                f"/apps/XuHosted.xapp/manifest.xun={xuhosted_manifest}",
                f"/apps/XuHosted.xapp/bin/main-x64.xex={xuos_hosted_xex}",
                f"/apps/XuBrowser.xapp/manifest.xun={xubrowser_manifest}",
                f"/apps/XuBrowser.xapp/bin/main-x64.xex={xubrowser_xex}",
                f"/apps/XuScope.xapp/manifest.xun={xuscope_manifest}",
                f"/apps/XuScope.xapp/bin/main-x64.xex={xuscope_xex}",
                f"/apps/XuForge.xapp/manifest.xun={xuforge_manifest}",
                f"/apps/XuForge.xapp/bin/main-x64.xex={xuforge_xex}",
                f"/apps/XuPrompt.xapp/manifest.xun={xuprompt_manifest}",
                f"/apps/XuPrompt.xapp/bin/main-x64.xex={xuprompt_xex}",
                f"/apps/XuFolio.xapp/manifest.xun={xufolio_manifest}",
                f"/apps/XuFolio.xapp/bin/main-x64.xex={xufolio_xex}",
                f"/apps/XuAtelier.xapp/manifest.xun={xuatelier_manifest}",
                f"/apps/XuAtelier.xapp/bin/main-x64.xex={xuatelier_xex}",
                f"/apps/XuHallmark.xapp/manifest.xun={xuhallmark_manifest}",
                f"/apps/XuHallmark.xapp/bin/main-x64.xex={xuhallmark_xex}",
                f"/apps/XuDesktop.xapp/manifest.xun={xudesktop_manifest}",
                f"/apps/XuDesktop.xapp/bin/main-x64.xex={xudesktop_xex}",
                f"/bin/linux_app={linux_app}",
                f"/bin/macos_app={macos_app}",
                f"/bin/windows_app.exe={windows_app}",
                f"/bin/desktop_linux={desktop_linux}",
                f"/bin/desktop_macos={desktop_macos}",
                f"/etc/font.ttf={font_ttf}",
                f"/etc/mono.ttf={mono_ttf}",
                f"/etc/cjk.ttf={cjk_ttf}",
                f"/etc/icons.ttf={icons_ttf}",
            ]
        )
        subprocess.check_call([sys.executable, mkfat32, nvme_img])
        subprocess.check_call([sys.executable, mkext2, sata_img])

        hostshare_dir = os.path.join(tmp_rt, "hostshare")
        os.makedirs(hostshare_dir, exist_ok=True)
        seed_file = os.path.join(hostshare_dir, "hello_host.txt")
        with open(seed_file, "wb") as sf:
            sf.write(b"XUOS-9P2000L-HOST-SEED!\n")
        pipe_base = os.path.join(tmp_rt, "tcpecho")

        sess = QemuSession(kernel, disk, nvme_img, sata_img, hostshare_dir, pipe_base, timeout=60.0)
        try:
            boot_out = sess.read_until("xu-os> ")
            must_contain(boot_out, "XUOS Kernel (x86_64 Long Mode, Freestanding)", "boot")
            must_contain(boot_out, "[BOOT] IDT (48 vectors), PIC 8259A, PIT 1000 Hz initialized.", "boot")
            must_contain(boot_out, "[BOOT] PMM bitmap frame allocator initialized", "boot")
            cr3 = must_parse_hex(boot_out, r"\[BOOT\] VMM 4-level paging active, CR3=0x([0-9a-fA-F]+)", "boot", min_val=0x1000)
            if (cr3 & 0xFFF) != 0:
                raise AssertionError(f"[boot] CR3 not page-aligned: 0x{cr3:x}")
            must_contain(boot_out, "[BOOT] GDT/TSS (64-bit) & SYSCALL/SYSRET MSRs configured.", "boot")
            must_contain(boot_out, "[BOOT] XuCore native kernel foundation (RAII/VMO/Caps/Channel/WaitSet) ready.", "boot")
            must_contain(boot_out, "[BOOT] XNU 64-bit CommPage & Darwin hybrid layer ready.", "boot")
            must_contain(boot_out, "[BOOT] Framebuffer 1280x800x32 (Bochs VBE) & PS/2 input ready.", "boot")
            must_parse_int(boot_out, r"\[BOOT\] VirtIO-Blk PCI driver ready \((\d+) sectors\)", "boot", min_val=131072)
            must_parse_int(boot_out, r"\[BOOT\] XuFS mounted on VirtIO-Blk \((\d+) files\)\.", "boot", min_val=30)
            must_contain(boot_out, "[BOOT] Cooperative #core/task.switch_context test PASSED.", "boot")
            must_contain(boot_out, "[BOOT] Enabling interrupts and starting preemptive scheduler...", "boot")
            if "[SIM]" in boot_out:
                raise AssertionError(f"[boot] Unexpected '[SIM]' in boot output:\n{boot_out}")

            out_help = sess.send_cmd("help")
            must_contain(out_help, "[SIM] diagnostic device models seeded", "help")
            must_contain(out_help, "Available commands:", "help")
            must_contain(out_help, "Show CPU, BootInfo, CR3, and IRQ stats", "help")
            for cmd_name in (
                "elftest",
                "pftest",
                "linuxtest",
                "mactest",
                "uitest",
                "hpettest",
                "pietest",
                "barriertest",
                "kwxtest",
                "smpschedtest",
                "msixtest",
                "nettest",
                "smaptest",
                "dhcptest",
                "fscrctest",
                "ipctest",
                "cowtest",
                "tcptest",
                "nvmetest",
                "isttest",
                "ucowtest",
                "ahcitest",
                "rngtest",
                "rtctest",
                "sigtest",
                "aslrtest",
                "vgputest",
                "xhcitest",
                "xsavetest",
                "umippkutest",
                "slabtest",
                "v9ptest",
                "usbhidtest",
                "upipetest",
                "sw_vers",
                "vm_stat",
                "ioreg",
                "sysctl",
                "machtest",
                "kqueuetest",
                "gcdtest",
                "commpagetest",
                "iokittest",
                "apfstest",
                "codesigntest",
                "sandboxtest",
                "sechardentest",
                "vmcomptest",
                "launchdtest",
                "notifytest",
                "oslogtest",
                "xucoretest",
                "xupmtest",
                "xusystest",
                "p6test",
                "xextest",
                "xapptest",
                "xapphostedtest",
                "xuarchtest",
                "xuiotest",
                "xupolltest",
                "xufasttest",
                "xuv7test",
                "xuv8test",
                "xuv9test",
                "xuv10test",
                "xuv11test",
                "xuv12test",
                "xuv13test",
                "xuv14test",
                "xuv15test",
                "xuv16test",
                "xuv17test",
                "xuv18test",
                "xuv19test",
                "xuv20test",
                "xuv21test",
                "xuv22test",
                "xuv23test",
                "xuv24test",
                "xuv25test",
                "xuv26test",
                "xuv27test",
                "xuv28test",
                "xuv29test",
                "xuv30test",
                "xuv31test",
                "xuv32test",
                "xuv33test",
                "xuv34test",
                "xuv35test",
                "xuv36test",
                "xuv37test",
                "xuv38test",
                "xuv39test",
                "xuv40test",
                "xuv41test",
                "xuv42test",
                "xuv43test",
                "xuv44test",
                "xuv45test",
                "xuv46test",
                "xuv47test",
                "xuv48test",
                "xuv49test",
                "xuv50test",
                "xuv51test",
                "xuv52test",
                "xuv53test",
                "xuv54test",
                "xuv55test",
                "xuv56test",
                "xuv57test",
                "drvinfo",
                "drvctl",
                "surfinfo",
                "wintest",
                "launchctl",
                "log",
            ):
                must_contain(out_help, cmd_name, "help")

            out_self = sess.send_cmd("selftest", timeout=120.0)
            if "[FAIL]" in out_self:
                raise AssertionError(f"[selftest] Unexpected [FAIL] in output:\n{out_self}")
            pass_lines = re.findall(r"\[PASS\] \d+/\d+", out_self)
            if len(pass_lines) != 122:
                raise AssertionError(f"[selftest] Expected 122 [PASS] lines, got {len(pass_lines)}:\n{out_self}")
            st_passed = must_parse_int(out_self, r"\[SELFTEST-SUMMARY\] passed=(\d+)", "selftest", eq_val=122)
            st_total = must_parse_int(out_self, r"\[SELFTEST-SUMMARY\] passed=\d+ total=(\d+)", "selftest", eq_val=122)
            st_failed = must_parse_int(out_self, r"\[SELFTEST-SUMMARY\] passed=\d+ total=\d+ failed=(\d+)", "selftest", eq_val=0)
            if st_passed + st_failed != st_total:
                raise AssertionError(f"[selftest] Summary arithmetic mismatch: {st_passed}+{st_failed}!={st_total}")

            out_info = sess.send_cmd("info")
            must_contain(out_info, "CPU Vendor     :", "info")
            must_parse_int(out_info, r"NXE=(\d+)", "info", eq_val=1)
            must_parse_hex(out_info, r"CR3\s*:\s*0x([0-9a-fA-F]+)", "info", min_val=0x1000)
            must_parse_int(out_info, r"PIT Ticks\s*:\s*(\d+)", "info", min_val=1)

            out_mem = sess.send_cmd("mem")
            pmm_total = must_parse_int(out_mem, r"\[PMM\]\s+total=(\d+)", "mem", min_val=1)
            pmm_free = must_parse_int(out_mem, r"free=(\d+)", "mem", min_val=0)
            pmm_used = must_parse_int(out_mem, r"used=(\d+)", "mem", min_val=1)
            pmm_res = must_parse_int(out_mem, r"reserved=(\d+)", "mem", min_val=0)
            if pmm_total != pmm_free + pmm_used or pmm_res > pmm_used:
                raise AssertionError(f"[mem] PMM accounting mismatch: total={pmm_total} free={pmm_free} used={pmm_used} reserved={pmm_res}")
            must_parse_int(out_mem, r"e820_regions=(\d+)", "mem", min_val=1)
            must_contain(out_mem, "[VMM]", "mem")
            must_contain(out_mem, "[HEAP]", "mem")

            out_ps1 = sess.send_cmd("ps")
            must_contain(out_ps1, "shell", "ps1")
            must_contain(out_ps1, "idle", "ps1")
            must_contain(out_ps1, "worker_a", "ps1")
            must_contain(out_ps1, "worker_b", "ps1")

            out_vm = sess.send_cmd("vmtest")
            must_contain(out_vm, "[VMM] PASS", "vmtest")

            out_heap = sess.send_cmd("heaptest")
            must_contain(out_heap, "[HEAP] PASS", "heaptest")

            out_user = sess.send_cmd("usertest")
            must_contain(out_user, "[RING3] Hello from CPL=3 via syscall/sysret!", "usertest")
            must_parse_int(out_user, r"\[USER\] Ring3 exit=(\d+)", "usertest", eq_val=42)
            must_parse_int(out_user, r"syscalls=(\d+)", "usertest", eq_val=4)
            must_parse_int(out_user, r"rejected_kptr=(\d+)", "usertest", eq_val=1)
            must_contain(out_user, "[USER] PASS", "usertest")

            out_blk = sess.send_cmd("blktest")
            blk_secs = must_parse_int(out_blk, r"\[BLK\] VirtIO-PCI DMA RW OK sectors=(\d+)", "blktest", eq_val=131072)
            must_parse_int(out_blk, r"\((\d+) KiB\)", "blktest", eq_val=blk_secs // 2)
            must_contain(out_blk, "[BLK] PASS", "blktest")

            out_ls = sess.send_cmd("ls")
            must_contain(out_ls, "/etc/motd", "ls")
            must_contain(out_ls, "/etc/locale.conf", "ls")
            must_contain(out_ls, "/bin/hello.elf", "ls")
            must_contain(out_ls, "/bin/fault.elf", "ls")
            must_contain(out_ls, "/bin/vfs_ipc.elf", "ls")
            must_contain(out_ls, "/bin/darwin_xnu.elf", "ls")
            must_contain(out_ls, "/bin/linux_app", "ls")
            must_contain(out_ls, "/bin/macos_app", "ls")
            must_contain(out_ls, "/bin/desktop_linux", "ls")
            must_contain(out_ls, "/bin/desktop_macos", "ls")
            must_contain(out_ls, "/etc/font.ttf", "ls")
            must_contain(out_ls, "/etc/mono.ttf", "ls")
            must_contain(out_ls, "/etc/cjk.ttf", "ls")
            must_contain(out_ls, "/etc/icons.ttf", "ls")
            must_contain(out_ls, "/tmp/persist.txt", "ls")

            out_cat = sess.send_cmd("cat")
            must_contain(out_cat, "Welcome to Xu OS (XuFS on VirtIO-Blk)!", "cat")

            out_fs = sess.send_cmd("fstest")
            must_contain(out_fs, "[FS] PASS", "fstest")

            out_elf = sess.send_cmd("elftest")
            must_parse_int(out_elf, r"\[RING3-XU\] Hello from pure-Xu ELF! data=(\d+)", "elftest", eq_val=4661)
            must_parse_int(out_elf, r"motd_bytes=(\d+)", "elftest", min_val=30)
            must_parse_int(out_elf, r"\[ELF\] Pure-Xu Ring3 ELF64 W\^X\+NX OK exit=(\d+)", "elftest", eq_val=42)
            must_contain(out_elf, "[ELF] PASS", "elftest")

            out_pf = sess.send_cmd("pftest")
            must_contain(out_pf, "[RING3-FAULT] Triggering intentional #PF on kernel addr...", "pftest")
            must_contain(out_pf, "[USER EXCEPTION] Contained Ring3 fault vec=14", "pftest")
            must_contain(out_pf, "[PF] Demand paging + Ring3 #PF containment OK", "pftest")
            must_contain(out_pf, "[PF] PASS", "pftest")

            out_lnx = sess.send_cmd("linuxtest")
            must_contain(out_lnx, "[GUEST-LINUX]", "linuxtest")
            must_contain(out_lnx, "[GUEST-LINUX] fs_rw=OK container=/linux/x64", "linuxtest")
            must_contain(out_lnx, "[LINUX-APP] Unmodified Linux x86_64 ELF64 OK", "linuxtest")
            must_contain(out_lnx, "[LINUX] PASS", "linuxtest")

            out_mac = sess.send_cmd("mactest")
            must_contain(out_mac, "[GUEST-MACOS]", "mactest")
            must_contain(out_mac, "[GUEST-MACOS] fs_rw=OK container=/macos/x64", "mactest")
            must_contain(out_mac, "[MACOS-APP] Unmodified macOS x86_64 Mach-O OK", "mactest")
            must_contain(out_mac, "[MACOS] PASS", "mactest")

            out_ui = sess.send_cmd("uitest")
            must_contain(out_ui, "[UI-DESKTOP] ABI=xuos", "uitest")
            must_contain(out_ui, "zcfb=1 ninp=1 nspawn=1 nloc=1 npwr=1 nxlist=1 nnet=1 ntel=1 OK", "uitest")
            must_contain(out_ui, "[XUBROWSER] ABI=xuos zcfb=1 ninp=1 nloc=1 npwr=1 nnet=1 nvfs=1 ntel=1 nipc=1", "uitest")
            must_contain(out_ui, "[XUSCOPE] ABI=xuos zcfb=1 ninp=1 nloc=1 npwr=1 nnet=1 nvfs=1 ntel=1 nipc=1", "uitest")
            must_contain(out_ui, "[XUFORGE] ABI=xuos zcfb=1 ninp=1 nloc=1 npwr=1 nnet=1 ntel=1 nipc=1", "uitest")
            must_contain(out_ui, "[XUPROMPT] ABI=xuos zcfb=1 ninp=1 nloc=1 npwr=1 nnet=1 ntel=1 nipc=1", "uitest")
            must_contain(out_ui, "[XUFOLIO] ABI=xuos zcfb=1 ninp=1 nloc=1 npwr=1 nnet=1 nvfs=1 ntel=1 nipc=1", "uitest")
            must_contain(out_ui, "[XUATELIER] ABI=xuos zcfb=1 ninp=1 nloc=1 npwr=1 nnet=1 nvfs=1 ntel=1 nipc=1", "uitest")
            must_contain(out_ui, "[XUHALLMARK] ABI=xuos zcfb=1 ninp=1 nloc=1 npwr=1 nnet=1 nvfs=1 ntel=1 nipc=1", "uitest")
            must_contain(out_ui, "[UI-DESKTOP] ABI=linux", "uitest")
            must_contain(out_ui, "[UI-DESKTOP] ABI=macos", "uitest")
            must_contain(out_ui, "[UI-WIDGETS] Ring3 #ui/widgets Desktop (XuCore .xapp + Linux ELF64 + macOS Mach-O) OK", "uitest")
            must_contain(out_ui, "[UI] PASS", "uitest")

            out_sub = sess.send_cmd("subtest")
            must_contain(out_sub, "[SUBSTRATE] extern_static+@weak+@naked+@interrupt+asm_ops+atomics+lapic_ver=", "subtest")
            must_contain(out_sub, "[SUBSTRATE] PASS", "subtest")

            out_smp = sess.send_cmd("smptest")
            must_parse_int(out_smp, r"\[SMP\] ACPI MADT cpus=(\d+)", "smptest", min_val=2)
            must_parse_int(out_smp, r"lock=(\d+)", "smptest", eq_val=40000)
            must_parse_int(out_smp, r"ipi_cpu=(\d+)", "smptest", eq_val=1)
            must_parse_int(out_smp, r"lapic_timer=(\d+)", "smptest", min_val=1)
            must_contain(out_smp, "[SMP] PASS", "smptest")

            out_lspci = sess.send_cmd("lspci")
            must_contain(out_lspci, "[PCI] PCIe/PCI devices", "lspci")
            must_contain(out_lspci, "vendor=0x1af4 device=0x1001", "lspci")

            out_pci = sess.send_cmd("pcitest")
            must_parse_hex(out_pci, r"virtio_blk=0x([0-9a-fA-F]+):0x[0-9a-fA-F]+", "pcitest", eq_val=0x1AF4)
            must_parse_hex(out_pci, r"virtio_blk=0x[0-9a-fA-F]+:0x([0-9a-fA-F]+)", "pcitest", eq_val=0x1001)
            must_parse_int(out_pci, r"msix_entries=(\d+)", "pcitest", min_val=1)
            must_contain(out_pci, "[PCI] PASS", "pcitest")

            out_tlb = sess.send_cmd("tlbtest")
            must_contain(out_tlb, "shootdown=OK", "tlbtest")
            must_parse_int(out_tlb, r"ap_timer_ticks=(\d+)", "tlbtest", min_val=1)
            must_contain(out_tlb, "[TLB-ACPI] PASS", "tlbtest")

            out_hpet = sess.send_cmd("hpettest")
            must_parse_int(out_hpet, r"\[SMP-HPET\] period_fs=(\d+)", "hpettest", min_val=1)
            must_parse_int(out_hpet, r"ap_jobs=(\d+)", "hpettest", eq_val=8)
            must_parse_int(out_hpet, r"sum=(\d+)", "hpettest", eq_val=3600)
            must_contain(out_hpet, "[HPET-FPU] PASS", "hpettest")

            out_pie = sess.send_cmd("pietest")
            must_contain(out_pie, "[HARDENING] Linux Static-PIE (W^X+RELRO) + macOS __DATA_CONST (SG_READ_ONLY) + User TLS OK", "pietest")
            must_contain(out_pie, "[PIE-HARDENING] PASS", "pietest")

            out_bar = sess.send_cmd("barriertest")
            must_parse_int(out_bar, r"\[SMP-BARRIER\] tsc_khz=(\d+)", "barriertest", min_val=1000)
            rounds = must_parse_int(out_bar, r"rounds=(\d+)", "barriertest", eq_val=1000)
            must_parse_int(out_bar, r"total_hits=(\d+)", "barriertest", eq_val=rounds * 2)
            must_contain(out_bar, "[BARRIER-TSC] PASS", "barriertest")

            out_kwx = sess.send_cmd("kwxtest")
            must_contain(out_kwx, "[HARDEN-KWX] cr0_wp=1 cr4_smep=1 text_rx=OK rodata_rnx=OK data_rwnx=OK", "kwxtest")
            must_contain(out_kwx, "[KWX] PASS", "kwxtest")

            out_smpsched = sess.send_cmd("smpschedtest")
            must_parse_int(out_smpsched, r"\[SMP-SCHED\] cpus=(\d+)", "smpschedtest", min_val=2)
            must_parse_int(out_smpsched, r"tasks=(\d+)", "smpschedtest", eq_val=4)
            must_contain(out_smpsched, "[SMP-SCHED] PASS", "smpschedtest")

            out_msix = sess.send_cmd("msixtest")
            must_parse_hex(out_msix, r"\[MSIX\] vec=0x([0-9a-fA-F]+)", "msixtest", eq_val=0x50)
            must_contain(out_msix, "[MSIX] PASS", "msixtest")

            out_net = sess.send_cmd("nettest")
            must_contain(out_net, "[NET] virtio-net-pci mac=", "nettest")
            must_contain(out_net, "icmp_echo=OK", "nettest")
            must_contain(out_net, "[NET] PASS", "nettest")

            out_smap = sess.send_cmd("smaptest")
            must_contain(out_smap, "[SMAP] cr4_smap=1 fmask_ac=1 copy_user=OK kptr_reject=1 OK", "smaptest")
            must_contain(out_smap, "[SMAP] PASS", "smaptest")

            out_dhcp = sess.send_cmd("dhcptest")
            must_contain(out_dhcp, "[DHCP] lease=", "dhcptest")
            must_contain(out_dhcp, "gw=10.0.2.2", "dhcptest")
            must_contain(out_dhcp, "[DHCP] PASS", "dhcptest")

            out_fscrc = sess.send_cmd("fscrctest")
            must_parse_hex(out_fscrc, r"\[FS-CRC\] crc32c=0x([0-9a-fA-F]+)", "fscrctest", min_val=1)
            must_contain(out_fscrc, "extents=OK dual_sb=OK pcache=OK", "fscrctest")
            must_contain(out_fscrc, "[FS-CRC] PASS", "fscrctest")

            out_ipc = sess.send_cmd("ipctest")
            must_parse_int(out_ipc, r"\[IPC\] cpus=(\d+)", "ipctest", min_val=2)
            must_parse_int(out_ipc, r"pipe_bytes=(\d+)", "ipctest", eq_val=2048)
            must_parse_int(out_ipc, r"msgs=(\d+)", "ipctest", eq_val=256)
            must_parse_int(out_ipc, r"sem_ops=(\d+)", "ipctest", eq_val=256)
            must_contain(out_ipc, "checksum=OK", "ipctest")
            must_contain(out_ipc, "[IPC] PASS", "ipctest")

            out_cow = sess.send_cmd("cowtest")
            must_parse_int(out_cow, r"faults=(\d+)", "cowtest", eq_val=2)
            must_contain(out_cow, "split=OK sole_upgrade=OK", "cowtest")
            must_contain(out_cow, "[COW] PASS", "cowtest")

            out_tcp = sess.send_cmd("tcptest")
            must_contain(out_tcp, "[TCP] peer=10.0.2.100:8080 handshake=OK echo=22B fin=OK", "tcptest")
            must_contain(out_tcp, "[TCP] PASS", "tcptest")

            out_nvme = sess.send_cmd("nvmetest")
            must_parse_int(out_nvme, r"\[NVME-FAT32\] blocks=(\d+)", "nvmetest", eq_val=4096)
            must_parse_int(out_nvme, r"clusters=(\d+)", "nvmetest", min_val=1)
            must_contain(out_nvme, "fat32=OK file=HELLO.TXT", "nvmetest")
            must_contain(out_nvme, "[NVME-FAT32] PASS", "nvmetest")

            out_ist = sess.send_cmd("isttest")
            must_parse_hex(out_ist, r"\[IST-GUARD\] tss_ist1=0x([0-9a-fA-F]+)", "isttest", min_val=0x1000)
            must_parse_int(out_ist, r"df_ist=(\d+)", "isttest", eq_val=1)
            must_parse_int(out_ist, r"nmi_ist=(\d+)", "isttest", eq_val=1)
            must_contain(out_ist, "guard_page=OK", "isttest")
            must_contain(out_ist, "[IST-GUARD] PASS", "isttest")

            out_ucow = sess.send_cmd("ucowtest")
            must_contain(out_ucow, "[UCOW] mprotect=OK clone_refcnt=2->1 cow_split=OK isolated=OK reclaim=OK", "ucowtest")
            must_contain(out_ucow, "[UCOW] PASS", "ucowtest")

            out_ahci = sess.send_cmd("ahcitest")
            must_parse_int(out_ahci, r"\[AHCI-EXT2\] port=(\d+)", "ahcitest", eq_val=0)
            must_parse_int(out_ahci, r"sectors=(\d+)", "ahcitest", eq_val=2048)
            must_parse_hex(out_ahci, r"magic=0x([0-9a-fA-F]+)", "ahcitest", eq_val=0xEF53)
            must_parse_int(out_ahci, r"bytes=(\d+)", "ahcitest", eq_val=24)
            must_contain(out_ahci, "[AHCI-EXT2] PASS", "ahcitest")

            out_rng = sess.send_cmd("rngtest")
            must_parse_int(out_rng, r"\[RNG\] virtio-rng-pci samples=(\d+)B", "rngtest", eq_val=64)
            must_parse_int(out_rng, r"distinct=(\d+)", "rngtest", min_val=16)
            must_contain(out_rng, "seeded=OK", "rngtest")
            must_contain(out_rng, "[RNG] PASS", "rngtest")

            out_rtc = sess.send_cmd("rtctest")
            must_contain(out_rtc, "[RTC] utc=", "rtctest")
            must_contain(out_rtc, "clock_realtime=OK", "rtctest")
            must_contain(out_rtc, "[RTC] PASS", "rtctest")

            out_sig = sess.send_cmd("sigtest")
            must_contain(out_sig, "[USIG] rt_sigaction=OK mask=OK siginfo=OK fpu=OK deliver=2 sigreturn=OK regs_preserved=OK", "sigtest")
            must_contain(out_sig, "[USIG] PASS", "sigtest")

            out_aslr = sess.send_cmd("aslrtest")
            bias1 = must_parse_hex(out_aslr, r"bias1=0x([0-9a-fA-F]+)", "aslrtest", min_val=0x1000)
            bias2 = must_parse_hex(out_aslr, r"bias2=0x([0-9a-fA-F]+)", "aslrtest", min_val=0x1000)
            if bias1 == bias2:
                raise AssertionError(f"[aslrtest] Expected distinct ASLR biases, both 0x{bias1:x}")
            if not f"{bias1:x}".startswith("5555") or not f"{bias2:x}".startswith("5555"):
                raise AssertionError(f"[aslrtest] Expected 0x5555* user PIE prefix, got 0x{bias1:x} / 0x{bias2:x}")
            if (bias1 & 0xFFF) != 0 or (bias2 & 0xFFF) != 0:
                raise AssertionError(f"[aslrtest] Biases not page-aligned: 0x{bias1:x} / 0x{bias2:x}")
            must_contain(out_aslr, "relro=OK wx=OK", "aslrtest")
            must_contain(out_aslr, "[ASLR] PASS", "aslrtest")

            out_vgpu = sess.send_cmd("vgputest")
            must_contain(out_vgpu, "[VGPU] virtio-gpu-pci display=", "vgputest")
            must_contain(out_vgpu, "res2d=64x64 flush=OK", "vgputest")
            must_contain(out_vgpu, "[VGPU] PASS", "vgputest")

            out_xhci = sess.send_cmd("xhcitest")
            must_parse_hex(out_xhci, r"\[XHCI\] ver=0x([0-9a-fA-F]+)", "xhcitest", min_val=0x0100)
            must_parse_int(out_xhci, r"ports=(\d+)", "xhcitest", min_val=1)
            must_parse_int(out_xhci, r"slot=(\d+)", "xhcitest", min_val=1)
            must_contain(out_xhci, "noop=OK", "xhcitest")
            must_contain(out_xhci, "[XHCI] PASS", "xhcitest")

            out_xsave = sess.send_cmd("xsavetest")
            must_parse_int(out_xsave, r"\[XSAVE-AVX\] cr4_osxsave=(\d+)", "xsavetest", eq_val=1)
            must_parse_hex(out_xsave, r"xcr0=0x([0-9a-fA-F]+)", "xsavetest", eq_val=0x7)
            must_parse_int(out_xsave, r"area=(\d+)B", "xsavetest", min_val=832)
            must_parse_hex(out_xsave, r"ap_xcr0=0x([0-9a-fA-F]+)", "xsavetest", eq_val=0x7)
            must_contain(out_xsave, "[XSAVE-AVX] PASS", "xsavetest")

            out_umippku = sess.send_cmd("umippkutest")
            must_contain(out_umippku, "[UMIP-PKU] cr4_umip=1 fsgsbase=OK pke_pkru_pf=OK umip_gp=OK", "umippkutest")
            must_contain(out_umippku, "[UMIP-PKU] PASS", "umippkutest")

            out_slab = sess.send_cmd("slabtest")
            must_parse_int(out_slab, r"slab_classes=(\d+)", "slabtest", eq_val=8)
            must_parse_int(out_slab, r"seqlock_smp=(\d+)", "slabtest", eq_val=512)
            must_contain(out_slab, "coalesce=OK", "slabtest")
            must_contain(out_slab, "[SLAB-BUDDY] PASS", "slabtest")

            out_v9p = sess.send_cmd("v9ptest")
            must_parse_int(out_v9p, r"read=(\d+)B", "v9ptest", eq_val=24)
            must_parse_int(out_v9p, r"write=(\d+)B", "v9ptest", eq_val=16)
            must_contain(out_v9p, "proto=9P2000.L", "v9ptest")
            must_contain(out_v9p, "[V9P] PASS", "v9ptest")

            out_usbhid = sess.send_cmd("usbhidtest")
            must_parse_hex(out_usbhid, r"vid=0x([0-9a-fA-F]+)", "usbhidtest", eq_val=0x0627)
            must_parse_hex(out_usbhid, r"pid=0x([0-9a-fA-F]+)", "usbhidtest", eq_val=0x0001)
            must_parse_int(out_usbhid, r"cfg=(\d+)", "usbhidtest", eq_val=1)
            must_contain(out_usbhid, "[USB-HID] PASS", "usbhidtest")

            out_upipe = sess.send_cmd("upipetest")
            must_contain(out_upipe, "[UVFS-PIPE] uname=XuOS pipe_dup2=OK xufs_rw_seek=OK fstat=24B unlink=OK exit=0", "upipetest")
            must_contain(out_upipe, "[UVFS-PIPE] PASS", "upipetest")

            out_sw_vers = sess.send_cmd("sw_vers")
            must_contain(out_sw_vers, "ProductName:", "sw_vers")
            must_contain(out_sw_vers, "Darwin Kernel Version 24.0.0", "sw_vers")

            out_vm_stat = sess.send_cmd("vm_stat")
            must_contain(out_vm_stat, "Mach Virtual Memory Statistics:", "vm_stat")
            must_contain(out_vm_stat, "Pages stored in compressor (WKdm):", "vm_stat")
            must_contain(out_vm_stat, "CommPage shared RO VA:", "vm_stat")

            out_ioreg = sess.send_cmd("ioreg")
            must_contain(out_ioreg, "+-o MacPro7,1 <class IOPlatformExpertDevice", "ioreg")
            must_contain(out_ioreg, "VirtIOBlockStorage <class IOBlockStorageDriver", "ioreg")

            out_sysctl = sess.send_cmd("sysctl")
            must_contain(out_sysctl, "kern.ostype: Darwin", "sysctl")
            must_contain(out_sysctl, "hw.model: MacPro7,1", "sysctl")

            out_mach = sess.send_cmd("machtest")
            must_contain(out_mach, "[MACH] ports=R/S/SO rpc=OK ool_cow_4k=", "machtest")
            must_contain(out_mach, "cow_split=OK reclaim=OK", "machtest")
            must_contain(out_mach, "[MACH] PASS", "machtest")

            out_kq = sess.send_cmd("kqueuetest")
            must_contain(out_kq, "[KQUEUE] filters=READ/WRITE/TIMER/USER kevent64=OK oneshot=OK evts=", "kqueuetest")
            must_contain(out_kq, "[KQUEUE] PASS", "kqueuetest")

            out_gcd = sess.send_cmd("gcdtest")
            must_parse_int(out_gcd, r"\[GCD-QOS\] cpus=(\d+)", "gcdtest", eq_val=2)
            must_parse_int(out_gcd, r"serial_fifo=(\d+)", "gcdtest", eq_val=32)
            apply_n = must_parse_int(out_gcd, r"apply=(\d+)", "gcdtest", eq_val=64)
            expected_gcd_sum = sum(k * k for k in range(1, apply_n + 1))
            must_parse_int(out_gcd, r"sum=(\d+)", "gcdtest", eq_val=expected_gcd_sum)
            must_parse_int(out_gcd, r"bsp=(\d+)", "gcdtest", min_val=1)
            must_parse_int(out_gcd, r"ap=(\d+)", "gcdtest", min_val=1)
            must_contain(out_gcd, "group_notify=OK", "gcdtest")
            must_contain(out_gcd, "[GCD-QOS] PASS", "gcdtest")

            out_cp = sess.send_cmd("commpagetest")
            must_parse_hex(out_cp, r"\[COMMPAGE\] va=0x([0-9a-fA-F]+)", "commpagetest", eq_val=0x7FFFFFE00000)
            must_parse_int(out_cp, r"ver=(\d+)", "commpagetest", eq_val=14)
            must_parse_int(out_cp, r"tsc_khz=(\d+)", "commpagetest", min_val=1000)
            must_contain(out_cp, "rdtsc_0syscall=OK ro_pf=OK sysctl=Darwin OK", "commpagetest")
            must_contain(out_cp, "[COMMPAGE] PASS", "commpagetest")

            out_iokit = sess.send_cmd("iokittest")
            must_parse_int(out_iokit, r"\[IOKIT\] plane=IOService nodes=(\d+)", "iokittest", min_val=2)
            must_parse_int(out_iokit, r"dataq_wrap=(\d+)", "iokittest", eq_val=24)
            must_contain(out_iokit, "[IOKIT] PASS", "iokittest")

            out_apfs = sess.send_cmd("apfstest")
            must_parse_int(out_apfs, r"\[APFS\] magic=NXSB/APSB fletcher64=OK xid=(\d+)", "apfstest", min_val=1)
            must_contain(out_apfs, "snap_mount=OK", "apfstest")
            must_contain(out_apfs, "[APFS] PASS", "apfstest")

            out_cs = sess.send_cmd("codesigntest")
            must_contain(out_cs, "[CODESIGN] magic=0xfade0cc0/0xfade0c02 sha256=NIST_OK pages=2 cs_hard_kill=OK", "codesigntest")
            must_contain(out_cs, "[CODESIGN] PASS", "codesigntest")

            out_sbx = sess.send_cmd("sandboxtest")
            must_contain(out_sbx, "[SANDBOX] policy=Seatbelt profiles=3 tmp_w=ALLOW sys_w=EPERM pure_comp=OK", "sandboxtest")
            must_contain(out_sbx, "[SANDBOX] PASS", "sandboxtest")

            out_vmc = sess.send_cmd("vmcomptest")
            raw_b = must_parse_int(out_vmc, r"\[VM-COMPRESS\] algo=WKdm raw=(\d+)B", "vmcomptest", eq_val=16384)
            cmp_b = must_parse_int(out_vmc, r"compressed=(\d+)B", "vmcomptest", min_val=1)
            if cmp_b >= raw_b:
                raise AssertionError(f"[vmcomptest] Expected compressed < raw ({cmp_b} >= {raw_b})")
            must_parse_int(out_vmc, r"pages=(\d+)", "vmcomptest", eq_val=4)
            must_contain(out_vmc, "roundtrip=BIT_EXACT", "vmcomptest")
            must_contain(out_vmc, "[VM-COMPRESS] PASS", "vmcomptest")

            out_ld = sess.send_cmd("launchdtest")
            must_contain(out_ld, "[LAUNCHD] pid=1 bootstrap_svcs=7 windowserver=OK ondemand_activate=OK", "launchdtest")
            must_contain(out_ld, "[LAUNCHD] PASS", "launchdtest")

            out_ntf = sess.send_cmd("notifytest")
            must_contain(out_ntf, "[NOTIFY] shm_va=0x7fffffe00200 check_0syscall=OK state64=0xda2c0001 kqueue_push=OK", "notifytest")
            must_contain(out_ntf, "[NOTIFY] PASS", "notifytest")

            out_oslog = sess.send_cmd("oslogtest")
            must_parse_int(out_oslog, r"unfair_lock_smp=(\d+)", "oslogtest", eq_val=2500)
            q_from = must_parse_int(out_oslog, r"qos_boost=(\d+)->\d+", "oslogtest", eq_val=9)
            q_to = must_parse_int(out_oslog, r"qos_boost=\d+->(\d+)", "oslogtest", eq_val=33)
            if q_to <= q_from:
                raise AssertionError(f"[oslogtest] Expected qos boost > base ({q_to} <= {q_from})")
            must_contain(out_oslog, "[OSLOG-ULOCK] PASS", "oslogtest")

            out_xucore = sess.send_cmd("xucoretest")
            must_contain(out_xucore, "[XUCORE] raii_frames=OK vmo_cow=OK addrspace=OK caps=OK chan_vmo=OK waitset=OK err_bridge=OK reclaim=OK", "xucoretest")
            must_contain(out_xucore, "[XUCORE] PASS", "xucoretest")

            out_xupm = sess.send_cmd("xupmtest")
            must_contain(out_xupm, "[XUCORE-PM] procs=3 personalities=XU/LNX/WIN prio=UI>NORM>BG chan_wake=OK sleep_wake=OK reclaim=OK", "xupmtest")
            must_contain(out_xupm, "[XUCORE-PM] PASS", "xupmtest")

            out_xusys = sess.send_cmd("xusystest")
            must_contain(out_xusys, "[XUCORE-SYS] ring3_native=OK vmo_vmar=OK cap_deny=OK chan_vmo=OK waitset=OK reclaim=OK", "xusystest")
            must_contain(out_xusys, "[XUCORE-SYS] PASS", "xusystest")

            out_xex = sess.send_cmd("xextest")
            must_contain(out_xex, "[XEX] run_xex=OK startinfo=OK aslr=OK sha256_tamper_deny=OK wx_deny=OK reclaim=OK", "xextest")
            must_contain(out_xex, "[XEX] PASS", "xextest")

            out_xapp = sess.send_cmd("xapptest")
            must_contain(out_xapp, "[XAPP] manifest=OK boot_chan=OK cap_grant=OK cap_ro_enforce=OK cap_policy_deny=OK reclaim=OK", "xapptest")
            must_contain(out_xapp, "[XAPP] PASS", "xapptest")

            out_xapph = sess.send_cmd("xapphostedtest")
            vlen = must_parse_int(out_xapph, r"vec_len=(\d+)", "xapphostedtest", eq_val=100)
            must_parse_int(out_xapph, r"sum=(\d+)", "xapphostedtest", eq_val=vlen * (vlen + 1) // 2)
            must_parse_int(out_xapph, r"motd=(\d+)", "xapphostedtest", min_val=30)
            must_contain(out_xapph, "[XAPP-HOSTED] xuos_runtime_core=OK vmo_heap=OK debug_write=OK unified_launch=OK reclaim=OK", "xapphostedtest")
            must_contain(out_xapph, "[XAPP-HOSTED] PASS", "xapphostedtest")

            out_xuarch = sess.send_cmd("xuarchtest")
            must_contain(out_xuarch, "[XUARCH] pcp_mag=OK tlb_batch_20p=1_IPI pcid=", "xuarchtest")
            must_contain(out_xuarch, "radix_vmo=OK cap_xfer=OK waitset_push=OK xuring_zc=OK reclaim=OK", "xuarchtest")
            must_contain(out_xuarch, "[XUARCH] PASS", "xuarchtest")

            out_xuio = sess.send_cmd("xuiotest")
            must_contain(out_xuio, "[XUIO] asid_gen=OK fb_vmo_1000p=OK ring_blk_zc=OK ring_vfs_zc=OK ring_tcp_zc=OK desktop_ring=OK reclaim=OK", "xuiotest")
            must_contain(out_xuio, "[XUIO] PASS", "xuiotest")

            out_xupoll = sess.send_cmd("xupolltest")
            must_contain(out_xupoll, "[XUPOLL] sqpoll_ap=OK waitset_ring=OK msix50_irq_push=OK irq_cap_sandbox=OK mpu_cap_dom=OK reclaim=OK", "xupolltest")
            must_contain(out_xupoll, "[XUPOLL] PASS", "xupolltest")

            out_xufast = sess.send_cmd("xufasttest")
            must_contain(out_xufast, "[XUFAST] emit=SSE2+RDTSC+DIRECT", "xufasttest")
            must_contain(out_xufast, "clk_1000=0_sys", "xufasttest")
            must_contain(out_xufast, "reclaim=OK", "xufasttest")
            must_contain(out_xufast, "[XUFAST] PASS", "xufasttest")
            m_fast_sys = re.search(r"syscalls=(\d+)", out_xufast)
            if not m_fast_sys or int(m_fast_sys.group(1)) != 0:
                raise AssertionError(f"[xufasttest] Expected literal 0 syscalls, got:\n{out_xufast}")

            out_xuv7 = sess.send_cmd("xuv7test")
            must_contain(out_xuv7, "[XUV7] sqpoll_fibers=4 zero_sys=OK sqpoll_cqe=", "xuv7test")
            must_contain(out_xuv7, "avx2_ymm=256b xex_sha256=OK reclaim=OK", "xuv7test")
            must_contain(out_xuv7, "[XUV7] PASS", "xuv7test")

            out_xuv8 = sess.send_cmd("xuv8test")
            must_contain(out_xuv8, "[XUV8] sqpoll_tcp=22B boot_ipc=PONG vmo_atten=OK sqpoll_cap_deny=OK sqpoll_cqe=", "xuv8test")
            must_contain(out_xuv8, "reclaim=OK", "xuv8test")
            must_contain(out_xuv8, "[XUV8] PASS", "xuv8test")

            out_xuv9 = sess.send_cmd("xuv9test")
            must_contain(out_xuv9, "[XUV9] tcp_pool_4x=OK vmo_view_0sys=OK vmo_cow_split=OK ring_vmo_zc=OK sqpoll_cqe=", "xuv9test")
            must_contain(out_xuv9, "reclaim=OK", "xuv9test")
            must_contain(out_xuv9, "[XUV9] PASS", "xuv9test")

            out_xuv10 = sess.send_cmd("xuv10test")
            must_contain(out_xuv10, "[XUV10] tcp_listen_srv=OK shm_ring_0sys=OK sqe_io_link=OK sqpoll_cqe=", "xuv10test")
            must_contain(out_xuv10, "reclaim=OK", "xuv10test")
            must_contain(out_xuv10, "[XUV10] PASS", "xuv10test")

            out_xuv11 = sess.send_cmd("xuv11test")
            must_contain(out_xuv11, "[XUV11] eventset_0sys=OK http_keepalive=OK sendfile_vmo_zc=OK xunp_crc16=OK sqpoll_cqe=", "xuv11test")
            must_contain(out_xuv11, "reclaim=OK", "xuv11test")
            must_contain(out_xuv11, "[XUV11] PASS", "xuv11test")

            out_xuv12 = sess.send_cmd("xuv12test")
            must_contain(out_xuv12, "[XUV12] udp_0sys=OK fileserver_zc=OK eventset_udp_tcp=OK xunp_mux=OK sqpoll_cqe=", "xuv12test")
            must_contain(out_xuv12, "reclaim=OK", "xuv12test")
            must_contain(out_xuv12, "[XUV12] PASS", "xuv12test")

            out_xuv13 = sess.send_cmd("xuv13test")
            must_contain(out_xuv13, "[XUV13] dns_2tier_0sys=OK websocket_rfc6455=OK writev_hardlink_zc=OK xunp_tls_ctrl=OK sqpoll_cqe=", "xuv13test")
            must_contain(out_xuv13, "reclaim=OK", "xuv13test")
            must_contain(out_xuv13, "[XUV13] PASS", "xuv13test")

            out_xuv14 = sess.send_cmd("xuv14test")
            must_contain(out_xuv14, "[XUV14] fixed_vmo_0lock=OK ws_avx2_deflate=OK ws_writev_1sqe=OK xunp_wifi_ble_ota=OK fixed_hits=", "xuv14test")
            must_contain(out_xuv14, "reclaim=OK", "xuv14test")
            must_contain(out_xuv14, "[XUV14] PASS", "xuv14test")

            out_xuv15 = sess.send_cmd("xuv15test")
            must_contain(out_xuv15, "[XUV15] vfs_meta_0sys=OK avx2_find_any3=OK xunp_22op_pmp=OK fixed_hits=", "xuv15test")
            must_contain(out_xuv15, "reclaim=OK", "xuv15test")
            must_contain(out_xuv15, "[XUV15] PASS", "xuv15test")

            out_xuv16 = sess.send_cmd("xuv16test")
            must_contain(out_xuv16, "[XUV16] sqpoll_timer_0sys=OK sse42_crc32c=OK avx2_json_scan=OK timer_fires=", "xuv16test")
            must_contain(out_xuv16, "reclaim=OK", "xuv16test")
            must_contain(out_xuv16, "[XUV16] PASS", "xuv16test")

            out_xuv17 = sess.send_cmd("xuv17test")
            must_contain(out_xuv17, "[XUV17] timer_cancel_0sys=OK linked_deadline=OK avx2_hex_256b=OK timer_cancels=", "xuv17test")
            must_contain(out_xuv17, "reclaim=OK", "xuv17test")
            must_contain(out_xuv17, "[XUV17] PASS", "xuv17test")

            out_xuv18 = sess.send_cmd("xuv18test")
            must_contain(out_xuv18, "[XUV18] cap_ctl_0sys=OK batch_close_guard=OK avx2_b64_256b=OK cap_ops=", "xuv18test")
            must_contain(out_xuv18, "reclaim=OK", "xuv18test")
            must_contain(out_xuv18, "[XUV18] PASS", "xuv18test")

            out_xuv19 = sess.send_cmd("xuv19test")
            must_contain(out_xuv19, "[XUV19] vmo_create_0sys=OK console_ring_0sys=OK avx2_adler32_utf8=OK console_bytes=", "xuv19test")
            must_contain(out_xuv19, "reclaim=OK", "xuv19test")
            must_contain(out_xuv19, "[XUV19] PASS", "xuv19test")

            out_xuv20 = sess.send_cmd("xuv20test")
            must_contain(out_xuv20, "[XUV20] prewarm_0sys=OK si_v2=304B avx2_xxh64_swar32=OK cap_ops=", "xuv20test")
            must_contain(out_xuv20, "reclaim=OK", "xuv20test")
            must_contain(out_xuv20, "[XUV20] PASS", "xuv20test")

            out_xuv21 = sess.send_cmd("xuv21test")
            must_contain(out_xuv21, "[XUV21] vmar_arena_0sys=OK ctl=64B@2112 avx2_chacha20_aead=OK cap_ops=", "xuv21test")
            must_contain(out_xuv21, "reclaim=OK", "xuv21test")
            must_contain(out_xuv21, "[XUV21] PASS", "xuv21test")

            out_xuv22 = sess.send_cmd("xuv22test")
            must_contain(out_xuv22, "[XUV22] vfs_rw_0sys=OK poly1305_mul128=OK sha256_hw=OK fixed_hits=", "xuv22test")
            must_contain(out_xuv22, "reclaim=OK", "xuv22test")
            must_contain(out_xuv22, "[XUV22] PASS", "xuv22test")

            out_xuv23 = sess.send_cmd("xuv23test")
            must_contain(out_xuv23, "[XUV23] vmar_0sys=OK syscalls=", "xuv23test")
            must_contain(out_xuv23, "blake2b_avx2=OK blake3_simd=OK moved_ptes=", "xuv23test")
            must_contain(out_xuv23, "reclaim=OK", "xuv23test")
            must_contain(out_xuv23, "[XUV23] PASS", "xuv23test")
            m_v23_sys = re.search(r"syscalls=(\d+)", out_xuv23)
            if not m_v23_sys or int(m_v23_sys.group(1)) > 1:
                raise AssertionError(f"[xuv23test] Expected <=1 syscalls, got:\n{out_xuv23}")

            out_xuv24 = sess.send_cmd("xuv24test")
            must_contain(out_xuv24, "[XUV24] zero_syscall_lifecycle=OK syscalls=0 exit_ipi=", "xuv24test")
            must_contain(out_xuv24, "vmo_map_0sys=OK sha512_x64=OK x25519_mulq=OK sqpoll_cqe=", "xuv24test")
            must_contain(out_xuv24, "reclaim=OK", "xuv24test")
            must_contain(out_xuv24, "[XUV24] PASS", "xuv24test")
            m_v24_sys = re.search(r"syscalls=(\d+)", out_xuv24)
            if not m_v24_sys or int(m_v24_sys.group(1)) != 0:
                raise AssertionError(f"[xuv24test] Expected literal 0 syscalls, got:\n{out_xuv24}")

            out_xuv25 = sess.send_cmd("xuv25test")
            must_contain(out_xuv25, "[XUV25] stream_vfs_0sys=OK syscalls=0 exit_ipi=", "xuv25test")
            must_contain(out_xuv25, "dir_rename_0sys=OK sleep_0sys=OK ed25519_mulq=OK vfs_writes=", "xuv25test")
            must_contain(out_xuv25, "reclaim=OK", "xuv25test")
            must_contain(out_xuv25, "[XUV25] PASS", "xuv25test")
            m_v25_sys = re.search(r"syscalls=(\d+)", out_xuv25)
            if not m_v25_sys or int(m_v25_sys.group(1)) != 0:
                raise AssertionError(f"[xuv25test] Expected literal 0 syscalls, got:\n{out_xuv25}")

            out_xuv26 = sess.send_cmd("xuv26test")
            must_contain(out_xuv26, "[XUV26] cwd_pipe_0sys=OK syscalls=0 exit_ipi=", "xuv26test")
            must_contain(out_xuv26, "dir_dup_trunc_0sys=OK aes_gcm_pclmul=OK vfs_writes=", "xuv26test")
            must_contain(out_xuv26, "reclaim=OK", "xuv26test")
            must_contain(out_xuv26, "[XUV26] PASS", "xuv26test")
            m_v26_sys = re.search(r"syscalls=(\d+)", out_xuv26)
            if not m_v26_sys or int(m_v26_sys.group(1)) != 0:
                raise AssertionError(f"[xuv26test] Expected literal 0 syscalls, got:\n{out_xuv26}")

            out_xuv27 = sess.send_cmd("xuv27test")
            must_contain(out_xuv27, "[XUV27] unix_symlink_0sys=OK syscalls=0 exit_ipi=", "xuv27test")
            must_contain(out_xuv27, "eventset32_ppoll=OK sha3_keccak_x64=OK vfs_writes=", "xuv27test")
            must_contain(out_xuv27, "reclaim=OK", "xuv27test")
            must_contain(out_xuv27, "[XUV27] PASS", "xuv27test")
            m_v27_sys = re.search(r"syscalls=(\d+)", out_xuv27)
            if not m_v27_sys or int(m_v27_sys.group(1)) != 0:
                raise AssertionError(f"[xuv27test] Expected literal 0 syscalls, got:\n{out_xuv27}")

            out_xuv28 = sess.send_cmd("xuv28test")
            must_contain(out_xuv28, "[XUV28] mmap_ffi_fsnotify_0sys=OK syscalls=0 exit_ipi=", "xuv28test")
            must_contain(out_xuv28, "mlkem_fips203=OK vfs_writes=", "xuv28test")
            must_contain(out_xuv28, "reclaim=OK", "xuv28test")
            must_contain(out_xuv28, "[XUV28] PASS", "xuv28test")
            m_v28_sys = re.search(r"syscalls=(\d+)", out_xuv28)
            if not m_v28_sys or int(m_v28_sys.group(1)) != 0:
                raise AssertionError(f"[xuv28test] Expected literal 0 syscalls, got:\n{out_xuv28}")

            out_drv = sess.send_cmd("drvinfo")
            must_contain(out_drv, "[DRV] Unified Hardware Driver Registry active=", "drvinfo")
            must_contain(out_drv, "dma_rings=", "drvinfo")
            must_contain(out_drv, "irq_routes=", "drvinfo")
            must_contain(out_drv, "pwr_domains=", "drvinfo")
            must_contain(out_drv, "match_rules=", "drvinfo")
            must_contain(out_drv, "apertures=", "drvinfo")
            must_contain(out_drv, "dma_timelines=", "drvinfo")
            must_contain(out_drv, "iommu_domains=", "drvinfo")
            must_contain(out_drv, "msix_groups=", "drvinfo")
            must_contain(out_drv, "suspend_snaps=", "drvinfo")
            must_contain(out_drv, "dirty_bitmaps=", "drvinfo")
            must_contain(out_drv, "qos_policies=", "drvinfo")
            must_contain(out_drv, "thermal_stage=", "drvinfo")
            must_contain(out_drv, "clk_gates=", "drvinfo")
            must_contain(out_drv, "fw_ab_pairs=", "drvinfo")
            must_contain(out_drv, "opp_domains=", "drvinfo")
            must_contain(out_drv, "pmu_overflows=", "drvinfo")
            must_contain(out_drv, "cxl_devs=", "drvinfo")
            must_contain(out_drv, "ufshci_ctrls=", "drvinfo")
            must_contain(out_drv, "zns_ns=", "drvinfo")
            must_contain(out_drv, "vfs_dax=", "drvinfo")
            must_contain(out_drv, "vsock=", "drvinfo")
            must_contain(out_drv, "viommu=", "drvinfo")
            must_contain(out_drv, "pmem=", "drvinfo")
            must_contain(out_drv, "vsnd=", "drvinfo")
            must_contain(out_drv, "vgpio=", "drvinfo")
            must_contain(out_drv, "vi2c=", "drvinfo")
            must_contain(out_drv, "[DRV-MGR] tree_nodes=", "drvinfo")
            must_contain(out_drv, "[DRV] selftest=OK", "drvinfo")

            out_dt = sess.send_cmd("drvctl tree")
            for tok in ("x86_64-pc", "pci-host-bridge", "virtio-blk-pci", "nvme-pcie", "ahci-sata", "virtio-net-pci"):
                must_contain(out_dt, tok, "drvctl tree")

            out_dc = sess.send_cmd("drvctl classes")
            for tok in ("vda", "nvme0n1", "sda", "eth0", "hwrng0", "ttyS0"):
                must_contain(out_dc, tok, "drvctl classes")

            out_di = sess.send_cmd("drvctl irqs")
            for tok in ("vec=36", "vec=33", "vec=44"):
                must_contain(out_di, tok, "drvctl irqs")

            out_dh = sess.send_cmd("drvctl hosts")
            for tok in ("host-vblk0", "host-vnet0"):
                must_contain(out_dh, tok, "drvctl hosts")

            out_dtest = sess.send_cmd("drvctl test")
            must_contain(out_dtest, "[DRVCTL] PASS", "drvctl test")

            out_dhost = sess.send_cmd("drvhosttest")
            must_contain(out_dhost, "[DRVHOST] mmio_uc=OK oob_deny=OK dma_contig=OK pci_cfg=OK irq_ws=OK proxy_quarantine=OK leak=0", "drvhosttest")
            must_contain(out_dhost, "[DRVHOST] PASS", "drvhosttest")

            out_surf = sess.send_cmd("surfinfo")
            must_contain(out_surf, "[SURF] embedded=OK mobile=OK desktop=OK server=OK contract=OK handoff=4WAY_OK input_bus=4SURF_A11Y_OK frame_ime=4SURF_UTF8_OK share_dpi=4SURF_CAP_Q8_OK persist_theme=4SURF_CRC32C_OK a11y_multitouch=4SURF_Q8_OK damage_vrr=4SURF_ADAPTIVE_OK color_hdr=4SURF_PQ_8PLANE_OK haptics_capture=4SURF_LRA_DRM_OK audio_occlusion=4SURF_DUCK_CULL_OK clip_cursor=4SURF_OK gesture_ime=4SURF_PALM_CAND_OK dnd_pip=4SURF_CAP_SNAP_OK toast_split=4SURF_DND_SNAP_OK shortcut_inset=4SURF_CHORD_SAFE_OK focus_tooltip=4SURF_RING_CLAMP_OK ctxmenu_scroll=4SURF_FLIP_Q8_OK", "surfinfo")
            must_contain(out_surf, "tabs_undo=4SURF_8TAB_16RING_OK", "surfinfo")
            must_contain(out_surf, "tree_bc=4SURF_16NODE_8CRUMB_OK", "surfinfo")
            must_contain(out_surf, "insp_sb=4SURF_16KV_8SLOT_OK", "surfinfo")
            must_contain(out_surf, "grid_dock=4SURF_16X6_8PANE_OK", "surfinfo")

            out_xuv29 = sess.send_cmd("xuv29test")
            must_contain(out_xuv29, "[XUV29] signal_user_iov_0sys=OK syscalls=0 exit_ipi=", "xuv29test")
            must_contain(out_xuv29, "mldsa_fips204=OK drv_surfaces=4PLAT_OK vfs_writes=", "xuv29test")
            must_contain(out_xuv29, "reclaim=OK", "xuv29test")
            must_contain(out_xuv29, "[XUV29] PASS", "xuv29test")
            m_v29_sys = re.search(r"syscalls=(\d+)", out_xuv29)
            if not m_v29_sys or int(m_v29_sys.group(1)) != 0:
                raise AssertionError(f"[xuv29test] Expected literal 0 syscalls, got:\n{out_xuv29}")

            out_xuv30 = sess.send_cmd("xuv30test")
            must_contain(out_xuv30, "[XUV30] exec_0sys=OK syscalls=0 exit_ipi=", "xuv30test")
            must_contain(out_xuv30, "sm3_sm4=OK drv_hotplug=EVT16_OK vfs_writes=", "xuv30test")
            must_contain(out_xuv30, "reclaim=OK", "xuv30test")
            must_contain(out_xuv30, "[XUV30] PASS", "xuv30test")
            m_v30_sys = re.search(r"syscalls=(\d+)", out_xuv30)
            if not m_v30_sys or int(m_v30_sys.group(1)) != 0:
                raise AssertionError(f"[xuv30test] Expected literal 0 syscalls, got:\n{out_xuv30}")

            out_xuv31 = sess.send_cmd("xuv31test")
            must_contain(out_xuv31, "[XUV31] posix_0sys=OK syscalls=0 exit_ipi=", "xuv31test")
            must_contain(out_xuv31, "zuc_eia3=OK drv_dma_handoff=4SURF_OK vfs_writes=", "xuv31test")
            must_contain(out_xuv31, "reclaim=OK", "xuv31test")
            must_contain(out_xuv31, "[XUV31] PASS", "xuv31test")
            m_v31_sys = re.search(r"syscalls=(\d+)", out_xuv31)
            if not m_v31_sys or int(m_v31_sys.group(1)) != 0:
                raise AssertionError(f"[xuv31test] Expected literal 0 syscalls, got:\n{out_xuv31}")

            out_xuv32 = sess.send_cmd("xuv32test")
            must_contain(out_xuv32, "[XUV32] proc_posix40_0sys=OK syscalls=0 exit_ipi=", "xuv32test")
            must_contain(out_xuv32, "sm2_solinas16=OK drv_irq_input_a11y=4SURF_OK vfs_writes=", "xuv32test")
            must_contain(out_xuv32, "reclaim=OK", "xuv32test")
            must_contain(out_xuv32, "[XUV32] PASS", "xuv32test")
            m_v32_sys = re.search(r"syscalls=(\d+)", out_xuv32)
            if not m_v32_sys or int(m_v32_sys.group(1)) != 0:
                raise AssertionError(f"[xuv32test] Expected literal 0 syscalls, got:\n{out_xuv32}")

            out_xuv33 = sess.send_cmd("xuv33test")
            must_contain(out_xuv33, "[XUV33] sysfs_posix48_0sys=OK syscalls=0 exit_ipi=", "xuv33test")
            must_contain(out_xuv33, "secp256k1_solinas16=OK drv_pwr_frame_ime=4SURF_OK vfs_writes=", "xuv33test")
            must_contain(out_xuv33, "reclaim=OK", "xuv33test")
            must_contain(out_xuv33, "[XUV33] PASS", "xuv33test")
            m_v33_sys = re.search(r"syscalls=(\d+)", out_xuv33)
            if not m_v33_sys or int(m_v33_sys.group(1)) != 0:
                raise AssertionError(f"[xuv33test] Expected literal 0 syscalls, got:\n{out_xuv33}")

            out_xuv34 = sess.send_cmd("xuv34test")
            must_contain(out_xuv34, "[XUV34] bus_posix56_0sys=OK syscalls=0 exit_ipi=", "xuv34test")
            must_contain(out_xuv34, "p256_solinas16=OK drv_probe_share_dpi=4SURF_OK vfs_writes=", "xuv34test")
            must_contain(out_xuv34, "reclaim=OK", "xuv34test")
            must_contain(out_xuv34, "[XUV34] PASS", "xuv34test")
            m_v34_sys = re.search(r"syscalls=(\d+)", out_xuv34)
            if not m_v34_sys or int(m_v34_sys.group(1)) != 0:
                raise AssertionError(f"[xuv34test] Expected literal 0 syscalls, got:\n{out_xuv34}")

            out_xuv35 = sess.send_cmd("xuv35test")
            must_contain(out_xuv35, "[XUV35] drv_posix64_0sys=OK syscalls=0 exit_ipi=", "xuv35test")
            must_contain(out_xuv35, "p384_solinas24=OK drv_fence_theme_crc32c=4SURF_OK vfs_writes=", "xuv35test")
            must_contain(out_xuv35, "reclaim=OK", "xuv35test")
            must_contain(out_xuv35, "[XUV35] PASS", "xuv35test")
            m_v35_sys = re.search(r"syscalls=(\d+)", out_xuv35)
            if not m_v35_sys or int(m_v35_sys.group(1)) != 0:
                raise AssertionError(f"[xuv35test] Expected literal 0 syscalls, got:\n{out_xuv35}")

            out_xuv36 = sess.send_cmd("xuv36test")
            must_contain(out_xuv36, "[XUV36] iommu_posix72_0sys=OK syscalls=0 exit_ipi=", "xuv36test")
            must_contain(out_xuv36, "p521_mersenne33=OK drv_iommu_msix_a11y_mt=4SURF_OK vfs_writes=", "xuv36test")
            must_contain(out_xuv36, "reclaim=OK", "xuv36test")
            must_contain(out_xuv36, "[XUV36] PASS", "xuv36test")
            m_v36_sys = re.search(r"syscalls=(\d+)", out_xuv36)
            if not m_v36_sys or int(m_v36_sys.group(1)) != 0:
                raise AssertionError(f"[xuv36test] Expected literal 0 syscalls, got:\n{out_xuv36}")

            out_xuv37 = sess.send_cmd("xuv37test")
            must_contain(out_xuv37, "[XUV37] suspend_posix80_0sys=OK syscalls=0 exit_ipi=", "xuv37test")
            must_contain(out_xuv37, "x448_goldilocks28=OK drv_suspend_dirty_vrr=4SURF_OK vfs_writes=", "xuv37test")
            must_contain(out_xuv37, "reclaim=OK", "xuv37test")
            must_contain(out_xuv37, "[XUV37] PASS", "xuv37test")
            m_v37_sys = re.search(r"syscalls=(\d+)", out_xuv37)
            if not m_v37_sys or int(m_v37_sys.group(1)) != 0:
                raise AssertionError(f"[xuv37test] Expected literal 0 syscalls, got:\n{out_xuv37}")

            out_xuv38 = sess.send_cmd("xuv38test")
            must_contain(out_xuv38, "[XUV38] qos_posix88_0sys=OK syscalls=0 exit_ipi=", "xuv38test")
            must_contain(out_xuv38, "ed448_goldilocks=OK drv_qos_color_hdr=4SURF_OK vfs_writes=", "xuv38test")
            must_contain(out_xuv38, "reclaim=OK", "xuv38test")
            must_contain(out_xuv38, "[XUV38] PASS", "xuv38test")
            m_v38_sys = re.search(r"syscalls=(\d+)", out_xuv38)
            if not m_v38_sys or int(m_v38_sys.group(1)) != 0:
                raise AssertionError(f"[xuv38test] Expected literal 0 syscalls, got:\n{out_xuv38}")

            out_xuv39 = sess.send_cmd("xuv39test")
            must_contain(out_xuv39, "[XUV39] ras_posix96_0sys=OK syscalls=0 exit_ipi=", "xuv39test")
            must_contain(out_xuv39, "ristretto255_rfc9496=OK drv_clk_ras_haptics=4SURF_OK vfs_writes=", "xuv39test")
            must_contain(out_xuv39, "reclaim=OK", "xuv39test")
            must_contain(out_xuv39, "[XUV39] PASS", "xuv39test")
            m_v39_sys = re.search(r"syscalls=(\d+)", out_xuv39)
            if not m_v39_sys or int(m_v39_sys.group(1)) != 0:
                raise AssertionError(f"[xuv39test] Expected literal 0 syscalls, got:\n{out_xuv39}")

            out_xuv40 = sess.send_cmd("xuv40test")
            must_contain(out_xuv40, "[XUV40] pmu_posix104_0sys=OK syscalls=0 exit_ipi=", "xuv40test")
            must_contain(out_xuv40, "blake2b_rfc7693=OK drv_pmu_opp_audio_occ=4SURF_OK vfs_writes=", "xuv40test")
            must_contain(out_xuv40, "reclaim=OK", "xuv40test")
            must_contain(out_xuv40, "[XUV40] PASS", "xuv40test")
            m_v40_sys = re.search(r"syscalls=(\d+)", out_xuv40)
            if not m_v40_sys or int(m_v40_sys.group(1)) != 0:
                raise AssertionError(f"[xuv40test] Expected literal 0 syscalls, got:\n{out_xuv40}")

            out_xuv41 = sess.send_cmd("xuv41test")
            must_contain(out_xuv41, "[XUV41] sriov_posix112_0sys=OK syscalls=0 exit_ipi=", "xuv41test")
            must_contain(out_xuv41, "xchacha20_aead=OK drv_sriov_clip_cursor=4SURF_OK vfs_writes=", "xuv41test")
            must_contain(out_xuv41, "reclaim=OK", "xuv41test")
            must_contain(out_xuv41, "[XUV41] PASS", "xuv41test")
            m_v41_sys = re.search(r"syscalls=(\d+)", out_xuv41)
            if not m_v41_sys or int(m_v41_sys.group(1)) != 0:
                raise AssertionError(f"[xuv41test] Expected literal 0 syscalls, got:\n{out_xuv41}")

            out_xuv42 = sess.send_cmd("xuv42test")
            must_contain(out_xuv42, "[XUV42] cxl_posix120_0sys=OK syscalls=0 exit_ipi=", "xuv42test")
            must_contain(out_xuv42, "hkdf_pbkdf2=OK drv_cxl_gesture_ime=4SURF_OK vfs_writes=", "xuv42test")
            must_contain(out_xuv42, "reclaim=OK", "xuv42test")
            must_contain(out_xuv42, "[XUV42] PASS", "xuv42test")
            m_v42_sys = re.search(r"syscalls=(\d+)", out_xuv42)
            if not m_v42_sys or int(m_v42_sys.group(1)) != 0:
                raise AssertionError(f"[xuv42test] Expected literal 0 syscalls, got:\n{out_xuv42}")

            out_xuv43 = sess.send_cmd("xuv43test")
            must_contain(out_xuv43, "[XUV43] ufs_posix128_0sys=OK syscalls=0 exit_ipi=", "xuv43test")
            must_contain(out_xuv43, "cshake_kmac=OK drv_ufshci_dnd_pip=4SURF_OK vfs_writes=", "xuv43test")
            must_contain(out_xuv43, "reclaim=OK", "xuv43test")
            must_contain(out_xuv43, "[XUV43] PASS", "xuv43test")
            m_v43_sys = re.search(r"syscalls=(\d+)", out_xuv43)
            if not m_v43_sys or int(m_v43_sys.group(1)) != 0:
                raise AssertionError(f"[xuv43test] Expected literal 0 syscalls, got:\n{out_xuv43}")

            out_xuv44 = sess.send_cmd("xuv44test")
            must_contain(out_xuv44, "[XUV44] zns_posix136_0sys=OK syscalls=0 exit_ipi=", "xuv44test")
            must_contain(out_xuv44, "cmac_siv=OK drv_zns_toast_split=4SURF_OK vfs_writes=", "xuv44test")
            must_contain(out_xuv44, "reclaim=OK", "xuv44test")
            must_contain(out_xuv44, "[XUV44] PASS", "xuv44test")
            m_v44_sys = re.search(r"syscalls=(\d+)", out_xuv44)
            if not m_v44_sys or int(m_v44_sys.group(1)) != 0:
                raise AssertionError(f"[xuv44test] Expected literal 0 syscalls, got:\n{out_xuv44}")

            out_xuv45 = sess.send_cmd("xuv45test")
            must_contain(out_xuv45, "[XUV45] vfsdax_posix144_0sys=OK syscalls=0 exit_ipi=", "xuv45test")
            must_contain(out_xuv45, "gcmsiv_kw=OK drv_vfsdax_shortcut_inset=4SURF_OK vfs_writes=", "xuv45test")
            must_contain(out_xuv45, "reclaim=OK", "xuv45test")
            must_contain(out_xuv45, "[XUV45] PASS", "xuv45test")
            m_v45_sys = re.search(r"syscalls=(\d+)", out_xuv45)
            if not m_v45_sys or int(m_v45_sys.group(1)) != 0:
                raise AssertionError(f"[xuv45test] Expected literal 0 syscalls, got:\n{out_xuv45}")

            out_xuv46 = sess.send_cmd("xuv46test")
            must_contain(out_xuv46, "[XUV46] vsock_posix152_0sys=OK syscalls=0 exit_ipi=", "xuv46test")
            must_contain(out_xuv46, "blake2s_ocb3=OK drv_vsock_focus_tooltip=4SURF_OK vfs_writes=", "xuv46test")
            must_contain(out_xuv46, "reclaim=OK", "xuv46test")
            must_contain(out_xuv46, "[XUV46] PASS", "xuv46test")
            m_v46_sys = re.search(r"syscalls=(\d+)", out_xuv46)
            if not m_v46_sys or int(m_v46_sys.group(1)) != 0:
                raise AssertionError(f"[xuv46test] Expected literal 0 syscalls, got:\n{out_xuv46}")

            out_xuv47 = sess.send_cmd("xuv47test")
            must_contain(out_xuv47, "[XUV47] viommu_posix160_0sys=OK syscalls=0 exit_ipi=", "xuv47test")
            must_contain(out_xuv47, "siphash_eax=OK drv_viommu_ctxmenu_scroll=4SURF_OK vfs_writes=", "xuv47test")
            must_contain(out_xuv47, "reclaim=OK", "xuv47test")
            must_contain(out_xuv47, "[XUV47] PASS", "xuv47test")
            m_v47_sys = re.search(r"syscalls=(\d+)", out_xuv47)
            if not m_v47_sys or int(m_v47_sys.group(1)) != 0:
                raise AssertionError(f"[xuv47test] Expected literal 0 syscalls, got:\n{out_xuv47}")

            out_xuv48 = sess.send_cmd("xuv48test")
            must_contain(out_xuv48, "[XUV48] vcrypto_posix168_0sys=OK syscalls=0 exit_ipi=", "xuv48test")
            must_contain(out_xuv48, "ascon_sp800_232=OK drv_vcrypto_cmdpal_popover=4SURF_OK vfs_writes=", "xuv48test")
            must_contain(out_xuv48, "reclaim=OK", "xuv48test")
            must_contain(out_xuv48, "[XUV48] PASS", "xuv48test")
            m_v48_sys = re.search(r"syscalls=(\d+)", out_xuv48)
            if not m_v48_sys or int(m_v48_sys.group(1)) != 0:
                raise AssertionError(f"[xuv48test] Expected literal 0 syscalls, got:\n{out_xuv48}")

            out_xuv49 = sess.send_cmd("xuv49test")
            must_contain(out_xuv49, "[XUV49] vmem_posix176_0sys=OK syscalls=0 exit_ipi=", "xuv49test")
            must_contain(out_xuv49, "xts_rmd160=OK drv_vmem_vlist_modal=4SURF_OK vfs_writes=", "xuv49test")
            must_contain(out_xuv49, "reclaim=OK", "xuv49test")
            must_contain(out_xuv49, "[XUV49] PASS", "xuv49test")
            m_v49_sys = re.search(r"syscalls=(\d+)", out_xuv49)
            if not m_v49_sys or int(m_v49_sys.group(1)) != 0:
                raise AssertionError(f"[xuv49test] Expected literal 0 syscalls, got:\n{out_xuv49}")

            out_xuv50 = sess.send_cmd("xuv50test")
            must_contain(out_xuv50, "[XUV50] vpmem_posix184_0sys=OK syscalls=0 exit_ipi=", "xuv50test")
            must_contain(out_xuv50, "xsalsa_sha512t=OK drv_vpmem_tabs_undo=4SURF_OK vfs_writes=", "xuv50test")
            must_contain(out_xuv50, "reclaim=OK", "xuv50test")
            must_contain(out_xuv50, "[XUV50] PASS", "xuv50test")
            m_v50_sys = re.search(r"syscalls=(\d+)", out_xuv50)
            if not m_v50_sys or int(m_v50_sys.group(1)) != 0:
                raise AssertionError(f"[xuv50test] Expected literal 0 syscalls, got:\n{out_xuv50}")

            out_xuv51 = sess.send_cmd("xuv51test")
            must_contain(out_xuv51, "[XUV51] vsnd_posix192_0sys=OK syscalls=0 exit_ipi=", "xuv51test")
            must_contain(out_xuv51, "kt128_drbg=OK drv_vsnd_tree_bc=4SURF_OK vfs_writes=", "xuv51test")
            must_contain(out_xuv51, "reclaim=OK", "xuv51test")
            must_contain(out_xuv51, "[XUV51] PASS", "xuv51test")
            m_v51_sys = re.search(r"syscalls=(\d+)", out_xuv51)
            if not m_v51_sys or int(m_v51_sys.group(1)) != 0:
                raise AssertionError(f"[xuv51test] Expected literal 0 syscalls, got:\n{out_xuv51}")

            out_xuv52 = sess.send_cmd("xuv52test")
            must_contain(out_xuv52, "[XUV52] vgpio_posix200_0sys=OK syscalls=0 exit_ipi=", "xuv52test")
            must_contain(out_xuv52, "tuple_ff1=OK drv_vgpio_insp_sb=4SURF_OK vfs_writes=", "xuv52test")
            must_contain(out_xuv52, "reclaim=OK", "xuv52test")
            must_contain(out_xuv52, "[XUV52] PASS", "xuv52test")
            m_v52_sys = re.search(r"syscalls=(\d+)", out_xuv52)
            if not m_v52_sys or int(m_v52_sys.group(1)) != 0:
                raise AssertionError(f"[xuv52test] Expected literal 0 syscalls, got:\n{out_xuv52}")

            out_xuv53 = sess.send_cmd("xuv53test")
            must_contain(out_xuv53, "[XUV53] vi2c_posix208_0sys=OK syscalls=0 exit_ipi=", "xuv53test")
            must_contain(out_xuv53, "kt256_ff3=OK drv_vi2c_grid_dock=4SURF_OK vfs_writes=", "xuv53test")
            must_contain(out_xuv53, "reclaim=OK", "xuv53test")
            must_contain(out_xuv53, "[XUV53] PASS", "xuv53test")
            m_v53_sys = re.search(r"syscalls=(\d+)", out_xuv53)
            if not m_v53_sys or int(m_v53_sys.group(1)) != 0:
                raise AssertionError(f"[xuv53test] Expected literal 0 syscalls, got:\n{out_xuv53}")

            out_xuv54 = sess.send_cmd("xuv54test")
            must_contain(out_xuv54, "[XUV54] vcan_posix216_0sys=OK syscalls=0 exit_ipi=", "xuv54test")
            must_contain(out_xuv54, "aegis_drbg=OK drv_vcan_tl_carousel=4SURF_OK vfs_writes=", "xuv54test")
            must_contain(out_xuv54, "reclaim=OK", "xuv54test")
            must_contain(out_xuv54, "[XUV54] PASS", "xuv54test")
            m_v54_sys = re.search(r"syscalls=(\d+)", out_xuv54)
            if not m_v54_sys or int(m_v54_sys.group(1)) != 0:
                raise AssertionError(f"[xuv54test] Expected literal 0 syscalls, got:\n{out_xuv54}")

            out_xuv55 = sess.send_cmd("xuv55test")
            must_contain(out_xuv55, "[XUV55] vspi_posix224_0sys=OK syscalls=0 exit_ipi=", "xuv55test")
            must_contain(out_xuv55, "hashdrbg_kbkdf=OK drv_vspi_kanban_gauge=4SURF_OK vfs_writes=", "xuv55test")
            must_contain(out_xuv55, "reclaim=OK", "xuv55test")
            must_contain(out_xuv55, "[XUV55] PASS", "xuv55test")
            m_v55_sys = re.search(r"syscalls=(\d+)", out_xuv55)
            if not m_v55_sys or int(m_v55_sys.group(1)) != 0:
                raise AssertionError(f"[xuv55test] Expected literal 0 syscalls, got:\n{out_xuv55}")

            out_xuv56 = sess.send_cmd("xuv56test")
            must_contain(out_xuv56, "[XUV56] vrtc_posix232_0sys=OK syscalls=0 exit_ipi=", "xuv56test")
            must_contain(out_xuv56, "asconcxof_kdm56c=OK drv_vrtc_stepper_sparkline=4SURF_OK vfs_writes=", "xuv56test")
            must_contain(out_xuv56, "reclaim=OK", "xuv56test")
            must_contain(out_xuv56, "[XUV56] PASS", "xuv56test")
            m_v56_sys = re.search(r"syscalls=(\d+)", out_xuv56)
            if not m_v56_sys or int(m_v56_sys.group(1)) != 0:
                raise AssertionError(f"[xuv56test] Expected literal 0 syscalls, got:\n{out_xuv56}")

            out_xuv57 = sess.send_cmd("xuv57test")
            must_contain(out_xuv57, "[XUV57] vscmi_posix240_0sys=OK syscalls=0 exit_ipi=", "xuv57test")
            must_contain(out_xuv57, "h2c9380_hpkekdf=OK drv_vscmi_accordion_colorpicker=4SURF_OK vfs_writes=", "xuv57test")
            must_contain(out_xuv57, "reclaim=OK", "xuv57test")
            must_contain(out_xuv57, "[XUV57] PASS", "xuv57test")
            m_v57_sys = re.search(r"syscalls=(\d+)", out_xuv57)
            if not m_v57_sys or int(m_v57_sys.group(1)) != 0:
                raise AssertionError(f"[xuv57test] Expected literal 0 syscalls, got:\n{out_xuv57}")

            out_win = sess.send_cmd("wintest")
            must_contain(out_win, "[GUEST-WINDOWS] fs_rw=OK drives=C/D/E/Z", "wintest")
            must_contain(out_win, "[GUEST-WINDOWS] abi=2 sum=89440 map=600 motd=39 OK", "wintest")
            must_contain(out_win, "[WINDOWS-APP] Unmodified Windows x86_64 PE32+ (XUOS ASLR+RO-IAT Bridge) OK", "wintest")
            must_contain(out_win, "[WINDOWS] PASS", "wintest")

            out_dos = sess.send_cmd("dosdev")
            must_contain(out_dos, "C:", "dosdev")
            must_contain(out_dos, "/windows/x64/c", "dosdev")
            must_contain(out_dos, "/windows/x64/d", "dosdev")
            must_contain(out_dos, "/windows/x64/e", "dosdev")
            must_contain(out_dos, "/windows/x64/z", "dosdev")
            must_contain(out_dos, "PhysicalDrive0", "dosdev")

            out_wenv = sess.send_cmd("winenvtest")
            must_contain(out_wenv, "[WIN-ENV] drives=C/D/E/H/Z physdisk=OK fat32=OK ext2_casefold=OK utf16=OK reg=OK", "winenvtest")
            must_contain(out_wenv, "[WIN-ENV] PASS", "winenvtest")

            out_wdrv = sess.send_cmd("windrvtest")
            must_contain(out_wdrv, "[WINDRV] pe_sys=OK wx_relro=OK iat=ntoskrnl+ndis mmio_cap=OK nt_dev=OK leak=0", "windrvtest")
            must_contain(out_wdrv, "[WINDRV] PASS", "windrvtest")

            out_sec = sess.send_cmd("sechardentest")
            sec_passed = must_parse_int(out_sec, r"\[SECHARDEN\] checks=(\d+)/\d+", "sechardentest", eq_val=9)
            sec_total = must_parse_int(out_sec, r"\[SECHARDEN\] checks=\d+/(\d+)", "sechardentest", eq_val=9)
            if sec_passed != sec_total:
                raise AssertionError(f"[sechardentest] checks mismatch: {sec_passed}/{sec_total}")
            must_contain(out_sec, "[SECHARDEN] PASS", "sechardentest")

            out_p6 = sess.send_cmd("p6test")
            must_parse_int(out_p6, r"\[P6-METRICS\] e820=(\d+)", "p6test", min_val=1)
            must_parse_int(out_p6, r"grows=(\d+)", "p6test", min_val=1)
            must_parse_int(out_p6, r"slab=(\d+)", "p6test", min_val=16)
            must_parse_int(out_p6, r"gsi=(\d+)", "p6test", eq_val=2)
            must_parse_int(out_p6, r"msix50=(\d+)", "p6test", min_val=1)
            must_parse_int(out_p6, r"cpus=(\d+)", "p6test", min_val=2)
            must_parse_int(out_p6, r"vhits=(\d+)", "p6test", min_val=1)
            must_contain(out_p6, "[P6-DEPTH] PASS", "p6test")

            out_lctl = sess.send_cmd("launchctl")
            must_contain(out_lctl, "org.xulang.lattice", "launchctl")

            out_log_cli = sess.send_cmd("log")
            must_contain(out_log_cli, "[org.xulang.xucore]", "log")

            out_spawn = sess.send_cmd("spawn")
            must_contain(out_spawn, "[SCHED] Spawned dyn_worker tid=", "spawn")

            time.sleep(0.25)
            out_ps2 = sess.send_cmd("ps")
            must_contain(out_ps2, "dyn_worker", "ps2")
            m_dyn = re.search(r"dyn_worker=(\d+)", out_ps2)
            if not m_dyn or int(m_dyn.group(1)) <= 0:
                raise AssertionError(f"[ps2] Expected dyn_worker > 0, got:\n{out_ps2}")

            out_up1 = sess.send_cmd("uptime")
            m1 = re.search(r"PIT Ticks\s*:\s*(\d+)", out_info)
            m2 = re.search(r"Ticks=(\d+)", out_up1)
            if not m1 or not m2 or int(m2.group(1)) <= int(m1.group(1)):
                raise AssertionError(f"[uptime] Expected ticks to advance: {m1} -> {m2}")

            rc = sess.send_poweroff()
            if rc != 0:
                raise AssertionError(f"[poweroff] Expected QEMU exit code 0, got {rc}")

            with open(disk, "rb") as f:
                disk_after = f.read()
            if disk_after[512:536] != b"XU-OS-VIRTIO-BLK-DMA-OK!":
                raise AssertionError(
                    f"[disk] Expected VirtIO-Blk DMA write persisted at sector 1, got {disk_after[512:540]!r}"
                )

            persisted = subprocess.check_output([sys.executable, mkdisk, "--read", disk, "/tmp/persist.txt"])
            if persisted != b"XUFS-PERSIST-OK":
                raise AssertionError(f"[xufs] Expected /tmp/persist.txt == b'XUFS-PERSIST-OK', got {persisted!r}")

            guest_9p_out = os.path.join(hostshare_dir, "guest_out.txt")
            if not os.path.exists(guest_9p_out):
                raise AssertionError(f"[v9p] Expected {guest_9p_out} written by guest via 9P2000.L")
            with open(guest_9p_out, "rb") as gf:
                guest_9p_bytes = gf.read()
            if guest_9p_bytes != b"XUOS-9P-WRITE-OK":
                raise AssertionError(
                    f"[v9p] Expected guest_out.txt == b'XUOS-9P-WRITE-OK', got {guest_9p_bytes!r}"
                )

            print(sess.full_log)
            print(
                "VERIFICATION PASSED: All 60 kernel subsystems (incl. Apple XNU Mach IPC/OOL CoW, "
                "Darwin BSD kqueue/kevent64, Grand Central Dispatch 4-Band QoS & Dual-Core Workqueues, "
                "XNU 64-bit CommPage 0-Syscall RDTSC & Darwin sysctl, Apple IOKit IORegistry & IOSharedDataQueue, "
                "APFS Fletcher-64 & CoW Snapshots, Apple Code Signing SHA-256 & CS_KILL, Seatbelt MAC Sandbox, "
                "WKdm VM Page Compressor, launchd PID-1 Bootstrap, libnotify 0-Syscall CommPage, os_unfair_lock & os_log, "
                "XSAVE/XRSTOR 256-bit AVX/AVX2, CR4.UMIP+FSGSBASE+PKU/PKRU, "
                "Buddy+8-Class Slab+SMP SeqLock/WaitQueue, VirtIO-9P 9P2000.L, USB 3.0 xHCI HID Boot Keyboard, "
                "Ring 3 POSIX Pipe/dup2/uname/XuFS VFS, Kernel W^X+SMEP+SMAP, User mprotect+CoW #PF, Ring 3 POSIX Signals, "
                "PIE ASLR+Reloc, TSS IST1+Guard Page, Dual-Core SMP Scheduler & Pipe IPC, Real MSI-X IRQ, "
                "VirtIO-Net ARP/ICMP/DHCPv4/TCP, VirtIO-GPU 2D, PCIe NVMe+GPT+FAT32, PCIe SATA AHCI+ext2, "
                "VirtIO-PCI RNG, CMOS RTC, XuFS CRC32C/Unlink, Static-PIE RELRO, Mach-O __DATA_CONST, and User TLS) verified in QEMU!"
            )
            return 0
        finally:
            sess.close()


if __name__ == "__main__":
    sys.exit(main())
