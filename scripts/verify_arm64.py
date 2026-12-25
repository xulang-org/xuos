#!/usr/bin/env python3
"""Verify all 11 ARM64 `.xex` binaries (header + W^X + per-page SHA-256) and run full-stack `qemu-system-aarch64` OS + `.xapp` + interactive shell checks."""

import hashlib
import os
from pathlib import Path
import platform
import re
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import threading

from verify_helpers import must_match_regex, must_parse_int, must_parse_kv, parse_kv_tokens, scaled_timeout


ROOT = Path(__file__).resolve().parent.parent
BUILD_ARM64 = ROOT / "build" / "arm64"
QEMU_AARCH64 = os.environ.get("QEMU_AARCH64", "qemu-system-aarch64")

XEX_MAGIC = 0x00584558
XEX_VERSION = 1
XEX_ARCH_ARM64 = 2
XEX_ABI_XUCORE = 0x03000000
XEX_FLAG_PIE = 1
XEX_FLAG_WX_STRICT = 2
XEX_FLAG_SIGNED = 4
XEX_PERM_W = 2
XEX_PERM_X = 4
XEX_PAGE_SIZE = 4096

XEX_FILES = [
    BUILD_ARM64 / "app_arm64.xex",
    BUILD_ARM64 / "xucore_native_arm64.xex",
    BUILD_ARM64 / "xuos_hosted_arm64.xex",
    BUILD_ARM64 / "xudesktop_arm64.xex",
    BUILD_ARM64 / "xubrowser_arm64.xex",
    BUILD_ARM64 / "xuscope_arm64.xex",
    BUILD_ARM64 / "xuforge_arm64.xex",
    BUILD_ARM64 / "xuprompt_arm64.xex",
    BUILD_ARM64 / "xufolio_arm64.xex",
    BUILD_ARM64 / "xuatelier_arm64.xex",
    BUILD_ARM64 / "xuhallmark_arm64.xex",
    BUILD_ARM64 / "xuinstaller_arm64.xex",
    BUILD_ARM64 / "xudisplayd_arm64.xex",
    BUILD_ARM64 / "xuxunpd_arm64.xex",
    BUILD_ARM64 / "xupkgd_arm64.xex",
    BUILD_ARM64 / "xunetd_arm64.xex",
    BUILD_ARM64 / "xuaudiod_arm64.xex",
    BUILD_ARM64 / "xumobile_arm64.xex",
    BUILD_ARM64 / "xuembedded_arm64.xex",
]


def detect_with_horizon(xex_path: Path) -> bool:
    env_val = os.environ.get("WITH_HORIZON")
    if env_val is not None and env_val != "":
        return env_val == "1"
    return xex_path.is_file()


def active_xex_files() -> list[Path]:
    with_horizon = detect_with_horizon(BUILD_ARM64 / "xubrowser_arm64.xex")
    if with_horizon:
        return list(XEX_FILES)
    return [p for p in XEX_FILES if p.name != "xubrowser_arm64.xex"]


class PipeEchoWorker:
    """Named-FIFO loopback TCP echo worker for QEMU user-net `guestfwd=tcp:10.0.2.100:8080..8083`."""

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
            for fd in (fd_r, fd_w):
                if fd >= 0:
                    try:
                        os.close(fd)
                    except OSError:
                        pass

    def stop(self):
        self._stop.set()


def qemu_accel_args() -> list[str]:
    if sys.platform == "darwin" and platform.machine() == "arm64":
        return ["-accel", "hvf", "-cpu", "host"]
    return ["-accel", "tcg,thread=multi", "-cpu", "max"]


def verify_xex_binary(path: Path) -> tuple[bool, str]:
    if not path.is_file():
        return False, f"missing file {path}"
    data = path.read_bytes()
    if len(data) < 128:
        return False, f"{path.name}: file too small ({len(data)} bytes)"

    (
        magic,
        version,
        arch,
        abi_class,
        flags,
        entry_rva,
        _stack_pages,
        _tls_size,
        _tls_align,
        _min_ver,
        seg_off,
        seg_count,
        _cap_count,
        _cap_off,
        _reloc_off,
        _reloc_count,
        hash_off,
        hash_page_count,
        page_shift,
    ) = struct.unpack_from("<IHHIIQIIIIIIHHIIIIB", data, 0)

    if magic != XEX_MAGIC:
        return False, f"{path.name}: bad magic 0x{magic:08x}"
    if version != XEX_VERSION:
        return False, f"{path.name}: bad version {version}"
    if arch != XEX_ARCH_ARM64:
        return False, f"{path.name}: expected XEX_ARCH_ARM64 (2), got {arch}"
    if abi_class != XEX_ABI_XUCORE:
        return False, f"{path.name}: bad ABI 0x{abi_class:08x}"
    req_flags = XEX_FLAG_PIE | XEX_FLAG_WX_STRICT | XEX_FLAG_SIGNED
    if (flags & req_flags) != req_flags:
        return False, f"{path.name}: missing required flags (0x{flags:x})"
    if page_shift != 12:
        return False, f"{path.name}: unexpected page_shift {page_shift}"
    if seg_count == 0 or seg_off + seg_count * 48 > len(data):
        return False, f"{path.name}: invalid segment table"

    entry_in_exec = False
    page_idx = 0
    for si in range(seg_count):
        kind, sflags, vaddr_rva, memsz, file_off, filesz, _align = struct.unpack_from(
            "<IIQQQQQ", data, seg_off + si * 48
        )
        if (sflags & (XEX_PERM_W | XEX_PERM_X)) == (XEX_PERM_W | XEX_PERM_X):
            return False, f"{path.name}: W^X violation in segment {si} (kind={kind})"
        if (sflags & XEX_PERM_X) != 0 and vaddr_rva <= entry_rva < vaddr_rva + memsz:
            entry_in_exec = True
        seg_pages = (filesz + XEX_PAGE_SIZE - 1) // XEX_PAGE_SIZE
        if filesz == 0 and kind == 1:
            seg_pages = 1
        for sp in range(seg_pages):
            if page_idx >= hash_page_count:
                return False, f"{path.name}: hash_page_count too small"
            off = file_off + sp * XEX_PAGE_SIZE
            remain = max(0, min(XEX_PAGE_SIZE, (file_off + filesz) - off))
            chunk = data[off : off + remain]
            if len(chunk) < XEX_PAGE_SIZE:
                chunk = chunk + b"\x00" * (XEX_PAGE_SIZE - len(chunk))
            expected = data[hash_off + page_idx * 32 : hash_off + (page_idx + 1) * 32]
            actual = hashlib.sha256(chunk).digest()
            if actual != expected:
                return False, f"{path.name}: SHA-256 mismatch at page {page_idx}"
            page_idx += 1

    if not entry_in_exec:
        return False, f"{path.name}: entry_rva 0x{entry_rva:x} not inside executable segment"
    if page_idx != hash_page_count:
        return False, f"{path.name}: hashed {page_idx} pages != hash_page_count {hash_page_count}"

    return True, f"{len(data) // 1024} KiB, {seg_count} segs, {hash_page_count} SHA-256 pages OK"


def verify_fat32_persisted_file(
    img_path: Path,
    path_83: tuple[str, ...],
    expected_size: int,
    expected_head: bytes,
    expected_tail: bytes,
) -> tuple[bool, str]:
    raw = img_path.read_bytes()
    part_lba = struct.unpack_from("<Q", raw, 2 * 512 + 32)[0]
    bpb = raw[part_lba * 512 : (part_lba + 1) * 512]
    spc = bpb[13]
    rsvd = struct.unpack_from("<H", bpb, 14)[0]
    nfats = bpb[16]
    fatsz = struct.unpack_from("<I", bpb, 36)[0]
    root_clus = struct.unpack_from("<I", bpb, 44)[0]
    fat1_off = (part_lba + rsvd) * 512
    fat1 = raw[fat1_off : fat1_off + fatsz * 512]
    if nfats >= 2:
        fat2_off = (part_lba + rsvd + fatsz) * 512
        fat2 = raw[fat2_off : fat2_off + fatsz * 512]
        if fat1 != fat2:
            return False, "FAT1 and FAT2 tables diverged after write"
    data_lba = part_lba + rsvd + nfats * fatsz

    def next_clus(c: int) -> int:
        return struct.unpack_from("<I", fat1, c * 4)[0] & 0x0FFFFFFF

    def read_chain(first_c: int) -> bytes:
        out = bytearray()
        c = first_c
        steps = 0
        while 2 <= c < 0x0FFFFFF8 and steps < 256:
            lba = data_lba + (c - 2) * spc
            out.extend(raw[lba * 512 : (lba + spc) * 512])
            c = next_clus(c)
            steps += 1
        return bytes(out)

    cur_clus = root_clus
    cur_size = 0
    for idx, name11 in enumerate(path_83):
        target = name11.encode("ascii")
        dir_bytes = read_chain(cur_clus)
        found = False
        for off in range(0, len(dir_bytes), 32):
            fb0 = dir_bytes[off]
            if fb0 == 0:
                break
            if fb0 == 0xE5 or dir_bytes[off + 11] == 0x0F:
                continue
            if dir_bytes[off : off + 11] == target:
                hi = struct.unpack_from("<H", dir_bytes, off + 20)[0]
                lo = struct.unpack_from("<H", dir_bytes, off + 26)[0]
                cur_clus = (hi << 16) | lo
                cur_size = struct.unpack_from("<I", dir_bytes, off + 28)[0]
                is_dir = (dir_bytes[off + 11] & 0x10) != 0
                if idx + 1 < len(path_83) and not is_dir:
                    return False, f"{name11!r} is not a directory"
                found = True
                break
        if not found:
            return False, f"entry {name11!r} not found on FAT32 image"
    if cur_size != expected_size:
        return False, f"size={cur_size} != expected {expected_size}"
    payload = read_chain(cur_clus)[:cur_size]
    if not payload.startswith(expected_head) or not payload.endswith(expected_tail):
        return False, f"payload mismatch: head={payload[:28]!r} tail={payload[-24:]!r}"
    return True, "OK"


def fat32_vfat_checksum(short11: bytes) -> int:
    s = 0
    for b in short11:
        s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
    return s


def verify_fat32_vfat_lfn_file(
    img_path: Path,
    dir_83: str,
    expected_lfn: str,
    expected_payload: bytes,
) -> tuple[bool, str]:
    raw = img_path.read_bytes()
    part_lba = struct.unpack_from("<Q", raw, 2 * 512 + 32)[0]
    bpb = raw[part_lba * 512 : (part_lba + 1) * 512]
    spc = bpb[13]
    rsvd = struct.unpack_from("<H", bpb, 14)[0]
    nfats = bpb[16]
    fatsz = struct.unpack_from("<I", bpb, 36)[0]
    root_clus = struct.unpack_from("<I", bpb, 44)[0]
    fat1_off = (part_lba + rsvd) * 512
    fat1 = raw[fat1_off : fat1_off + fatsz * 512]
    data_lba = part_lba + rsvd + nfats * fatsz

    def next_clus(c: int) -> int:
        return struct.unpack_from("<I", fat1, c * 4)[0] & 0x0FFFFFFF

    def read_chain(first_c: int) -> bytes:
        out = bytearray()
        c = first_c
        steps = 0
        while 2 <= c < 0x0FFFFFF8 and steps < 256:
            lba = data_lba + (c - 2) * spc
            out.extend(raw[lba * 512 : (lba + spc) * 512])
            c = next_clus(c)
            steps += 1
        return bytes(out)

    root_bytes = read_chain(root_clus)
    sub_clus = 0
    for off in range(0, len(root_bytes), 32):
        if root_bytes[off] == 0:
            break
        if root_bytes[off : off + 11] == dir_83.encode("ascii"):
            hi = struct.unpack_from("<H", root_bytes, off + 20)[0]
            lo = struct.unpack_from("<H", root_bytes, off + 26)[0]
            sub_clus = (hi << 16) | lo
            break
    if sub_clus < 2:
        return False, f"directory {dir_83!r} not found"

    sub_bytes = read_chain(sub_clus)
    lfn_parts: dict[int, str] = {}
    lfn_chk = -1
    char_offs = (1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30)
    for off in range(0, len(sub_bytes), 32):
        b0 = sub_bytes[off]
        if b0 == 0:
            break
        if b0 == 0xE5:
            lfn_parts.clear()
            lfn_chk = -1
            continue
        attr = sub_bytes[off + 11]
        if attr == 0x0F:
            if (b0 & 0x40) != 0:
                lfn_parts.clear()
                lfn_chk = sub_bytes[off + 13]
            seq = b0 & 0x1F
            chars: list[str] = []
            for co in char_offs:
                cp = struct.unpack_from("<H", sub_bytes, off + co)[0]
                if cp in (0x0000, 0xFFFF):
                    break
                chars.append(chr(cp))
            lfn_parts[seq] = "".join(chars)
        elif (attr & 0x08) == 0:
            short11 = sub_bytes[off : off + 11]
            if lfn_parts and lfn_chk == fat32_vfat_checksum(short11):
                full_name = "".join(lfn_parts[k] for k in sorted(lfn_parts))
                if full_name == expected_lfn:
                    hi = struct.unpack_from("<H", sub_bytes, off + 20)[0]
                    lo = struct.unpack_from("<H", sub_bytes, off + 26)[0]
                    fclus = (hi << 16) | lo
                    fsize = struct.unpack_from("<I", sub_bytes, off + 28)[0]
                    data = read_chain(fclus)[:fsize]
                    if data != expected_payload:
                        return False, f"VFAT payload mismatch: {data!r}"
                    return True, "OK"
            lfn_parts.clear()
            lfn_chk = -1
    return False, f"VFAT LFN {expected_lfn!r} not found in {dir_83!r}"


def verify_ext2_persisted_file(
    img_path: Path,
    rel_parts: tuple[str, ...],
    expected_size: int,
    expected_head: bytes,
    expected_tail: bytes,
    expected_free_blocks: int,
    expected_free_inodes: int,
    expected_min_ino: int = 1,
    absent_parts: tuple[str, ...] | None = None,
    require_dblind: bool = False,
    expected_i_blocks: int | None = None,
) -> tuple[bool, str]:
    raw = img_path.read_bytes()
    sb_off = 1024
    tot_inos, tot_blks, _rsvd, free_blks, free_inos, first_data, log_bsz = struct.unpack_from(
        "<7I", raw, sb_off
    )
    blks_per_grp, _frags_per_grp, inos_per_grp = struct.unpack_from("<3I", raw, sb_off + 32)
    magic = struct.unpack_from("<H", raw, sb_off + 56)[0]
    if magic != 0xEF53:
        return False, f"bad ext2 magic 0x{magic:04x}"
    if free_blks != expected_free_blocks or free_inos != expected_free_inodes:
        return False, f"superblock free_blks={free_blks} (exp {expected_free_blocks}), free_inos={free_inos} (exp {expected_free_inodes})"
    bsz = 1024 << log_bsz
    ptrs_per_blk = bsz // 4
    num_groups = ((tot_blks - first_data) + blks_per_grp - 1) // blks_per_grp
    bgd_off = (first_data + 1 if bsz == 1024 else 1) * bsz
    sum_fb = 0
    sum_fi = 0
    sum_dirs = 0
    itables: list[int] = []
    for g in range(num_groups):
        _bbmp, _ibmp, itab_blk, bg_fb, bg_fi, bg_dirs = struct.unpack_from("<IIIHHH", raw, bgd_off + g * 32)
        itables.append(itab_blk)
        sum_fb += bg_fb
        sum_fi += bg_fi
        sum_dirs += bg_dirs
    if sum_fb != expected_free_blocks or sum_fi != expected_free_inodes or sum_dirs < 2:
        return False, f"multi-BG BGD sum mismatch: groups={num_groups} fb={sum_fb} fi={sum_fi} dirs={sum_dirs}"

    def read_inode(ino: int) -> bytes:
        grp = (ino - 1) // inos_per_grp
        local_idx = (ino - 1) % inos_per_grp
        off = itables[grp] * bsz + local_idx * 128
        return raw[off : off + 128]

    def read_ptr(blk_num: int, idx: int) -> int:
        if blk_num == 0:
            return 0
        return struct.unpack_from("<I", raw, blk_num * bsz + idx * 4)[0]

    def map_logical_blk(ino_bytes: bytes, lblk: int) -> int:
        if lblk < 12:
            return struct.unpack_from("<I", ino_bytes, 40 + lblk * 4)[0]
        if lblk < 12 + ptrs_per_blk:
            ind1 = struct.unpack_from("<I", ino_bytes, 88)[0]
            return read_ptr(ind1, lblk - 12)
        base2 = 12 + ptrs_per_blk
        p2 = ptrs_per_blk * ptrs_per_blk
        if lblk < base2 + p2:
            ind2 = struct.unpack_from("<I", ino_bytes, 92)[0]
            rel2 = lblk - base2
            l1 = read_ptr(ind2, rel2 // ptrs_per_blk)
            return read_ptr(l1, rel2 % ptrs_per_blk)
        base3 = base2 + p2
        ind3 = struct.unpack_from("<I", ino_bytes, 96)[0]
        rel3 = lblk - base3
        l1 = read_ptr(ind3, rel3 // p2)
        l2 = read_ptr(l1, (rel3 // ptrs_per_blk) % ptrs_per_blk)
        return read_ptr(l2, rel3 % ptrs_per_blk)

    def read_inode_data(ino_bytes: bytes) -> bytes:
        sz = struct.unpack_from("<I", ino_bytes, 4)[0]
        nblks = (sz + bsz - 1) // bsz
        out = bytearray()
        for lblk in range(nblks):
            pblk = map_logical_blk(ino_bytes, lblk)
            if pblk == 0:
                out.extend(b"\x00" * bsz)
            else:
                out.extend(raw[pblk * bsz : (pblk + 1) * bsz])
        return bytes(out[:sz])

    def lookup_path(parts: tuple[str, ...]) -> int:
        c_ino = 2
        for part in parts:
            dino = read_inode(c_ino)
            dbytes = read_inode_data(dino)
            off = 0
            found_ino = 0
            while off + 8 <= len(dbytes):
                de_ino, de_rec, de_nlen, _de_ft = struct.unpack_from("<IHBB", dbytes, off)
                if de_rec < 8:
                    break
                if de_ino != 0 and dbytes[off + 8 : off + 8 + de_nlen].decode("utf-8", "replace") == part:
                    found_ino = de_ino
                    break
                off += de_rec
            if found_ino == 0:
                return 0
            c_ino = found_ino
        return c_ino

    if absent_parts is not None and lookup_path(absent_parts) != 0:
        return False, f"old renamed ext2 path {absent_parts!r} still present"

    cur_ino = lookup_path(rel_parts)
    if cur_ino == 0:
        return False, f"ext2 path {rel_parts!r} not found"
    if cur_ino < expected_min_ino:
        return False, f"expected multi-BG inode >= {expected_min_ino}, got {cur_ino}"

    fino = read_inode(cur_ino)
    fsize = struct.unpack_from("<I", fino, 4)[0]
    if fsize != expected_size:
        return False, f"ext2 file size={fsize} != expected {expected_size}"
    if require_dblind and struct.unpack_from("<I", fino, 92)[0] == 0:
        return False, "expected non-zero doubly-indirect i_block[13] pointer"
    if expected_i_blocks is not None:
        iblocks = struct.unpack_from("<I", fino, 28)[0]
        if iblocks != expected_i_blocks:
            return False, f"ext2 i_blocks={iblocks} != expected {expected_i_blocks}"
    payload = read_inode_data(fino)
    if not payload.startswith(expected_head) or not payload.endswith(expected_tail):
        return False, f"ext2 payload mismatch: head={payload[:28]!r} tail={payload[-24:]!r}"
    return True, "OK"


def verify_qemu_arm64() -> tuple[bool, str]:
    elf = BUILD_ARM64 / "arm64.elf"
    kimg = BUILD_ARM64 / "arm64.img"
    disk = BUILD_ARM64 / "disk.img"
    nvme_img = ROOT / "build" / "nvme.img"
    sata_img = ROOT / "build" / "sata.img"
    if not elf.is_file():
        return False, f"missing kernel ELF {elf}"
    if not kimg.is_file():
        return False, f"missing kernel Image {kimg}"
    if not disk.is_file():
        return False, f"missing ARM64 disk image {disk}"
    if not nvme_img.is_file():
        return False, f"missing external FAT32 disk image {nvme_img}"
    if not sata_img.is_file():
        return False, f"missing external ext2 disk image {sata_img}"

    with tempfile.TemporaryDirectory(prefix="xuos_a64_") as tmpdir:
        tmp_disk = Path(tmpdir) / "disk.img"
        tmp_nvme = Path(tmpdir) / "nvme.img"
        tmp_sata = Path(tmpdir) / "sata.img"
        shutil.copyfile(disk, tmp_disk)
        shutil.copyfile(nvme_img, tmp_nvme)
        subprocess.check_call([sys.executable, str(ROOT / "scripts" / "mkext2.py"), "--size-mib", "12", str(tmp_sata)])
        pipe_bases = [os.path.join(tmpdir, f"echo_{i}") for i in range(4)]
        workers = [PipeEchoWorker(pb) for pb in pipe_bases]
        for w in workers:
            w.start()

        netdev_opts = ",".join(
            ["user,id=n0"]
            + [f"guestfwd=tcp:10.0.2.100:{8080 + i}-chardev:tcpecho{i}" for i in range(4)]
        )
        chardev_args: list[str] = []
        for i, pb in enumerate(pipe_bases):
            chardev_args.extend(["-chardev", f"pipe,id=tcpecho{i},path={pb}"])

        cmd = [
            QEMU_AARCH64,
            *qemu_accel_args(),
            "-M",
            "virt",
            "-global",
            "virtio-mmio.force-legacy=false",
            "-m",
            "512M",
            "-smp",
            "2",
            "-display",
            "none",
            "-serial",
            "stdio",
            "-monitor",
            "none",
            "-kernel",
            str(kimg),
            "-drive",
            f"file={tmp_disk},if=none,format=raw,id=hd0",
            "-device",
            "virtio-blk-device,drive=hd0",
            "-drive",
            f"file={tmp_nvme},if=none,format=raw,id=hd1",
            "-device",
            "virtio-blk-device,drive=hd1",
            "-drive",
            f"file={tmp_sata},if=none,format=raw,id=hd2",
            "-device",
            "virtio-blk-device,drive=hd2",
            "-device",
            "virtio-gpu-device,xres=1280,yres=800",
            "-device",
            "virtio-keyboard-device",
            "-device",
            "virtio-tablet-device",
            "-device",
            "virtio-rng-device",
            *chardev_args,
            "-netdev",
            netdev_opts,
            "-device",
            "virtio-net-device,netdev=n0",
        ]
        try:
            completed = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=scaled_timeout(90))
        except subprocess.TimeoutExpired as exc:
            for w in workers:
                w.stop()
            out = (exc.stdout or b"").decode("utf-8", errors="replace")
            return False, f"QEMU timed out after 90s:\n{out}"
        except OSError as exc:
            for w in workers:
                w.stop()
            return False, f"failed to launch {QEMU_AARCH64}: {exc}"
        finally:
            for w in workers:
                w.stop()

        out = completed.stdout.decode("utf-8", errors="replace")
        if completed.returncode != 0:
            return False, f"rc={completed.returncode}\n{out.strip()}"

        must_parse_int(out, r"XUOS-ARM64\s+BOOT:\s+EL(\d+)", "arm64_boot", eq_val=1)
        must_match_regex(out, r"XUOS-ARM64\s+XKERNEL\+SCHED:\s+PASS", "arm64_sched")
        must_match_regex(out, r"XUOS-ARM64\s+MMU48:\s+PASS", "arm64_mmu48")
        must_parse_int(out, r"XUOS-ARM64\s+SMP2:\s+PASS\s+\(sum=(\d+)\)", "arm64_smp2", eq_val=2000)

        m_xex = must_match_regex(out, r"XUOS-ARM64\s+XEX\s+PASS\s+\[arm64\s+pid=(\d+)([^\]]*)\]", "arm64_xex")
        if int(m_xex.group(1), 10) != 77:
            raise AssertionError(f"[arm64_xex] Expected pid=77, got {m_xex.group(1)}")
        xex_kv = parse_kv_tokens(m_xex.group(2))
        required_xex_kv = (
            "mlkem", "mldsa", "sm3_sm4", "zuc", "sm2", "secp256k1", "p256", "p384",
            "p521", "x448", "ed448", "ristretto255", "blake2b", "xchacha20",
            "hkdf_pbkdf2", "cshake_kmac", "cmac_siv", "gcmsiv_kw", "blake2s_ocb3",
            "siphash_eax", "ascon", "xts_rmd160", "xsalsa_sha512t", "kt128_drbg",
            "tuple_ff1", "kt256_ff3", "aegis_drbg", "hashdrbg_kbkdf",
            "asconcxof_kdm56c", "h2c9380_hpkekdf",
        )
        bad_xex = {k: xex_kv.get(k) for k in required_xex_kv if xex_kv.get(k) != "OK"}
        if bad_xex:
            raise AssertionError(f"[arm64_xex] Missing/failed crypto tokens: {bad_xex}")

        must_parse_int(out, r"XUOS-ARM64\s+COW\+XEX:\s+PASS\s+\([^\)]*cow_faults=(\d+)", "arm64_cow", min_val=1)
        must_parse_int(out, r"XUOS-ARM64\s+COW\+XEX:\s+PASS\s+\([^\)]*syscalls=(\d+)", "arm64_cow", min_val=1)
        must_parse_int(out, r"XUOS-ARM64\s+BLK\+XUFS:\s+PASS\s+\(files=(\d+)/", "arm64_blk", min_val=1)

        m_ext = must_match_regex(out, r"XUOS-ARM64\s+EXT-VOLUMES:\s+PASS\s+\(([^)]+)\)", "arm64_ext_volumes")
        ext_kv = parse_kv_tokens(m_ext.group(1))
        want_ext = {
            "fat32": "/Volumes/NVMe",
            "vfat+rw+rename": "OK",
            "ext2": "/Volumes/SATA",
            "multi-bg+dblind300k+bfs_dirs+rename": "OK",
            "bcache_wb+pdflush+sync": "OK",
        }
        for k, v in want_ext.items():
            if ext_kv.get(k) != v:
                raise AssertionError(f"[arm64_ext_volumes] Expected {k}={v!r}, got {ext_kv.get(k)!r} in {ext_kv}")

        m_vgpu = must_match_regex(out, r"XUOS-ARM64\s+VGPU\+INPUT:\s+PASS\s+\((\d+)x(\d+)x(\d+)\s+inputs=(\d+)\)", "arm64_vgpu")
        if (int(m_vgpu.group(1)), int(m_vgpu.group(2)), int(m_vgpu.group(3))) != (1280, 800, 32) or int(m_vgpu.group(4)) < 2:
            raise AssertionError(f"[arm64_vgpu] Unexpected display/input params: {m_vgpu.groups()}")
        must_match_regex(out, r"XUOS-ARM64\s+RNG\+RTC:\s+PASS", "arm64_rng_rtc")
        must_match_regex(out, r"XUOS-ARM64\s+VIRTIO-NET:\s+PASS", "arm64_net")
        must_match_regex(out, r"XUOS-ARM64\s+XUNATIVE\.XAPP:\s+PASS", "arm64_xunative")
        must_match_regex(out, r"XUOS-ARM64\s+XUHOSTED\.XAPP:\s+PASS", "arm64_xuhosted")
        with_horizon = detect_with_horizon(BUILD_ARM64 / "xubrowser_arm64.xex")
        want_gui = 11 if with_horizon else 10
        if not with_horizon:
            must_parse_kv(out, "XUBROWSER", "arm64_xubrowser_skip", eq={"external": "absent"})
        else:
            must_parse_kv(
                out,
                "XUBROWSER",
                "arm64_xubrowser",
                eq={"ABI": "xuos"},
                eq_ints={"zcfb": 1, "ninp": 1, "nloc": 1, "npwr": 1, "nnet": 1, "ntel": 1, "nipc": 1, "nvfs": 1},
                min_ints={"h1": 1},
            )
        must_parse_kv(out, "DESKTOP-COMP", "arm64_desktop_comp", eq={"work_area": "1280x708", "insets": "28/64", "snap_crc": "OK", "tamper_reject": "OK"})
        must_parse_kv(out, "DISPLAYD", "arm64_displayd", eq={"ABI": "xuos", "wire": "OK", "snap_crc": "OK", "tamper_reject": "OK", "master": "OK", "fence": "OK", "vmo_blit": "OK", "alpha_blend": "OK"}, eq_ints={"proto": 1, "surfaces": 3, "hit_id": 3, "zcfb": 1}, min_ints={"dirty_px": 1, "h1": 1, "h2": 1})
        must_parse_kv(out, "EMBEDDED-HMI", "arm64_embedded_hmi", eq={"ABI": "xuos", "scanout": "strip_dma", "panel": "480x320", "focus_wrap": "OK", "modal_trap": "OK"}, eq_ints={"strip_rows": 32, "sram_kib": 60, "zcfb": 1}, min_ints={"strips": 20, "h1": 1, "h2": 1})
        must_parse_kv(out, "XUINSTALLER", "arm64_xuinstaller", eq={"ABI": "xuos", "arch": "arm64"}, eq_ints={"zcfb": 1, "ninp": 1, "nnet": 1, "nvfs": 1}, min_ints={"h1": 1, "h2": 1})
        must_parse_kv(out, "PROFILE-ISO", "arm64_profile_iso", eq={"desktop_deny_mobile": "OK"})
        m_gui = must_match_regex(out, r"XUOS-ARM64\s+GUI-XAPPS\s+\((\d+)/(\d+)\):\s+PASS", "arm64_gui_xapps")
        if int(m_gui.group(1)) != want_gui or int(m_gui.group(2)) != want_gui:
            raise AssertionError(f"[arm64_gui_xapps] Expected {want_gui}/{want_gui} GUI apps, got {m_gui.groups()}")
        must_parse_kv(out, "HERALD", "arm64_herald", eq={"ABI": "xuos", "profile": "desktop", "cycle_reject": "OK", "backoff": "100/200/400", "budget_stop": "OK", "wire": "OK"}, eq_ints={"proto": 1, "started": 5, "skipped": 2})
        must_parse_kv(out, "LIFECYCLED", "arm64_lifecycled", eq={"ABI": "xuos", "profile": "desktop", "mode": "advisory", "pinned_safe": "OK", "audio_kept": "OK", "emb_static": "OK"}, eq_ints={"frozen": 0, "evicted": 0}, min_ints={"xapps": 10, "free_kib": 1})
        must_parse_kv(out, "POWERD", "arm64_powerd", eq={"ABI": "xuos", "profile": "desktop", "cap_power": "OK", "wl_block": "OK", "sleep": "s3", "emb_sleep": "wfi_retention"}, eq_ints={"opp_nom": 3200, "opp_therm": 1800})
        must_parse_kv(out, "PORTALD", "arm64_portald", eq={"ABI": "xuos", "profile": "desktop", "grant": "session", "vnode_ro_read": "OK", "write_deny": "OK", "re_dup_deny": "OK", "etc_rw_deny": "OK", "chan_xfer": "OK", "bg_cam_deny": "OK", "emb_static": "OK"})
        must_parse_kv(out, "PKGD", "arm64_pkgd", eq={"id": "org.xulang.pkgd", "sha256": "ok", "sig": "ok", "ed25519": "ok", "mldsa65": "ok", "vfs_cap": "ok", "crash_cap": "ok", "anti_rollback": "ok"})
        must_parse_kv(
            out,
            "NETD",
            "arm64_netd",
            eq={
                "ABI": "xuos",
                "profile": "desktop",
                "backend": "virtio-mmio",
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
            out,
            "A64-TLS13",
            "arm64_tls13",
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
            "arm64_tcp_window",
            eq={
                "fast_retx": "OK",
                "rto_backoff": "OK",
                "rwnd_flow": "OK",
                "ooo_4seg": "OK",
            },
            eq_ints={"tx_ring": 8, "leak": 0},
        )
        m_sysd = must_match_regex(out, r"XUOS-ARM64\s+SYSD\s+\((\d+)/(\d+)\):\s+PASS", "arm64_sysd")
        if (int(m_sysd.group(1)), int(m_sysd.group(2))) != (6, 6):
            raise AssertionError(f"[arm64_sysd] Expected 6/6 system daemons, got {m_sysd.groups()}")

        drvhost_rows = {}
        for mh in re.finditer(r"(?m)^\[A64-DRVHOST\]\s+([^\r\n]+)\r?$", out):
            kv = parse_kv_tokens(mh.group(1))
            if "dev" in kv:
                drvhost_rows[kv["dev"]] = kv
        for rdev in ("virtio-mmio-rng", "virtio-mmio-blk1", "virtio-mmio-net", "virtio-mmio-gpu2d", "virtio-mmio-touch"):
            row = drvhost_rows.get(rdev)
            if not row:
                raise AssertionError(f"[arm64_drvhost] Missing [A64-DRVHOST] line for {rdev!r}:\n{out}")
            if row.get("el") != "0" or row.get("iommu") != "smmuv3" or row.get("proxy") != "OK" or row.get("reclaim") != "OK" or row.get("leak") != "0":
                raise AssertionError(f"[arm64_drvhost] Invalid metrics for {rdev!r}: {row}")
            if rdev == "virtio-mmio-rng" and row.get("crash_quiesce") != "OK":
                raise AssertionError(f"[arm64_drvhost] Expected crash_quiesce=OK for rng: {row}")
            if rdev == "virtio-mmio-touch":
                abs_max = int(row.get("abs_max", "0"), 10)
                if abs_max < 1:
                    raise AssertionError(f"[arm64_drvhost] Expected abs_max>=1 for touch: {row}")
        must_parse_kv(
            out,
            "XUNPD",
            "arm64_xunpd",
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
        m_dh = must_match_regex(out, r"XUOS-ARM64\s+DRVHOST\+XUNP\s+\((\d+)/(\d+)\):\s+PASS", "arm64_drvhost_xunp")
        if (int(m_dh.group(1)), int(m_dh.group(2))) != (5, 5):
            raise AssertionError(f"[arm64_drvhost_xunp] Expected 5/5 DriverHosts, got {m_dh.groups()}")

        must_parse_kv(
            out,
            "A64-SMP-USER",
            "arm64_smp_user",
            eq={"ap_hw": "OK", "ttbr0_iso": "OK", "workers": "4/4"},
            eq_ints={"leak": 0},
            min_ints={"bsp_preempts": 1, "ap_preempts": 1, "bsp_syscalls": 20, "ap_syscalls": 20},
        )
        must_match_regex(out, r"\[A64-SMP-USER\][^\r\n]*\bPASS\b", "arm64_smp_user_pass")

        must_parse_kv(
            out,
            "HERALD-CLUSTER",
            "arm64_herald_cluster",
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
            out,
            "A64-SVCBUS",
            "arm64_svcbus",
            eq={"ktest": "OK", "cluster": "OK", "daemons": "5/5", "restart": "OK"},
            eq_ints={"leak": 0},
            min_ints={"syscalls": 20},
        )

        must_parse_kv(
            out,
            "COMP-LIVE",
            "arm64_comp_live",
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
            out,
            "A64-COMPTEST",
            "arm64_comptest",
            eq={"ktest": "OK", "live": "OK", "hw_fb": "OK", "z_order": "OK", "master_free": "OK"},
            eq_ints={"leak": 0},
            min_ints={"presents": 4},
        )

        must_parse_kv(
            out,
            "PKG-LIVE",
            "arm64_pkg_live",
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
            eq_ints={"crash_vec": 36, "crash_addr": 0xDEAD, "rc": 0},
        )
        must_parse_kv(
            out,
            "A64-PKGTEST",
            "arm64_pkgtest",
            eq={"ktest": "OK", "smoke": "OK", "live": "OK"},
            eq_ints={"leak": 0},
            min_ints={"syscalls": 20},
        )

        must_parse_kv(
            out,
            "NET-LIVE",
            "arm64_net_live",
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
            out,
            "A64-NETDTEST",
            "arm64_netdtest",
            eq={"ktest": "OK", "smoke": "OK", "live": "OK"},
            eq_ints={"leak": 0},
            min_ints={"syscalls": 20},
        )
        must_parse_kv(
            out,
            "INPUT-SESSION",
            "arm64_input_session",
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
            out,
            "A64-INPUTTEST",
            "arm64_inputtest",
            eq={"ktest": "OK", "live": "OK"},
            eq_ints={"leak": 0},
            min_ints={"syscalls": 20},
        )
        must_parse_kv(
            out,
            "AUDIOD",
            "arm64_audiod",
            eq={
                "ABI": "xuos",
                "profile": "desktop",
                "backend": "virtio-snd",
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
            out,
            "AUDIO-LIVE",
            "arm64_audio_live",
            eq={
                "ABI": "xuos",
                "profile": "desktop",
                "backend": "virtio-snd",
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
            out,
            "A64-AUDIOTEST",
            "arm64_audiotest",
            eq={"ktest": "OK", "smoke": "OK", "live": "OK"},
            eq_ints={"leak": 0},
            min_ints={"syscalls": 20},
        )
        must_parse_kv(
            out,
            "PID1-FULL",
            "arm64_pid1_full",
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
            out,
            "A64-PID1",
            "arm64_pid1",
            eq={"live": "OK", "reclaim": "OK"},
            eq_ints={"leak": 0, "rc": 0},
            min_ints={"syscalls": 40},
        )

        m_lc = must_match_regex(out, r"XUOS-ARM64\s+LIVE-CLUSTERS\s+\((\d+)/(\d+)\):\s+PASS", "arm64_live_clusters")
        if (int(m_lc.group(1)), int(m_lc.group(2))) != (7, 7):
            raise AssertionError(f"[arm64_live_clusters] Expected 7/7 live clusters, got {m_lc.groups()}")

        must_parse_kv(
            out,
            "A64-P13-SCALE",
            "arm64_p13_scale",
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
            "EXEC-GUARD-E2E",
            "arm64_execguard",
            eq={"status": "PASS"},
            eq_ints={"tests": 10, "passed": 10},
            min_ints={"blocked": 4, "approved": 2, "requarantined": 2},
        )
        must_parse_kv(
            out,
            "PERM-E2E",
            "arm64_perm",
            eq={"status": "PASS"},
            eq_ints={"tests": 10, "passed": 10, "leak": 0},
            min_ints={"esc_blocked": 1, "spoofs_blocked": 1, "revokes": 1, "self_drops": 1},
        )
        must_parse_kv(
            out,
            "AUTH-E2E",
            "arm64_auth",
            eq={"status": "PASS"},
            eq_ints={"tests": 12, "passed": 12, "leak": 0},
            min_ints={"logins": 3, "lockouts": 1, "elevations": 1},
        )
        must_parse_kv(
            out,
            "SECAGENTD",
            "arm64_secagentd",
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
            out,
            "KEYCHAIND",
            "arm64_keychaind",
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
            out,
            "SECGOV-E2E",
            "arm64_secgov",
            eq={"status": "PASS"},
            eq_ints={"tests": 12, "passed": 12, "leak": 0},
            min_ints={"audit_events": 4, "denied": 4, "quota_hits": 2},
        )
        must_match_regex(out, r"\[PCC-GATE\]\s+PASS", "arm64_pcc_gate")
        must_parse_kv(
            out,
            "A64-SECHARDEN",
            "arm64_secharden",
            eq={"konly_l2": "OK", "ro_lock": "OK", "dma_pin": "OK", "aspace_iso": "OK", "ubuf_pte": "OK", "l3_batch_64": "OK"},
            eq_ints={"leak": 0},
        )

        must_match_regex(out, r"XUOS-ARM64\s+VERIFY\s+PASS", "arm64_verify")

        # Verify on-disk persistence written into VirtIO-Blk XuFS during run
        persisted = subprocess.run(
            [sys.executable, str(ROOT / "scripts" / "mkdisk.py"), "--read", str(tmp_disk), "/tmp/persist.txt"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        if persisted.returncode != 0 or persisted.stdout != b"XUFS-PERSIST-OK":
            return False, f"VirtIO-Blk XuFS persistence check failed: {persisted.stdout!r}"

        # Verify host-side FAT32 on-disk persistence (FAT1 == FAT2 + ARM64/PERSIST.TXT 700-byte 2-cluster chain)
        fat_ok, fat_err = verify_fat32_persisted_file(
            tmp_nvme,
            ("ARM64      ", "PERSIST TXT"),
            700,
            b"XUOS-ARM64-FAT32-RW-HEAD!\n",
            b"FAT32-C2-PERSIST-OK!\n",
        )
        if not fat_ok:
            return False, f"VirtIO-Blk FAT32 persistence check failed: {fat_err}"

        vfat_old_ok, _ = verify_fat32_vfat_lfn_file(
            tmp_nvme,
            "ARM64      ",
            "Draft_Before_Rename.xu",
            b"// VFAT LFN Demo OK\nfn main() { << }\n",
        )
        if vfat_old_ok:
            return False, "old VFAT LFN Draft_Before_Rename.xu still exists after in-place rename"

        vfat_ok, vfat_err = verify_fat32_vfat_lfn_file(
            tmp_nvme,
            "ARM64      ",
            "Hello_VFAT_LongDemo.xu",
            b"// VFAT LFN Demo OK\nfn main() { << }\n",
        )
        if not vfat_ok:
            return False, f"VirtIO-Blk VFAT LFN persistence check failed: {vfat_err}"

        ext2_ok, ext2_err = verify_ext2_persisted_file(
            tmp_sata,
            ("arm64", "ext2_persist.txt"),
            1500,
            b"XUOS-ARM64-EXT2-RW-HEAD!\n",
            b"EXT2-BLK2-PERSIST-OK!\n",
            expected_free_blocks=11939,
            expected_free_inodes=241,
            expected_min_ino=129,
            absent_parts=("arm64", "draft_ext2.txt"),
        )
        if not ext2_ok:
            return False, f"VirtIO-Blk 12 MiB Multi-BG ext2 persistence check failed: {ext2_err}"

        big_ok, big_err = verify_ext2_persisted_file(
            tmp_sata,
            ("arm64", "big300k.bin"),
            307200,
            b"XUOS-EXT2-300K-DBLIND-HEAD!\n",
            b"EXT2-300K-DBLIND-TAIL-OK!\n",
            expected_free_blocks=11939,
            expected_free_inodes=241,
            expected_min_ino=129,
            require_dblind=True,
            expected_i_blocks=606,
        )
        if not big_ok:
            return False, f"VirtIO-Blk 300 KiB doubly-indirect ext2 persistence check failed: {big_err}"

        # Verify interactive UART shell (`-append shell`) including external /Volumes RW & free-space telemetry
        shell_cmd = [
            QEMU_AARCH64,
            *qemu_accel_args(),
            "-M",
            "virt",
            "-global",
            "virtio-mmio.force-legacy=false",
            "-m",
            "512M",
            "-smp",
            "2",
            "-display",
            "none",
            "-serial",
            "stdio",
            "-monitor",
            "none",
            "-kernel",
            str(kimg),
            "-append",
            "shell",
            "-drive",
            f"file={tmp_disk},if=none,format=raw,id=hd0",
            "-device",
            "virtio-blk-device,drive=hd0",
            "-drive",
            f"file={tmp_nvme},if=none,format=raw,id=hd1",
            "-device",
            "virtio-blk-device,drive=hd1",
            "-drive",
            f"file={tmp_sata},if=none,format=raw,id=hd2",
            "-device",
            "virtio-blk-device,drive=hd2",
            "-device",
            "virtio-rng-device",
        ]
        shell_run = subprocess.run(
            shell_cmd,
            input=(
                b"uname\ndrvinfo\ndrvctl tree\ndrvctl classes\ndrvctl hosts\ndrvctl test\nsurfinfo\nfree\nmount\ndf\n"
                b"ls /Volumes\nls /Volumes/NVMe/ARM64\ncat /Volumes/NVMe/HELLO.TXT\ncat /Volumes/NVMe/ARM64/PERSIST.TXT\n"
                b"write /Volumes/NVMe/sh_vfat_note.txt SHELL-FAT32-WRITE-OK\nmv /Volumes/NVMe/sh_vfat_note.txt /Volumes/NVMe/sh_vfat_moved.txt\ncat /Volumes/NVMe/sh_vfat_moved.txt\n"
                b"cat /Volumes/SATA/hello.txt\ncat /Volumes/SATA/arm64/ext2_persist.txt\n"
                b"write /Volumes/SATA/sh_ext2.txt SHELL-EXT2-WRITE-OK\nmv /Volumes/SATA/sh_ext2.txt /Volumes/SATA/sh_ext2_moved.txt\nsync\ncat /Volumes/SATA/sh_ext2_moved.txt\n"
                b"cat /tmp/persist.txt\npoweroff\n"
            ),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=scaled_timeout(20),
        )
        sh_out = shell_run.stdout.decode("utf-8", errors="replace")
        must_match_regex(sh_out, r"xuos-arm64>", "arm64_sh_prompt")
        must_match_regex(sh_out, r"XUOS\s+v\d+\.\d+\.\d+\s+aarch64", "arm64_sh_uname")
        must_parse_int(sh_out, r"Registered\s+drivers:\s*(\d+)", "arm64_sh_drvinfo", min_val=5)
        must_parse_kv(sh_out, "DRV-MGR", "arm64_sh_drvinfo", min_ints={"tree_nodes": 6, "drivers": 5, "active": 5, "hosts": 0})

        dt_nodes = set(re.findall(r"(?m)^\s+#\d+\s+p=\d+\s+(\S+)\s+bus=", sh_out))
        for req_node in ("arm64-virt", "virtio-mmio-blk0"):
            if req_node not in dt_nodes:
                raise AssertionError(f"[arm64_sh_dt] Missing node {req_node!r} in {dt_nodes}")

        dc_names = set(re.findall(r"(?m)^\s+(?:blk|net|disp|inp|rng|chr)\[\d+\]\s+(\S+)", sh_out))
        for req_dev in ("vda", "hwrng0"):
            if req_dev not in dc_names:
                raise AssertionError(f"[arm64_sh_dc] Missing device {req_dev!r} in {dc_names}")

        dh_hosts = set(re.findall(r"(?m)^\s+#\d+\s+(\S+)\s+iso=", sh_out))
        if "host-vblk0" not in dh_hosts:
            raise AssertionError(f"[arm64_sh_dh] Missing 'host-vblk0' in {dh_hosts}")

        must_match_regex(sh_out, r"\[DRVCTL\]\s+PASS", "arm64_sh_drvctl")
        must_match_regex(sh_out, r"/Volumes/NVMe\s+\(fat32,\s*rw,\s*gpt,\s*virtio-mmio-blk\)", "arm64_sh_mount_nvme")
        must_match_regex(sh_out, r"/Volumes/SATA\s+\(ext2,\s*rw,\s*virtio-mmio-blk\)", "arm64_sh_mount_sata")

        must_parse_int(sh_out, r"bcache_hits=(\d+)", "arm64_sh_df", min_val=0)
        must_parse_int(sh_out, r"bcache_flushes=(\d+)", "arm64_sh_df", min_val=0)
        must_parse_int(sh_out, r"bcache_bg=(\d+)", "arm64_sh_df", min_val=0)
        must_parse_int(sh_out, r"VFS\s+block\s+cache\s+synced\s*\([^\)]*total_flushes=(\d+)", "arm64_sh_sync", min_val=1)
        must_match_regex(sh_out, r"free_sectors=23878/24576\s+inodes=15/256\s+groups=2", "arm64_sh_ext2_df")
        must_match_regex(sh_out, r"Hello_VFAT_LongDemo\.xu", "arm64_sh_vfat_ls")

        if len(re.findall(r"wrote\s+ok", sh_out)) < 2 or len(re.findall(r"renamed\s+ok", sh_out)) < 2:
            raise AssertionError(f"[arm64_sh_io] Expected >=2 wrote/renamed acknowledgments:\n{sh_out}")

        for pat_ctx, pat in (
            ("xufs_persist", r"XUFS-PERSIST-OK"),
            ("fat32_hello", r"XU-OS-NVME-FAT32-OK"),
            ("fat32_tail", r"CLUSTER2-TAIL-OK"),
            ("fat32_head", r"XUOS-ARM64-FAT32-RW-HEAD!"),
            ("fat32_c2", r"FAT32-C2-PERSIST-OK!"),
            ("fat32_shell", r"SHELL-FAT32-WRITE-OK"),
            ("ext2_hello", r"XU-OS-AHCI-EXT2-DMA-OK!"),
            ("ext2_head", r"XUOS-ARM64-EXT2-RW-HEAD!"),
            ("ext2_blk2", r"EXT2-BLK2-PERSIST-OK!"),
            ("ext2_shell", r"SHELL-EXT2-WRITE-OK"),
        ):
            must_match_regex(sh_out, pat, f"arm64_sh_{pat_ctx}")

    return True, out.strip() + "\n  XUOS-ARM64 PERSIST+SHELL: PASS"


def main() -> int:
    all_ok = True
    for xex_path in active_xex_files():
        ok, info = verify_xex_binary(xex_path)
        print(f"XEX {xex_path.name}: {'PASS' if ok else 'FAIL'} ({info})")
        if not ok:
            all_ok = False

    q_ok, q_info = verify_qemu_arm64()
    print(f"QEMU AArch64 virt (-m 512M -smp 2, Full OS + 10 .xapp + Shell): {'PASS' if q_ok else 'FAIL'}")
    for line in q_info.splitlines():
        print(f"  {line}")
    if not q_ok:
        all_ok = False

    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
