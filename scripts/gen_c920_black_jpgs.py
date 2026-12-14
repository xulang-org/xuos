#!/usr/bin/env python3
"""Generate 12-resolution genuine C920 4:2:2 dark-sensor idle JPEGs in usb_black_jpgs.bin."""

import hashlib
import io
import os
import struct
import sys

from PIL import Image

_REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
ZB_TOOLS = os.environ.get("ZB_TOOLS", os.path.abspath(os.path.join(_REPO_ROOT, "..", "zb", "tools")))
sys.path.insert(0, ZB_TOOLS)
import cam_profile as cp

C920_MODES = [
    (1920, 1080),
    (1600, 896),
    (1280, 960),
    (1280, 720),
    (1024, 576),
    (960, 540),
    (864, 480),
    (800, 600),
    (640, 480),
    (640, 360),
    (432, 240),
    (320, 240),
]

OUT_BIN = os.path.join(_REPO_ROOT, "arch", "esp32p4", "usb_black_jpgs.bin")


def make_dark_sensor_image(w: int, h: int, idx: int) -> Image.Image:
    """Create a covered-lens CMOS dark frame: faint dark level + subtle sensor grain."""
    # Coarse 16x16 seeded PRNG block-level + subtle pixel grain that compresses cleanly under C920 DQT
    seed_bytes = bytearray(w * h * 3)
    cx = w * 0.5
    cy = h * 0.5
    inv_r2 = 1.0 / (cx * cx + cy * cy + 1.0)
    # Build deterministic row-seeded subtle noise (1..5 luma) so DCT AC terms stay nearly 0 (compact!)
    # while DC blocks vary gently like a physical dark sensor.
    for y in range(0, h, 8):
        dy = (y + 4) - cy
        dy2 = dy * dy
        for x in range(0, w, 8):
            dx = (x + 4) - cx
            vig = max(0.0, 1.0 - (dx * dx + dy2) * inv_r2 * 0.6)
            hval = hashlib.blake2b(f"c920:{idx}:{x}:{y}".encode(), digest_size=4).digest()
            base_y = 2 + int(vig * 2.0 + 0.5) + (hval[0] % 3)
            r = base_y + (hval[1] & 1)
            g = base_y
            b = base_y + (hval[2] & 1)
            for yy in range(y, min(y + 8, h)):
                row_off = yy * w * 3
                for xx in range(x, min(x + 8, w)):
                    p = row_off + xx * 3
                    seed_bytes[p] = r
                    seed_bytes[p + 1] = g
                    seed_bytes[p + 2] = b
    return Image.frombytes("RGB", (w, h), bytes(seed_bytes))


def main() -> None:
    _, c920_mode = cp.load_mode("c920", 1920, 1080)
    qtables_list = []
    for dqt_set in c920_mode["dqt_sets"][:2]:
        tables = dqt_set["tables"]
        if len(tables) == 3 and tables[1] == tables[2]:
            qtables_list.append([cp.zigzag_to_natural(tables[0]), cp.zigzag_to_natural(tables[1])])
        else:
            qtables_list.append([cp.zigzag_to_natural(t) for t in tables])

    blobs = []
    for idx, (w, h) in enumerate(C920_MODES):
        for v in range(2):
            seed_idx = idx * 2 + v
            img = make_dark_sensor_image(w, h, seed_idx)
            buf = io.BytesIO()
            img.save(buf, "JPEG", qtables=qtables_list[v], subsampling=1, optimize=False)
            raw_jpg = buf.getvalue()
            frames = cp.parse_frames(raw_jpg)
            if len(frames) != 1:
                raise RuntimeError(f"Expected 1 frame for {w}x{h} v={v}, got {len(frames)}")
            shaped = cp.reshape_frame(raw_jpg, frames[0], c920_mode)

            # Verify reshaped frame structure
            chk = cp.parse_frames(shaped)
            assert len(chk) == 1
            f = chk[0]
            sampling = [(c[1], c[2]) for c in f["sof"]["comps"]]
            assert sampling == [(2, 1), (1, 1), (1, 1)], f"Bad sampling {sampling}"
            assert len(f["dqt"]) == 3, f"Expected 3 DQT tables, got {len(f['dqt'])}"
            assert len(f["app"]) == 1 and f["app"][0][0] == 0xE0 and f["app"][0][1] == bytes(14)
            assert b"JFIF" not in shaped[:512]
            assert f["com"][0][0] == bytes(8)
            assert f["dri"] == 0
            blobs.append(shaped)
            print(f"[{seed_idx:2d}] {w:4d}x{h:<4d} v={v} -> {len(shaped):6d} bytes (4:2:2 C920 reshaped OK)")

    total = 96 + sum(len(b) for b in blobs)
    with open(OUT_BIN, "wb") as f:
        f.write(struct.pack("<24I", *[len(b) for b in blobs]))
        for b in blobs:
            f.write(b)
    print(f"Wrote {OUT_BIN}: {total} bytes ({total/1024:.1f} KiB) for 24 C920 modes (12x2).")


if __name__ == "__main__":
    main()
