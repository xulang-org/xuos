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
]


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
            completed = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        except subprocess.TimeoutExpired as exc:
            for w in workers:
                w.stop()
            out = (exc.stdout or b"").decode("utf-8", errors="replace")
            return False, f"QEMU timed out after 60s:\n{out}"
        except OSError as exc:
            for w in workers:
                w.stop()
            return False, f"failed to launch {QEMU_AARCH64}: {exc}"
        finally:
            for w in workers:
                w.stop()

        out = completed.stdout.decode("utf-8", errors="replace")
        required = [
            "XUOS-ARM64 BOOT: EL1",
            "XUOS-ARM64 XKERNEL+SCHED: PASS",
            "XUOS-ARM64 MMU48: PASS",
            "XUOS-ARM64 SMP2: PASS (sum=2000)",
            "XUOS-ARM64 XEX PASS [arm64 pid=77",
            "mlkem=OK",
            "mldsa=OK",
            "sm3_sm4=OK",
            "zuc=OK",
            "sm2=OK",
            "secp256k1=OK",
            "p256=OK",
            "p384=OK",
            "p521=OK",
            "x448=OK",
            "ed448=OK",
            "ristretto255=OK",
            "blake2b=OK",
            "xchacha20=OK",
            "hkdf_pbkdf2=OK",
            "cshake_kmac=OK",
            "cmac_siv=OK",
            "gcmsiv_kw=OK",
            "blake2s_ocb3=OK",
            "siphash_eax=OK",
            "ascon=OK",
            "xts_rmd160=OK",
            "xsalsa_sha512t=OK",
            "kt128_drbg=OK",
            "tuple_ff1=OK",
            "kt256_ff3=OK",
            "aegis_drbg=OK",
            "hashdrbg_kbkdf=OK",
            "asconcxof_kdm56c=OK",
            "h2c9380_hpkekdf=OK",
            "XUOS-ARM64 COW+XEX: PASS",
            "XUOS-ARM64 BLK+XUFS: PASS",
            "XUOS-ARM64 EXT-VOLUMES: PASS (fat32=/Volumes/NVMe vfat+rw+rename=OK ext2=/Volumes/SATA multi-bg+dblind300k+bfs_dirs+rename=OK bcache_wb+pdflush+sync=OK)",
            "XUOS-ARM64 VGPU+INPUT: PASS",
            "XUOS-ARM64 RNG+RTC: PASS",
            "XUOS-ARM64 VIRTIO-NET: PASS",
            "XUOS-ARM64 XUNATIVE.XAPP: PASS",
            "XUOS-ARM64 XUHOSTED.XAPP: PASS",
            "XUOS-ARM64 GUI-XAPPS (8/8): PASS",
            "XUOS-ARM64 VERIFY PASS",
        ]
        missing = [m for m in required if m not in out]
        if missing or completed.returncode != 0:
            return False, f"rc={completed.returncode}, missing={missing}\n{out.strip()}"

        m = re.search(r"cow_faults=(\d+)", out)
        if not m or int(m.group(1)) < 1:
            return False, f"expected cow_faults >= 1 in output:\n{out.strip()}"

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
            timeout=20,
        )
        sh_out = shell_run.stdout.decode("utf-8", errors="replace")
        for tok in (
            "xuos-arm64>",
            "XUOS v0.57.0 aarch64",
            "Registered drivers:",
            "[DRV-MGR] tree_nodes=",
            "arm64-virt",
            "virtio-mmio-blk0",
            "vda",
            "hwrng0",
            "host-vblk0",
            "[DRVCTL] PASS",
            "XUFS-PERSIST-OK",
            "/Volumes/NVMe (fat32, rw, gpt, virtio-mmio-blk)",
            "/Volumes/SATA (ext2, rw, virtio-mmio-blk)",
            "bcache_hits=",
            "bcache_flushes=",
            "bcache_bg=",
            "VFS block cache synced",
            "free_sectors=23878/24576  inodes=15/256  groups=2",
            "Hello_VFAT_LongDemo.xu",
            "XU-OS-NVME-FAT32-OK",
            "CLUSTER2-TAIL-OK",
            "XUOS-ARM64-FAT32-RW-HEAD!",
            "FAT32-C2-PERSIST-OK!",
            "wrote ok",
            "renamed ok",
            "SHELL-FAT32-WRITE-OK",
            "XU-OS-AHCI-EXT2-DMA-OK!",
            "XUOS-ARM64-EXT2-RW-HEAD!",
            "EXT2-BLK2-PERSIST-OK!",
            "SHELL-EXT2-WRITE-OK",
        ):
            if tok not in sh_out:
                return False, f"interactive shell check missing {tok!r}:\n{sh_out}"

    return True, out.strip() + "\n  XUOS-ARM64 PERSIST+SHELL: PASS"


def main() -> int:
    all_ok = True
    for xex_path in XEX_FILES:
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
