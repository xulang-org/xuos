#!/usr/bin/env python3
"""Convert freestanding `arm64.elf` (linked at 0x40080000) into a bootable AArch64 `Image` (`arm64.img`) so QEMU `-M virt` populates FDT (`x0 = dtb_pa`) and `/chosen/bootargs` (`-append`)."""

from pathlib import Path
import struct
import sys

ARM64_LOAD_BASE = 0x40080000
ARM64_TEXT_OFFSET = 0x00080000
ARM64_IMAGE_MAGIC = 0x644D5241  # "ARM\x64"
ELF_MAGIC = b"\x7fELF"
EM_AARCH64 = 183
PT_LOAD = 1


def build_arm64_image(elf_path: Path, out_path: Path) -> None:
    raw = elf_path.read_bytes()
    if len(raw) < 64 or raw[:4] != ELF_MAGIC or raw[4] != 2 or raw[5] != 1:
        raise SystemExit(f"{elf_path}: not a 64-bit little-endian ELF")

    e_machine = struct.unpack_from("<H", raw, 18)[0]
    if e_machine != EM_AARCH64:
        raise SystemExit(f"{elf_path}: expected EM_AARCH64 (183), got {e_machine}")

    e_entry, e_phoff = struct.unpack_from("<QQ", raw, 24)
    e_phentsize, e_phnum = struct.unpack_from("<HH", raw, 54)

    segs = []
    max_end = ARM64_LOAD_BASE
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, _p_flags, p_off, _p_vaddr, p_paddr, p_filesz, p_memsz, _p_align = struct.unpack_from(
            "<IIQQQQQQ", raw, off
        )
        if p_type != PT_LOAD or p_memsz == 0:
            continue
        if p_paddr < ARM64_LOAD_BASE:
            raise SystemExit(f"{elf_path}: PT_LOAD paddr 0x{p_paddr:x} below 0x{ARM64_LOAD_BASE:x}")
        segs.append((p_paddr, p_off, p_filesz, p_memsz))
        end = p_paddr + p_memsz
        if end > max_end:
            max_end = end

    if not segs:
        raise SystemExit(f"{elf_path}: no PT_LOAD segments")

    img_size = ((max_end - ARM64_LOAD_BASE) + 4095) & ~4095
    entry_off = e_entry - ARM64_LOAD_BASE
    if entry_off < 64 or entry_off >= img_size or (entry_off & 3) != 0:
        raise SystemExit(f"{elf_path}: invalid entry 0x{e_entry:x} for base 0x{ARM64_LOAD_BASE:x}")
    if (entry_off >> 2) >= (1 << 25):
        raise SystemExit(f"{elf_path}: entry offset 0x{entry_off:x} exceeds AArch64 B range")

    buf = bytearray(img_size)
    for p_paddr, p_off, p_filesz, _p_memsz in segs:
        dst = p_paddr - ARM64_LOAD_BASE
        buf[dst : dst + p_filesz] = raw[p_off : p_off + p_filesz]

    b_insn = 0x14000000 | ((entry_off >> 2) & 0x03FFFFFF)
    struct.pack_into(
        "<IIQQQQQQII",
        buf,
        0,
        b_insn,
        0,
        ARM64_TEXT_OFFSET,
        img_size,
        0xA,  # LE + 4K pages + physical placement anywhere
        0,
        0,
        0,
        ARM64_IMAGE_MAGIC,
        0,
    )
    out_path.write_bytes(buf)


def main() -> int:
    if len(sys.argv) != 3:
        print(f"usage: {sys.argv[0]} <arm64.elf> <arm64.img>", file=sys.stderr)
        return 2
    build_arm64_image(Path(sys.argv[1]), Path(sys.argv[2]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
