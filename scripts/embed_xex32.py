#!/usr/bin/env python3
"""Embed a compiled 32-bit/64-bit .xex binary as a packed little-endian u32 array for freestanding Xu kernels."""

from pathlib import Path
import struct
import sys


def main() -> int:
    if len(sys.argv) != 4:
        print("usage: embed_xex32.py <input.xex> <output.xu> <attr:$riscv32|$thumb|$arm64>", file=sys.stderr)
        return 1
    in_path = Path(sys.argv[1])
    out_path = Path(sys.argv[2])
    attr = sys.argv[3]

    data = in_path.read_bytes()
    n = len(data)
    pad = (4 - (n % 4)) % 4
    padded = data + (b"\x00" * pad)
    w = len(padded) // 4
    words = struct.unpack(f"<{w}I", padded)

    lines = [
        "@main",
        attr,
        "$freestanding",
        "",
        f"// Auto-generated from {in_path.name} ({n} bytes, {w} u32 words).",
        f"const EMBEDDED_XEX_LEN = {n}",
        f"static $embedded_xex_words [{w}]u32 = [{w}]u32{{",
    ]
    row_size = 8
    for i in range(0, w, row_size):
        chunk = words[i : i + row_size]
        items = ", ".join(f"u32({val})" for val in chunk)
        comma = "," if i + row_size < w else ""
        lines.append(f"    {items}{comma}")
    lines.append("}")
    lines.append("")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
