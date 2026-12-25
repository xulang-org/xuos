#!/usr/bin/env python3
"""Minimal PE32+ Win32 GUI fallback generator when x86_64-w64-mingw32-gcc is unavailable."""
from __future__ import annotations
import struct
import sys

def build_pe() -> bytes:
    # Minimal valid PE32+ importing ExitProcess from kernel32.dll and MessageBoxA from user32.dll
    base = 0x140000000
    text_rva = 0x1000
    rdata_rva = 0x2000
    # Code: sub rsp, 0x28; xor ecx,ecx; lea rdx,[msg]; lea r8,[cap]; xor r9d,r9d; call [MessageBoxA]; xor ecx,ecx; call [ExitProcess]
    code = bytearray()
    code.extend(b"\x48\x83\xEC\x28")
    code.extend(b"\x31\xC9")
    code.extend(b"\x48\x8D\x15" + struct.pack("<i", (rdata_rva + 0x100) - (text_rva + len(code) + 7)))
    code.extend(b"\x4C\x8D\x05" + struct.pack("<i", (rdata_rva + 0x120) - (text_rva + len(code) + 7)))
    code.extend(b"\x45\x31\xC9")
    code.extend(b"\xFF\x15" + struct.pack("<i", (rdata_rva + 0x60) - (text_rva + len(code) + 6)))
    code.extend(b"\x31\xC9")
    code.extend(b"\xFF\x15" + struct.pack("<i", (rdata_rva + 0x40) - (text_rva + len(code) + 6)))
    code.extend(b"\xEB\xFE")

    rdata = bytearray(0x200)
    # Import descriptors (3 x 20B) at 0x00
    struct.pack_into("<IIIII", rdata, 0, rdata_rva + 0x40, 0, 0, rdata_rva + 0x80, rdata_rva + 0x40)
    struct.pack_into("<IIIII", rdata, 20, rdata_rva + 0x60, 0, 0, rdata_rva + 0x90, rdata_rva + 0x60)
    # IAT/ILT
    struct.pack_into("<QQ", rdata, 0x40, rdata_rva + 0xA0, 0)
    struct.pack_into("<QQ", rdata, 0x60, rdata_rva + 0xC0, 0)
    rdata[0x80:0x8D] = b"kernel32.dll\x00"
    rdata[0x90:0x9B] = b"user32.dll\x00"
    rdata[0xA2:0xAE] = b"ExitProcess\x00"
    rdata[0xC2:0xCE] = b"MessageBoxA\x00"
    rdata[0x100:0x116] = b"XuWin32 fallback OK!\x00\x00"
    rdata[0x120:0x12C] = b"XuOS Win32\x00\x00"

    buf = bytearray(0x800)
    buf[0:2] = b"MZ"
    struct.pack_into("<I", buf, 0x3C, 0x80)
    struct.pack_into("<IHHIIIHH", buf, 0x80, 0x4550, 0x8664, 2, 0, 0, 0, 0xF0, 0x22)
    opt = 0x80 + 24
    struct.pack_into("<HBBIIIIIQ", buf, opt, 0x20B, 1, 0, 0x200, 0x200, 0, text_rva, text_rva, base)
    struct.pack_into("<IIHHHHHHIIIIHHQQQQII", buf, opt + 32,
                     0x1000, 0x200, 6, 0, 0, 0, 6, 0, 0, 0x3000, 0x200, 0, 2, 0,
                     0x10000, 0x1000, 0x10000, 0x1000, 0, 16)
    # Import directory (entry 1 at opt+120)
    struct.pack_into("<II", buf, opt + 120, rdata_rva, 60)
    sec = opt + 0xF0
    buf[sec:sec + 8] = b".text\x00\x00\x00"
    struct.pack_into("<IIIIIIHHI", buf, sec + 8, len(code), text_rva, 0x200, 0x200, 0, 0, 0, 0, 0x60000020)
    buf[sec + 40:sec + 48] = b".rdata\x00\x00"
    struct.pack_into("<IIIIIIHHI", buf, sec + 48, len(rdata), rdata_rva, 0x200, 0x400, 0, 0, 0, 0, 0x40000040)
    buf[0x200:0x200 + len(code)] = code
    buf[0x400:0x400 + len(rdata)] = rdata
    return bytes(buf)

if __name__ == "__main__":
    with open(sys.argv[1], "wb") as f:
        f.write(build_pe())
