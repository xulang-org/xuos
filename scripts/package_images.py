#!/usr/bin/env python3
"""Package CI-built XuOS QEMU kernels, disk images, and helper launch scripts."""

from __future__ import annotations

import argparse
import gzip
import hashlib
import io
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tarfile
import tempfile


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


def render_grub_cfg() -> str:
    return """set timeout=5
set default=0

insmod gzio
insmod all_video

serial --unit=0 --speed=115200 --word=8 --parity=no --stop=1
terminal_input console serial
terminal_output console serial

set gfxpayload=1280x800x32,1280x800,1024x768x32,auto

menuentry "XUOS Desktop (Graphical 1280x800)" {
    multiboot /boot/os.elf ui
    module /boot/disk.img.gz
    boot
}

menuentry "XUOS Serial Console (Shell)" {
    multiboot /boot/os.elf
    module /boot/disk.img.gz
    boot
}

menuentry "XUOS Release Desktop (Production)" {
    multiboot /boot/os_release.elf ui
    module /boot/disk.img.gz
    boot
}

menuentry "XUOS Release Serial Console (Production)" {
    multiboot /boot/os_release.elf
    module /boot/disk.img.gz
    boot
}
"""


_XUFS_MAGIC = 0x5346555830303430
_XUFS_SUPER_A = 3
_XUFS_SUPER_B = 4
_XUFS_SUPER_PREFIX_FMT = "<QQIIIIIIIIIII"
_XUFS_SUPER_FMT = "<QQIIIIIIIIIIII"
_XUFS_INODE_HDR_FMT = "<IIIIIIIIIHH96s"
_XUFS_EXTENT_FMT = "<II"
_XUFS_INODE_SIZE = 256
_CRC32C_NIB = (
    0x00000000, 0x105EC76F, 0x20BD8EDE, 0x30E349B1,
    0x417B1DBC, 0x5125DAD3, 0x61C69362, 0x7198540D,
    0x82F63B78, 0x92A8FC17, 0xA24BB5A6, 0xB21572C9,
    0xC38D26C4, 0xD3D3E1AB, 0xE330A81A, 0xF36E6F75,
)


def _xufs_crc32c(data: bytes | bytearray | memoryview) -> int:
    if len(data) == 0:
        return 0
    crc = 0xFFFFFFFF
    tbl = _CRC32C_NIB
    for b in data:
        crc = (crc >> 4) ^ tbl[(crc ^ (b & 0x0F)) & 0x0F]
        crc = (crc >> 4) ^ tbl[(crc ^ ((b >> 4) & 0x0F)) & 0x0F]
    return (crc ^ 0xFFFFFFFF) & 0xFFFFFFFF


def inject_xufs_files(disk_bytes: bytes, extras: list[tuple[str, bytes, int]]) -> bytes:
    """Return a copy of a XuFS v4 disk image with extra payload files appended into free space."""
    buf = bytearray(disk_bytes)
    best_gen = -1
    best_sup = None
    for slot in (_XUFS_SUPER_A, _XUFS_SUPER_B):
        off = slot * 512
        tup = struct.unpack_from(_XUFS_SUPER_FMT, buf, off)
        if tup[0] == _XUFS_MAGIC and tup[2] == 4 and _xufs_crc32c(buf[off : off + 60]) == tup[13]:
            if tup[1] >= best_gen:
                best_gen = tup[1]
                best_sup = tup
    if best_sup is None:
        raise ValueError("invalid XuFS v4 superblock when injecting installer payloads")

    (
        _magic, gen, _ver, total_secs, bm_start, bm_secs,
        in_start, in_secs, d_start, d_secs, fcnt, next_sec, free_secs, _crc,
    ) = best_sup
    needed_extra_secs = sum(max(1, (len(data) + 511) // 512) for _p, data, _f in extras)
    if next_sec + needed_extra_secs > total_secs or free_secs < needed_extra_secs:
        new_total = ((next_sec + needed_extra_secs + 4096 + 32767) // 32768) * 32768
        new_bm_secs = (new_total + 4095) // 4096
        delta = new_bm_secs - bm_secs
        nbuf = bytearray(new_total * 512)
        nbuf[: bm_start * 512] = buf[: bm_start * 512]
        old_in_off = in_start * 512
        new_in_start = in_start + delta
        new_in_off = new_in_start * 512
        new_d_start = d_start + delta
        nbuf[new_in_off : new_in_off + in_secs * 512] = buf[old_in_off : old_in_off + in_secs * 512]
        nbuf[new_d_start * 512 : (next_sec + delta) * 512] = buf[d_start * 512 : next_sec * 512]
        max_ino_g = in_secs * 2
        for idx in range(max_ino_g):
            ibase = new_in_off + idx * _XUFS_INODE_SIZE
            used, sz, ss, sc, flags, dc, ec, mt, pin, nlen, res, raw_nm = struct.unpack_from(
                _XUFS_INODE_HDR_FMT, nbuf, ibase
            )
            if used != 1:
                continue
            if (flags & 0x40) != 0:
                raise ValueError("cannot auto-grow XuFS image containing indirect extents")
            if ss >= d_start:
                ss += delta
                struct.pack_into(
                    _XUFS_INODE_HDR_FMT, nbuf, ibase,
                    used, sz, ss, sc, flags, dc, ec, mt, pin, nlen, res, raw_nm,
                )
            for ei in range(min(ec, 15)):
                e_ss, e_sc = struct.unpack_from(_XUFS_EXTENT_FMT, nbuf, ibase + 136 + ei * 8)
                if e_sc > 0 and e_ss >= d_start:
                    struct.pack_into(_XUFS_EXTENT_FMT, nbuf, ibase + 136 + ei * 8, e_ss + delta, e_sc)
        bm_off_new = bm_start * 512
        for sec in range(0, next_sec + delta):
            nbuf[bm_off_new + (sec >> 3)] |= 1 << (sec & 7)
        buf = nbuf
        total_secs = new_total
        bm_secs = new_bm_secs
        in_start = new_in_start
        d_start = new_d_start
        d_secs = total_secs - d_start
        next_sec += delta
        free_secs = total_secs - next_sec
    max_inodes = in_secs * 2
    bm_off = bm_start * 512
    in_off = in_start * 512

    def _find_free_inode() -> int:
        for idx in range(max_inodes):
            used = struct.unpack_from("<I", buf, in_off + idx * _XUFS_INODE_SIZE)[0]
            if used == 0:
                return idx
        raise ValueError(f"No free XuFS inodes left (max={max_inodes})")

    def _find_or_mkdir(parent_ino: int, comp: str) -> int:
        nonlocal fcnt
        comp_b = comp.encode("ascii")
        if not (0 < len(comp_b) <= 95):
            raise ValueError(f"XuFS component invalid: {comp}")
        for idx in range(max_inodes):
            ibase = in_off + idx * _XUFS_INODE_SIZE
            used, _sz, _ss, _sc, flags, _dc, _ec, _mt, pin, nlen, _res, raw_nm = struct.unpack_from(
                _XUFS_INODE_HDR_FMT, buf, ibase
            )
            if used == 1 and pin == parent_ino and (flags & 4) != 0 and nlen == len(comp_b):
                if raw_nm[:nlen] == comp_b:
                    return idx
        new_idx = _find_free_inode()
        ibase = in_off + new_idx * _XUFS_INODE_SIZE
        name_padded = comp_b + b"\x00" * (96 - len(comp_b))
        struct.pack_into(
            _XUFS_INODE_HDR_FMT, buf, ibase,
            1, 0, 0, 0, 4, 0, 0, 0, parent_ino, len(comp_b), 0, name_padded,
        )
        fcnt += 1
        return new_idx

    for guest_path, data, flags in extras:
        parts = [p for p in guest_path.split("/") if p and p != "."]
        if not parts:
            raise ValueError(f"XuFS guest path invalid: {guest_path}")
        cur_parent = 0
        for seg in parts[:-1]:
            cur_parent = _find_or_mkdir(cur_parent, seg)
        base_b = parts[-1].encode("ascii")
        if not (0 < len(base_b) <= 95):
            raise ValueError(f"XuFS guest path component length invalid: {guest_path}")
        sec_cnt = max(1, (len(data) + 511) // 512)
        if free_secs < sec_cnt or next_sec + sec_cnt > total_secs:
            raise ValueError(f"Insufficient free space in XuFS image for {guest_path} ({sec_cnt} > {free_secs})")

        free_idx = _find_free_inode()
        buf[next_sec * 512 : next_sec * 512 + len(data)] = data
        if len(data) % 512 != 0:
            pad_start = next_sec * 512 + len(data)
            pad_len = 512 - (len(data) % 512)
            buf[pad_start : pad_start + pad_len] = b"\x00" * pad_len
        for sec in range(next_sec, next_sec + sec_cnt):
            buf[bm_off + (sec >> 3)] |= 1 << (sec & 7)

        ibase = in_off + free_idx * _XUFS_INODE_SIZE
        name_padded = base_b + b"\x00" * (96 - len(base_b))
        file_crc = _xufs_crc32c(data)
        struct.pack_into(
            _XUFS_INODE_HDR_FMT,
            buf,
            ibase,
            1,
            len(data),
            next_sec,
            sec_cnt,
            flags,
            file_crc,
            1,
            0,
            cur_parent,
            len(base_b),
            0,
            name_padded,
        )
        struct.pack_into(_XUFS_EXTENT_FMT, buf, ibase + 136, next_sec, sec_cnt)
        fcnt += 1
        next_sec += sec_cnt
        free_secs -= sec_cnt

    for step, slot in ((1, _XUFS_SUPER_A), (2, _XUFS_SUPER_B)):
        prefix = struct.pack(
            _XUFS_SUPER_PREFIX_FMT,
            _XUFS_MAGIC,
            gen + step,
            4,
            total_secs,
            bm_start,
            bm_secs,
            in_start,
            in_secs,
            d_start,
            d_secs,
            fcnt,
            next_sec,
            free_secs,
        )
        raw_sb = prefix + struct.pack("<I", _xufs_crc32c(prefix))
        off = slot * 512
        buf[off : off + 64] = raw_sb
    return bytes(buf)


def build_x86_64_iso(ver: str, commit: str, build_dir: Path, out_dir: Path) -> int:
    _ = commit
    os_elf = build_dir / "os.elf"
    os_rel = build_dir / "os_release.elf"
    efi_bin = build_dir / "BOOTX64.EFI"
    bios_mbr = build_dir / "BIOS_MBR.BIN"
    bios_st2 = build_dir / "BIOS_ST2.BIN"
    disk_img = build_dir / "disk.img"
    for req in (os_elf, os_rel, efi_bin, bios_mbr, bios_st2, disk_img):
        if not req.is_file() or req.stat().st_size <= 0:
            raise FileNotFoundError(f"missing or empty required build artifact: {req}")

    os_bytes = os_elf.read_bytes()
    rel_bytes = os_rel.read_bytes()
    efi_bytes = efi_bin.read_bytes()
    mbr_bytes = bios_mbr.read_bytes()
    st2_bytes = bios_st2.read_bytes()
    installer_disk = inject_xufs_files(
        disk_img.read_bytes(),
        [
            ("/install/BOOTX64.EFI", efi_bytes, 1),
            ("/install/OS.ELF", os_bytes, 1),
            ("/install/OS_REL.ELF", rel_bytes, 1),
            ("/install/BIOS_MBR.BIN", mbr_bytes, 1),
            ("/install/BIOS_ST2.BIN", st2_bytes, 1),
        ],
    )

    iso_path = out_dir / f"xuos-{ver}-x86_64.iso"
    grub_mkrescue = shutil.which("grub-mkrescue")
    if grub_mkrescue:
        with tempfile.TemporaryDirectory(prefix="xuos-iso-") as tmp:
            stage = Path(tmp) / "iso_root"
            boot_dir = stage / "boot"
            grub_dir = boot_dir / "grub"
            grub_dir.mkdir(parents=True, exist_ok=True)

            shutil.copy2(os_elf, boot_dir / "os.elf")
            shutil.copy2(os_rel, boot_dir / "os_release.elf")
            with gzip.open(boot_dir / "disk.img.gz", "wb", compresslevel=6) as dst_f:
                dst_f.write(installer_disk)

            (grub_dir / "grub.cfg").write_text(render_grub_cfg(), encoding="utf-8")

            subprocess.run(
                [grub_mkrescue, "-o", str(iso_path), "-V", "XUOS", str(stage)],
                check=True,
            )
    else:
        esp_bytes = build_fat12_efi_shim("BOOTX64.EFI", efi_bytes)
        boot_gz_files = [
            ("OS.GZ", gzip_deterministic(os_bytes)),
            ("OS_REL.GZ", gzip_deterministic(rel_bytes)),
            ("DISK.GZ", gzip_deterministic(installer_disk)),
        ]
        write_pure_uefi_iso(esp_bytes, boot_gz_files, iso_path, vol_label="XUOS")

    size = iso_path.stat().st_size
    if size <= 1024 * 1024:
        raise ValueError(f"generated ISO looks unexpectedly small ({size} bytes): {iso_path}")
    with iso_path.open("rb") as fh:
        fh.seek(0x8001)
        pvd_sig = fh.read(5)
    if pvd_sig != b"CD001":
        raise ValueError(f"invalid ISO9660 primary volume descriptor signature: {pvd_sig!r}")

    digest = hashlib.sha256(iso_path.read_bytes()).hexdigest()
    print(f"PACKAGED {iso_path} ({size} bytes) sha256={digest}")
    return 0


def encode_sparse_xus(raw_bytes: bytes, block_size: int = 4096) -> bytes:
    if len(raw_bytes) % block_size != 0:
        pad = block_size - (len(raw_bytes) % block_size)
        raw_bytes = raw_bytes + (b"\x00" * pad)
    num_blocks = len(raw_bytes) // block_size
    mv = memoryview(raw_bytes)
    non_zero: list[tuple[int, bytes]] = []
    for idx in range(num_blocks):
        chunk = mv[idx * block_size : (idx + 1) * block_size]
        if any(chunk):
            non_zero.append((idx, bytes(chunk)))
    out = bytearray()
    out += struct.pack("<8sQII", b"XUSPARSE", len(raw_bytes), block_size, len(non_zero))
    for idx, chunk in non_zero:
        out += struct.pack("<I", idx)
        out += chunk
    return bytes(out)


def _fat_entry_83(name83: bytes, attr: int, first_clus: int, size: int) -> bytes:
    assert len(name83) == 11
    return struct.pack(
        "<11sBBBHHHHHHHI",
        name83,
        attr,
        0,
        0,
        0,
        0x598E,
        0x598E,
        (first_clus >> 16) & 0xFFFF,
        0,
        0x598E,
        first_clus & 0xFFFF,
        size,
    )


def _fat_name83(filename: str) -> bytes:
    if "." in filename:
        stem, ext = filename.split(".", 1)
    else:
        stem, ext = filename, ""
    assert len(stem) <= 8 and len(ext) <= 3, f"expected 8.3 name, got {filename}"
    return (stem.upper().ljust(8) + ext.upper().ljust(3)).encode("ascii")


def gzip_deterministic(data: bytes) -> bytes:
    return gzip.compress(data, compresslevel=6, mtime=0)


def build_fat12_efi_shim(efi_boot_name: str, efi_boot_bytes: bytes) -> bytes:
    """Build a minimal 512 KiB (1024x512B) spec-compliant FAT12 image holding ONLY \\EFI\\BOOT\\<name>."""
    if len(efi_boot_bytes) == 0 or len(efi_boot_bytes) > 480 * 1024:
        raise ValueError(f"EFI shim binary size out of 512 KiB FAT12 budget: {len(efi_boot_bytes)}")
    total_secs = 1024  # 512 KiB, 2048-byte CD-ROM aligned
    rsvd_secs = 1
    num_fats = 2
    fat_secs = 4
    root_secs = 1
    data_off_sec = rsvd_secs + num_fats * fat_secs + root_secs  # 10
    data_clus = total_secs - data_off_sec  # 1014 (< 4085 -> strictly FAT12)
    assert data_clus < 4085

    img = bytearray(total_secs * 512)
    fat_off = rsvd_secs * 512
    root_off = (rsvd_secs + num_fats * fat_secs) * 512
    data_off = data_off_sec * 512

    def clus_off(c: int) -> int:
        return data_off + (c - 2) * 512

    def fat12_set(c: int, val: int) -> None:
        v = val & 0xFFF
        for fcopy in range(num_fats):
            base = fat_off + fcopy * fat_secs * 512 + (c * 3) // 2
            if (c & 1) == 0:
                img[base] = v & 0xFF
                img[base + 1] = (img[base + 1] & 0xF0) | ((v >> 8) & 0x0F)
            else:
                img[base] = (img[base] & 0x0F) | ((v & 0x0F) << 4)
                img[base + 1] = (v >> 4) & 0xFF

    bpb = bytearray(512)
    bpb[0:3] = b"\xEB\x3C\x90"
    bpb[3:11] = b"MSDOS5.0"
    struct.pack_into("<HBHBHHBHHHII", bpb, 11, 512, 1, rsvd_secs, num_fats, 16, total_secs, 0xF8, fat_secs, 32, 64, 0, 0)
    bpb[36] = 0x80
    bpb[38] = 0x29
    struct.pack_into("<I11s8s", bpb, 39, 0x58554136, b"XUOS_EFI   ", b"FAT12   ")
    bpb[510:512] = b"\x55\xAA"
    img[0:512] = bpb

    fat12_set(0, 0xFF8)
    fat12_set(1, 0xFFF)
    fat12_set(2, 0xFFF)  # /EFI
    fat12_set(3, 0xFFF)  # /EFI/BOOT

    # Root dir (sector 9): volume label + EFI
    img[root_off : root_off + 32] = _fat_entry_83(b"XUOS_EFI   ", 0x08, 0, 0)
    img[root_off + 32 : root_off + 64] = _fat_entry_83(_fat_name83("EFI"), 0x10, 2, 0)

    # Cluster 2: /EFI -> ., .., BOOT (3)
    img[clus_off(2) : clus_off(2) + 32] = _fat_entry_83(b".          ", 0x10, 2, 0)
    img[clus_off(2) + 32 : clus_off(2) + 64] = _fat_entry_83(b"..         ", 0x10, 0, 0)
    img[clus_off(2) + 64 : clus_off(2) + 96] = _fat_entry_83(_fat_name83("BOOT"), 0x10, 3, 0)

    # Write /EFI/BOOT/<efi_boot_name> starting at cluster 4
    cnt = max(1, (len(efi_boot_bytes) + 511) // 512)
    first_c = 4
    for i in range(cnt):
        c = first_c + i
        fat12_set(c, (c + 1) if (i + 1 < cnt) else 0xFFF)
        chunk = efi_boot_bytes[i * 512 : (i + 1) * 512]
        off = clus_off(c)
        img[off : off + len(chunk)] = chunk

    img[clus_off(3) : clus_off(3) + 32] = _fat_entry_83(b".          ", 0x10, 3, 0)
    img[clus_off(3) + 32 : clus_off(3) + 64] = _fat_entry_83(b"..         ", 0x10, 2, 0)
    img[clus_off(3) + 64 : clus_off(3) + 96] = _fat_entry_83(_fat_name83(efi_boot_name), 0x20, first_c, len(efi_boot_bytes))
    return bytes(img)


def build_fat32_esp_files(
    efi_boot_name: str,
    efi_boot_bytes: bytes,
    boot_files: list[tuple[str, bytes]],
) -> bytes:
    payloads: list[tuple[str, bytes, str]] = [(efi_boot_name, efi_boot_bytes, "efiboot")]
    for fname, fdata in boot_files:
        payloads.append((fname, fdata, "boot"))
    data_file_clusters = sum((len(data) + 511) // 512 for _, data, _ in payloads if len(data) > 0)
    min_clus = max(66560, 4 + data_file_clusters + 512)
    rsvd_secs = 32
    num_fats = 2
    fat_secs = ((min_clus + 2) * 4 + 511) // 512
    total_secs = rsvd_secs + num_fats * fat_secs + min_clus
    # Align whole image to 2048-byte CD-ROM sector size
    if total_secs % 4 != 0:
        total_secs += 4 - (total_secs % 4)
    data_clus = total_secs - rsvd_secs - num_fats * fat_secs
    assert data_clus >= 65525, f"FAT32 requires >=65525 clusters, got {data_clus}"
    assert fat_secs * 128 >= data_clus + 2

    img = bytearray(total_secs * 512)
    fat_offset = rsvd_secs * 512
    data_offset = (rsvd_secs + num_fats * fat_secs) * 512

    def clus_off(c: int) -> int:
        return data_offset + (c - 2) * 512

    # Boot Sector (sector 0) and Backup Boot Sector (sector 6)
    bpb = bytearray(512)
    bpb[0:3] = b"\xEB\x58\x90"
    bpb[3:11] = b"MSDOS5.0"
    struct.pack_into("<HBHBHHBHHHII", bpb, 11, 512, 1, rsvd_secs, num_fats, 0, 0, 0xF8, 0, 32, 64, 0, total_secs)
    struct.pack_into("<IHHIHH", bpb, 36, fat_secs, 0, 0, 2, 1, 6)
    bpb[64] = 0x80
    bpb[66] = 0x29
    struct.pack_into("<I11s8s", bpb, 67, 0x58554136, b"XUOS_EFI   ", b"FAT32   ")
    bpb[510:512] = b"\x55\xAA"

    fsi = bytearray(512)
    struct.pack_into("<I", fsi, 0, 0x41615252)
    struct.pack_into("<I", fsi, 484, 0x61417272)
    struct.pack_into("<II", fsi, 488, data_clus - (4 + data_file_clusters), 6 + data_file_clusters)
    struct.pack_into("<I", fsi, 508, 0xAA550000)

    img[0:512] = bpb
    img[512:1024] = fsi
    img[6 * 512 : 7 * 512] = bpb
    img[7 * 512 : 8 * 512] = fsi

    def fat_set(clus: int, val: int) -> None:
        val32 = val & 0xFFFFFFFF
        struct.pack_into("<I", img, fat_offset + clus * 4, val32)
        struct.pack_into("<I", img, fat_offset + fat_secs * 512 + clus * 4, val32)

    fat_set(0, 0x0FFFFFF8)
    fat_set(1, 0x0FFFFFFF)
    for dclus in (2, 3, 4, 5):
        fat_set(dclus, 0x0FFFFFFF)

    # Cluster 2: / -> EFI (3), BOOT (5)
    root_dir = bytearray(512)
    root_dir[0:32] = _fat_entry_83(b"XUOS_EFI   ", 0x08, 0, 0)
    root_dir[32:64] = _fat_entry_83(_fat_name83("EFI"), 0x10, 3, 0)
    root_dir[64:96] = _fat_entry_83(_fat_name83("BOOT"), 0x10, 5, 0)
    img[clus_off(2) : clus_off(2) + 512] = root_dir

    # Cluster 3: /EFI -> ., .., BOOT (4)
    efi_dir = bytearray(512)
    efi_dir[0:32] = _fat_entry_83(b".          ", 0x10, 3, 0)
    efi_dir[32:64] = _fat_entry_83(b"..         ", 0x10, 0, 0)
    efi_dir[64:96] = _fat_entry_83(_fat_name83("BOOT"), 0x10, 4, 0)
    img[clus_off(3) : clus_off(3) + 512] = efi_dir

    efiboot_entries: list[bytes] = [
        _fat_entry_83(b".          ", 0x10, 4, 0),
        _fat_entry_83(b"..         ", 0x10, 3, 0),
    ]
    boot_entries: list[bytes] = [
        _fat_entry_83(b".          ", 0x10, 5, 0),
        _fat_entry_83(b"..         ", 0x10, 0, 0),
    ]

    next_clus = 6
    for fname, data, target_dir in payloads:
        cnt = max(1, (len(data) + 511) // 512)
        first_c = next_clus
        for i in range(cnt):
            c = first_c + i
            fat_set(c, (c + 1) if (i + 1 < cnt) else 0x0FFFFFFF)
            chunk = data[i * 512 : (i + 1) * 512]
            if chunk:
                off = clus_off(c)
                img[off : off + len(chunk)] = chunk
        next_clus += cnt
        ent = _fat_entry_83(_fat_name83(fname), 0x20, first_c, len(data))
        if target_dir == "efiboot":
            efiboot_entries.append(ent)
        else:
            boot_entries.append(ent)

    for idx, ent in enumerate(efiboot_entries):
        img[clus_off(4) + idx * 32 : clus_off(4) + (idx + 1) * 32] = ent
    for idx, ent in enumerate(boot_entries):
        img[clus_off(5) + idx * 32 : clus_off(5) + (idx + 1) * 32] = ent

    return bytes(img)


def _both32(v: int) -> bytes:
    return struct.pack("<II", v, v)


def _both16(v: int) -> bytes:
    return struct.pack("<HH", v, v)


def _iso_dir_rec(lba: int, size: int, flags: int, ident: bytes) -> bytes:
    rec_len = 33 + len(ident)
    if rec_len % 2 != 0:
        rec_len += 1
    out = bytearray(rec_len)
    out[0] = rec_len
    out[1] = 0
    out[2:10] = _both32(lba)
    out[10:18] = _both32(size)
    out[18:25] = bytes([126, 12, 14, 12, 0, 0, 0])
    out[25] = flags
    out[28:32] = _both16(1)
    out[32] = len(ident)
    out[33 : 33 + len(ident)] = ident
    return bytes(out)


def write_pure_uefi_iso(
    esp_bytes: bytes,
    boot_files: list[tuple[str, bytes]],
    iso_path: Path,
    vol_label: str = "XUOS ARM64",
) -> None:
    if len(esp_bytes) % 2048 != 0:
        esp_bytes = esp_bytes + (b"\x00" * (2048 - (len(esp_bytes) % 2048)))
    esp_secs = len(esp_bytes) // 2048
    esp_rba = 23
    cur_rba = esp_rba + esp_secs

    file_layout: list[tuple[str, bytes, int, int]] = []
    for fname, fdata in boot_files:
        pad = (2048 - (len(fdata) % 2048)) % 2048
        padded = fdata + (b"\x00" * pad)
        secs = len(padded) // 2048
        file_layout.append((fname, padded, cur_rba, len(fdata)))
        cur_rba += secs
    total_secs = cur_rba

    hdr = bytearray(esp_rba * 2048)

    # Sector 16: Primary Volume Descriptor
    pvd = hdr[16 * 2048 : 17 * 2048]
    pvd[0] = 1
    pvd[1:6] = b"CD001"
    pvd[6] = 1
    sys_b = vol_label.encode("ascii")[:32].ljust(32)
    vol_b = vol_label.replace(" ", "_").encode("ascii")[:32].ljust(32)
    pvd[8:40] = sys_b
    pvd[40:72] = vol_b
    pvd[80:88] = _both32(total_secs)
    pvd[120:124] = _both16(1)
    pvd[124:128] = _both16(1)
    pvd[128:132] = _both16(2048)
    pt_bytes = struct.pack("<BBIHBB", 1, 0, 20, 1, 0, 0) + struct.pack("<BBIH", 4, 0, 22, 1) + b"BOOT"
    pvd[132:140] = _both32(len(pt_bytes))
    struct.pack_into("<I", pvd, 140, 21)
    struct.pack_into(">I", pvd, 148, 0)
    root_rec = _iso_dir_rec(20, 2048, 0x02, b"\x00")
    pvd[156 : 156 + len(root_rec)] = root_rec
    pvd[881] = 1
    hdr[16 * 2048 : 17 * 2048] = pvd

    # Sector 17: El Torito Boot Record Volume Descriptor
    br = bytearray(2048)
    br[0] = 0
    br[1:6] = b"CD001"
    br[6] = 1
    br[7:39] = b"EL TORITO SPECIFICATION".ljust(32, b"\x00")
    struct.pack_into("<I", br, 0x47, 19)
    hdr[17 * 2048 : 18 * 2048] = br

    # Sector 18: Volume Descriptor Set Terminator
    term = bytearray(2048)
    term[0] = 255
    term[1:6] = b"CD001"
    term[6] = 1
    hdr[18 * 2048 : 19 * 2048] = term

    # Sector 19: El Torito Boot Catalog (Platform ID 0xEF = EFI, Boot Media 0 = No Emul)
    cat = bytearray(2048)
    val = bytearray(32)
    struct.pack_into("<BBH24sHBB", val, 0, 0x01, 0xEF, 0, b"XUOS".ljust(24, b"\x00"), 0, 0x55, 0xAA)
    words = struct.unpack_from("<16H", val, 0)
    chk = (-sum(words)) & 0xFFFF
    struct.pack_into("<H", val, 28, chk)
    cat[0:32] = val
    ent = bytearray(32)
    struct.pack_into("<BBHBBHI", ent, 0, 0x88, 0x00, 0x0000, 0x00, 0, 0, esp_rba)
    cat[32:64] = ent
    hdr[19 * 2048 : 20 * 2048] = cat

    # Sector 20: Root Directory
    rdir = bytearray(2048)
    pos = 0
    for rec in (
        _iso_dir_rec(20, 2048, 0x02, b"\x00"),
        _iso_dir_rec(20, 2048, 0x02, b"\x01"),
        _iso_dir_rec(22, 2048, 0x02, b"BOOT"),
        _iso_dir_rec(esp_rba, len(esp_bytes), 0x00, b"EFIBOOT.IMG;1"),
    ):
        rdir[pos : pos + len(rec)] = rec
        pos += len(rec)
    hdr[20 * 2048 : 21 * 2048] = rdir

    # Sector 21: Path Table
    hdr[21 * 2048 : 21 * 2048 + len(pt_bytes)] = pt_bytes

    # Sector 22: /BOOT Directory
    bdir = bytearray(2048)
    bpos = 0
    for rec in (
        _iso_dir_rec(22, 2048, 0x02, b"\x00"),
        _iso_dir_rec(20, 2048, 0x02, b"\x01"),
    ):
        bdir[bpos : bpos + len(rec)] = rec
        bpos += len(rec)
    for fname, _padded, flba, rsz in file_layout:
        ident = (fname.upper() + ";1").encode("ascii")
        rec = _iso_dir_rec(flba, rsz, 0x00, ident)
        assert bpos + len(rec) <= 2048
        bdir[bpos : bpos + len(rec)] = rec
        bpos += len(rec)
    hdr[22 * 2048 : 23 * 2048] = bdir

    with iso_path.open("wb") as fh:
        fh.write(hdr)
        fh.write(esp_bytes)
        for _fname, padded, _flba, _rsz in file_layout:
            fh.write(padded)


def build_arm64_iso(ver: str, commit: str, build_dir: Path, out_dir: Path) -> int:
    _ = commit
    a64 = build_dir / "arm64"
    efi_bin = a64 / "BOOTAA64.EFI"
    arm64_img = a64 / "arm64.img"
    rel_img = a64 / "arm64_release.img"
    mob_img = a64 / "arm64_mobile_release.img"
    disk_img = a64 / "disk.img"
    for req in (efi_bin, arm64_img, rel_img, mob_img, disk_img):
        if not req.is_file() or req.stat().st_size <= 0:
            raise FileNotFoundError(f"missing or empty required build artifact: {req}")

    efi_bytes = efi_bin.read_bytes()
    arm64_bytes = arm64_img.read_bytes()
    rel_bytes = rel_img.read_bytes()
    mob_bytes = mob_img.read_bytes()
    installer_disk = inject_xufs_files(
        disk_img.read_bytes(),
        [
            ("/install/BOOTAA64.EFI", efi_bytes, 1),
            ("/install/ARM64.IMG", arm64_bytes, 1),
            ("/install/RELEASE.IMG", rel_bytes, 1),
        ],
    )
    esp_bytes = build_fat12_efi_shim("BOOTAA64.EFI", efi_bytes)
    boot_gz_files = [
        ("ARM64.GZ", gzip_deterministic(arm64_bytes)),
        ("RELEASE.GZ", gzip_deterministic(rel_bytes)),
        ("MOBILE.GZ", gzip_deterministic(mob_bytes)),
        ("DISK.GZ", gzip_deterministic(installer_disk)),
    ]

    iso_path = out_dir / f"xuos-{ver}-arm64.iso"
    xorriso = shutil.which("xorriso")
    if xorriso:
        with tempfile.TemporaryDirectory(prefix="xuos-arm64-iso-") as tmp:
            stage = Path(tmp) / "iso_root"
            (stage / "BOOT").mkdir(parents=True, exist_ok=True)
            for fname, gz_bytes in boot_gz_files:
                (stage / "BOOT" / fname).write_bytes(gz_bytes)
            (stage / "efiboot.img").write_bytes(esp_bytes)
            subprocess.run(
                [
                    xorriso,
                    "-as",
                    "mkisofs",
                    "-R",
                    "-V",
                    "XUOS_ARM64",
                    "-e",
                    "efiboot.img",
                    "-no-emul-boot",
                    "-isohybrid-gpt-basdat",
                    "-o",
                    str(iso_path),
                    str(stage),
                ],
                check=True,
            )
    else:
        write_pure_uefi_iso(esp_bytes, boot_gz_files, iso_path, vol_label="XUOS ARM64")

    size = iso_path.stat().st_size
    if size <= 1024 * 1024:
        raise ValueError(f"generated ARM64 ISO looks unexpectedly small ({size} bytes): {iso_path}")
    with iso_path.open("rb") as fh:
        fh.seek(0x8001)
        pvd_sig = fh.read(5)
        fh.seek(0x8807)
        eltorito_sig = fh.read(23)
    if pvd_sig != b"CD001":
        raise ValueError(f"invalid ISO9660 primary volume descriptor signature: {pvd_sig!r}")
    if eltorito_sig != b"EL TORITO SPECIFICATION":
        raise ValueError(f"invalid El Torito signature: {eltorito_sig!r}")

    digest = hashlib.sha256(iso_path.read_bytes()).hexdigest()
    print(f"PACKAGED {iso_path} ({size} bytes) sha256={digest}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Package XuOS QEMU image release bundles and ISO.")
    ap.add_argument("--arch", required=True, choices=("x86_64", "x86_64-iso", "arm64", "arm64-iso", "embedded"))
    ap.add_argument("--version", required=True)
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("--commit", default="")
    args = ap.parse_args()

    ver = normalize_version(args.version)
    build_dir = Path(args.build_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    if args.arch == "x86_64-iso":
        return build_x86_64_iso(ver, args.commit, build_dir, out_dir)
    if args.arch == "arm64-iso":
        return build_arm64_iso(ver, args.commit, build_dir, out_dir)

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
