#!/usr/bin/env python3
"""Host-side xum media transcoding HTTP bridge for XuOS / XuBrowser (QEMU 10.0.2.2:18088).

Converts remote H.264/HEVC/AV1/VP9 + AAC/Opus/MP3/FLAC media into lightweight
RIFF/AVI (MJPEG + PCM16 48kHz stereo) or RIFF/WAV (PCM16 48kHz stereo) that
XuOS Ring-3 apps can decode directly with zero host-library dependencies.
"""

from __future__ import annotations

import argparse
import hashlib
import ipaddress
import json
import os
import shutil
import socket
import subprocess
import sys
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parents[1]
DEFAULT_XUM = ROOT_DIR.parent / "xum" / "xum"
DEFAULT_CACHE = Path("/tmp/xum_bridge_cache")
MAX_DOWNLOAD_BYTES = 64 * 1024 * 1024


def find_transcode_tool(xum_bin: Path) -> tuple[str, str]:
    ff = shutil.which("ffmpeg")
    if ff:
        return (ff, "ffmpeg")
    if xum_bin.is_file() and os.access(xum_bin, os.X_OK):
        return (str(xum_bin), "xum")
    return ("", "none")


def is_blocked_ip(ip_str: str, allow_local: bool) -> bool:
    try:
        ip = ipaddress.ip_address(ip_str)
    except ValueError:
        return True
    if ip.is_link_local or ip.is_multicast or ip.is_unspecified or ip.is_reserved:
        return True
    if not allow_local and (ip.is_loopback or ip.is_private):
        return True
    return False


def validate_url(raw_url: str, allow_local: bool) -> str | None:
    try:
        parsed = urllib.parse.urlparse(raw_url)
    except Exception:
        return None
    if parsed.scheme not in ("http", "https") or not parsed.hostname:
        return None
    port = parsed.port or (443 if parsed.scheme == "https" else 80)
    try:
        infos = socket.getaddrinfo(parsed.hostname, port, type=socket.SOCK_STREAM)
    except OSError:
        return None
    if not infos:
        return None
    for _, _, _, _, sockaddr in infos:
        if is_blocked_ip(sockaddr[0], allow_local):
            return None
    return raw_url


def download_source(url: str, dst_path: Path) -> int:
    req = urllib.request.Request(
        url,
        headers={
            "User-Agent": "Mozilla/5.0 XuMediaBridge/1.0",
            "Accept": "*/*",
        },
    )
    total = 0
    tmp_path = dst_path.with_suffix(".part")
    with urllib.request.urlopen(req, timeout=20) as resp, open(tmp_path, "wb") as out:
        while True:
            chunk = resp.read(65536)
            if not chunk:
                break
            total += len(chunk)
            if total > MAX_DOWNLOAD_BYTES:
                tmp_path.unlink(missing_ok=True)
                raise ValueError("source exceeds 64 MiB limit")
            out.write(chunk)
    tmp_path.replace(dst_path)
    return total


def run_transcode(tool: str, kind: str, src_path: Path, out_path: Path, mode: str, maxw: int, fps: int) -> None:
    tmp_out = out_path.with_suffix(out_path.suffix + ".tmp" + out_path.suffix)
    prefix = [tool, "--ffmpeg"] if kind == "xum" else [tool]
    if mode == "audio":
        cmd = prefix + [
            "-y",
            "-i", str(src_path),
            "-vn",
            "-acodec", "pcm_s16le",
            "-ar", "48000",
            "-ac", "2",
            "-f", "wav",
            str(tmp_out),
        ]
    else:
        scale_expr = f"scale='min({maxw},iw)':-2"
        cmd = prefix + [
            "-y",
            "-i", str(src_path),
            "-vf", scale_expr,
            "-r", str(fps),
            "-c:v", "mjpeg",
            "-q:v", "6",
            "-c:a", "pcm_s16le",
            "-ar", "48000",
            "-ac", "2",
            "-f", "avi",
            str(tmp_out),
        ]
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
    if proc.returncode != 0 or not tmp_out.is_file() or tmp_out.stat().st_size == 0:
        tmp_out.unlink(missing_ok=True)
        raise RuntimeError((proc.stderr or proc.stdout or "transcode failed")[-400:])
    tmp_out.replace(out_path)


def make_handler(xum_bin: Path, cache_dir: Path, allow_local: bool):
    tool, tool_kind = find_transcode_tool(xum_bin)

    class BridgeHandler(BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args) -> None:
            sys.stderr.write("[xum-bridge] " + (fmt % args) + "\n")

        def send_json(self, code: int, payload: dict) -> None:
            raw = json.dumps(payload).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self) -> None:
            parsed = urllib.parse.urlparse(self.path)
            if parsed.path == "/health":
                self.send_json(200, {
                    "ok": bool(tool),
                    "tool": tool,
                    "kind": tool_kind,
                    "allow_local": allow_local,
                })
                return

            if parsed.path != "/transcode":
                self.send_json(404, {"error": "not found"})
                return

            if not tool:
                self.send_json(503, {"error": "no xum or ffmpeg binary available"})
                return

            qs = urllib.parse.parse_qs(parsed.query)
            raw_url = (qs.get("url") or [""])[0].strip()
            mode = (qs.get("mode") or ["video"])[0].strip().lower()
            if mode not in ("video", "audio"):
                mode = "video"
            try:
                maxw = max(160, min(800, int((qs.get("maxw") or ["480"])[0])))
            except ValueError:
                maxw = 480
            try:
                fps = max(5, min(30, int((qs.get("fps") or ["12"])[0])))
            except ValueError:
                fps = 12

            safe_url = validate_url(raw_url, allow_local)
            if not safe_url:
                self.send_json(400, {"error": "invalid or disallowed url"})
                return

            cache_dir.mkdir(parents=True, exist_ok=True)
            key = hashlib.sha256(f"{mode}:{maxw}:{fps}:{safe_url}".encode("utf-8")).hexdigest()[:24]
            ext = ".wav" if mode == "audio" else ".avi"
            out_path = cache_dir / f"{key}{ext}"
            src_path = cache_dir / f"{key}.src"

            try:
                if not out_path.is_file() or out_path.stat().st_size == 0:
                    if not src_path.is_file() or src_path.stat().st_size == 0:
                        download_source(safe_url, src_path)
                    run_transcode(tool, tool_kind, src_path, out_path, mode, maxw, fps)
            except Exception as exc:
                self.send_json(502, {"error": str(exc)})
                return

            data = out_path.read_bytes()
            ctype = "audio/wav" if mode == "audio" else "video/avi"
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    return BridgeHandler


def main() -> int:
    ap = argparse.ArgumentParser(description="XuOS xum media transcoding HTTP bridge")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=18088)
    ap.add_argument("--xum", default=str(DEFAULT_XUM))
    ap.add_argument("--cache-dir", default=str(DEFAULT_CACHE))
    ap.add_argument("--allow-local", action="store_true", help="Allow localhost/private URLs for local testing")
    args = ap.parse_args()

    srv = ThreadingHTTPServer((args.host, args.port), make_handler(Path(args.xum), Path(args.cache_dir), args.allow_local))
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        srv.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
