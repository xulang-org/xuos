#!/usr/bin/env python3
"""Build, flash, and verify XuOS v0.10.0 dual-core RISC-V silicon co-design on attached ESP32-P4 hardware."""

import argparse
import glob
import os
from pathlib import Path
import shutil
import subprocess
import sys
import termios
import time


ROOT = Path(__file__).resolve().parent.parent
XU_BIN = ROOT.parent / "xu" / "build" / "xu"
DEFAULT_IDF_CANDIDATES = [
    os.environ.get("IDF_PATH", ""),
    os.path.expanduser("~/esp/esp-idf-v6.1.1"),
    os.path.expanduser("~/esp/esp-idf"),
]


def detect_serial_port(explicit: str) -> str:
    if explicit:
        return explicit
    for pat in ("/dev/cu.usbmodem*", "/dev/cu.usbserial*", "/dev/ttyACM*", "/dev/ttyUSB*"):
        matches = sorted(glob.glob(pat))
        if matches:
            return matches[0]
    raise RuntimeError("未检测到已连接的 ESP32-P4 串口设备 (/dev/cu.usbmodem*)")


def compile_xu_esp32p4_objects() -> None:
    print("[ESP32-P4] Building build/esp32p4/kernel.o via Makefile ...")
    make_cmd = ["make", "build/esp32p4/kernel.o"]
    if not shutil.which("riscv32-esp-elf-objcopy"):
        for cand in ("/opt/homebrew/opt/llvm/bin/llvm-objcopy", shutil.which("llvm-objcopy") or ""):
            if cand and Path(cand).exists():
                make_cmd.append(f"ESP32P4_OBJCOPY={cand}")
                break
    subprocess.run(make_cmd, cwd=str(ROOT), check=True)
    xu = str(ROOT.parent / "xu" / "bin" / "xu")
    if not Path(xu).exists():
        xu = str(XU_BIN) if XU_BIN.exists() else (shutil.which("xu") or "xu")
    emb_srcs = sorted(str(p.relative_to(ROOT)) for p in (ROOT / "arch" / "embedded").glob("*.xu"))
    xk_srcs = sorted(str(p.relative_to(ROOT)) for p in (ROOT / "xkernel").glob("*.xu"))
    arch_layer_srcs = ["drivers/mod.xu", "drivers/class_ops.xu", "drivers/devmgr.xu", "drivers/drvhost.xu", "drivers/power_match.xu", "drivers/dma_fence.xu", "drivers/iommu_msix.xu", "drivers/suspend_dirty.xu", "drivers/qos_telemetry.xu", "drivers/clk_ras.xu", "drivers/pmu_opp.xu", "drivers/pcie_sriov.xu", "drivers/cxl_mem.xu", "drivers/ufshci_mcq.xu", "drivers/nvme_zns.xu", "drivers/virtio_fs.xu", "drivers/virtio_vsock.xu", "drivers/virtio_iommu.xu", "drivers/virtio_crypto.xu", "drivers/virtio_mem.xu", "drivers/virtio_pmem.xu", "drivers/virtio_snd.xu", "drivers/virtio_gpio.xu", "drivers/virtio_i2c.xu", "drivers/virtio_can.xu", "drivers/virtio_spi.xu", "drivers/virtio_rtc.xu", "drivers/virtio_scmi.xu", "surfaces/mod.xu", "surfaces/embedded_ui/mod.xu"]
    bridge_cmd = [
        xu,
        "build",
        "--profile=freestanding",
        "--target",
        "esp32p4",
        "--allow-int64-pairs",
        "--emit-obj",
        "-o",
        str(ROOT / "build" / "esp32p4" / "idf_bridge.o"),
        "idf/components/xuos_kernel/xuos_idf_bridge.xu",
        *emb_srcs,
        *xk_srcs,
        *arch_layer_srcs,
    ]
    print("[ESP32-P4] Compiling xuos_idf_bridge.xu -> build/esp32p4/idf_bridge.o")
    subprocess.run(bridge_cmd, cwd=str(ROOT), check=True)


def flash_via_idf(port: str) -> None:
    print(f"[ESP32-P4] Linking & flashing build/esp32p4/xuos.bin via make esp32p4-flash to {port} ...")
    subprocess.run(["make", f"ESP32P4_PORT={port}", "esp32p4", "esp32p4-flash"], cwd=str(ROOT), check=True)


def capture_and_verify_serial(port: str, timeout_s: float, pulse_reset: bool) -> str:
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        attrs[0] = 0
        attrs[1] = 0
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] = 0
        attrs[4] = termios.B115200
        attrs[5] = termios.B115200
        termios.tcsetattr(fd, termios.TCSANOW, attrs)

        if pulse_reset:
            import fcntl
            TIOCMGET = 0x4004746A if sys.platform == "darwin" else 0x5415
            TIOCMSET = 0x8004746D if sys.platform == "darwin" else 0x5418
            TIOCM_DTR = 0x002
            TIOCM_RTS = 0x004
            try:
                buf = bytearray(4)
                fcntl.ioctl(fd, TIOCMGET, buf)
                val = int.from_bytes(buf, "little")
                # USB-Serial/JTAG reset sequence on ESP32-P4
                fcntl.ioctl(fd, TIOCMSET, (val & ~TIOCM_DTR | TIOCM_RTS).to_bytes(4, "little"))
                time.sleep(0.1)
                fcntl.ioctl(fd, TIOCMSET, (val & ~(TIOCM_DTR | TIOCM_RTS)).to_bytes(4, "little"))
            except OSError:
                pass

        deadline = time.monotonic() + timeout_s
        collected = bytearray()
        while time.monotonic() < deadline:
            try:
                chunk = os.read(fd, 4096)
                if chunk:
                    collected.extend(chunk)
                    text = collected.decode("utf-8", errors="replace")
                    if (
                        "XUOS P4 PASS: xkernel, CLIC preemption & dual-core SMP" in text
                        and "[ESP32P4-V10] cow_split=OK shm_ring_64=OK cpu1_sqpoll_cqe=4" in text
                        and "[ESP32P4-V11] xunp_bridge=18x18_CRC16 dual_vmo_0trap=OK" in text
                        and "[ESP32P4-V12] xunp_mux=24x24_UDP_TCP sdio_daemon=READY" in text
                        and "[ESP32P4-V13] xunp_full=32x32_TLS_WIFI_TIME kstat_tx=56" in text
                        and "[ESP32P4-V14] xunp_v14=16x16_WIFI_BLE_OTA kstat_tx=72 ota_commits=1" in text
                        and "[ESP32P4-V15] xunp_v15=12x12_FULL_22OP_PMP" in text
                    ):
                        return text
            except BlockingIOError:
                pass
            time.sleep(0.02)
        return collected.decode("utf-8", errors="replace")
    finally:
        os.close(fd)


def main() -> int:
    ap = argparse.ArgumentParser(description="Verify XuOS v0.15.0 on physical ESP32-P4 rev v3.2 hardware.")
    ap.add_argument("--port", default="", help="Serial device (default: auto-detect /dev/cu.usbmodem*)")
    ap.add_argument("--compile-only", action="store_true", help="Only compile build/esp32p4/{kernel,idf_bridge}.o")
    ap.add_argument("--no-flash", action="store_true", help="Skip idf.py flash and only monitor serial output")
    ap.add_argument("--timeout", type=float, default=12.0, help="Serial capture timeout in seconds")
    args = ap.parse_args()

    compile_xu_esp32p4_objects()
    if args.compile_only:
        print("[ESP32-P4] freestanding RV32IMAC objects compiled cleanly.")
        return 0

    port = detect_serial_port(args.port)
    if not args.no_flash:
        flash_via_idf(port)

    log_text = capture_and_verify_serial(port, args.timeout, pulse_reset=args.no_flash)
    print(log_text)
    if "XUOS P4 PASS: xkernel, CLIC preemption & dual-core SMP" not in log_text:
        print("[ESP32-P4] FAIL: missing SMP PASS banner", file=sys.stderr)
        return 1
    if "[ESP32P4-V10] cow_split=OK shm_ring_64=OK cpu1_sqpoll_cqe=4" not in log_text:
        print("[ESP32-P4] FAIL: missing [ESP32P4-V10] co-design telemetry banner", file=sys.stderr)
        return 1
    if "[ESP32P4-V11] xunp_bridge=18x18_CRC16 dual_vmo_0trap=OK" not in log_text:
        print("[ESP32-P4] FAIL: missing [ESP32P4-V11] XUNP bridge telemetry banner", file=sys.stderr)
        return 1
    if "[ESP32P4-V12] xunp_mux=24x24_UDP_TCP sdio_daemon=READY" not in log_text:
        print("[ESP32-P4] FAIL: missing [ESP32P4-V12] XUNP mux daemon banner", file=sys.stderr)
        return 1
    if "[ESP32P4-V13] xunp_full=32x32_TLS_WIFI_TIME kstat_tx=56" not in log_text:
        print("[ESP32-P4] FAIL: missing [ESP32P4-V13] XUNP full offload telemetry banner", file=sys.stderr)
        return 1
    if "[ESP32P4-V14] xunp_v14=16x16_WIFI_BLE_OTA kstat_tx=72 ota_commits=1" not in log_text:
        print("[ESP32-P4] FAIL: missing [ESP32P4-V14] XUNP Wi-Fi/BLE/OTA telemetry banner", file=sys.stderr)
        return 1
    print(f"[ESP32-P4] HARDWARE VERIFICATION PASSED on {port}!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
