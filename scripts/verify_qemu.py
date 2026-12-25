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

from verify_helpers import (
    must_match_regex,
    must_parse_hex,
    must_parse_int,
    must_parse_kv,
    must_pass,
    parse_kv_tokens,
    scaled_timeout,
)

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
                "virtio-tablet-pci",
                "-device",
                "qemu-xhci,id=xhci",
                "-device",
                "usb-kbd,bus=xhci.0",
                "-audiodev",
                "none,id=snd0",
                "-device",
                "AC97,audiodev=snd0",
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


def main() -> int:
    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    build_dir = os.path.join(root_dir, "build")
    xubrowser_xex = os.path.join(build_dir, "xubrowser.xex")
    env_wh = os.environ.get("WITH_HORIZON")
    with_horizon = (env_wh == "1") if (env_wh is not None and env_wh != "") else os.path.isfile(xubrowser_xex)
    kernel = os.path.join(build_dir, "os.elf")
    hello_elf = os.path.join(build_dir, "hello.elf")
    fault_elf = os.path.join(build_dir, "fault.elf")
    vfs_ipc_elf = os.path.join(build_dir, "vfs_ipc.elf")
    darwin_xnu_elf = os.path.join(build_dir, "darwin_xnu.elf")
    drvhost_c_elf = os.path.join(build_dir, "drvhost_c.elf")
    virtio_rng_drv_elf = os.path.join(build_dir, "virtio_rng_drv.elf")
    virtio_drvhost_elf = os.path.join(build_dir, "virtio_drvhost.elf")
    xucore_native_elf = os.path.join(build_dir, "xucore_native.elf")
    proccap_elf = os.path.join(build_dir, "proccap.elf")
    xucore_native_xex = os.path.join(build_dir, "xucore_native.xex")
    xuos_hosted_xex = os.path.join(build_dir, "xuos_hosted_app.xex")
    xubrowser_xex = os.path.join(build_dir, "xubrowser.xex")
    xuscope_xex = os.path.join(build_dir, "xuscope.xex")
    xuforge_xex = os.path.join(build_dir, "xuforge.xex")
    xuprompt_xex = os.path.join(build_dir, "xuprompt.xex")
    xufolio_xex = os.path.join(build_dir, "xufolio.xex")
    xuatelier_xex = os.path.join(build_dir, "xuatelier.xex")
    xuhallmark_xex = os.path.join(build_dir, "xuhallmark.xex")
    xuinstaller_xex = os.path.join(build_dir, "xuinstaller.xex")
    xudesktop_xex = os.path.join(build_dir, "xudesktop.xex")
    xudisplayd_xex = os.path.join(build_dir, "xudisplayd.xex")
    xuherald_xex = os.path.join(build_dir, "xuherald.xex")
    xulifecycled_xex = os.path.join(build_dir, "xulifecycled.xex")
    xupowerd_xex = os.path.join(build_dir, "xupowerd.xex")
    xuportald_xex = os.path.join(build_dir, "xuportald.xex")
    xuxunpd_xex = os.path.join(build_dir, "xuxunpd.xex")
    xupkgd_xex = os.path.join(build_dir, "xupkgd.xex")
    xunetd_xex = os.path.join(build_dir, "xunetd.xex")
    xuaudiod_xex = os.path.join(build_dir, "xuaudiod.xex")
    xusecagentd_xex = os.path.join(build_dir, "xusecagentd.xex")
    xukeychaind_xex = os.path.join(build_dir, "xukeychaind.xex")
    xumobile_xex = os.path.join(build_dir, "xumobile.xex")
    xuembedded_xex = os.path.join(build_dir, "xuembedded.xex")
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
    xuinstaller_manifest = os.path.join(root_dir, "apps", "installer", "manifest.xun")
    xudesktop_manifest = os.path.join(root_dir, "apps", "desktop", "manifest.xun")
    xudisplayd_manifest = os.path.join(root_dir, "services", "displayd", "manifest.xun")
    xuherald_manifest = os.path.join(root_dir, "services", "herald", "manifest.xun")
    xulifecycled_manifest = os.path.join(root_dir, "services", "lifecycled", "manifest.xun")
    xupowerd_manifest = os.path.join(root_dir, "services", "powerd", "manifest.xun")
    xuportald_manifest = os.path.join(root_dir, "services", "portald", "manifest.xun")
    xuxunpd_manifest = os.path.join(root_dir, "services", "xunpd", "manifest.xun")
    xupkgd_manifest = os.path.join(root_dir, "services", "pkgd", "manifest.xun")
    xunetd_manifest = os.path.join(root_dir, "services", "netd", "manifest.xun")
    xuaudiod_manifest = os.path.join(root_dir, "services", "audiod", "manifest.xun")
    xusecagentd_manifest = os.path.join(root_dir, "services", "secagentd", "manifest.xun")
    xukeychaind_manifest = os.path.join(root_dir, "services", "keychaind", "manifest.xun")
    xumobile_manifest = os.path.join(root_dir, "shells", "mobile", "manifest.xun")
    xuembedded_manifest = os.path.join(root_dir, "shells", "embedded", "manifest.xun")
    linux_app = os.path.join(build_dir, "linux_app")
    macos_app = os.path.join(build_dir, "macos_app")
    windows_app = os.path.join(build_dir, "windows_app.exe")
    libxucocoa_elf = os.path.join(build_dir, "libxucocoa.elf")
    libxuwin32_elf = os.path.join(build_dir, "libxuwin32.elf")
    cocoa_demo_macos = os.path.join(build_dir, "cocoa_demo_macos")
    win32_gui_demo = os.path.join(build_dir, "win32_gui_demo.exe")
    desktop_linux = os.path.join(build_dir, "desktop_linux")
    desktop_macos = os.path.join(build_dir, "desktop_macos")
    font_ttf = os.path.join(root_dir, "assets", "font.ttf")
    mono_ttf = os.path.join(root_dir, "assets", "mono.ttf")
    cjk_ttf = os.path.join(root_dir, "assets", "cjk.ttf")
    icons_ttf = os.path.join(root_dir, "assets", "icons.ttf")
    mkdisk = os.path.join(root_dir, "scripts", "mkdisk.py")
    mkfat32 = os.path.join(root_dir, "scripts", "mkfat32.py")
    mkext2 = os.path.join(root_dir, "scripts", "mkext2.py")
    req_paths = [
        kernel,
        hello_elf,
        fault_elf,
        vfs_ipc_elf,
        darwin_xnu_elf,
        drvhost_c_elf,
        virtio_rng_drv_elf,
        virtio_drvhost_elf,
        xucore_native_elf,
        proccap_elf,
        xucore_native_xex,
        xuos_hosted_xex,
        xuscope_xex,
        xuforge_xex,
        xuprompt_xex,
        xufolio_xex,
        xuatelier_xex,
        xuhallmark_xex,
        xuinstaller_xex,
        xudesktop_xex,
        xudisplayd_xex,
        xuherald_xex,
        xulifecycled_xex,
        xupowerd_xex,
        xuportald_xex,
        xuxunpd_xex,
        xupkgd_xex,
        xunetd_xex,
        xuaudiod_xex,
        xusecagentd_xex,
        xukeychaind_xex,
        xumobile_xex,
        xuembedded_xex,
        xunative_manifest,
        xuhosted_manifest,
        xuscope_manifest,
        xuforge_manifest,
        xuprompt_manifest,
        xufolio_manifest,
        xuatelier_manifest,
        xuhallmark_manifest,
        xuinstaller_manifest,
        xudesktop_manifest,
        xudisplayd_manifest,
        xuherald_manifest,
        xulifecycled_manifest,
        xupowerd_manifest,
        xuportald_manifest,
        xuxunpd_manifest,
        xupkgd_manifest,
        xunetd_manifest,
        xuaudiod_manifest,
        xusecagentd_manifest,
        xukeychaind_manifest,
        xumobile_manifest,
        xuembedded_manifest,
        linux_app,
        macos_app,
        windows_app,
        libxucocoa_elf,
        libxuwin32_elf,
        cocoa_demo_macos,
        win32_gui_demo,
        desktop_linux,
        desktop_macos,
        font_ttf,
        mono_ttf,
        cjk_ttf,
        icons_ttf,
    ]
    if with_horizon:
        req_paths.extend([xubrowser_xex, xubrowser_manifest])
    for p in req_paths:
        if not os.path.exists(p):
            print(f"Required build artifact not found: {p}", file=sys.stderr)
            return 1

    with tempfile.TemporaryDirectory(prefix="xuos_verify_") as tmp_rt:
        disk = os.path.join(tmp_rt, "disk.img")
        nvme_img = os.path.join(tmp_rt, "nvme.img")
        sata_img = os.path.join(tmp_rt, "sata.img")
        disk_args = [
            sys.executable,
            mkdisk,
            disk,
            f"/bin/hello.elf={hello_elf}",
            f"/bin/fault.elf={fault_elf}",
            f"/bin/vfs_ipc.elf={vfs_ipc_elf}",
            f"/bin/darwin_xnu.elf={darwin_xnu_elf}",
            f"/bin/drvhost_c.elf={drvhost_c_elf}",
            f"/bin/virtio_rng_drv.elf={virtio_rng_drv_elf}",
            f"/bin/virtio_drvhost.elf={virtio_drvhost_elf}",
            f"/bin/xucore_native.elf={xucore_native_elf}",
            f"/bin/proccap.elf={proccap_elf}",
            f"/bin/xucore_native.xex={xucore_native_xex}",
            f"/apps/XuNative.xapp/manifest.xun={xunative_manifest}",
            f"/apps/XuNative.xapp/bin/main-x64.xex={xucore_native_xex}",
            f"/apps/XuHosted.xapp/manifest.xun={xuhosted_manifest}",
            f"/apps/XuHosted.xapp/bin/main-x64.xex={xuos_hosted_xex}",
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
            f"/apps/XuInstaller.xapp/manifest.xun={xuinstaller_manifest}",
            f"/apps/XuInstaller.xapp/bin/main-x64.xex={xuinstaller_xex}",
            f"/apps/XuDesktop.xapp/manifest.xun={xudesktop_manifest}",
            f"/apps/XuDesktop.xapp/bin/main-x64.xex={xudesktop_xex}",
            f"/apps/XuDisplayD.xapp/manifest.xun={xudisplayd_manifest}",
            f"/apps/XuDisplayD.xapp/bin/main-x64.xex={xudisplayd_xex}",
            f"/apps/XuHerald.xapp/manifest.xun={xuherald_manifest}",
            f"/apps/XuHerald.xapp/bin/main-x64.xex={xuherald_xex}",
            f"/apps/XuLifecycleD.xapp/manifest.xun={xulifecycled_manifest}",
            f"/apps/XuLifecycleD.xapp/bin/main-x64.xex={xulifecycled_xex}",
            f"/apps/XuPowerD.xapp/manifest.xun={xupowerd_manifest}",
            f"/apps/XuPowerD.xapp/bin/main-x64.xex={xupowerd_xex}",
            f"/apps/XuPortalD.xapp/manifest.xun={xuportald_manifest}",
            f"/apps/XuPortalD.xapp/bin/main-x64.xex={xuportald_xex}",
            f"/apps/XuXunpD.xapp/manifest.xun={xuxunpd_manifest}",
            f"/apps/XuXunpD.xapp/bin/main-x64.xex={xuxunpd_xex}",
            f"/apps/XuPkgD.xapp/manifest.xun={xupkgd_manifest}",
            f"/apps/XuPkgD.xapp/bin/main-x64.xex={xupkgd_xex}",
            f"/apps/XuNetD.xapp/manifest.xun={xunetd_manifest}",
            f"/apps/XuNetD.xapp/bin/main-x64.xex={xunetd_xex}",
            f"/apps/XuAudioD.xapp/manifest.xun={xuaudiod_manifest}",
            f"/apps/XuAudioD.xapp/bin/main-x64.xex={xuaudiod_xex}",
            f"/apps/XuSecAgentD.xapp/manifest.xun={xusecagentd_manifest}",
            f"/apps/XuSecAgentD.xapp/bin/main-x64.xex={xusecagentd_xex}",
            f"/apps/XuKeychainD.xapp/manifest.xun={xukeychaind_manifest}",
            f"/apps/XuKeychainD.xapp/bin/main-x64.xex={xukeychaind_xex}",
            f"/apps/XuMobile.xapp/manifest.xun={xumobile_manifest}",
            f"/apps/XuMobile.xapp/bin/main-x64.xex={xumobile_xex}",
            f"/apps/XuEmbedded.xapp/manifest.xun={xuembedded_manifest}",
            f"/apps/XuEmbedded.xapp/bin/main-x64.xex={xuembedded_xex}",
            f"/bin/linux_app={linux_app}",
            f"/bin/macos_app={macos_app}",
            f"/bin/windows_app.exe={windows_app}",
            f"/lib/libxucocoa.elf={libxucocoa_elf}",
            f"/lib/libxuwin32.elf={libxuwin32_elf}",
            f"/bin/cocoa_demo_macos={cocoa_demo_macos}",
            f"/bin/win32_gui_demo.exe={win32_gui_demo}",
            f"/bin/desktop_linux={desktop_linux}",
            f"/bin/desktop_macos={desktop_macos}",
            f"/etc/font.ttf={font_ttf}",
            f"/etc/mono.ttf={mono_ttf}",
            f"/etc/cjk.ttf={cjk_ttf}",
            f"/etc/icons.ttf={icons_ttf}",
        ]
        if with_horizon:
            disk_args.extend(
                [
                    f"/apps/XuBrowser.xapp/manifest.xun={xubrowser_manifest}",
                    f"/apps/XuBrowser.xapp/bin/main-x64.xex={xubrowser_xex}",
                ]
            )
        subprocess.check_call(disk_args)
        subprocess.check_call([sys.executable, mkfat32, nvme_img])
        subprocess.check_call([sys.executable, mkext2, sata_img])

        hostshare_dir = os.path.join(tmp_rt, "hostshare")
        os.makedirs(hostshare_dir, exist_ok=True)
        seed_file = os.path.join(hostshare_dir, "hello_host.txt")
        with open(seed_file, "wb") as sf:
            sf.write(b"XUOS-9P2000L-HOST-SEED!\n")
        pipe_base = os.path.join(tmp_rt, "tcpecho")

        sess = QemuSession(kernel, disk, nvme_img, sata_img, hostshare_dir, pipe_base, timeout=scaled_timeout(60.0))
        try:
            boot_out = sess.read_until("xu-os> ")
            m_hdr = re.search(r"XUOS Kernel \(x86_64 Long Mode, (\w+)\)", boot_out)
            if not m_hdr or m_hdr.group(1) != "Freestanding":
                raise AssertionError(f"[boot] Missing freestanding banner in:\n{boot_out}")
            must_parse_int(boot_out, r"\[BOOT\] IDT \((\d+) vectors\)", "boot", eq_val=48)
            must_parse_int(boot_out, r"PIT (\d+) Hz initialized", "boot", eq_val=1000)
            must_parse_int(boot_out, r"\[BOOT\] PMM bitmap frame allocator initialized \((\d+) frames free\)", "boot", min_val=1000)
            cr3 = must_parse_hex(boot_out, r"\[BOOT\] VMM 4-level paging active, CR3=0x([0-9a-fA-F]+)", "boot", min_val=0x1000)
            if (cr3 & 0xFFF) != 0:
                raise AssertionError(f"[boot] CR3 not page-aligned: 0x{cr3:x}")
            must_parse_int(boot_out, r"\[BOOT\] GDT/TSS \((\d+)-bit\) & SYSCALL/SYSRET", "boot", eq_val=64)
            for boot_pat in (
                r"\[BOOT\] XuCore native kernel foundation \(RAII/VMO/Caps/",
                r"\[BOOT\] XNU (\d+)-bit CommPage & Darwin hybrid",
                r"\[BOOT\] Cooperative #core/task\.switch_context test PASSED",
                r"\[BOOT\] Enabling interrupts and starting preemptive scheduler",
            ):
                if not re.search(boot_pat, boot_out):
                    raise AssertionError(f"[boot] Missing expected boot stage {boot_pat!r}:\n{boot_out}")
            must_parse_int(boot_out, r"\[BOOT\] Framebuffer (\d+)x800x32", "boot", eq_val=1280)
            must_parse_int(boot_out, r"\[BOOT\] VirtIO-Blk PCI driver ready \((\d+) sectors\)", "boot", min_val=131072)
            must_parse_int(boot_out, r"\[BOOT\] XuFS mounted on VirtIO-Blk \((\d+) files\)\.", "boot", min_val=30)
            if "[SIM]" in boot_out:
                raise AssertionError(f"[boot] Unexpected '[SIM]' in boot output:\n{boot_out}")

            out_help = sess.send_cmd("help")
            if not re.search(r"\[SIM\]\s+diagnostic\s+device\s+models\s+seeded", out_help):
                raise AssertionError(f"[help] Expected lazy [SIM] seed marker:\n{out_help}")
            help_cmds = set(re.findall(r"(?m)^\s{2}([a-z0-9_]+)\s+-\s+.+$", out_help))
            if len(help_cmds) < 120:
                raise AssertionError(f"[help] Expected >=120 commands in help table, got {len(help_cmds)}")
            for cmd_name in (
                "info",
                "mem",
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
                "smpusertest",
                "proccaptest",
                "hwdrvtest",
                "sysdtest",
                "multidrvtest",
                "svcbustest",
                "comptest",
                "pkgtest",
                "p13test",
                "pid1test",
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
                "vgpu3dtest",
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
                "tls13test",
                "drvinfo",
                "drvctl",
                "surfinfo",
                "wintest",
                "launchctl",
                "log",
            ):
                if cmd_name not in help_cmds:
                    raise AssertionError(f"[help] Missing command {cmd_name!r} in help table:\n{out_help}")

            out_tls13 = sess.send_cmd("tls13test", timeout=scaled_timeout(60.0))
            must_parse_kv(
                out_tls13,
                "TLS13-WIRE",
                "tls13test",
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
                out_tls13,
                "TCP-WINDOW",
                "tls13test:tcp_window",
                eq={
                    "fast_retx": "OK",
                    "rto_backoff": "OK",
                    "rwnd_flow": "OK",
                    "ooo_4seg": "OK",
                },
                eq_ints={"tx_ring": 8, "leak": 0},
            )

            out_self = sess.send_cmd("selftest", timeout=scaled_timeout(240.0))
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
            if not re.search(r"CPU Vendor\s*:\s*\S+", out_info):
                raise AssertionError(f"[info] Missing CPU Vendor in:\n{out_info}")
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
            must_parse_hex(out_mem, r"\[VMM\]\s+kernel_pml4=0x([0-9a-fA-F]+)", "mem", min_val=0x1000)
            must_parse_int(out_mem, r"\[VMM\].*mapped_4k=(\d+)", "mem", min_val=1)
            must_parse_int(out_mem, r"\[VMM\].*kmmio_4k=(\d+)", "mem", min_val=512)
            must_parse_int(out_mem, r"\[HEAP\].*\bsize=(\d+)", "mem", min_val=1048576)
            must_parse_int(out_mem, r"\[HEAP\].*\bsegs=(\d+)", "mem", min_val=1)

            out_ps1 = sess.send_cmd("ps")
            ps1_rows = {name: (st, int(ticks)) for _, st, ticks, _, name in re.findall(r"(?m)^\s*(\d+)\s+(RUNNING|READY|SLEEP|DEAD)\s+(\d+)\s+(\d+)\s+(\S+)\s*$", out_ps1)}
            for task_name in ("shell", "idle", "worker_a", "worker_b"):
                if task_name not in ps1_rows:
                    raise AssertionError(f"[ps1] Missing task {task_name!r} in:\n{out_ps1}")

            out_vm = sess.send_cmd("vmtest")
            must_pass(out_vm, "VMM", "vmtest")

            out_heap = sess.send_cmd("heaptest")
            must_pass(out_heap, "HEAP", "heaptest")

            out_user = sess.send_cmd("usertest")
            must_parse_int(out_user, r"\[RING3\] Hello from CPL=(\d+) via syscall/sysret", "usertest", eq_val=3)
            must_parse_kv(out_user, "USER", "usertest", eq_ints={"exit": 42, "syscalls": 4, "rejected_kptr": 1})
            must_pass(out_user, "USER", "usertest")

            out_blk = sess.send_cmd("blktest")
            blk_secs = must_parse_int(out_blk, r"\[BLK\] VirtIO-PCI DMA RW OK sectors=(\d+)", "blktest", eq_val=131072)
            must_parse_int(out_blk, r"\((\d+) KiB\)", "blktest", eq_val=blk_secs // 2)
            must_pass(out_blk, "BLK", "blktest")

            out_ls = sess.send_cmd("ls")
            ls_paths = set(re.findall(r"(/[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)+)", out_ls))
            req_ls = {
                "/etc/motd", "/etc/locale.conf", "/bin/hello.elf", "/bin/fault.elf",
                "/bin/vfs_ipc.elf", "/bin/darwin_xnu.elf", "/bin/linux_app", "/bin/macos_app",
                "/bin/desktop_linux", "/bin/desktop_macos", "/etc/font.ttf", "/etc/mono.ttf",
                "/etc/cjk.ttf", "/etc/icons.ttf", "/tmp/persist.txt",
            }
            missing_ls = sorted(req_ls - ls_paths)
            if missing_ls:
                raise AssertionError(f"[ls] Missing paths {missing_ls} in:\n{out_ls}")

            out_cat = sess.send_cmd("cat")
            if not re.search(r"Welcome to Xu OS \(XuFS on VirtIO-Blk\)", out_cat):
                raise AssertionError(f"[cat] Unexpected motd output:\n{out_cat}")

            out_fs = sess.send_cmd("fstest")
            must_pass(out_fs, "FS", "fstest")

            out_elf = sess.send_cmd("elftest")
            must_parse_kv(out_elf, "RING3-XU", "elftest", eq_ints={"data": 4661}, min_ints={"motd_bytes": 30})
            must_parse_kv(out_elf, "ELF", "elftest", eq_ints={"exit": 42})
            must_pass(out_elf, "ELF", "elftest")

            out_pf = sess.send_cmd("pftest")
            must_parse_int(out_pf, r"\[USER EXCEPTION\] Contained Ring3 fault vec=(\d+)", "pftest", eq_val=14)
            must_parse_hex(out_pf, r"err=0x([0-9a-fA-F]+)", "pftest", min_val=1)
            if not re.search(r"\[PF\]\s+Demand paging \+ Ring3 #PF containment OK", out_pf):
                raise AssertionError(f"[pftest] Missing #PF containment line:\n{out_pf}")
            must_pass(out_pf, "PF", "pftest")

            out_lnx = sess.send_cmd("linuxtest")
            must_parse_kv(out_lnx, "GUEST-LINUX", "linuxtest", eq={"fs_rw": "OK", "container": "/linux/x64"}, eq_ints={"abi": 1, "sum": 89440, "map": 600}, min_ints={"motd": 30})
            if not re.search(r"\[LINUX-APP\].*ELF64 OK", out_lnx):
                raise AssertionError(f"[linuxtest] Missing [LINUX-APP] OK in:\n{out_lnx}")
            must_pass(out_lnx, "LINUX", "linuxtest")

            out_mac = sess.send_cmd("mactest")
            must_parse_kv(out_mac, "GUEST-MACOS", "mactest", eq={"fs_rw": "OK", "container": "/macos/x64"}, eq_ints={"abi": 0, "sum": 89440, "map": 600}, min_ints={"motd": 30})
            if not re.search(r"\[MACOS-APP\].*Mach-O OK", out_mac):
                raise AssertionError(f"[mactest] Missing [MACOS-APP] OK in:\n{out_mac}")
            must_pass(out_mac, "MACOS", "mactest")

            out_ui = sess.send_cmd("uitest")
            ui_abis = re.findall(r"\[UI-DESKTOP\] ABI=(\w+)", out_ui)
            if ui_abis != ["xuos", "linux", "macos"]:
                raise AssertionError(f"[uitest] Expected [UI-DESKTOP] ABIs ['xuos', 'linux', 'macos'], got {ui_abis}:\n{out_ui}")
            if not re.search(r"\[UI-DESKTOP\] ABI=xuos xdf_bytes=\d+ h1=\d+ h2=\d+ zcfb=1 ninp=1 nspawn=1 nloc=1 npwr=1 nxlist=1 nnet=1 ntel=1 OK", out_ui):
                raise AssertionError(f"[uitest] Missing xuos desktop capability vector:\n{out_ui}")
            ui_tags = ["XUSCOPE", "XUFORGE", "XUPROMPT", "XUFOLIO", "XUATELIER", "XUHALLMARK", "XUINSTALLER"]
            if with_horizon:
                ui_tags.insert(0, "XUBROWSER")
            else:
                must_parse_kv(out_ui, "XUBROWSER", "uitest:XUBROWSER", eq={"external": "absent"})
            for ui_tag in ui_tags:
                expected_eq = {"ABI": "xuos"}
                expected_ints = {"zcfb": 1, "ninp": 1, "nloc": 1, "npwr": 1, "nnet": 1, "ntel": 1, "nipc": 1}
                if ui_tag == "XUINSTALLER":
                    expected_ints = {"zcfb": 1, "ninp": 1, "nnet": 1, "nvfs": 1, "nipc": 1}
                elif ui_tag in ("XUBROWSER", "XUSCOPE", "XUFOLIO", "XUATELIER", "XUHALLMARK"):
                    expected_ints["nvfs"] = 1
                must_parse_kv(out_ui, ui_tag, f"uitest:{ui_tag}", eq=expected_eq, eq_ints=expected_ints, min_ints={"h1": 1})
            must_parse_kv(out_ui, "DESKTOP-COMP", "uitest:desktop_comp", eq={"work_area": "1280x708", "insets": "28/64", "snap_crc": "OK", "tamper_reject": "OK"})
            must_parse_kv(out_ui, "DISPLAYD", "uitest:displayd", eq={"ABI": "xuos", "wire": "OK", "snap_crc": "OK", "tamper_reject": "OK", "master": "OK", "fence": "OK", "vmo_blit": "OK", "alpha_blend": "OK"}, eq_ints={"proto": 1, "surfaces": 3, "hit_id": 3, "zcfb": 1}, min_ints={"dirty_px": 1, "h1": 1, "h2": 1})
            must_parse_kv(out_ui, "EMBEDDED-HMI", "uitest:embedded_hmi", eq={"ABI": "xuos", "scanout": "strip_dma", "panel": "480x320", "focus_wrap": "OK", "modal_trap": "OK"}, eq_ints={"strip_rows": 32, "sram_kib": 60, "zcfb": 1}, min_ints={"strips": 20, "h1": 1, "h2": 1})
            must_parse_kv(out_ui, "PROFILE-ISO", "uitest:profile_iso", eq={"desktop_deny_mobile": "OK"})
            if not re.search(r"\[UI-WIDGETS\].*Desktop.*OK", out_ui):
                raise AssertionError(f"[uitest] Missing [UI-WIDGETS] summary:\n{out_ui}")
            must_pass(out_ui, "UI", "uitest")

            out_sub = sess.send_cmd("subtest")
            must_parse_hex(out_sub, r"\[SUBSTRATE\].*lapic_ver=0x([0-9a-fA-F]+)", "subtest", min_val=0x10000)
            must_parse_int(out_sub, r"\[SUBSTRATE\].*apic_id=(\d+)", "subtest", min_val=0)
            must_pass(out_sub, "SUBSTRATE", "subtest")

            out_smp = sess.send_cmd("smptest")
            must_parse_kv(out_smp, "SMP", "smptest", min_ints={"cpus": 2, "lapic_timer": 1}, eq_ints={"lock": 40000, "ipi_cpu": 1})
            must_pass(out_smp, "SMP", "smptest")

            out_lspci = sess.send_cmd("lspci")
            pci_cnt = must_parse_int(out_lspci, r"\[PCI\] PCIe/PCI devices \((\d+)", "lspci", min_val=4) if re.search(r"\[PCI\] PCIe/PCI devices \((\d+)", out_lspci) else len(re.findall(r"vendor=0x[0-9a-fA-F]+ device=0x[0-9a-fA-F]+", out_lspci))
            if pci_cnt < 4:
                raise AssertionError(f"[lspci] Expected >=4 PCI devices, got {pci_cnt}:\n{out_lspci}")
            pci_devs = {(int(v, 16), int(d, 16)) for v, d in re.findall(r"vendor=0x([0-9a-fA-F]+) device=0x([0-9a-fA-F]+)", out_lspci)}
            if (0x1AF4, 0x1001) not in pci_devs:
                raise AssertionError(f"[lspci] Missing VirtIO-Blk (0x1af4:0x1001) in {pci_devs}")

            out_pci = sess.send_cmd("pcitest")
            must_parse_hex(out_pci, r"virtio_blk=0x([0-9a-fA-F]+):0x[0-9a-fA-F]+", "pcitest", eq_val=0x1AF4)
            must_parse_hex(out_pci, r"virtio_blk=0x[0-9a-fA-F]+:0x([0-9a-fA-F]+)", "pcitest", eq_val=0x1001)
            must_parse_int(out_pci, r"msix_entries=(\d+)", "pcitest", min_val=1)
            must_pass(out_pci, "PCI", "pcitest")

            out_tlb = sess.send_cmd("tlbtest")
            must_parse_kv(out_tlb, "SMP-TLB", "tlbtest", eq={"shootdown": "OK"}, min_ints={"ap_timer_ticks": 1})
            must_pass(out_tlb, "TLB-ACPI", "tlbtest")

            out_hpet = sess.send_cmd("hpettest")
            must_parse_kv(out_hpet, "SMP-HPET", "hpettest", min_ints={"period_fs": 1}, eq_ints={"ap_jobs": 8, "sum": 3600})
            must_pass(out_hpet, "HPET-FPU", "hpettest")

            out_pie = sess.send_cmd("pietest")
            if not re.search(r"\[HARDENING\] Linux Static-PIE.*User TLS OK", out_pie):
                raise AssertionError(f"[pietest] Missing [HARDENING] line:\n{out_pie}")
            must_pass(out_pie, "PIE-HARDENING", "pietest")

            out_bar = sess.send_cmd("barriertest")
            bar_kv = must_parse_kv(out_bar, "SMP-BARRIER", "barriertest", min_ints={"tsc_khz": 1000}, eq_ints={"rounds": 1000})
            if int(bar_kv["total_hits"]) != int(bar_kv["rounds"]) * 2:
                raise AssertionError(f"[barriertest] total_hits mismatch: {bar_kv}")
            must_pass(out_bar, "BARRIER-TSC", "barriertest")

            out_kwx = sess.send_cmd("kwxtest")
            must_parse_kv(
                out_kwx,
                "HARDEN-KWX",
                "kwxtest",
                eq={"text_rx": "OK", "rodata_rnx": "OK", "data_rwnx": "OK", "bss_rwnx": "OK", "kwin": "OK"},
                eq_ints={"cr0_wp": 1, "cr4_smep": 1},
                min_ints={"bt_depth": 3, "kwin_free_kib": 8192},
            )
            must_parse_hex(out_kwx, r"\[HARDEN-KWX\].*kbase=0x([0-9a-fA-F]+)", "kwxtest", eq_val=0x01200000)
            must_pass(out_kwx, "KWX", "kwxtest")

            out_smpsched = sess.send_cmd("smpschedtest")
            must_parse_kv(out_smpsched, "SMP-SCHED", "smpschedtest", min_ints={"cpus": 2}, eq_ints={"tasks": 4})
            must_pass(out_smpsched, "SMP-SCHED", "smpschedtest")

            out_smpuser = sess.send_cmd("smpusertest")
            must_parse_kv(
                out_smpuser,
                "SMP-USER",
                "smpusertest",
                eq={"ap_hw": "OK", "cr3_iso": "OK", "workers": "4/4"},
                eq_ints={"leak": 0},
                min_ints={"bsp_preempts": 1, "ap_preempts": 1, "bsp_syscalls": 20, "ap_syscalls": 20},
            )
            must_pass(out_smpuser, "SMP-USER", "smpusertest")

            out_proccap = sess.send_cmd("proccaptest")
            must_parse_kv(
                out_proccap,
                "PROCCAP",
                "proccaptest",
                eq_ints={"parent_exit": 0},
                min_ints={"syscalls": 20},
                eq={"obj_proc": "OK", "obj_vnode": "OK", "cap_delegate": "OK", "preempt_kill": "OK", "waitset_mux": "OK", "reclaim": "OK"},
            )
            must_pass(out_proccap, "PROCCAP", "proccaptest")

            out_msix = sess.send_cmd("msixtest")
            must_parse_hex(out_msix, r"\[MSIX\] vec=0x([0-9a-fA-F]+)", "msixtest", eq_val=0x50)
            must_pass(out_msix, "MSIX", "msixtest")

            out_net = sess.send_cmd("nettest")
            m_mac = re.search(r"\[NET\] virtio-net-pci mac=((?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2})", out_net)
            if not m_mac:
                raise AssertionError(f"[nettest] Missing valid MAC address in:\n{out_net}")
            must_parse_kv(out_net, "NET", "nettest", eq={"icmp_echo": "OK"})
            must_pass(out_net, "NET", "nettest")

            out_smap = sess.send_cmd("smaptest")
            must_parse_kv(out_smap, "SMAP", "smaptest", eq={"copy_user": "OK"}, eq_ints={"cr4_smap": 1, "fmask_ac": 1, "kptr_reject": 1})
            must_pass(out_smap, "SMAP", "smaptest")

            out_dhcp = sess.send_cmd("dhcptest")
            if not re.search(r"\[DHCP\] lease=\d+\.\d+\.\d+\.\d+\b", out_dhcp):
                raise AssertionError(f"[dhcptest] Missing valid IPv4 lease in:\n{out_dhcp}")
            must_parse_kv(out_dhcp, "DHCP", "dhcptest", eq={"gw": "10.0.2.2"})
            must_pass(out_dhcp, "DHCP", "dhcptest")

            out_fscrc = sess.send_cmd("fscrctest")
            must_parse_hex(out_fscrc, r"\[FS-CRC\] crc32c=0x([0-9a-fA-F]+)", "fscrctest", min_val=1)
            must_parse_kv(out_fscrc, "FS-CRC", "fscrctest", eq={"extents": "OK", "dual_sb": "OK", "pcache": "OK"})
            must_pass(out_fscrc, "FS-CRC", "fscrctest")

            out_ipc = sess.send_cmd("ipctest")
            must_parse_kv(out_ipc, "IPC", "ipctest", min_ints={"cpus": 2}, eq_ints={"pipe_bytes": 2048, "msgs": 256, "sem_ops": 256}, eq={"checksum": "OK"})
            must_pass(out_ipc, "IPC", "ipctest")

            out_cow = sess.send_cmd("cowtest")
            must_parse_kv(out_cow, "COW", "cowtest", eq={"refcnt": "2->1", "split": "OK", "sole_upgrade": "OK"}, eq_ints={"faults": 2})
            must_pass(out_cow, "COW", "cowtest")

            out_tcp = sess.send_cmd("tcptest")
            must_parse_kv(out_tcp, "TCP", "tcptest", eq={"peer": "10.0.2.100:8080", "handshake": "OK", "fin": "OK"}, eq_ints={"echo": 22})
            must_pass(out_tcp, "TCP", "tcptest")

            out_nvme = sess.send_cmd("nvmetest")
            must_parse_kv(out_nvme, "NVME-FAT32", "nvmetest", eq_ints={"blocks": 4096}, min_ints={"clusters": 1}, eq={"gpt": "OK", "fat32": "OK", "file": "HELLO.TXT", "rw": "OK"})
            must_pass(out_nvme, "NVME-FAT32", "nvmetest")

            out_ist = sess.send_cmd("isttest")
            must_parse_hex(out_ist, r"\[IST-GUARD\] tss_ist1=0x([0-9a-fA-F]+)", "isttest", min_val=0x1000)
            must_parse_kv(out_ist, "IST-GUARD", "isttest", eq_ints={"df_ist": 1, "nmi_ist": 1}, eq={"guard_page": "OK"})
            must_pass(out_ist, "IST-GUARD", "isttest")

            out_ucow = sess.send_cmd("ucowtest")
            must_parse_kv(out_ucow, "UCOW", "ucowtest", eq={"mprotect": "OK", "clone_refcnt": "2->1", "cow_split": "OK", "isolated": "OK", "reclaim": "OK"})
            must_pass(out_ucow, "UCOW", "ucowtest")

            out_ahci = sess.send_cmd("ahcitest")
            must_parse_hex(out_ahci, r"\[AHCI-EXT2\].*magic=0x([0-9a-fA-F]+)", "ahcitest", eq_val=0xEF53)
            must_parse_kv(out_ahci, "AHCI-EXT2", "ahcitest", eq_ints={"port": 0, "sectors": 2048, "bytes": 24}, eq={"file": "hello.txt", "rw": "OK"})
            must_pass(out_ahci, "AHCI-EXT2", "ahcitest")

            out_rng = sess.send_cmd("rngtest")
            must_parse_kv(out_rng, "RNG", "rngtest", eq_ints={"samples": 64}, min_ints={"distinct": 16}, eq={"seeded": "OK"})
            must_pass(out_rng, "RNG", "rngtest")

            out_rtc = sess.send_cmd("rtctest")
            if not re.search(r"\[RTC\] utc=\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\b", out_rtc):
                raise AssertionError(f"[rtctest] Missing formatted UTC timestamp in:\n{out_rtc}")
            must_parse_kv(out_rtc, "RTC", "rtctest", min_ints={"epoch": 1700000000}, eq={"clock_realtime": "OK"})
            must_pass(out_rtc, "RTC", "rtctest")

            out_sig = sess.send_cmd("sigtest")
            must_parse_kv(out_sig, "USIG", "sigtest", eq={"rt_sigaction": "OK", "mask": "OK", "siginfo": "OK", "fpu": "OK", "sigreturn": "OK", "regs_preserved": "OK"}, eq_ints={"deliver": 2})
            must_pass(out_sig, "USIG", "sigtest")

            out_aslr = sess.send_cmd("aslrtest")
            bias1 = must_parse_hex(out_aslr, r"bias1=0x([0-9a-fA-F]+)", "aslrtest", min_val=0x1000)
            bias2 = must_parse_hex(out_aslr, r"bias2=0x([0-9a-fA-F]+)", "aslrtest", min_val=0x1000)
            if bias1 == bias2:
                raise AssertionError(f"[aslrtest] Expected distinct ASLR biases, both 0x{bias1:x}")
            if not f"{bias1:x}".startswith("5555") or not f"{bias2:x}".startswith("5555"):
                raise AssertionError(f"[aslrtest] Expected 0x5555* user PIE prefix, got 0x{bias1:x} / 0x{bias2:x}")
            if (bias1 & 0xFFF) != 0 or (bias2 & 0xFFF) != 0:
                raise AssertionError(f"[aslrtest] Biases not page-aligned: 0x{bias1:x} / 0x{bias2:x}")
            must_parse_kv(out_aslr, "PIE-ASLR", "aslrtest", eq_ints={"bits": 20}, eq={"relro": "OK", "wx": "OK"})
            must_pass(out_aslr, "ASLR", "aslrtest")

            out_vgpu = sess.send_cmd("vgputest")
            m_disp = re.search(r"\[VGPU\] virtio-gpu-pci display=(\d+)x(\d+)", out_vgpu)
            if not m_disp or int(m_disp.group(1)) < 640 or int(m_disp.group(2)) < 480:
                raise AssertionError(f"[vgputest] Invalid display geometry in:\n{out_vgpu}")
            must_parse_kv(out_vgpu, "VGPU", "vgputest", eq={"res2d": "64x64", "flush": "OK"})
            must_pass(out_vgpu, "VGPU", "vgputest")

            out_vgpu3d = sess.send_cmd("vgpu3dtest")
            must_parse_kv(
                out_vgpu3d,
                "VGPU3D",
                "vgpu3dtest",
                eq={"backend": "sw-virgl", "bg": "0xFF102040", "tri": "0xFF7C7361"},
                eq_ints={"rc": 0},
                min_ints={"cmds": 4},
                require_keys=("hash",),
            )
            must_pass(out_vgpu3d, "VGPU3D", "vgpu3dtest")

            out_xhci = sess.send_cmd("xhcitest")
            must_parse_hex(out_xhci, r"\[XHCI\] ver=0x([0-9a-fA-F]+)", "xhcitest", min_val=0x0100)
            must_parse_kv(out_xhci, "XHCI", "xhcitest", min_ints={"ports": 1, "slot": 1}, eq={"noop": "OK"})
            must_pass(out_xhci, "XHCI", "xhcitest")

            out_xsave = sess.send_cmd("xsavetest")
            must_parse_hex(out_xsave, r"xcr0=0x([0-9a-fA-F]+)", "xsavetest", eq_val=0x7)
            must_parse_hex(out_xsave, r"ap_xcr0=0x([0-9a-fA-F]+)", "xsavetest", eq_val=0x7)
            must_parse_kv(out_xsave, "XSAVE-AVX", "xsavetest", eq_ints={"cr4_osxsave": 1}, min_ints={"area": 832}, eq={"ymm_hi128": "OK"})
            must_pass(out_xsave, "XSAVE-AVX", "xsavetest")

            out_umippku = sess.send_cmd("umippkutest")
            must_parse_kv(out_umippku, "UMIP-PKU", "umippkutest", eq_ints={"cr4_umip": 1}, eq={"fsgsbase": "OK", "pke_pkru_pf": "OK", "umip_gp": "OK"})
            must_pass(out_umippku, "UMIP-PKU", "umippkutest")

            out_slab = sess.send_cmd("slabtest")
            must_parse_kv(out_slab, "SLAB-BUDDY", "slabtest", eq={"buddy_orders": "0..6", "coalesce": "OK", "dblfree_guard": "OK", "waitq": "OK"}, eq_ints={"slab_classes": 8, "seqlock_smp": 512})
            must_pass(out_slab, "SLAB-BUDDY", "slabtest")

            out_v9p = sess.send_cmd("v9ptest")
            must_parse_kv(out_v9p, "V9P", "v9ptest", eq={"tag": "hostshare", "proto": "9P2000.L", "qid": "OK"}, eq_ints={"read": 24, "write": 16})
            must_pass(out_v9p, "V9P", "v9ptest")

            out_usbhid = sess.send_cmd("usbhidtest")
            must_parse_hex(out_usbhid, r"vid=0x([0-9a-fA-F]+)", "usbhidtest", eq_val=0x0627)
            must_parse_hex(out_usbhid, r"pid=0x([0-9a-fA-F]+)", "usbhidtest", eq_val=0x0001)
            must_parse_kv(out_usbhid, "USB-HID", "usbhidtest", eq={"class": "3:1:1"}, eq_ints={"cfg": 1})
            must_pass(out_usbhid, "USB-HID", "usbhidtest")

            out_upipe = sess.send_cmd("upipetest")
            must_parse_kv(out_upipe, "UVFS-PIPE", "upipetest", eq={"uname": "XuOS", "pipe_dup2": "OK", "xufs_rw_seek": "OK", "unlink": "OK"}, eq_ints={"fstat": 24, "exit": 0})
            must_pass(out_upipe, "UVFS-PIPE", "upipetest")

            out_sw_vers = sess.send_cmd("sw_vers")
            sw_kv = dict(re.findall(r"(?m)^([A-Za-z]+):\s+(.+?)\s*$", out_sw_vers))
            if "XuOS" not in sw_kv.get("ProductName", "") or not re.search(r"Darwin Kernel Version 24\.0\.0", sw_kv.get("KernelVersion", "")):
                raise AssertionError(f"[sw_vers] Unexpected headers {sw_kv} in:\n{out_sw_vers}")

            out_vm_stat = sess.send_cmd("vm_stat")
            must_parse_int(out_vm_stat, r"\(page size of (\d+) bytes\)", "vm_stat", eq_val=4096)
            must_parse_int(out_vm_stat, r"Pages stored in compressor \(WKdm\):\s*(\d+)\.", "vm_stat", min_val=1)
            must_parse_hex(out_vm_stat, r"CommPage shared RO VA:\s*0x([0-9a-fA-F]+)", "vm_stat", eq_val=0x7FFFFFE00000)

            out_ioreg = sess.send_cmd("ioreg")
            for ioreg_pat in (
                r"\+-o MacPro7,1 <class IOPlatformExpertDevice",
                r"\+-o VirtIOBlockStorage <class IOBlockStorageDriver",
            ):
                if not re.search(ioreg_pat, out_ioreg):
                    raise AssertionError(f"[ioreg] Missing node matching {ioreg_pat!r}:\n{out_ioreg}")

            out_sysctl = sess.send_cmd("sysctl")
            sysctl_kv = dict(re.findall(r"(?m)^([a-z0-9_.]+):\s+(.+?)\s*$", out_sysctl))
            if sysctl_kv.get("kern.ostype") != "Darwin" or sysctl_kv.get("hw.model") != "MacPro7,1":
                raise AssertionError(f"[sysctl] Unexpected Darwin sysctl map {sysctl_kv}")
            must_parse_int(out_sysctl, r"hw\.availcpu:\s*(\d+)", "sysctl", min_val=2)

            out_mach = sess.send_cmd("machtest")
            must_parse_kv(out_mach, "MACH", "machtest", eq={"ports": "R/S/SO", "rpc": "OK", "cow_split": "OK", "reclaim": "OK"}, eq_ints={"ool_cow_4k": 4})
            must_pass(out_mach, "MACH", "machtest")

            out_kq = sess.send_cmd("kqueuetest")
            must_parse_kv(out_kq, "KQUEUE", "kqueuetest", eq={"filters": "READ/WRITE/TIMER/USER", "kevent64": "OK", "oneshot": "OK"}, min_ints={"evts": 10})
            must_pass(out_kq, "KQUEUE", "kqueuetest")

            out_gcd = sess.send_cmd("gcdtest")
            must_parse_int(out_gcd, r"\[GCD-QOS\] cpus=(\d+)", "gcdtest", eq_val=2)
            must_parse_int(out_gcd, r"serial_fifo=(\d+)", "gcdtest", eq_val=32)
            apply_n = must_parse_int(out_gcd, r"apply=(\d+)", "gcdtest", eq_val=64)
            expected_gcd_sum = sum(k * k for k in range(1, apply_n + 1))
            must_parse_int(out_gcd, r"sum=(\d+)", "gcdtest", eq_val=expected_gcd_sum)
            must_parse_int(out_gcd, r"bsp=(\d+)", "gcdtest", min_val=1)
            must_parse_int(out_gcd, r"ap=(\d+)", "gcdtest", min_val=1)
            must_parse_kv(out_gcd, "GCD-QOS", "gcdtest", eq={"qos": "UI>IN>UT>BG", "group_notify": "OK"})
            must_pass(out_gcd, "GCD-QOS", "gcdtest")

            out_cp = sess.send_cmd("commpagetest")
            must_parse_hex(out_cp, r"\[COMMPAGE\] va=0x([0-9a-fA-F]+)", "commpagetest", eq_val=0x7FFFFFE00000)
            must_parse_kv(out_cp, "COMMPAGE", "commpagetest", eq_ints={"ver": 14}, min_ints={"tsc_khz": 1000}, eq={"rdtsc_0syscall": "OK", "ro_pf": "OK", "sysctl": "Darwin"})
            must_pass(out_cp, "COMMPAGE", "commpagetest")

            out_iokit = sess.send_cmd("iokittest")
            must_parse_kv(out_iokit, "IOKIT", "iokittest", eq={"plane": "IOService"}, min_ints={"nodes": 2}, eq_ints={"dataq_wrap": 24})
            must_pass(out_iokit, "IOKIT", "iokittest")

            out_apfs = sess.send_cmd("apfstest")
            must_parse_kv(out_apfs, "APFS", "apfstest", eq={"magic": "NXSB/APSB", "fletcher64": "OK", "snap_mount": "OK"}, min_ints={"xid": 1})
            must_pass(out_apfs, "APFS", "apfstest")

            out_cs = sess.send_cmd("codesigntest")
            must_parse_kv(out_cs, "CODESIGN", "codesigntest", eq={"magic": "0xfade0cc0/0xfade0c02", "sha256": "NIST_OK", "cs_hard_kill": "OK"}, eq_ints={"pages": 2})
            must_pass(out_cs, "CODESIGN", "codesigntest")

            out_sbx = sess.send_cmd("sandboxtest")
            must_parse_kv(out_sbx, "SANDBOX", "sandboxtest", eq={"policy": "Seatbelt", "tmp_w": "ALLOW", "sys_w": "EPERM", "pure_comp": "OK"}, eq_ints={"profiles": 3}, min_ints={"denials": 1})
            must_pass(out_sbx, "SANDBOX", "sandboxtest")

            out_vmc = sess.send_cmd("vmcomptest")
            raw_b = must_parse_int(out_vmc, r"\[VM-COMPRESS\] algo=WKdm raw=(\d+)B", "vmcomptest", eq_val=16384)
            cmp_b = must_parse_int(out_vmc, r"compressed=(\d+)B", "vmcomptest", min_val=1)
            if cmp_b >= raw_b:
                raise AssertionError(f"[vmcomptest] Expected compressed < raw ({cmp_b} >= {raw_b})")
            must_parse_kv(out_vmc, "VM-COMPRESS", "vmcomptest", eq_ints={"pages": 4}, eq={"roundtrip": "BIT_EXACT"})
            must_pass(out_vmc, "VM-COMPRESS", "vmcomptest")

            out_ld = sess.send_cmd("launchdtest")
            must_parse_kv(out_ld, "LAUNCHD", "launchdtest", eq_ints={"pid": 1, "bootstrap_svcs": 7}, eq={"windowserver": "OK", "ondemand_activate": "OK"})
            must_pass(out_ld, "LAUNCHD", "launchdtest")

            out_ntf = sess.send_cmd("notifytest")
            must_parse_hex(out_ntf, r"\[NOTIFY\] shm_va=0x([0-9a-fA-F]+)", "notifytest", eq_val=0x7FFFFFE00200)
            must_parse_hex(out_ntf, r"state64=0x([0-9a-fA-F]+)", "notifytest", eq_val=0xDA2C0001)
            must_parse_kv(out_ntf, "NOTIFY", "notifytest", eq={"check_0syscall": "OK", "kqueue_push": "OK"})
            must_pass(out_ntf, "NOTIFY", "notifytest")

            out_oslog = sess.send_cmd("oslogtest")
            q_from = must_parse_int(out_oslog, r"qos_boost=(\d+)->\d+", "oslogtest", eq_val=9)
            q_to = must_parse_int(out_oslog, r"qos_boost=\d+->(\d+)", "oslogtest", eq_val=33)
            if q_to <= q_from:
                raise AssertionError(f"[oslogtest] Expected qos boost > base ({q_to} <= {q_from})")
            must_parse_kv(out_oslog, "OSLOG-ULOCK", "oslogtest", eq_ints={"unfair_lock_smp": 2500}, eq={"owner_guard": "OK"})
            must_pass(out_oslog, "OSLOG-ULOCK", "oslogtest")

            out_xucore = sess.send_cmd("xucoretest")
            must_parse_kv(out_xucore, "XUCORE", "xucoretest", eq={"raii_frames": "OK", "vmo_cow": "OK", "addrspace": "OK", "caps": "OK", "chan_vmo": "OK", "waitset": "OK", "err_bridge": "OK", "reclaim": "OK"})
            must_pass(out_xucore, "XUCORE", "xucoretest")

            out_xupm = sess.send_cmd("xupmtest")
            must_parse_kv(out_xupm, "XUCORE-PM", "xupmtest", eq_ints={"procs": 3}, eq={"personalities": "XU/LNX/WIN", "prio": "UI>NORM>BG", "chan_wake": "OK", "sleep_wake": "OK", "reclaim": "OK"})
            must_pass(out_xupm, "XUCORE-PM", "xupmtest")

            out_xusys = sess.send_cmd("xusystest")
            must_parse_kv(out_xusys, "XUCORE-SYS", "xusystest", eq={"ring3_native": "OK", "vmo_vmar": "OK", "cap_deny": "OK", "chan_vmo": "OK", "waitset": "OK", "reclaim": "OK"})
            must_pass(out_xusys, "XUCORE-SYS", "xusystest")

            out_xex = sess.send_cmd("xextest")
            must_parse_kv(
                out_xex,
                "XEX",
                "xextest",
                eq={
                    "run_xex": "OK",
                    "startinfo": "OK",
                    "aslr": "OK",
                    "sha256_tamper_deny": "OK",
                    "ed25519_sig_deny": "OK",
                    "unsigned_sys_deny": "OK",
                    "wx_deny": "OK",
                    "reclaim": "OK",
                },
            )
            must_pass(out_xex, "XEX", "xextest")

            out_xapp = sess.send_cmd("xapptest")
            must_parse_kv(out_xapp, "XAPP", "xapptest", eq={"manifest": "OK", "boot_chan": "OK", "cap_grant": "OK", "cap_ro_enforce": "OK", "cap_policy_deny": "OK", "reclaim": "OK"})
            must_pass(out_xapp, "XAPP", "xapptest")

            out_xapph = sess.send_cmd("xapphostedtest")
            vlen = must_parse_int(out_xapph, r"vec_len=(\d+)", "xapphostedtest", eq_val=100)
            must_parse_int(out_xapph, r"sum=(\d+)", "xapphostedtest", eq_val=vlen * (vlen + 1) // 2)
            must_parse_int(out_xapph, r"motd=(\d+)", "xapphostedtest", min_val=30)
            must_parse_kv(out_xapph, "XAPP-HOSTED", "xapphostedtest", eq={"xuos_runtime_core": "OK", "vmo_heap": "OK", "debug_write": "OK", "unified_launch": "OK", "reclaim": "OK"})
            must_pass(out_xapph, "XAPP-HOSTED", "xapphostedtest")

            out_xuarch = sess.send_cmd("xuarchtest")
            must_parse_kv(out_xuarch, "XUARCH", "xuarchtest", eq={"pcp_mag": "OK", "tlb_batch_20p": "1_IPI", "radix_vmo": "OK", "cap_xfer": "OK", "waitset_push": "OK", "xuring_zc": "OK", "reclaim": "OK"}, min_ints={"pcid": 0})
            must_pass(out_xuarch, "XUARCH", "xuarchtest")

            out_xuio = sess.send_cmd("xuiotest")
            must_parse_kv(out_xuio, "XUIO", "xuiotest", eq={"asid_gen": "OK", "fb_vmo_1000p": "OK", "ring_blk_zc": "OK", "ring_vfs_zc": "OK", "ring_tcp_zc": "OK", "desktop_ring": "OK", "reclaim": "OK"})
            must_pass(out_xuio, "XUIO", "xuiotest")

            out_xupoll = sess.send_cmd("xupolltest")
            must_parse_kv(out_xupoll, "XUPOLL", "xupolltest", eq={"sqpoll_ap": "OK", "waitset_ring": "OK", "msix50_irq_push": "OK", "irq_cap_sandbox": "OK", "mpu_cap_dom": "OK", "reclaim": "OK"})
            must_pass(out_xupoll, "XUPOLL", "xupolltest")

            out_xufast = sess.send_cmd("xufasttest")
            must_parse_kv(out_xufast, "XUFAST", "xufasttest", eq={"emit": "SSE2+RDTSC+DIRECT", "clk_1000": "0_sys", "reclaim": "OK"}, eq_ints={"syscalls": 0})
            must_pass(out_xufast, "XUFAST", "xufasttest")

            xuv_part1 = [
                (7, {"zero_sys": "OK", "avx2_ymm": "256b", "xex_sha256": "OK", "reclaim": "OK"}, {"sqpoll_cqe": 1, "vfs_w": 1}, {"sqpoll_fibers": 4}),
                (8, {"sqpoll_tcp": "22B", "boot_ipc": "PONG", "vmo_atten": "OK", "sqpoll_cap_deny": "OK", "reclaim": "OK"}, {"sqpoll_cqe": 1}, {}),
                (9, {"tcp_pool_4x": "OK", "vmo_view_0sys": "OK", "vmo_cow_split": "OK", "ring_vmo_zc": "OK", "reclaim": "OK"}, {"sqpoll_cqe": 1}, {}),
                (10, {"tcp_listen_srv": "OK", "shm_ring_0sys": "OK", "sqe_io_link": "OK", "reclaim": "OK"}, {"sqpoll_cqe": 1}, {}),
                (11, {"eventset_0sys": "OK", "http_keepalive": "OK", "sendfile_vmo_zc": "OK", "xunp_crc16": "OK", "reclaim": "OK"}, {"sqpoll_cqe": 1}, {}),
                (12, {"udp_0sys": "OK", "fileserver_zc": "OK", "eventset_udp_tcp": "OK", "xunp_mux": "OK", "reclaim": "OK"}, {"sqpoll_cqe": 1}, {}),
                (13, {"dns_2tier_0sys": "OK", "websocket_rfc6455": "OK", "writev_hardlink_zc": "OK", "xunp_tls_ctrl": "OK", "reclaim": "OK"}, {"sqpoll_cqe": 1}, {}),
                (14, {"fixed_vmo_0lock": "OK", "ws_avx2_deflate": "OK", "ws_writev_1sqe": "OK", "xunp_wifi_ble_ota": "OK", "reclaim": "OK"}, {"fixed_hits": 1, "sqpoll_cqe": 1}, {}),
                (15, {"vfs_meta_0sys": "OK", "avx2_find_any3": "OK", "xunp_22op_pmp": "OK", "reclaim": "OK"}, {"fixed_hits": 1, "sqpoll_cqe": 1}, {}),
                (16, {"sqpoll_timer_0sys": "OK", "sse42_crc32c": "OK", "avx2_json_scan": "OK", "reclaim": "OK"}, {"timer_fires": 1, "fixed_hits": 1, "sqpoll_cqe": 1}, {}),
                (17, {"timer_cancel_0sys": "OK", "linked_deadline": "OK", "avx2_hex_256b": "OK", "reclaim": "OK"}, {"timer_cancels": 1, "fixed_hits": 1, "sqpoll_cqe": 1}, {}),
                (18, {"cap_ctl_0sys": "OK", "batch_close_guard": "OK", "avx2_b64_256b": "OK", "reclaim": "OK"}, {"cap_ops": 1, "fixed_hits": 1, "sqpoll_cqe": 1}, {}),
                (19, {"vmo_create_0sys": "OK", "console_ring_0sys": "OK", "avx2_adler32_utf8": "OK", "reclaim": "OK"}, {"console_bytes": 1, "cap_ops": 1, "sqpoll_cqe": 1}, {}),
                (20, {"prewarm_0sys": "OK", "si_v2": "304B", "avx2_xxh64_swar32": "OK", "reclaim": "OK"}, {"cap_ops": 1, "sqpoll_cqe": 1}, {}),
                (21, {"vmar_arena_0sys": "OK", "ctl": "64B@2112", "avx2_chacha20_aead": "OK", "reclaim": "OK"}, {"cap_ops": 1, "sqpoll_cqe": 1}, {}),
                (22, {"vfs_rw_0sys": "OK", "poly1305_mul128": "OK", "sha256_hw": "OK", "reclaim": "OK"}, {"fixed_hits": 1, "sqpoll_cqe": 1}, {}),
                (23, {"vmar_0sys": "OK", "blake2b_avx2": "OK", "blake3_simd": "OK", "reclaim": "OK"}, {"moved_ptes": 1, "sqpoll_cqe": 1}, {}),
                (24, {"zero_syscall_lifecycle": "OK", "vmo_map_0sys": "OK", "sha512_x64": "OK", "x25519_mulq": "OK", "reclaim": "OK"}, {"exit_ipi": 1, "sqpoll_cqe": 1}, {"syscalls": 0}),
                (25, {"stream_vfs_0sys": "OK", "dir_rename_0sys": "OK", "sleep_0sys": "OK", "ed25519_mulq": "OK", "reclaim": "OK"}, {"exit_ipi": 1, "vfs_writes": 1, "sqpoll_cqe": 1}, {"syscalls": 0}),
                (26, {"cwd_pipe_0sys": "OK", "dir_dup_trunc_0sys": "OK", "aes_gcm_pclmul": "OK", "reclaim": "OK"}, {"exit_ipi": 1, "vfs_writes": 1, "sqpoll_cqe": 1}, {"syscalls": 0}),
                (27, {"unix_symlink_0sys": "OK", "eventset32_ppoll": "OK", "sha3_keccak_x64": "OK", "reclaim": "OK"}, {"exit_ipi": 1, "vfs_writes": 1, "sqpoll_cqe": 1}, {"syscalls": 0}),
                (28, {"mmap_ffi_fsnotify_0sys": "OK", "mlkem_fips203": "OK", "reclaim": "OK"}, {"exit_ipi": 1, "vfs_writes": 1, "sqpoll_cqe": 1}, {"syscalls": 0}),
            ]
            for ver, eq_kv, min_ints, eq_ints in xuv_part1:
                out_xuv = sess.send_cmd(f"xuv{ver}test")
                kv = must_parse_kv(out_xuv, f"XUV{ver}", f"xuv{ver}test", eq=eq_kv, min_ints=min_ints, eq_ints=eq_ints)
                if ver == 23 and int(kv.get("syscalls", "99")) > 1:
                    raise AssertionError(f"[xuv23test] Expected <=1 syscalls, got {kv}")
                must_pass(out_xuv, f"XUV{ver}", f"xuv{ver}test")

            out_drv = sess.send_cmd("drvinfo")
            drv_min_ints = {
                "active": 1, "dma_rings": 1, "irq_routes": 1, "pwr_domains": 1,
                "match_rules": 1, "apertures": 1, "dma_timelines": 1, "iommu_domains": 1,
                "msix_groups": 1, "suspend_snaps": 1, "dirty_bitmaps": 1, "qos_policies": 1,
                "thermal_stage": 0, "clk_gates": 1, "fw_ab_pairs": 1, "opp_domains": 1,
                "pmu_overflows": 0, "cxl_devs": 1, "ufshci_ctrls": 1, "zns_ns": 1,
                "vfs_dax": 1, "vsock": 1, "viommu": 1, "pmem": 1, "vsnd": 1, "vgpio": 1, "vi2c": 1,
            }
            must_parse_kv(out_drv, "DRV", "drvinfo", eq={"selftest": "OK"}, min_ints=drv_min_ints)
            must_parse_kv(out_drv, "DRV-MGR", "drvinfo", min_ints={"tree_nodes": 10, "hosts": 2})

            out_dt = sess.send_cmd("drvctl tree")
            must_parse_int(out_dt, r"\[DRVCTL-TREE\] count=(\d+)", "drvctl tree", min_val=10)
            dt_devs = set(re.findall(r"(?m)^\s+#\d+\s+p=\d+\s+(\S+)\s+bus=", out_dt))
            for tok in ("x86_64-pc", "pci-host-bridge", "virtio-blk-pci", "nvme-pcie", "ahci-sata", "virtio-net-pci"):
                if tok not in dt_devs:
                    raise AssertionError(f"[drvctl tree] Missing node {tok!r} in {dt_devs}")

            out_dc = sess.send_cmd("drvctl classes")
            dc_names = set(re.findall(r"(?m)^\s+(?:blk|net|disp|inp|rng|chr)\[\d+\]\s+(\S+)", out_dc))
            for tok in ("vda", "nvme0n1", "sda", "eth0", "hwrng0", "ttyS0"):
                if tok not in dc_names:
                    raise AssertionError(f"[drvctl classes] Missing class dev {tok!r} in {dc_names}")

            out_di = sess.send_cmd("drvctl irqs")
            must_parse_int(out_di, r"\[DRVCTL-IRQS\] count=(\d+)", "drvctl irqs", min_val=3)
            di_vecs = {int(v) for v in re.findall(r"\bvec=(\d+)\b", out_di)}
            for vec in (33, 36, 44):
                if vec not in di_vecs:
                    raise AssertionError(f"[drvctl irqs] Missing IRQ vec={vec} in {di_vecs}")

            out_dh = sess.send_cmd("drvctl hosts")
            must_parse_int(out_dh, r"\[DRVCTL-HOSTS\] count=(\d+)", "drvctl hosts", min_val=2)
            dh_hosts = set(re.findall(r"(?m)^\s+#\d+\s+(\S+)\s+dev=", out_dh))
            for tok in ("host-vblk0", "host-vnet0"):
                if tok not in dh_hosts:
                    raise AssertionError(f"[drvctl hosts] Missing host {tok!r} in {dh_hosts}")

            out_dtest = sess.send_cmd("drvctl test")
            must_pass(out_dtest, "DRVCTL", "drvctl test")

            out_sysd = sess.send_cmd("sysdtest")
            must_parse_kv(out_sysd, "HERALD", "sysdtest:herald", eq={"ABI": "xuos", "profile": "desktop", "cycle_reject": "OK", "backoff": "100/200/400", "budget_stop": "OK", "wire": "OK"}, eq_ints={"proto": 1, "started": 5, "skipped": 2})
            must_parse_kv(out_sysd, "LIFECYCLED", "sysdtest:lifecycled", eq={"ABI": "xuos", "profile": "desktop", "mode": "advisory", "pinned_safe": "OK", "audio_kept": "OK", "emb_static": "OK"}, eq_ints={"frozen": 0, "evicted": 0}, min_ints={"xapps": 10, "free_kib": 1})
            must_parse_kv(out_sysd, "POWERD", "sysdtest:powerd", eq={"ABI": "xuos", "profile": "desktop", "cap_power": "OK", "wl_block": "OK", "sleep": "s3", "emb_sleep": "wfi_retention"}, eq_ints={"opp_nom": 3200, "opp_therm": 1800})
            must_parse_kv(out_sysd, "PORTALD", "sysdtest:portald", eq={"ABI": "xuos", "profile": "desktop", "grant": "session", "vnode_ro_read": "OK", "write_deny": "OK", "re_dup_deny": "OK", "etc_rw_deny": "OK", "chan_xfer": "OK", "bg_cam_deny": "OK", "emb_static": "OK"})
            must_parse_kv(out_sysd, "SYSD", "sysdtest", eq={"daemons": "4/4", "profile": "desktop"}, eq_ints={"leak": 0})
            must_pass(out_sysd, "SYSD", "sysdtest")

            out_svcbus = sess.send_cmd("svcbustest", timeout=scaled_timeout(45))
            must_parse_kv(
                out_svcbus,
                "HERALD-CLUSTER",
                "svcbustest:cluster",
                eq={
                    "ABI": "xuos",
                    "profile": "desktop",
                    "daemons": "5/5",
                    "acl_deny": "OK",
                    "rpc_power": "OK",
                    "rpc_portal": "OK",
                    "rpc_lifecycle": "OK",
                    "rpc_display": "OK",
                    "rpc_xunp": "OK",
                    "crash_sig": "OK",
                    "auto_unreg": "OK",
                    "restart_pid_new": "OK",
                    "post_restart_rpc": "OK",
                    "shutdown": "OK",
                },
                eq_ints={"distinct_pids": 5},
            )
            must_parse_kv(
                out_svcbus,
                "SVCBUS",
                "svcbustest",
                eq={
                    "ktest": "OK",
                    "cluster": "OK",
                    "daemons": "5/5",
                    "restart": "OK",
                },
                eq_ints={"leak": 0, "rc": 0},
                min_ints={"syscalls": 20},
            )
            must_pass(out_svcbus, "SVCBUS", "svcbustest")

            out_comp = sess.send_cmd("comptest")
            must_parse_kv(
                out_comp,
                "COMP-LIVE",
                "comptest:live",
                eq={
                    "ABI": "xuos",
                    "profile": "desktop",
                    "clients": "2/2",
                    "master": "OK",
                    "direct_fb_deny": "OK",
                    "vmo_ro": "OK",
                    "fence_ro_deny": "OK",
                    "crash_abort": "OK",
                    "master_release": "OK",
                    "dirty_clip": "OK",
                    "cursor_plane": "OK",
                    "alpha_blend": "OK",
                },
                eq_ints={"distinct_pids": 3},
                min_ints={"presents": 4},
            )
            must_parse_kv(
                out_comp,
                "COMPTEST",
                "comptest",
                eq={
                    "ktest": "OK",
                    "live": "OK",
                    "hw_fb": "OK",
                    "z_order": "OK",
                    "master_free": "OK",
                },
                eq_ints={"leak": 0, "rc": 0},
                min_ints={"presents": 4},
            )
            must_pass(out_comp, "COMPTEST", "comptest")

            out_pkg = sess.send_cmd("pkgtest")
            must_parse_kv(
                out_pkg,
                "PKGD",
                "pkgtest:smoke",
                eq={
                    "id": "org.xulang.pkgd",
                    "sha256": "ok",
                    "sig": "ok",
                    "ed25519": "ok",
                    "mldsa65": "ok",
                    "key_rot": "ok",
                    "app_aead": "ok",
                    "vfs_cap": "ok",
                    "crash_cap": "ok",
                    "anti_rollback": "ok",
                },
            )
            must_parse_kv(
                out_pkg,
                "PKG-LIVE",
                "pkgtest:live",
                eq={
                    "install": "ok",
                    "tamper_reject": "ok",
                    "ed25519": "ok",
                    "mldsa65": "ok",
                    "key_rot": "ok",
                    "crl_reject": "ok",
                    "anti_rollback": "ok",
                    "app_aead": "ok",
                    "appdata_persist": "ok",
                    "dump_cap_deny": "ok",
                    "remove": "ok",
                },
                eq_ints={"crash_vec": 14, "crash_addr": 0xDEAD, "rc": 0},
            )
            must_parse_kv(
                out_pkg,
                "PKGTEST",
                "pkgtest",
                eq={
                    "ktest": "OK",
                    "smoke": "OK",
                    "live": "OK",
                },
                eq_ints={"leak": 0, "rc": 0},
                min_ints={"syscalls": 20},
            )
            must_pass(out_pkg, "PKGTEST", "pkgtest")

            out_netd = sess.send_cmd("netdtest")
            must_parse_kv(
                out_netd,
                "NETD",
                "netdtest:smoke",
                eq={
                    "ABI": "xuos",
                    "profile": "desktop",
                    "backend": "virtio-pci",
                    "arp": "OK",
                    "icmp": "OK",
                    "dhcp": "OK",
                    "dns": "OK",
                    "tcp_xunp": "OK",
                    "udp_xunp": "OK",
                    "sec_xunp": "OK",
                    "ipv6_ndp": "OK",
                    "tcpv6_xunp": "OK",
                    "sec_v6": "OK",
                    "tls13": "OK",
                    "ro_vmo": "OK",
                    "tamper_reject": "OK",
                    "master": "OK",
                },
                min_ints={"tx": 4, "rx": 4},
            )
            must_parse_kv(
                out_netd,
                "NET-LIVE",
                "netdtest:live",
                eq={
                    "ABI": "xuos",
                    "profile": "desktop",
                    "master": "OK",
                    "acl_deny": "OK",
                    "bypass_deny": "OK",
                    "raw_deny": "OK",
                    "arp_icmp": "OK",
                    "dhcp": "OK",
                    "dns": "OK",
                    "tcp_xunp": "OK",
                    "udp_xunp": "OK",
                    "sec_xunp": "OK",
                    "ipv6_ndp": "OK",
                    "tcpv6_xunp": "OK",
                    "sec_v6": "OK",
                    "tls13": "OK",
                    "zc_vmo": "OK",
                    "tamper_reject": "OK",
                    "crash_reclaim": "OK",
                    "restart": "OK",
                },
                eq_ints={"distinct_pids": 3, "rc": 0},
                min_ints={"tx": 4, "rx": 4},
            )
            must_parse_kv(
                out_netd,
                "NETDTEST",
                "netdtest",
                eq={
                    "ktest": "OK",
                    "smoke": "OK",
                    "live": "OK",
                },
                eq_ints={"leak": 0, "rc": 0},
                min_ints={"syscalls": 20},
            )
            must_pass(out_netd, "NETDTEST", "netdtest")

            out_inp = sess.send_cmd("inputtest")
            must_parse_kv(
                out_inp,
                "INPUT-SESSION",
                "inputtest",
                eq={
                    "ABI": "xuos",
                    "profile": "desktop",
                    "master": "OK",
                    "hid_deny": "OK",
                    "z_focus": "OK",
                    "touch_route": "OK",
                    "enc_mac": "OK",
                    "tamper_reject": "OK",
                    "key_iso": "OK",
                    "crash_respawn": "OK",
                    "master_release": "OK",
                },
                eq_ints={"distinct_pids": 4, "rc": 0},
                min_ints={"routed": 20, "kbd": 16, "denied": 6},
            )
            must_parse_kv(
                out_inp,
                "INPUTTEST",
                "inputtest",
                eq={"ktest": "OK", "live": "OK"},
                eq_ints={"leak": 0},
                min_ints={"syscalls": 20},
            )
            must_pass(out_inp, "INPUTTEST", "inputtest")

            out_audio = sess.send_cmd("audiotest")
            must_parse_kv(
                out_audio,
                "AUDIOD",
                "audiotest:smoke",
                eq={
                    "ABI": "xuos",
                    "profile": "desktop",
                    "backend": "ac97",
                    "mixer": "OK",
                    "crc_tamper": "OK",
                    "master": "OK",
                    "hw_pcm": "OK",
                    "stream_ctl": "OK",
                    "ring_pan": "OK",
                    "release": "OK",
                },
            )
            must_parse_kv(
                out_audio,
                "AUDIO-LIVE",
                "audiotest:live",
                eq={
                    "ABI": "xuos",
                    "profile": "desktop",
                    "backend": "ac97",
                    "master": "OK",
                    "bypass_deny": "OK",
                    "ro_vmo": "OK",
                    "vol_ctl": "OK",
                    "sat_mix": "OK",
                    "hw_hash": "OK",
                    "stream_ctl": "OK",
                    "ring_pan": "OK",
                    "master_release": "OK",
                },
                eq_ints={"distinct_pids": 3, "rc": 0},
                min_ints={"writes": 1, "bytes": 256, "denied": 4},
            )
            must_parse_kv(
                out_audio,
                "AUDIOTEST",
                "audiotest",
                eq={"ktest": "OK", "smoke": "OK", "live": "OK"},
                eq_ints={"leak": 0},
                min_ints={"syscalls": 20},
            )
            must_pass(out_audio, "AUDIOTEST", "audiotest")

            out_p13 = sess.send_cmd("p13test")
            must_parse_kv(
                out_p13,
                "P13-SCALE",
                "p13test",
                eq={"cow_split": "OK", "xufs_wal": "OK", "xufs_ind_ext": "OK", "xufs_cow_clone": "OK", "xufs_fscrypt": "OK", "xufs_dir_v4": "OK"},
                eq_ints={
                    "hts": 40,
                    "slots": 48,
                    "vmo_l1_pages": 3072,
                    "vmo_l2_pages": 8200,
                    "xufs_large_bytes": 2621440,
                    "pmm_max_frames": 1048576,
                    "smp_max_cpus": 64,
                    "leak": 0,
                },
            )
            must_pass(out_p13, "P13TEST", "p13test")

            out_pid1 = sess.send_cmd("pid1test", timeout=scaled_timeout(120.0))
            must_parse_kv(
                out_pid1,
                "PID1-FULL",
                "pid1test:herald",
                eq={
                    "ABI": "xuos",
                    "profile": "desktop",
                    "comp_client": "OK",
                    "chacha_input": "OK",
                    "keychain": "OK",
                    "secagent": "OK",
                    "pq_attest": "OK",
                    "pwr_gov": "OK",
                    "jetsam_coord": "OK",
                    "respawn": "OK",
                    "master_release": "OK",
                },
                eq_ints={"daemons": 10, "distinct_pids": 10, "masters": 4, "rc": 0},
            )
            must_parse_kv(
                out_pid1,
                "PID1TEST",
                "pid1test",
                eq={"live": "OK", "reclaim": "OK"},
                eq_ints={"leak": 0, "rc": 0},
                min_ints={"syscalls": 40},
            )
            must_pass(out_pid1, "PID1TEST", "pid1test")

            out_dhost = sess.send_cmd("drvhosttest")
            must_parse_kv(out_dhost, "LIBXUDF-RING3", "drvhosttest", eq={"raw_deny": "OK", "mmio": "OK", "iommu_dma": "OK", "bounce": "OK", "pci": "OK", "atten_ipc": "OK", "irq_bind": "OK"}, eq_ints={"cpl": 3})
            must_parse_kv(out_dhost, "DRVHOST", "drvhosttest", eq={"mmio_uc": "OK", "oob_deny": "OK", "dma_contig": "OK", "pci_cfg": "OK", "irq_ws": "OK", "proxy_quarantine": "OK", "cap_handle": "OK", "iommu_iso": "OK", "bounce_dma": "OK", "ring3_c_host": "OK"}, eq_ints={"leak": 0})
            must_pass(out_dhost, "DRVHOST", "drvhosttest")

            out_hwdrv = sess.send_cmd("hwdrvtest")
            must_parse_kv(
                out_hwdrv,
                "HWDRV",
                "hwdrvtest",
                eq={
                    "dev": "virtio-rng-pci",
                    "pci_cap": "OK",
                    "mmio_bar": "OK",
                    "dma_bus": "OK",
                    "proxy": "OK",
                    "crash_quiesce": "OK",
                    "kernel_reclaim": "OK",
                },
                eq_ints={"cpl": 3, "bytes": 128, "leak": 0},
                min_ints={"msix52": 4, "distinct": 24},
            )
            must_pass(out_hwdrv, "HWDRV", "hwdrvtest")

            out_mdrv = sess.send_cmd("multidrvtest")
            must_parse_kv(
                out_mdrv,
                "XUNPD",
                "multidrvtest:xunpd",
                eq={
                    "ABI": "xuos",
                    "profile": "desktop",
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
            must_parse_kv(
                out_mdrv,
                "MULTIDRV",
                "multidrvtest",
                eq={
                    "hosts": "5/5",
                    "net": "OK",
                    "blk": "OK",
                    "nvme": "OK",
                    "gpu": "OK",
                    "touch": "OK",
                    "xunp": "OK",
                    "reclaim": "OK",
                },
                eq_ints={"cpl": 3, "leak": 0},
            )
            must_pass(out_mdrv, "MULTIDRV", "multidrvtest")

            out_surf = sess.send_cmd("surfinfo")
            must_parse_kv(out_surf, "SURF", "surfinfo", eq={"profile": "desktop", "layout": "multi-pane"}, min_ints={"vram_kib": 4096})
            must_parse_kv(out_surf, "SURF-SUMMARY", "surfinfo", eq_ints={"passed": 5, "total": 5, "core": 1, "embedded": 1, "mobile": 1, "desktop": 1, "server": 1})
            must_pass(out_surf, "SURF", "surfinfo")

            xuv_part2 = [
                (29, {"signal_user_iov_0sys": "OK", "mldsa_fips204": "OK", "drv_surfaces": "4PLAT_OK", "reclaim": "OK"}),
                (30, {"exec_0sys": "OK", "sm3_sm4": "OK", "drv_hotplug": "EVT16_OK", "reclaim": "OK"}),
                (31, {"posix_0sys": "OK", "zuc_eia3": "OK", "drv_dma_handoff": "4SURF_OK", "reclaim": "OK"}),
                (32, {"proc_posix40_0sys": "OK", "sm2_solinas16": "OK", "drv_irq_input_a11y": "4SURF_OK", "reclaim": "OK"}),
                (33, {"sysfs_posix48_0sys": "OK", "secp256k1_solinas16": "OK", "drv_pwr_frame_ime": "4SURF_OK", "reclaim": "OK"}),
                (34, {"bus_posix56_0sys": "OK", "p256_solinas16": "OK", "drv_probe_share_dpi": "4SURF_OK", "reclaim": "OK"}),
                (35, {"drv_posix64_0sys": "OK", "p384_solinas24": "OK", "drv_fence_theme_crc32c": "4SURF_OK", "reclaim": "OK"}),
                (36, {"iommu_posix72_0sys": "OK", "p521_mersenne33": "OK", "drv_iommu_msix_a11y_mt": "4SURF_OK", "reclaim": "OK"}),
                (37, {"suspend_posix80_0sys": "OK", "x448_goldilocks28": "OK", "drv_suspend_dirty_vrr": "4SURF_OK", "reclaim": "OK"}),
                (38, {"qos_posix88_0sys": "OK", "ed448_goldilocks": "OK", "drv_qos_color_hdr": "4SURF_OK", "reclaim": "OK"}),
                (39, {"ras_posix96_0sys": "OK", "ristretto255_rfc9496": "OK", "drv_clk_ras_haptics": "4SURF_OK", "reclaim": "OK"}),
                (40, {"pmu_posix104_0sys": "OK", "blake2b_rfc7693": "OK", "drv_pmu_opp_audio_occ": "4SURF_OK", "reclaim": "OK"}),
                (41, {"sriov_posix112_0sys": "OK", "xchacha20_aead": "OK", "drv_sriov_clip_cursor": "4SURF_OK", "reclaim": "OK"}),
                (42, {"cxl_posix120_0sys": "OK", "hkdf_pbkdf2": "OK", "drv_cxl_gesture_ime": "4SURF_OK", "reclaim": "OK"}),
                (43, {"ufs_posix128_0sys": "OK", "cshake_kmac": "OK", "drv_ufshci_dnd_pip": "4SURF_OK", "reclaim": "OK"}),
                (44, {"zns_posix136_0sys": "OK", "cmac_siv": "OK", "drv_zns_toast_split": "4SURF_OK", "reclaim": "OK"}),
                (45, {"vfsdax_posix144_0sys": "OK", "gcmsiv_kw": "OK", "drv_vfsdax_shortcut_inset": "4SURF_OK", "reclaim": "OK"}),
                (46, {"vsock_posix152_0sys": "OK", "blake2s_ocb3": "OK", "drv_vsock_focus_tooltip": "4SURF_OK", "reclaim": "OK"}),
                (47, {"viommu_posix160_0sys": "OK", "siphash_eax": "OK", "drv_viommu_ctxmenu_scroll": "4SURF_OK", "reclaim": "OK"}),
                (48, {"vcrypto_posix168_0sys": "OK", "ascon_sp800_232": "OK", "drv_vcrypto_cmdpal_popover": "4SURF_OK", "reclaim": "OK"}),
                (49, {"vmem_posix176_0sys": "OK", "xts_rmd160": "OK", "drv_vmem_vlist_modal": "4SURF_OK", "reclaim": "OK"}),
                (50, {"vpmem_posix184_0sys": "OK", "xsalsa_sha512t": "OK", "drv_vpmem_tabs_undo": "4SURF_OK", "reclaim": "OK"}),
                (51, {"vsnd_posix192_0sys": "OK", "kt128_drbg": "OK", "drv_vsnd_tree_bc": "4SURF_OK", "reclaim": "OK"}),
                (52, {"vgpio_posix200_0sys": "OK", "tuple_ff1": "OK", "drv_vgpio_insp_sb": "4SURF_OK", "reclaim": "OK"}),
                (53, {"vi2c_posix208_0sys": "OK", "kt256_ff3": "OK", "drv_vi2c_grid_dock": "4SURF_OK", "reclaim": "OK"}),
                (54, {"vcan_posix216_0sys": "OK", "aegis_drbg": "OK", "drv_vcan_tl_carousel": "4SURF_OK", "reclaim": "OK"}),
                (55, {"vspi_posix224_0sys": "OK", "hashdrbg_kbkdf": "OK", "drv_vspi_kanban_gauge": "4SURF_OK", "reclaim": "OK"}),
                (56, {"vrtc_posix232_0sys": "OK", "asconcxof_kdm56c": "OK", "drv_vrtc_stepper_sparkline": "4SURF_OK", "reclaim": "OK"}),
                (57, {"vscmi_posix240_0sys": "OK", "h2c9380_hpkekdf": "OK", "drv_vscmi_accordion_colorpicker": "4SURF_OK", "reclaim": "OK"}),
            ]
            for ver, eq_kv in xuv_part2:
                out_xuv = sess.send_cmd(f"xuv{ver}test")
                must_parse_kv(out_xuv, f"XUV{ver}", f"xuv{ver}test", eq=eq_kv, eq_ints={"syscalls": 0}, min_ints={"exit_ipi": 1, "vfs_writes": 1, "sqpoll_cqe": 1})
                must_pass(out_xuv, f"XUV{ver}", f"xuv{ver}test")

            out_win = sess.send_cmd("wintest")
            must_parse_kv(out_win, "GUEST-WINDOWS", "wintest", eq={"fs_rw": "OK", "drives": "C/D/E/Z"}, eq_ints={"abi": 2, "sum": 89440, "map": 600}, min_ints={"motd": 30})
            if not re.search(r"\[WINDOWS-APP\].*PE32\+.*OK", out_win):
                raise AssertionError(f"[wintest] Missing [WINDOWS-APP] OK in:\n{out_win}")
            must_pass(out_win, "WINDOWS", "wintest")

            out_cocoa = sess.send_cmd("cocoatest")
            must_parse_kv(
                out_cocoa,
                "COCOA-MACOS",
                "cocoatest",
                eq={"abi": "macos-x64"},
                eq_ints={"rt": 1, "unresolved": 0, "ro_got": 1, "rc": 0, "leak": 0},
                min_ints={"binds": 3, "rebases": 1, "fb_presents": 1},
            )
            must_pass(out_cocoa, "COCOA", "cocoatest")

            out_w32gui = sess.send_cmd("win32guitest")
            must_parse_kv(
                out_w32gui,
                "WIN32-GUI",
                "win32guitest",
                eq={"abi": "windows-x64"},
                eq_ints={"rt": 1, "ro_iat": 1, "rc": 0, "leak": 0},
                min_ints={"gui_binds": 1, "fb_presents": 1},
            )
            must_pass(out_w32gui, "WIN32-GUI", "win32guitest")

            out_dos = sess.send_cmd("dosdev")
            dos_vols = dict(re.findall(r"(?m)^\s*\\+\?\?\\([A-Z]:)\s+->\s+\S+\s+=>\s+(\S+)\s+\[", out_dos))
            for drv, mount_path in (("C:", "/windows/x64/c"), ("D:", "/windows/x64/d"), ("E:", "/windows/x64/e"), ("Z:", "/windows/x64/z")):
                if dos_vols.get(drv) != mount_path:
                    raise AssertionError(f"[dosdev] Expected {drv}->{mount_path}, got {dos_vols}")
            if not re.search(r"\\+\?\?\\PhysicalDrive0\s+->", out_dos):
                raise AssertionError(f"[dosdev] Missing PhysicalDrive0 in:\n{out_dos}")

            out_wenv = sess.send_cmd("winenvtest")
            must_parse_kv(out_wenv, "WIN-ENV", "winenvtest", eq={"drives": "C/D/E/H/Z", "physdisk": "OK", "fat32": "OK", "ext2_casefold": "OK", "utf16": "OK", "reg": "OK"})
            must_pass(out_wenv, "WIN-ENV", "winenvtest")

            out_wdrv = sess.send_cmd("windrvtest")
            must_parse_kv(out_wdrv, "WINDRV", "windrvtest", eq={"pe_sys": "OK", "wx_relro": "OK", "iat": "ntoskrnl+ndis", "mmio_cap": "OK", "nt_dev": "OK"}, eq_ints={"leak": 0})
            must_pass(out_wdrv, "WINDRV", "windrvtest")

            out_sec = sess.send_cmd("sechardentest")
            sec_passed = must_parse_int(out_sec, r"\[SECHARDEN\] checks=(\d+)/\d+", "sechardentest", eq_val=15)
            sec_total = must_parse_int(out_sec, r"\[SECHARDEN\] checks=\d+/(\d+)", "sechardentest", eq_val=15)
            if sec_passed != sec_total:
                raise AssertionError(f"[sechardentest] checks mismatch: {sec_passed}/{sec_total}")
            must_parse_kv(
                out_sec,
                "SECHARDEN-MM",
                "sechardentest",
                eq={"klow_nx": "OK", "ro_lock": "OK", "dma_pin": "OK", "aspace_iso": "OK"},
                eq_ints={"leak": 0},
            )
            must_parse_kv(
                out_sec,
                "SECHARDEN-R2",
                "sechardentest",
                eq={"clamp": "OK", "deny": "OK", "ws_retain": "OK"},
            )
            must_parse_kv(
                out_sec,
                "EXEC-GUARD-E2E",
                "sechardentest:execguard",
                eq={"status": "PASS"},
                eq_ints={"tests": 11, "passed": 11},
                min_ints={"blocked": 4, "approved": 2, "requarantined": 2},
            )
            must_parse_kv(
                out_sec,
                "PERM-E2E",
                "sechardentest:perm",
                eq={"status": "PASS"},
                eq_ints={"tests": 10, "passed": 10},
                min_ints={"esc_blocked": 1, "spoofs_blocked": 1, "revokes": 1, "self_drops": 1},
            )
            must_parse_kv(
                out_sec,
                "AUTH-E2E",
                "sechardentest:auth",
                eq={"status": "PASS"},
                eq_ints={"tests": 12, "passed": 12, "leak": 0},
                min_ints={"logins": 3, "lockouts": 1, "elevations": 1},
            )
            must_parse_kv(
                out_sec,
                "SECAGENTD",
                "sechardentest:secagentd",
                eq={
                    "ABI": "xuos",
                    "cred_stamp": "OK",
                    "auth_ok": "OK",
                    "audit_ok": "OK",
                    "hash_chain": "OK",
                    "pq_attest": "OK",
                    "nonce_bind": "OK",
                },
                eq_ints={"rc": 0},
            )
            must_parse_kv(
                out_sec,
                "KEYCHAIND",
                "sechardentest:keychaind",
                eq={
                    "ABI": "xuos",
                    "enc_mac": "OK",
                    "iso_app": "OK",
                    "iso_uid": "OK",
                    "tamper_reject": "OK",
                    "persist": "OK",
                    "hkdf_aead": "OK",
                    "epoch_rot": "OK",
                    "multi_key": "OK",
                    "nonce_mono": "OK",
                },
                eq_ints={"rc": 0},
            )
            must_parse_kv(
                out_sec,
                "SECGOV-E2E",
                "sechardentest:secgov",
                eq={"status": "PASS"},
                eq_ints={"tests": 12, "passed": 12, "leak": 0},
                min_ints={"audit_events": 4, "denied": 4, "quota_hits": 2},
            )
            must_match_regex(out_sec, r"\[PCC-GATE\]\s+PASS", "sechardentest:pcc_gate")
            must_pass(out_sec, "SECHARDEN", "sechardentest")

            out_ag = sess.send_cmd("appguard status")
            m_ag = must_match_regex(out_ag, r"EXEC-GUARD\s+enabled=(\d+)\s+.*blocked=(\d+)", "appguard")
            if int(m_ag.group(1)) != 1 or int(m_ag.group(2)) < 4:
                raise AssertionError(f"[appguard] Unexpected status: enabled={m_ag.group(1)} blocked={m_ag.group(2)}")

            out_pm = sess.send_cmd("perm status")
            must_match_regex(out_pm, r"PERM-MGR\s+policies=\d+\s+revocations=\d+\s+grants=\d+\s+revokes=\d+\s+esc_blocked=\d+", "perm_status")

            out_who = sess.send_cmd("whoami")
            must_match_regex(out_who, r"USER\s+uid=\d+\s+name=\S+\s+role=admin\s+locked=0\s+elevated=\d+", "whoami")

            out_au = sess.send_cmd("auth status")
            must_match_regex(out_au, r"AUTH-MGR\s+active=\S+\s+uid=\d+\s+role=admin\s+locked=0\s+elevated=\d+\s+users=\d+", "auth_status")

            out_aud = sess.send_cmd("audit status")
            must_match_regex(out_aud, r"AUDIT-LOG\s+total=\d+\s+denied=\d+\s+auth=\d+\s+exec=\d+\s+perm=\d+\s+quota=\d+", "audit_status")

            out_p6 = sess.send_cmd("p6test")
            must_parse_kv(out_p6, "P6-METRICS", "p6test", min_ints={"e820": 1, "grows": 1, "slab": 16, "msix50": 1, "cpus": 2, "vhits": 1}, eq_ints={"gsi": 2})
            must_pass(out_p6, "P6-DEPTH", "p6test")

            out_lctl = sess.send_cmd("launchctl")
            lctl_run = dict(re.findall(r"(?m)^(\d+)\s+RUN\s+0x[0-9a-fA-F]+\s+\d+\s+(org\.xulang\.\S+)\s*$", out_lctl))
            if not any(lbl == "org.xulang.lattice" for lbl in lctl_run.values()):
                raise AssertionError(f"[launchctl] Expected running org.xulang.lattice in {lctl_run}")

            out_log_cli = sess.send_cmd("log")
            log_tags = set(re.findall(r"\[(\d+)\]\s+(?:DEFAULT|INFO)\s+\[(org\.xulang\.[a-z.]+)\]", out_log_cli))
            if not any(tag == "org.xulang.xucore" for _, tag in log_tags):
                raise AssertionError(f"[log] Missing [org.xulang.xucore] entry in:\n{out_log_cli}")

            out_spawn = sess.send_cmd("spawn")
            must_parse_int(out_spawn, r"\[SCHED\] Spawned dyn_worker tid=(\d+)", "spawn", min_val=1)

            time.sleep(0.25)
            out_ps2 = sess.send_cmd("ps")
            ps2_rows = {name: st for _, st, name in re.findall(r"(?m)^\s*(\d+)\s+(RUNNING|READY|SLEEP|DEAD)\s+\d+\s+\d+\s+(\S+)\s*$", out_ps2)}
            if "dyn_worker" not in ps2_rows:
                raise AssertionError(f"[ps2] Expected dyn_worker task row in:\n{out_ps2}")
            must_parse_int(out_ps2, r"dyn_worker=(\d+)", "ps2", min_val=1)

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
