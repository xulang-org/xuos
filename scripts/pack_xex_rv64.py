#!/usr/bin/env python3
"""Pure-Python RV64 ELF64 ET_REL (.o) -> Signed XEX_ARCH_RISCV64 (.xex) Packer.

Compiles freestanding Pure-Xu sources with `xu build --profile=freestanding
--target=riscv64-none --emit-obj` (or accepts a pre-built `.o`), lays out
strict W^X 4 KiB page-aligned segments (`.text` RX, `.rodata` R, `.data+.bss`
RW), resolves RISC-V psABI relocations, emits `XEX_FLAG_PIE | XEX_FLAG_WX_STRICT
| XEX_FLAG_SIGNED` with `XEX_ARCH_RISCV64 = 5`, and computes authentic per-4 KiB
page SHA-256 digests matching `xkernel.xex_verify_page_hashes_raw`.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

PAGE_SIZE = 4096

XEX_MAGIC = 0x00584558  # "XEX\0" LE
XEX_VERSION = 1
XEX_ARCH_RISCV64 = 5
XEX_ABI_XUCORE = 0x03000000

XEX_FLAG_PIE = 1
XEX_FLAG_WX_STRICT = 2
XEX_FLAG_SIGNED = 4
XEX_FLAG_GUI_APP = 8

XEX_SEG_TEXT = 1
XEX_SEG_RODATA = 2
XEX_SEG_DATA = 3

XEX_PERM_R = 1
XEX_PERM_W = 2
XEX_PERM_X = 4

XEX_HEADER_SIZE = 128
XEX_SEG_DESC_SIZE = 48
XEX_RELOC_SIZE = 16

EM_RISCV = 243
ET_REL = 1
SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_RELA = 4
SHT_NOBITS = 8
SHF_WRITE = 0x1
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4
SHN_UNDEF = 0
SHN_ABS = 0xFFF1

R_RISCV_NONE = 0
R_RISCV_64 = 2
R_RISCV_BRANCH = 16
R_RISCV_JAL = 17
R_RISCV_CALL = 18
R_RISCV_CALL_PLT = 19
R_RISCV_PCREL_HI20 = 23
R_RISCV_PCREL_LO12_I = 24
R_RISCV_PCREL_LO12_S = 25
R_RISCV_ALIGN = 43
R_RISCV_RELAX = 51


def align_up(v: int, a: int) -> int:
    if a <= 1:
        return v
    return (v + a - 1) & ~(a - 1)


def sext(v: int, bits: int) -> int:
    m = 1 << (bits - 1)
    return (v & ((1 << bits) - 1)) - ((v & m) << 1)


def check_srange(v: int, bits: int, label: str) -> None:
    lo = -(1 << (bits - 1))
    hi = (1 << (bits - 1)) - 1
    if v < lo or v > hi:
        raise ValueError(f"relocation overflow for {label}: {v} not in [{lo}, {hi}]")


def split_pcrel(delta: int) -> tuple[int, int]:
    hi20 = ((delta + 0x800) >> 12) & 0xFFFFF
    lo12 = delta - (sext(hi20, 20) << 12)
    return hi20, lo12


def rd_u32(buf: bytearray, off: int) -> int:
    return struct.unpack_from("<I", buf, off)[0]


def wr_u32(buf: bytearray, off: int, val: int) -> None:
    struct.pack_into("<I", buf, off, val & 0xFFFFFFFF)


def pack_obj_to_xex(obj_bytes: bytes, entry_sym: str = "_start", stack_pages: int = 16, gui: bool = False) -> bytes:
    if len(obj_bytes) < 64 or obj_bytes[:4] != b"\x7fELF":
        raise ValueError("input is not an ELF object")
    if obj_bytes[4] != 2 or obj_bytes[5] != 1:
        raise ValueError("expected ELF64 little-endian object")
    (
        e_type, e_machine, _e_ver, _e_entry, _e_phoff, e_shoff,
        _e_flags, _e_ehsize, _e_phentsize, _e_phnum, e_shentsize, e_shnum, e_shstrndx,
    ) = struct.unpack_from("<HHIQQQIHHHHHH", obj_bytes, 16)
    if e_type != ET_REL or e_machine != EM_RISCV:
        raise ValueError(f"expected ET_REL EM_RISCV (1, 243), got ({e_type}, {e_machine})")

    shs = []
    for i in range(e_shnum):
        shs.append(struct.unpack_from("<IIQQQQIIQQ", obj_bytes, e_shoff + i * e_shentsize))
    shstr_sh = shs[e_shstrndx]
    shstr = obj_bytes[shstr_sh[4] : shstr_sh[4] + shstr_sh[5]]

    def sh_name(idx: int) -> str:
        off = shs[idx][0]
        end = shstr.index(b"\x00", off)
        return shstr[off:end].decode("ascii", "replace")

    # Classify ALLOC sections strictly into RX (.text), R (.rodata), RW (.data/.bss)
    text_secs: list[int] = []
    ro_secs: list[int] = []
    rw_data_secs: list[int] = []
    rw_bss_secs: list[int] = []
    for i, sh in enumerate(shs):
        _nm_off, sh_type, sh_flags, _sh_addr, _sh_off, sh_size, _link, _info, _align, _entsz = sh
        if i == 0 or (sh_flags & SHF_ALLOC) == 0:
            continue
        if sh_type == SHT_NOBITS:
            rw_bss_secs.append(i)
        elif (sh_flags & SHF_EXECINSTR) != 0:
            if (sh_flags & SHF_WRITE) != 0:
                raise ValueError(f"W^X violation in section {sh_name(i)}")
            text_secs.append(i)
        elif (sh_flags & SHF_WRITE) != 0:
            rw_data_secs.append(i)
        else:
            ro_secs.append(i)

    if not text_secs:
        raise ValueError("object has no executable .text section")

    # Assign page-aligned virtual RVAs starting at 0x1000
    sec_rva: dict[int, int] = {}
    cur_rva = PAGE_SIZE

    def place_group(sec_list: list[int], start_rva: int, is_bss: bool = False) -> tuple[int, int, int]:
        pos = start_rva
        for idx in sec_list:
            sh = shs[idx]
            al = max(1, int(sh[8]))
            pos = align_up(pos, al)
            sec_rva[idx] = pos
            pos += int(sh[5])
        return start_rva, pos - start_rva, pos

    text_rva, text_memsz, cur_after_text = place_group(text_secs, cur_rva)
    text_span = max(PAGE_SIZE, align_up(text_memsz, PAGE_SIZE))
    cur_rva = text_rva + text_span

    has_ro = len(ro_secs) > 0 and any(shs[i][5] > 0 for i in ro_secs)
    ro_rva = ro_memsz = ro_span = 0
    if has_ro:
        ro_rva, ro_memsz, _ = place_group(ro_secs, cur_rva)
        ro_span = max(PAGE_SIZE, align_up(ro_memsz, PAGE_SIZE))
        cur_rva = ro_rva + ro_span
    else:
        for i in ro_secs:
            sec_rva[i] = cur_rva

    has_data = any(shs[i][5] > 0 for i in rw_data_secs)
    has_bss = any(shs[i][5] > 0 for i in rw_bss_secs)
    has_rw = has_data or has_bss
    rw_rva = rw_filesz = rw_memsz = rw_span = 0
    if has_rw:
        rw_rva = cur_rva
        pos = rw_rva
        if rw_data_secs:
            _, _, pos = place_group(rw_data_secs, pos)
        rw_filesz = pos - rw_rva
        if rw_bss_secs:
            _, _, pos = place_group(rw_bss_secs, pos, is_bss=True)
        rw_memsz = max(1, pos - rw_rva)
        rw_span = max(PAGE_SIZE, align_up(rw_memsz, PAGE_SIZE))
        cur_rva = rw_rva + rw_span

    # Build in-memory segment images indexed by RVA
    text_img = bytearray(text_span)
    for idx in text_secs:
        sh = shs[idx]
        if sh[5] > 0:
            off = sec_rva[idx] - text_rva
            text_img[off : off + sh[5]] = obj_bytes[sh[4] : sh[4] + sh[5]]

    ro_img = bytearray(ro_span)
    if has_ro:
        for idx in ro_secs:
            sh = shs[idx]
            if sh[5] > 0:
                off = sec_rva[idx] - ro_rva
                ro_img[off : off + sh[5]] = obj_bytes[sh[4] : sh[4] + sh[5]]

    rw_file_span = align_up(rw_filesz, PAGE_SIZE) if rw_filesz > 0 else 0
    rw_img = bytearray(rw_file_span)
    if rw_filesz > 0:
        for idx in rw_data_secs:
            sh = shs[idx]
            if sh[5] > 0:
                off = sec_rva[idx] - rw_rva
                rw_img[off : off + sh[5]] = obj_bytes[sh[4] : sh[4] + sh[5]]

    def seg_buf_for_rva(rva: int) -> tuple[bytearray, int]:
        if text_rva <= rva < text_rva + text_span:
            return text_img, rva - text_rva
        if has_ro and ro_rva <= rva < ro_rva + ro_span:
            return ro_img, rva - ro_rva
        if has_rw and rw_rva <= rva < rw_rva + rw_file_span:
            return rw_img, rva - rw_rva
        raise ValueError(f"relocation target RVA {rva:#x} outside file-backed segments")

    # Parse symbol table
    sym_sh_list = [sh for sh in shs if sh[1] == SHT_SYMTAB]
    if not sym_sh_list:
        raise ValueError("object has no .symtab")
    sym_sh = sym_sh_list[0]
    str_sh = shs[sym_sh[6]]
    strtab = obj_bytes[str_sh[4] : str_sh[4] + str_sh[5]]

    def sym_name(off: int) -> str:
        end = strtab.index(b"\x00", off)
        return strtab[off:end].decode("ascii", "replace")

    syms: list[tuple[str, int, int, int]] = []
    entry_rva: int | None = None
    for si in range(int(sym_sh[5] // sym_sh[9])):
        st_name, st_info, _st_other, st_shndx, st_value, _st_size = struct.unpack_from(
            "<IBBHQQ", obj_bytes, sym_sh[4] + si * sym_sh[9]
        )
        nm = sym_name(st_name)
        syms.append((nm, st_info, st_shndx, int(st_value)))
        if nm == entry_sym and st_shndx in sec_rva:
            entry_rva = sec_rva[st_shndx] + int(st_value)

    if entry_rva is None:
        raise ValueError(f"entry symbol {entry_sym!r} not found in executable sections")

    def resolve_sym_rva(si: int) -> int:
        nm, _info, shndx, val = syms[si]
        if shndx == SHN_UNDEF:
            raise ValueError(f"undefined symbol {nm!r} in RV64 freestanding object")
        if shndx == SHN_ABS:
            return val
        if shndx not in sec_rva:
            raise ValueError(f"symbol {nm!r} references non-allocated section {shndx}")
        return sec_rva[shndx] + val

    # First pass: collect PCREL_HI20 targets by instruction RVA for paired LO12 lookup
    pcrel_hi_map: dict[int, int] = {}
    all_relas: list[tuple[int, int, int, int, int]] = []
    for sh in shs:
        if sh[1] != SHT_RELA:
            continue
        tgt_idx = int(sh[7])
        if tgt_idx not in sec_rva:
            continue
        base_rva = sec_rva[tgt_idx]
        for ri in range(int(sh[5] // sh[9])):
            r_off, r_info, r_add = struct.unpack_from("<QQq", obj_bytes, sh[4] + ri * sh[9])
            rt = r_info & 0xFFFFFFFF
            si = r_info >> 32
            loc_rva = base_rva + int(r_off)
            all_relas.append((loc_rva, rt, si, int(r_add), tgt_idx))
            if rt == R_RISCV_PCREL_HI20:
                pcrel_hi_map[loc_rva] = resolve_sym_rva(si) + int(r_add)

    # Apply relocations; collect R_RISCV_64 for runtime XexReloc table
    xex_relocs: list[tuple[int, int]] = []
    for loc_rva, rt, si, addend, _tgt_idx in all_relas:
        if rt in (R_RISCV_NONE, R_RISCV_RELAX, R_RISCV_ALIGN):
            continue
        if rt == R_RISCV_64:
            target = resolve_sym_rva(si) + addend
            buf, off = seg_buf_for_rva(loc_rva)
            struct.pack_into("<Q", buf, off, target)
            xex_relocs.append((loc_rva, target))
            continue

        buf, off = seg_buf_for_rva(loc_rva)
        if rt == R_RISCV_PCREL_HI20:
            sym_rva = resolve_sym_rva(si) + addend
            delta = sym_rva - loc_rva
            hi20, _ = split_pcrel(delta)
            insn = rd_u32(buf, off)
            insn = (insn & 0x00000FFF) | ((hi20 & 0xFFFFF) << 12)
            wr_u32(buf, off, insn)
        elif rt in (R_RISCV_PCREL_LO12_I, R_RISCV_PCREL_LO12_S):
            hi_loc = resolve_sym_rva(si) + addend
            if hi_loc not in pcrel_hi_map:
                raise ValueError(f"PCREL_LO12 at {loc_rva:#x} references unknown HI20 at {hi_loc:#x}")
            sym_rva = pcrel_hi_map[hi_loc]
            delta = sym_rva - hi_loc
            _, lo12 = split_pcrel(delta)
            check_srange(lo12, 12, f"PCREL_LO12@{loc_rva:#x}")
            imm = lo12 & 0xFFF
            insn = rd_u32(buf, off)
            if rt == R_RISCV_PCREL_LO12_I:
                insn = (insn & 0x000FFFFF) | (imm << 20)
            else:
                imm_lo = imm & 0x1F
                imm_hi = (imm >> 5) & 0x7F
                insn = (insn & 0x01FFF07F) | (imm_lo << 7) | (imm_hi << 25)
            wr_u32(buf, off, insn)
        elif rt in (R_RISCV_CALL, R_RISCV_CALL_PLT):
            sym_rva = resolve_sym_rva(si) + addend
            delta = sym_rva - loc_rva
            hi20, lo12 = split_pcrel(delta)
            check_srange(lo12, 12, f"CALL@{loc_rva:#x}")
            ins0 = (rd_u32(buf, off) & 0x00000FFF) | ((hi20 & 0xFFFFF) << 12)
            ins1 = (rd_u32(buf, off + 4) & 0x000FFFFF) | ((lo12 & 0xFFF) << 20)
            wr_u32(buf, off, ins0)
            wr_u32(buf, off + 4, ins1)
        elif rt == R_RISCV_JAL:
            delta = (resolve_sym_rva(si) + addend) - loc_rva
            if (delta & 1) != 0:
                raise ValueError(f"misaligned R_RISCV_JAL target at {loc_rva:#x}")
            check_srange(delta, 21, f"JAL@{loc_rva:#x}")
            u = delta & 0x1FFFFF
            imm = (
                (((u >> 20) & 0x1) << 31)
                | (((u >> 1) & 0x3FF) << 21)
                | (((u >> 11) & 0x1) << 20)
                | (((u >> 12) & 0xFF) << 12)
            )
            wr_u32(buf, off, (rd_u32(buf, off) & 0xFFF) | imm)
        elif rt == R_RISCV_BRANCH:
            delta = (resolve_sym_rva(si) + addend) - loc_rva
            if (delta & 1) != 0:
                raise ValueError(f"misaligned R_RISCV_BRANCH target at {loc_rva:#x}")
            check_srange(delta, 13, f"BRANCH@{loc_rva:#x}")
            u = delta & 0x1FFF
            imm = (
                (((u >> 12) & 0x1) << 31)
                | (((u >> 5) & 0x3F) << 25)
                | (((u >> 1) & 0xF) << 8)
                | (((u >> 11) & 0x1) << 7)
            )
            wr_u32(buf, off, (rd_u32(buf, off) & 0x01FFF07F) | imm)
        else:
            raise ValueError(f"unsupported RV64 relocation type {rt} at {loc_rva:#x}")

    # Assemble segment descriptors & file layout (memsz >= filesz per xex_parse_and_validate_abi)
    segs: list[tuple[int, int, int, int, bytes, int]] = []
    segs.append((XEX_SEG_TEXT, XEX_PERM_R | XEX_PERM_X, text_rva, max(text_memsz, len(text_img)), bytes(text_img), PAGE_SIZE))
    if has_ro:
        segs.append((XEX_SEG_RODATA, XEX_PERM_R, ro_rva, max(ro_memsz, len(ro_img)), bytes(ro_img), PAGE_SIZE))
    if has_rw:
        segs.append((XEX_SEG_DATA, XEX_PERM_R | XEX_PERM_W, rw_rva, max(rw_memsz, len(rw_img)), bytes(rw_img), PAGE_SIZE))

    # Count per-page SHA-256 digests (matching xkernel.xex_parse_and_validate_abi)
    page_hashes: list[bytes] = []
    for kind, _fl, _rva, _memsz, fbytes, _al in segs:
        filesz = len(fbytes)
        n_pages = (filesz + PAGE_SIZE - 1) // PAGE_SIZE
        if filesz == 0 and kind == XEX_SEG_TEXT:
            n_pages = 1
        for p in range(n_pages):
            chunk = fbytes[p * PAGE_SIZE : (p + 1) * PAGE_SIZE]
            if len(chunk) < PAGE_SIZE:
                chunk = chunk + bytes(PAGE_SIZE - len(chunk))
            page_hashes.append(hashlib.sha256(chunk).digest())

    seg_off = XEX_HEADER_SIZE
    cap_off = seg_off + len(segs) * XEX_SEG_DESC_SIZE
    reloc_off = cap_off
    hash_off = reloc_off + len(xex_relocs) * XEX_RELOC_SIZE
    data_start = align_up(hash_off + len(page_hashes) * 32, PAGE_SIZE)

    out = bytearray(data_start)
    flags = XEX_FLAG_PIE | XEX_FLAG_WX_STRICT | XEX_FLAG_SIGNED
    if gui:
        flags |= XEX_FLAG_GUI_APP

    # 128-byte XEX header
    struct.pack_into(
        "<IHHIIQIIIIIHHIIIIIB",
        out,
        0,
        XEX_MAGIC,
        XEX_VERSION,
        XEX_ARCH_RISCV64,
        XEX_ABI_XUCORE,
        flags,
        entry_rva,
        stack_pages,
        0,  # tls_size
        16,  # tls_align
        1,  # min_ver
        seg_off,
        len(segs),
        0,  # cap_count
        cap_off,
        reloc_off,
        len(xex_relocs),
        hash_off,
        len(page_hashes),
        12,  # page_shift = 12 (4 KiB)
    )

    cur_foff = data_start
    for i, (kind, sflags, vrva, memsz, fbytes, sal) in enumerate(segs):
        filesz = len(fbytes)
        struct.pack_into(
            "<IIQQQQQ",
            out,
            seg_off + i * XEX_SEG_DESC_SIZE,
            kind,
            sflags,
            vrva,
            memsz,
            cur_foff,
            filesz,
            sal,
        )
        out.extend(fbytes)
        cur_foff += filesz

    for i, (rva, addend) in enumerate(xex_relocs):
        struct.pack_into("<QQ", out, reloc_off + i * XEX_RELOC_SIZE, rva, addend)

    for i, digest in enumerate(page_hashes):
        out[hash_off + i * 32 : hash_off + (i + 1) * 32] = digest

    return bytes(out)


def main() -> int:
    ap = argparse.ArgumentParser(description="Pack RV64 ELF64 ET_REL (.o) or Xu sources into signed .xex")
    ap.add_argument("-o", "--output", required=True, help="Output .xex path")
    ap.add_argument("--obj", help="Pre-built ELF64 EM_RISCV ET_REL .o input")
    ap.add_argument("--xu", default=os.environ.get("XU", "xu"), help="Path to xu compiler")
    ap.add_argument("--entry", default="_start", help="Entry symbol name (default: _start)")
    ap.add_argument("--stack-pages", type=int, default=16, help="U-mode stack pages")
    ap.add_argument("--gui", action="store_true", help="Set XEX_FLAG_GUI_APP")
    ap.add_argument("srcs", nargs="*", help="Freestanding Xu source files to compile with --emit-obj")
    args = ap.parse_args()

    if args.obj:
        with open(args.obj, "rb") as f:
            obj_bytes = f.read()
    elif args.srcs:
        with tempfile.TemporaryDirectory() as td:
            tmp_o = os.path.join(td, "prog.o")
            cmd = [args.xu, "build", "--profile=freestanding", "--target=riscv64-none", "--emit-obj", "-o", tmp_o, *args.srcs]
            res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if res.returncode != 0:
                sys.stderr.write(res.stdout)
                return res.returncode
            with open(tmp_o, "rb") as f:
                obj_bytes = f.read()
    else:
        ap.error("provide either --obj <file.o> or source files")

    xex = pack_obj_to_xex(obj_bytes, entry_sym=args.entry, stack_pages=args.stack_pages, gui=args.gui)
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "wb") as f:
        f.write(xex)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
