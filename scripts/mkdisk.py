#!/usr/bin/env python3
"""Create or inspect a 131072-sector (64 MiB) disk.img with XuFS v3 (XUFS0030) Ping-Pong dual superblocks, 32-sector bitmap, 256x256B multi-extent inodes, persistent directories, and CRC32C checksums."""

from __future__ import annotations

import os
import re
import struct
import sys

SECTOR_SIZE = 512
TOTAL_SECTORS = 131072
XUFS_MAGIC = 0x5346555830303330  # "XUFS0030" little-endian (XuFS v3)
XUFS_VERSION = 3
SUPER_SECTOR_A = 3
SUPER_SECTOR_B = 4
BITMAP_START = 5
BITMAP_SECTORS = 32   # 16,384 bytes = 131,072 sector bits
INODE_START = 37      # 5 + 32
INODE_SECTORS = 128   # 65,536 bytes = 256 * 256-byte inodes
MAX_INODES = 256
MAX_NAME = 103
MAX_EXTENTS = 15
DATA_START = 165      # 37 + 128
DATA_SECTORS = TOTAL_SECTORS - DATA_START

FLAG_FILE = 1
FLAG_EXEC = 2
FLAG_DIR = 4

SUPER_PREFIX_FMT = "<QQIIIIIIIIIII"   # 60 bytes (before super_crc32c)
SUPER_FMT = "<QQIIIIIIIIIIII"         # 64 bytes
INODE_HDR_FMT = "<IIIIIIII104s"       # 136 bytes
EXTENT_FMT = "<II"                    # 8 bytes
INODE_SIZE = 256

_CRC32C_NIB = (
    0x00000000, 0x105EC76F, 0x20BD8EDE, 0x30E349B1,
    0x417B1DBC, 0x5125DAD3, 0x61C69362, 0x7198540D,
    0x82F63B78, 0x92A8FC17, 0xA24BB5A6, 0xB21572C9,
    0xC38D26C4, 0xD3D3E1AB, 0xE330A81A, 0xF36E6F75,
)


def crc32c(data: bytes | bytearray | memoryview) -> int:
    if len(data) == 0:
        return 0
    crc = 0xFFFFFFFF
    tbl = _CRC32C_NIB
    for b in data:
        crc = (crc >> 4) ^ tbl[(crc ^ (b & 0x0F)) & 0x0F]
        crc = (crc >> 4) ^ tbl[(crc ^ ((b >> 4) & 0x0F)) & 0x0F]
    return (crc ^ 0xFFFFFFFF) & 0xFFFFFFFF


assert struct.calcsize(SUPER_PREFIX_FMT) == 60
assert struct.calcsize(SUPER_FMT) == 64
assert struct.calcsize(INODE_HDR_FMT) + MAX_EXTENTS * struct.calcsize(EXTENT_FMT) == INODE_SIZE
assert crc32c(b"123456789") == 0xE3069283


def _bmap_set_range(bitmap: bytearray, start_sec: int, count: int) -> None:
    for sec in range(start_sec, start_sec + count):
        bitmap[sec >> 3] |= 1 << (sec & 7)


def _pack_super(generation: int, file_count: int, next_sector: int, free_sectors: int) -> bytes:
    prefix = struct.pack(
        SUPER_PREFIX_FMT,
        XUFS_MAGIC,
        generation,
        XUFS_VERSION,
        TOTAL_SECTORS,
        BITMAP_START,
        BITMAP_SECTORS,
        INODE_START,
        INODE_SECTORS,
        DATA_START,
        DATA_SECTORS,
        file_count,
        next_sector,
        free_sectors,
    )
    return prefix + struct.pack("<I", crc32c(prefix))


def _load_latest_super(buf: bytes):
    best_slot = -1
    best_tup = None
    best_gen = -1
    for slot in (SUPER_SECTOR_A, SUPER_SECTOR_B):
        off = slot * SECTOR_SIZE
        if off + 64 > len(buf):
            continue
        tup = struct.unpack_from(SUPER_FMT, buf, off)
        magic, gen, ver = tup[0], tup[1], tup[2]
        sup_crc = tup[13]
        if magic != XUFS_MAGIC or ver != XUFS_VERSION:
            continue
        if crc32c(buf[off : off + 60]) != sup_crc:
            continue
        if gen >= best_gen:
            best_gen = gen
            best_slot = slot
            best_tup = tup
    return best_slot, best_tup


def _unpack_inode(buf: bytes, in_start: int, idx: int):
    base = in_start * SECTOR_SIZE + idx * INODE_SIZE
    (
        used,
        size,
        start_sec,
        sec_cnt,
        flags,
        data_crc,
        ext_cnt,
        mtime_sec,
        raw_name,
    ) = struct.unpack_from(INODE_HDR_FMT, buf, base)
    exts: list[tuple[int, int]] = []
    eoff = base + 136
    for ei in range(min(ext_cnt, MAX_EXTENTS)):
        es, ec = struct.unpack_from(EXTENT_FMT, buf, eoff + ei * 8)
        exts.append((es, ec))
    return used, size, start_sec, sec_cnt, flags, data_crc, ext_cnt, mtime_sec, raw_name, exts


def build_disk(disk_path: str, file_specs: list[tuple[str, str]]) -> None:
    files: list[tuple[str, bytes, int]] = [
        ("/etc/motd", b"Welcome to Xu OS (XuFS on VirtIO-Blk)!\n", FLAG_FILE),
        ("/etc/locale.conf", b"en-US\n", FLAG_FILE),
    ]
    for guest_path, host_path in file_specs:
        with open(host_path, "rb") as f:
            files.append((guest_path, f.read(), FLAG_EXEC))

    assert len(files) <= MAX_INODES, f"Too many files: {len(files)} > {MAX_INODES}"

    buf = bytearray(TOTAL_SECTORS * SECTOR_SIZE)
    bitmap = bytearray(BITMAP_SECTORS * SECTOR_SIZE)

    # Mark reserved + metadata sectors [0 .. DATA_START - 1] as allocated in bitmap
    _bmap_set_range(bitmap, 0, DATA_START)

    # Sector 0: host seed for blktest
    seed = b"XU-HOST-SEED-SECTOR0"
    buf[0 : len(seed)] = seed

    next_sector = DATA_START
    inode_bytes = bytearray(MAX_INODES * INODE_SIZE)
    for idx, (path, data, flags) in enumerate(files):
        path_b = path.encode("ascii")
        assert 0 < len(path_b) <= MAX_NAME, f"Path length out of range (1..{MAX_NAME}): {path} ({len(path_b)})"
        sec_cnt = max(1, (len(data) + SECTOR_SIZE - 1) // SECTOR_SIZE)
        assert next_sector + sec_cnt <= TOTAL_SECTORS, (
            f"Disk full packing {path}: {next_sector + sec_cnt} > {TOTAL_SECTORS}"
        )
        off = next_sector * SECTOR_SIZE
        buf[off : off + len(data)] = data
        _bmap_set_range(bitmap, next_sector, sec_cnt)
        name_padded = path_b + b"\x00" * (104 - len(path_b))
        file_crc = crc32c(data)
        base = idx * INODE_SIZE
        struct.pack_into(
            INODE_HDR_FMT,
            inode_bytes,
            base,
            1,
            len(data),
            next_sector,
            sec_cnt,
            flags,
            file_crc,
            1,
            0,
            name_padded,
        )
        struct.pack_into(EXTENT_FMT, inode_bytes, base + 136, next_sector, sec_cnt)
        next_sector += sec_cnt

    free_sectors = TOTAL_SECTORS - next_sector
    super_raw_a = _pack_super(1, len(files), next_sector, free_sectors)
    super_raw_b = _pack_super(2, len(files), next_sector, free_sectors)
    assert len(super_raw_a) == 64 and len(super_raw_b) == 64

    buf[SUPER_SECTOR_A * SECTOR_SIZE : SUPER_SECTOR_A * SECTOR_SIZE + 64] = super_raw_a
    buf[SUPER_SECTOR_B * SECTOR_SIZE : SUPER_SECTOR_B * SECTOR_SIZE + 64] = super_raw_b
    buf[BITMAP_START * SECTOR_SIZE : (BITMAP_START + BITMAP_SECTORS) * SECTOR_SIZE] = bitmap
    buf[INODE_START * SECTOR_SIZE : (INODE_START + INODE_SECTORS) * SECTOR_SIZE] = inode_bytes

    os.makedirs(os.path.dirname(os.path.abspath(disk_path)), exist_ok=True)
    with open(disk_path, "wb") as f:
        f.write(buf)


def read_xufs_file(disk_path: str, target_path: str) -> bytes | None:
    with open(disk_path, "rb") as f:
        buf = f.read()
    slot, sup = _load_latest_super(buf)
    if slot < 0 or sup is None:
        return None
    in_start = sup[6]
    for idx in range(MAX_INODES):
        used, size, _start_sec, _sec_cnt, flags, data_crc, ext_cnt, _mtime, raw_name, exts = _unpack_inode(
            buf, in_start, idx
        )
        if used == 0 or (flags & FLAG_DIR) != 0:
            continue
        name = raw_name.split(b"\x00", 1)[0].decode("ascii", errors="replace")
        if name == target_path:
            out = bytearray()
            rem = size
            for es, ec in exts[:ext_cnt]:
                if rem <= 0:
                    break
                chunk_cap = ec * SECTOR_SIZE
                take = min(rem, chunk_cap)
                off = es * SECTOR_SIZE
                out.extend(buf[off : off + take])
                rem -= take
            if len(out) != size:
                return None
            payload = bytes(out)
            if crc32c(payload) != data_crc:
                return None
            return payload
    return None


def print_xufs_info(disk_path: str) -> int:
    with open(disk_path, "rb") as f:
        buf = f.read()
    slot, sup = _load_latest_super(buf)
    if slot < 0 or sup is None:
        print("invalid XuFS v3 superblock", file=sys.stderr)
        return 1
    (
        _magic,
        gen,
        ver,
        total_sec,
        bm_start,
        bm_secs,
        in_start,
        in_secs,
        d_start,
        d_secs,
        fcnt,
        next_free,
        free_secs,
        sup_crc,
    ) = sup
    print(
        f"XuFS v{ver} (XUFS0030) slot={slot} gen={gen} total={total_sec} "
        f"bitmap={bm_start}..{bm_start + bm_secs - 1} inodes={in_start}..{in_start + in_secs - 1} "
        f"data={d_start}..{total_sec - 1} files={fcnt}/{MAX_INODES} "
        f"free_sectors={free_secs}/{d_secs} rover={next_free} super_crc=0x{sup_crc:08X} (OK)"
    )
    for idx in range(MAX_INODES):
        used, size, start_sec, sec_cnt, flags, data_crc, ext_cnt, _mtime, raw_name, _exts = _unpack_inode(
            buf, in_start, idx
        )
        if used == 0:
            continue
        name = raw_name.split(b"\x00", 1)[0].decode("ascii", errors="replace")
        kind = "DIR " if (flags & FLAG_DIR) != 0 else "FILE"
        print(
            f"  [{idx:3d}] {kind} start={start_sec:6d} secs={sec_cnt:5d} exts={ext_cnt:2d} "
            f"size={size:8d} flags={flags} crc=0x{data_crc:08X} {name}"
        )
    return 0


def collect_xu_stdlib_specs(src_root: str) -> list[tuple[str, str]]:
    seeds = [
        "runtime/core", "runtime", "errors", "unicode", "unicode/utf8",
        "strings", "strconv", "math", "fmt", "io", "os",
        "bytes", "cmp", "sort", "sync", "time",
    ]
    seen: set[str] = set()
    queue = list(seeds)
    specs: list[tuple[str, str]] = []
    imp_re = re.compile(r"^(?:[a-zA-Z0-9_]+\s+)?#([a-zA-Z0-9_/]+)", re.M)
    while queue:
        pkg = queue.pop(0)
        if pkg in seen:
            continue
        seen.add(pkg)
        d = os.path.join(src_root, pkg)
        if not os.path.isdir(d):
            continue
        for fn in sorted(os.listdir(d)):
            if not fn.endswith(".xu"):
                continue
            hp = os.path.join(d, fn)
            specs.append((f"/etc/xu/src/{pkg}/{fn}", hp))
            with open(hp, encoding="utf-8", errors="ignore") as f:
                txt = f.read()
            for m in imp_re.finditer(txt):
                imp = m.group(1)
                if imp not in seen and os.path.isdir(os.path.join(src_root, imp)):
                    queue.append(imp)
    return specs


def main() -> int:
    if len(sys.argv) == 4 and sys.argv[1] == "--read":
        data = read_xufs_file(sys.argv[2], sys.argv[3])
        if data is None:
            return 1
        sys.stdout.buffer.write(data)
        return 0
    if len(sys.argv) == 3 and sys.argv[1] in ("--info", "--list"):
        return print_xufs_info(sys.argv[2])
    if len(sys.argv) < 3:
        print(
            f"usage: {sys.argv[0]} <disk.img> [<guest_path=host_file>|--xu-stdlib <src_dir>]... | --read <disk.img> <path> | --info <disk.img>",
            file=sys.stderr,
        )
        return 1
    specs: list[tuple[str, str]] = []
    argv = sys.argv[2:]
    i = 0
    while i < len(argv):
        arg = argv[i]
        if arg == "--xu-stdlib":
            if i + 1 >= len(argv):
                print("missing directory after --xu-stdlib", file=sys.stderr)
                return 1
            specs.extend(collect_xu_stdlib_specs(argv[i + 1]))
            i += 2
            continue
        if "=" in arg:
            gp, hp = arg.split("=", 1)
            specs.append((gp, hp))
        else:
            specs.append((f"/bin/{os.path.basename(arg)}", arg))
        i += 1
    build_disk(sys.argv[1], specs)
    return 0


if __name__ == "__main__":
    sys.exit(main())
