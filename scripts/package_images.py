#!/usr/bin/env python3
"""Package CI-built XuOS QEMU kernels, disk images, and helper launch scripts."""

from __future__ import annotations

import argparse
import hashlib
import io
import os
from pathlib import Path
import tarfile


def normalize_version(raw: str) -> str:
    val = raw.strip()
    if not val:
        raise ValueError("empty version string")
    return val if val.startswith("v") else f"v{val}"


def render_x64_runner() -> str:
    return """#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="${1:-shell}"
HOSTSHARE="${DIR}/hostshare"
mkdir -p "${HOSTSHARE}/bin" "${HOSTSHARE}/cache" "${HOSTSHARE}/tmp"
if [ ! -f "${HOSTSHARE}/hello_host.txt" ]; then
  printf 'XUOS-9P2000L-HOST-SEED!\\n' > "${HOSTSHARE}/hello_host.txt"
fi

KERNEL="${DIR}/os.elf"
APPEND_ARGS=()
DISPLAY_ARGS=(-display none)
AUDIO_ARGS=(-audiodev none,id=snd0)
GUI_ARGS=()

case "${MODE}" in
  shell)
    ;;
  release)
    KERNEL="${DIR}/os_release.elf"
    ;;
  gui)
    APPEND_ARGS=(-append ui)
    GUI_ARGS=(-accel tcg,thread=multi -M pc,vmport=on -vga std -global VGA.refresh_rate=120)
    if [ "$(uname -s)" = "Darwin" ]; then
      DISPLAY_ARGS=(-display cocoa,show-cursor=off)
      AUDIO_ARGS=(-audiodev coreaudio,id=snd0)
    else
      DISPLAY_ARGS=()
    fi
    ;;
  *)
    echo "Usage: $0 [shell|release|gui]" >&2
    exit 2
    ;;
esac

exec qemu-system-x86_64 \\
  -m 512M -cpu max -smp 2 \\
  "${GUI_ARGS[@]}" \\
  "${DISPLAY_ARGS[@]}" \\
  -kernel "${KERNEL}" \\
  "${APPEND_ARGS[@]}" \\
  -drive "file=${DIR}/disk.img,if=none,format=raw,id=hd0" \\
  -device virtio-blk-pci,drive=hd0 \\
  -drive "file=${DIR}/nvme.img,if=none,format=raw,id=nvme0" \\
  -device nvme,serial=xuos0,drive=nvme0 \\
  -drive "file=${DIR}/sata.img,if=none,format=raw,id=sata0" \\
  -device ich9-ahci,id=ahci \\
  -device ide-hd,drive=sata0,bus=ahci.0 \\
  -device virtio-rng-pci \\
  -device virtio-gpu-pci \\
  -device virtio-tablet-pci \\
  -device qemu-xhci,id=xhci \\
  -device usb-kbd,bus=xhci.0 \\
  "${AUDIO_ARGS[@]}" \\
  -device AC97,audiodev=snd0 \\
  -fsdev "local,id=fsdev0,path=${HOSTSHARE},security_model=none" \\
  -device virtio-9p-pci,fsdev=fsdev0,mount_tag=hostshare \\
  -netdev user,id=n0 \\
  -device virtio-net-pci,netdev=n0 \\
  -serial stdio \\
  -no-reboot
"""


def render_arm64_runner() -> str:
    return """#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="${1:-shell}"

if [ "$(uname -s)-$(uname -m)" = "Darwin-arm64" ] && [ -z "${XUOS_NO_HVF:-}" ]; then
  ACCEL_ARGS=(-accel hvf -cpu host)
else
  ACCEL_ARGS=(-accel tcg,thread=multi -cpu max)
fi

KERNEL="${DIR}/arm64.img"
APPEND_ARGS=(-append shell)
DISPLAY_ARGS=(-display none)
EXTRA_DEV_ARGS=(
  -device virtio-gpu-device,xres=1280,yres=800
  -device virtio-keyboard-device
  -device virtio-tablet-device
  -device virtio-rng-device
  -netdev user,id=n0
  -device virtio-net-device,netdev=n0
)

case "${MODE}" in
  shell)
    ;;
  release)
    KERNEL="${DIR}/arm64_release.img"
    APPEND_ARGS=()
    EXTRA_DEV_ARGS=(-device virtio-rng-device)
    ;;
  mobile)
    KERNEL="${DIR}/arm64_mobile_release.img"
    APPEND_ARGS=()
    EXTRA_DEV_ARGS=(-device virtio-rng-device -device virtio-tablet-device)
    ;;
  gui)
    APPEND_ARGS=(-append ui)
    if [ "$(uname -s)" = "Darwin" ]; then
      DISPLAY_ARGS=(-display cocoa,show-cursor=off)
    else
      DISPLAY_ARGS=()
    fi
    ;;
  *)
    echo "Usage: $0 [shell|release|mobile|gui]" >&2
    exit 2
    ;;
esac

exec qemu-system-aarch64 \\
  "${ACCEL_ARGS[@]}" \\
  -M virt -global virtio-mmio.force-legacy=false \\
  -m 512M -smp 2 \\
  "${DISPLAY_ARGS[@]}" \\
  -kernel "${KERNEL}" \\
  "${APPEND_ARGS[@]}" \\
  -drive "file=${DIR}/disk.img,if=none,format=raw,id=hd0" \\
  -device virtio-blk-device,drive=hd0 \\
  -drive "file=${DIR}/nvme.img,if=none,format=raw,id=hd1" \\
  -device virtio-blk-device,drive=hd1 \\
  -drive "file=${DIR}/sata.img,if=none,format=raw,id=hd2" \\
  -device virtio-blk-device,drive=hd2 \\
  "${EXTRA_DEV_ARGS[@]}" \\
  -serial stdio -monitor none -no-reboot
"""


def render_embedded_runner() -> str:
    return """#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET="${1:-rv32}"

case "${TARGET}" in
  rv32)
    exec qemu-system-riscv32 -M virt -bios none -display none -serial stdio -monitor none -kernel "${DIR}/rv32.elf"
    ;;
  thumb)
    exec qemu-system-arm -M mps2-an386 -display none -serial stdio -monitor none -kernel "${DIR}/thumb.elf"
    ;;
  *)
    echo "Usage: $0 [rv32|thumb]" >&2
    exit 2
    ;;
esac
"""


def render_readme(arch: str, ver: str, commit: str) -> str:
    commit_line = f"Source Commit: {commit}\n" if commit else ""
    if arch == "x86_64":
        return (
            f"XUOS {ver} QEMU Image Bundle (x86_64)\n"
            f"{commit_line}\n"
            "Contents:\n"
            "  - os.elf          x86_64 Multiboot kernel (full diagnostic + shell build)\n"
            "  - os_release.elf  x86_64 stripped release kernel\n"
            "  - disk.img        VirtIO-Blk XuFS disk image (/apps/*.xapp, /bin/*, fonts)\n"
            "  - nvme.img        NVMe FAT32 image\n"
            "  - sata.img        AHCI ext2 image\n"
            "  - run-qemu.sh     Launch helper: ./run-qemu.sh [shell|release|gui]\n\n"
            "Requires: qemu-system-x86_64\n"
        )
    if arch == "arm64":
        return (
            f"XUOS {ver} QEMU Image Bundle (AArch64 / virt)\n"
            f"{commit_line}\n"
            "Contents:\n"
            "  - arm64.img / arm64.elf                         AArch64 desktop diagnostic kernel\n"
            "  - arm64_release.img / arm64_release.elf         AArch64 stripped release kernel\n"
            "  - arm64_mobile_release.img / arm64_mobile_release.elf  AArch64 mobile release kernel\n"
            "  - disk.img / nvme.img / sata.img                XuFS, FAT32, and ext2 disk images\n"
            "  - run-qemu-arm64.sh                             Launch helper: ./run-qemu-arm64.sh [shell|release|mobile|gui]\n\n"
            "Requires: qemu-system-aarch64\n"
        )
    return (
        f"XUOS {ver} QEMU Image Bundle (Embedded 32-bit)\n"
        f"{commit_line}\n"
        "Contents:\n"
        "  - rv32.elf            RISC-V 32 (qemu-system-riscv32 -M virt) image\n"
        "  - thumb.elf           ARM Cortex-M4 (qemu-system-arm -M mps2-an386) image\n"
        "  - run-qemu-embedded.sh  Launch helper: ./run-qemu-embedded.sh [rv32|thumb]\n\n"
        "Requires: qemu-system-riscv32 and/or qemu-system-arm\n"
    )


def add_bytes(tf: tarfile.TarFile, arcname: str, data: bytes, mode: int) -> None:
    info = tarfile.TarInfo(name=arcname)
    info.size = len(data)
    info.mode = mode
    info.uid = 0
    info.gid = 0
    info.uname = "root"
    info.gname = "root"
    info.mtime = 0
    tf.addfile(info, io.BytesIO(data))


def add_file(tf: tarfile.TarFile, arcname: str, src: Path, mode: int | None = None) -> None:
    if not src.is_file():
        raise FileNotFoundError(f"missing required build artifact: {src}")
    size = src.stat().st_size
    if size <= 0:
        raise ValueError(f"empty build artifact: {src}")
    info = tf.gettarinfo(name=str(src), arcname=arcname)
    if mode is not None:
        info.mode = mode
    info.uid = 0
    info.gid = 0
    info.uname = "root"
    info.gname = "root"
    info.mtime = 0
    with src.open("rb") as fh:
        tf.addfile(info, fh)


def main() -> int:
    ap = argparse.ArgumentParser(description="Package XuOS QEMU image release bundles.")
    ap.add_argument("--arch", required=True, choices=("x86_64", "arm64", "embedded"))
    ap.add_argument("--version", required=True)
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("--commit", default="")
    args = ap.parse_args()

    ver = normalize_version(args.version)
    build_dir = Path(args.build_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    bundle_name = f"xuos-{ver}-{args.arch}-qemu"
    archive_path = out_dir / f"{bundle_name}.tar.gz"

    if args.arch == "x86_64":
        files = [
            ("os.elf", build_dir / "os.elf", 0o755),
            ("os_release.elf", build_dir / "os_release.elf", 0o755),
            ("disk.img", build_dir / "disk.img", 0o644),
            ("nvme.img", build_dir / "nvme.img", 0o644),
            ("sata.img", build_dir / "sata.img", 0o644),
        ]
        runner = ("run-qemu.sh", render_x64_runner())
    elif args.arch == "arm64":
        a64 = build_dir / "arm64"
        files = [
            ("arm64.img", a64 / "arm64.img", 0o644),
            ("arm64.elf", a64 / "arm64.elf", 0o755),
            ("arm64_release.img", a64 / "arm64_release.img", 0o644),
            ("arm64_release.elf", a64 / "arm64_release.elf", 0o755),
            ("arm64_mobile_release.img", a64 / "arm64_mobile_release.img", 0o644),
            ("arm64_mobile_release.elf", a64 / "arm64_mobile_release.elf", 0o755),
            ("disk.img", a64 / "disk.img", 0o644),
            ("nvme.img", build_dir / "nvme.img", 0o644),
            ("sata.img", build_dir / "sata.img", 0o644),
        ]
        runner = ("run-qemu-arm64.sh", render_arm64_runner())
    else:
        q32 = build_dir / "qemu32"
        files = [
            ("rv32.elf", q32 / "rv32.elf", 0o755),
            ("thumb.elf", q32 / "thumb.elf", 0o755),
        ]
        runner = ("run-qemu-embedded.sh", render_embedded_runner())

    readme_bytes = render_readme(args.arch, ver, args.commit).encode("utf-8")
    runner_name, runner_src = runner

    with tarfile.open(archive_path, "w:gz", compresslevel=6) as tf:
        for rel_name, src_path, mode in files:
            add_file(tf, f"{bundle_name}/{rel_name}", src_path, mode)
        add_bytes(tf, f"{bundle_name}/{runner_name}", runner_src.encode("utf-8"), 0o755)
        add_bytes(tf, f"{bundle_name}/README.txt", readme_bytes, 0o644)

    digest = hashlib.sha256(archive_path.read_bytes()).hexdigest()
    print(f"PACKAGED {archive_path} ({archive_path.stat().st_size} bytes) sha256={digest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
