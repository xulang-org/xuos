#!/usr/bin/env python3
"""Embed a compiled 32-bit/64-bit .xex binary as a packed little-endian u32 array for freestanding Xu kernels."""

import argparse
from pathlib import Path
import struct
import sys


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Embed a compiled 32-bit/64-bit .xex binary as a packed little-endian u32 array for freestanding Xu kernels."
    )
    ap.add_argument("input_xex", help="Input .xex file path")
    ap.add_argument("output_xu", help="Output .xu file path")
    ap.add_argument("attr", help="Target attribute ($riscv32, $thumb, or $arm64)")
    ap.add_argument("--pkg", default="@main", help="Package header line (default: @main)")
    ap.add_argument("--tag", action="append", default=[], help="Extra compile-tag line after $freestanding")
    args = ap.parse_args()

    in_path = Path(args.input_xex)
    out_path = Path(args.output_xu)
    pkg_hdr = args.pkg if args.pkg.startswith("@") else f"@{args.pkg}"

    data = in_path.read_bytes()
    n = len(data)
    pad = (4 - (n % 4)) % 4
    padded = data + (b"\x00" * pad)
    w = len(padded) // 4
    words = struct.unpack(f"<{w}I", padded)

    lines = [
        pkg_hdr,
        args.attr,
        "$freestanding",
        *args.tag,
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
