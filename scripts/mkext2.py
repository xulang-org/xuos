#!/usr/bin/env python3
"""Generate a deterministic single-group (1 MiB) or multi-block-group (> 8 MiB) ext2 image."""

import os
import struct
import sys

SECTOR_SIZE = 512
BLOCK_SIZE = 1024

EXT2_MAGIC = 0xEF53
EXT2_VALID_FS = 1
EXT2_ERRORS_CONTINUE = 1
EXT2_GOOD_OLD_REV = 0
EXT2_DYNAMIC_REV = 1
EXT2_FEATURE_INCOMPAT_FILETYPE = 0x0002
EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER = 0x0001

EXT2_BLOCKS_PER_GROUP = 8192
EXT2_INODES_PER_GROUP = 128
EXT2_INODE_SIZE = 128
EXT2_FIRST_INO = 11

BLK_SUPERBLOCK = 1
BLK_GROUP_DESC = 2
BLK_BLOCK_BITMAP = 3
BLK_INODE_BITMAP = 4
BLK_INODE_TABLE = 5
BLK_ROOT_DIR = 21
BLK_HELLO_DATA = 22

INO_ROOT = 2
INO_HELLO = 12

EXT2_FT_REG_FILE = 1
EXT2_FT_DIR = 2

HELLO_NAME = b"hello.txt"
HELLO_PAYLOAD = b"XU-OS-AHCI-EXT2-DMA-OK!\n"
assert len(HELLO_PAYLOAD) == 24

FS_UUID = bytes.fromhex("58554f53455854320001020304050607")
VOLUME_NAME = b"XUOS-EXT2\x00"


def set_bitmap_range(buf: bytearray, base_off: int, count: int) -> None:
    """Set bits [0 .. count-1] in a bitmap starting at base_off."""
    for bit in range(count):
        buf[base_off + (bit // 8)] |= 1 << (bit % 8)


def write_inode_at(
    buf: bytearray,
    itable_blk: int,
    local_idx: int,
    mode: int,
    size: int,
    links_count: int,
    blocks_512: int,
    block0: int,
) -> None:
    """Write a 128-byte ext2 inode at `local_idx` (0-based within group's inode table)."""
    off = itable_blk * BLOCK_SIZE + local_idx * EXT2_INODE_SIZE
    struct.pack_into("<HHIIIIIHHIII", buf, off, mode, 0, size, 0, 0, 0, 0, 0, links_count, blocks_512, 0, 0)
    struct.pack_into("<I", buf, off + 40, block0)


def write_dir_entry(
    buf: bytearray,
    off: int,
    inode: int,
    rec_len: int,
    file_type: int,
    name: bytes,
) -> None:
    """Write an ext2 rev-1 directory entry at byte offset off."""
    struct.pack_into("<IHBB", buf, off, inode, rec_len, len(name), file_type)
    buf[off + 8 : off + 8 + len(name)] = name


def pack_superblock(
    img: bytearray,
    blk_num: int,
    total_inodes: int,
    total_blocks: int,
    free_blocks: int,
    free_inodes: int,
    block_group_nr: int,
    ro_compat: int,
) -> None:
    sb_off = blk_num * BLOCK_SIZE
    struct.pack_into(
        "<13I6H4I2HI2H3I",
        img,
        sb_off,
        total_inodes,            # 0x00: s_inodes_count
        total_blocks,            # 0x04: s_blocks_count
        0,                       # 0x08: s_r_blocks_count
        free_blocks,             # 0x0C: s_free_blocks_count
        free_inodes,             # 0x10: s_free_inodes_count
        1,                       # 0x14: s_first_data_block
        0,                       # 0x18: s_log_block_size (1024B)
        0,                       # 0x1C: s_log_frag_size
        EXT2_BLOCKS_PER_GROUP,   # 0x20: s_blocks_per_group
        EXT2_BLOCKS_PER_GROUP,   # 0x24: s_frags_per_group
        EXT2_INODES_PER_GROUP,   # 0x28: s_inodes_per_group
        0,                       # 0x2C: s_mtime
        0,                       # 0x30: s_wtime
        0,                       # 0x34: s_mnt_count
        0xFFFF,                  # 0x36: s_max_mnt_count
        EXT2_MAGIC,              # 0x38: s_magic
        EXT2_VALID_FS,           # 0x3A: s_state
        EXT2_ERRORS_CONTINUE,    # 0x3C: s_errors
        0,                       # 0x3E: s_minor_rev_level
        0,                       # 0x40: s_lastcheck
        0,                       # 0x44: s_checkinterval
        0,                       # 0x48: s_creator_os (Linux)
        EXT2_DYNAMIC_REV,        # 0x4C: s_rev_level
        0,                       # 0x50: s_def_resuid
        0,                       # 0x52: s_def_resgid
        EXT2_FIRST_INO,          # 0x54: s_first_ino
        EXT2_INODE_SIZE,         # 0x58: s_inode_size
        block_group_nr,          # 0x5A: s_block_group_nr
        0,                       # 0x5C: s_feature_compat
        EXT2_FEATURE_INCOMPAT_FILETYPE,  # 0x60: s_feature_incompat
        ro_compat,               # 0x64: s_feature_ro_compat
    )
    img[sb_off + 0x68 : sb_off + 0x78] = FS_UUID
    vol_padded = VOLUME_NAME.ljust(16, b"\x00")
    img[sb_off + 0x78 : sb_off + 0x88] = vol_padded


def is_sparse_backup_group(grp: int) -> bool:
    if grp <= 0:
        return False
    if grp == 1:
        return True
    for base in (3, 5, 7):
        v = grp
        while v % base == 0:
            v //= base
        if v == 1:
            return True
    return False


def build_image(out_path: str, size_mib: int = 1) -> None:
    """Construct a deterministic ext2 image (`1 MiB` single-BG default or `> 8 MiB` multi-BG)."""
    total_blocks = size_mib * 1024
    image_size = total_blocks * BLOCK_SIZE
    img = bytearray(image_size)

    if size_mib == 1:
        # Preserve exact 1 MiB (2048 sectors, 1000 free blocks, 116 free inodes) layout for x86_64 ahcitest
        pack_superblock(img, BLK_SUPERBLOCK, 128, 1024, 1000, 116, 0, 0)
        struct.pack_into(
            "<IIIHHH",
            img,
            BLK_GROUP_DESC * BLOCK_SIZE,
            BLK_BLOCK_BITMAP,
            BLK_INODE_BITMAP,
            BLK_INODE_TABLE,
            1000,
            116,
            1,
        )
        set_bitmap_range(img, BLK_BLOCK_BITMAP * BLOCK_SIZE, 23)
        set_bitmap_range(img, BLK_INODE_BITMAP * BLOCK_SIZE, 12)
        write_inode_at(img, BLK_INODE_TABLE, INO_ROOT - 1, 0x41ED, BLOCK_SIZE, 2, 2, BLK_ROOT_DIR)
        write_inode_at(img, BLK_INODE_TABLE, INO_HELLO - 1, 0x81A4, len(HELLO_PAYLOAD), 1, 2, BLK_HELLO_DATA)
    else:
        tracked_blocks = total_blocks - 1
        num_groups = (tracked_blocks + EXT2_BLOCKS_PER_GROUP - 1) // EXT2_BLOCKS_PER_GROUP
        total_inodes = num_groups * EXT2_INODES_PER_GROUP
        bgd_blocks = (num_groups * 32 + BLOCK_SIZE - 1) // BLOCK_SIZE
        itable_blocks = (EXT2_INODES_PER_GROUP * EXT2_INODE_SIZE + BLOCK_SIZE - 1) // BLOCK_SIZE

        bg_records: list[tuple[int, int, int, int, int, int]] = []
        total_free_blocks = 0
        total_free_inodes = 0

        for grp in range(num_groups):
            grp_start = 1 + grp * EXT2_BLOCKS_PER_GROUP
            grp_blks = min(EXT2_BLOCKS_PER_GROUP, total_blocks - grp_start)
            has_sb = (grp == 0) or is_sparse_backup_group(grp)
            cur = grp_start
            if has_sb:
                cur += 1 + bgd_blocks
            bbmp = cur
            ibmp = cur + 1
            itab = cur + 2
            meta_end = itab + itable_blocks
            if grp == 0:
                root_dir_blk = meta_end
                hello_blk = meta_end + 1
                used_blks = (hello_blk + 1) - grp_start
                used_inos = 12
                used_dirs = 1
            else:
                used_blks = meta_end - grp_start
                used_inos = 0
                used_dirs = 0

            free_blks_g = grp_blks - used_blks
            free_inos_g = EXT2_INODES_PER_GROUP - used_inos
            set_bitmap_range(img, bbmp * BLOCK_SIZE, used_blks)
            if grp_blks < EXT2_BLOCKS_PER_GROUP:
                for pad_bit in range(grp_blks, EXT2_BLOCKS_PER_GROUP):
                    img[bbmp * BLOCK_SIZE + (pad_bit // 8)] |= 1 << (pad_bit % 8)
            if used_inos > 0:
                set_bitmap_range(img, ibmp * BLOCK_SIZE, used_inos)

            if grp == 0:
                write_inode_at(img, itab, INO_ROOT - 1, 0x41ED, BLOCK_SIZE, 2, 2, root_dir_blk)
                write_inode_at(img, itab, INO_HELLO - 1, 0x81A4, len(HELLO_PAYLOAD), 1, 2, hello_blk)
                dir_off = root_dir_blk * BLOCK_SIZE
                write_dir_entry(img, dir_off + 0, INO_ROOT, 12, EXT2_FT_DIR, b".")
                write_dir_entry(img, dir_off + 12, INO_ROOT, 12, EXT2_FT_DIR, b"..")
                write_dir_entry(img, dir_off + 24, INO_HELLO, 1000, EXT2_FT_REG_FILE, HELLO_NAME)
                img[hello_blk * BLOCK_SIZE : hello_blk * BLOCK_SIZE + len(HELLO_PAYLOAD)] = HELLO_PAYLOAD

            bg_records.append((bbmp, ibmp, itab, free_blks_g, free_inos_g, used_dirs))
            total_free_blocks += free_blks_g
            total_free_inodes += free_inos_g

        bgd_bytes = bytearray(bgd_blocks * BLOCK_SIZE)
        for grp, rec in enumerate(bg_records):
            struct.pack_into("<IIIHHH", bgd_bytes, grp * 32, *rec)

        for grp in range(num_groups):
            if grp == 0 or is_sparse_backup_group(grp):
                sb_blk = 1 + grp * EXT2_BLOCKS_PER_GROUP
                pack_superblock(
                    img,
                    sb_blk,
                    total_inodes,
                    total_blocks,
                    total_free_blocks,
                    total_free_inodes,
                    grp,
                    EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER,
                )
                bgd_off = (sb_blk + 1) * BLOCK_SIZE
                img[bgd_off : bgd_off + len(bgd_bytes)] = bgd_bytes

        parent = os.path.dirname(os.path.abspath(out_path))
        if parent:
            os.makedirs(parent, exist_ok=True)
        with open(out_path, "wb") as f:
            f.write(img)
        return

    # 5. Root Directory (Block 21) & Data block for 1 MiB default
    dir_off = BLK_ROOT_DIR * BLOCK_SIZE
    write_dir_entry(img, dir_off + 0, INO_ROOT, 12, EXT2_FT_DIR, b".")
    write_dir_entry(img, dir_off + 12, INO_ROOT, 12, EXT2_FT_DIR, b"..")
    write_dir_entry(img, dir_off + 24, INO_HELLO, 1000, EXT2_FT_REG_FILE, HELLO_NAME)

    data_off = BLK_HELLO_DATA * BLOCK_SIZE
    img[data_off : data_off + len(HELLO_PAYLOAD)] = HELLO_PAYLOAD

    parent = os.path.dirname(os.path.abspath(out_path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(img)


def main() -> int:
    args = sys.argv[1:]
    size_mib = 1
    if len(args) == 3 and args[0] == "--size-mib":
        size_mib = int(args[1])
        out_path = args[2]
    elif len(args) == 1:
        out_path = args[0]
    else:
        print(f"usage: {sys.argv[0]} [--size-mib <MiB>] <out_img>", file=sys.stderr)
        return 1
    if size_mib < 1:
        print("size_mib must be >= 1", file=sys.stderr)
        return 1
    build_image(out_path, size_mib=size_mib)
    return 0


if __name__ == "__main__":
    sys.exit(main())
