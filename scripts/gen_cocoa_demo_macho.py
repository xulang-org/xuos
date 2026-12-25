#!/usr/bin/env python3
"""Generate a minimal valid x86_64 Mach-O executable with LC_DYLD_CHAINED_FIXUPS
calling libxucocoa.elf (non-Darwin fallback for Linux CI hosts without Apple Cocoa SDK)."""
from __future__ import annotations
import struct
import sys

PAGE = 0x1000
TEXT_VM = 0x100000000
DATA_CONST_VM = 0x100001000
LINKEDIT_VM = 0x100002000


def pad(buf: bytearray, size: int) -> None:
    if len(buf) < size:
        buf.extend(b"\x00" * (size - len(buf)))


def build_macho() -> bytes:
    # Entry machine code at offset 0x400 inside __TEXT:
    # Calls GOT[0] (_objc_autoreleasePoolPush), GOT[1] (_puts("XuCocoa fallback OK")),
    # GOT[2] (_objc_autoreleasePoolPop), returns 0 via LC_MAIN exit trampoline.
    code = bytearray()
    code_va = TEXT_VM + 0x400
    str_va = TEXT_VM + 0x500
    got_va = DATA_CONST_VM

    def call_got(idx: int) -> None:
        rip_next = code_va + len(code) + 6
        disp = (got_va + idx * 8) - rip_next
        code.extend(b"\xFF\x15" + struct.pack("<i", disp))

    code.extend(b"\x48\x83\xEC\x08")  # sub rsp, 8
    call_got(0)                        # _objc_autoreleasePoolPush
    code.extend(b"\x48\x89\xC3")      # mov rbx, rax (save pool)
    rip_next = code_va + len(code) + 7
    code.extend(b"\x48\x8D\x3D" + struct.pack("<i", str_va - rip_next))  # lea rdi, [str]
    call_got(1)                        # _puts
    code.extend(b"\x48\x89\xDF")      # mov rdi, rbx
    call_got(2)                        # _objc_autoreleasePoolPop
    code.extend(b"\x31\xC0")          # xor eax, eax
    code.extend(b"\x48\x83\xC4\x08")  # add rsp, 8
    code.extend(b"\xC3")              # ret

    # __DATA_CONST: 3 chained bind pointers (next_delta=2 qwords=8 bytes -> delta=2*4-byte strides)
    def bind_ptr(ordinal: int, next_stride: int) -> int:
        return (1 << 63) | ((next_stride & 0xFFF) << 51) | (ordinal & 0xFFFFFF)

    got_bytes = struct.pack(
        "<QQQ",
        bind_ptr(0, 2),
        bind_ptr(1, 2),
        bind_ptr(2, 0),
    )

    # __LINKEDIT: dyld_chained_fixups_header + starts_in_image + imports + symbols
    syms = b"_objc_autoreleasePoolPush\x00_puts\x00_objc_autoreleasePoolPop\x00"
    off0 = 0
    off1 = syms.index(b"_puts\x00")
    off2 = syms.index(b"_objc_autoreleasePoolPop\x00")
    imports = struct.pack("<III", (off0 << 9) | 1, (off1 << 9) | 1, (off2 << 9) | 1)

    # seg_count=2: [0]=__TEXT (0), [1]=__DATA_CONST (sio)
    seg_info = struct.pack("<IHHQIH", 24, PAGE, 6, 0x1000, 0, 1) + struct.pack("<H", 0)
    starts = struct.pack("<III", 2, 0, 12) + seg_info
    starts_off = 28
    imp_off = (starts_off + len(starts) + 3) & ~3
    sym_off = imp_off + len(imports)
    cf = bytearray()
    cf.extend(struct.pack("<IIIIIII", 0, starts_off, imp_off, sym_off, 3, 1, 0))
    cf.extend(starts)
    pad(cf, imp_off)
    cf.extend(imports)
    cf.extend(syms)

    # Load commands: __TEXT, __DATA_CONST, __LINKEDIT, LC_MAIN, LC_DYLD_CHAINED_FIXUPS
    def seg_cmd(name: str, vm: int, vmsz: int, fo: int, fsz: int, maxp: int, initp: int, fl: int = 0) -> bytes:
        return struct.pack(
            "<II16sQQQQIIII",
            0x19, 72, name.encode("ascii"), vm, vmsz, fo, fsz, maxp, initp, 0, fl
        )

    cmds = (
        seg_cmd("__TEXT", TEXT_VM, PAGE, 0, PAGE, 5, 5)
        + seg_cmd("__DATA_CONST", DATA_CONST_VM, PAGE, PAGE, PAGE, 3, 3, 0x10)
        + seg_cmd("__LINKEDIT", LINKEDIT_VM, PAGE, 2 * PAGE, len(cf), 1, 1)
        + struct.pack("<IIQQ", 0x80000028, 24, 0x400, 0)
        + struct.pack("<IIII", 0x80000034, 16, 2 * PAGE, len(cf))
    )
    hdr = struct.pack("<IIIIIIII", 0xFEEDFACF, 0x01000007, 3, 2, 5, len(cmds), 0x200085, 0)

    out = bytearray(hdr + cmds)
    pad(out, 0x400)
    out.extend(code)
    pad(out, 0x500)
    out.extend(b"XuCocoa fallback OK\x00")
    pad(out, PAGE)
    out.extend(got_bytes)
    pad(out, 2 * PAGE)
    out.extend(cf)
    return bytes(out)


if __name__ == "__main__":
    dst = sys.argv[1]
    with open(dst, "wb") as f:
        f.write(build_macho())
