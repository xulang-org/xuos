#!/usr/bin/env python3
"""Shared structured and computed verification assertion helpers for XuOS QEMU/device harnesses."""

from __future__ import annotations

import os
import re


def scaled_timeout(base_sec: float) -> float:
    raw = os.environ.get("XUOS_QEMU_TIMEOUT_SCALE", "").strip()
    if not raw:
        return base_sec
    scale = float(raw)
    return base_sec * (scale if scale > 0.0 else 1.0)


def must_match_regex(text: str, pattern: str, ctx: str, flags: int = 0) -> re.Match[str]:
    m = re.search(pattern, text, flags)
    if not m:
        raise AssertionError(f"[{ctx}] Pattern {pattern!r} not found in output:\n{text}")
    return m


def must_parse_int(
    text: str,
    pattern: str,
    ctx: str,
    *,
    min_val: int | None = None,
    max_val: int | None = None,
    eq_val: int | None = None,
) -> int:
    m = re.search(pattern, text)
    if not m:
        raise AssertionError(f"[{ctx}] Pattern {pattern!r} not found in output:\n{text}")
    val = int(m.group(1), 10)
    if eq_val is not None and val != eq_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} == {eq_val}, got {val}:\n{text}")
    if min_val is not None and val < min_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} >= {min_val}, got {val}:\n{text}")
    if max_val is not None and val > max_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} <= {max_val}, got {val}:\n{text}")
    return val


def must_parse_hex(
    text: str,
    pattern: str,
    ctx: str,
    *,
    min_val: int | None = None,
    max_val: int | None = None,
    eq_val: int | None = None,
) -> int:
    m = re.search(pattern, text)
    if not m:
        raise AssertionError(f"[{ctx}] Hex pattern {pattern!r} not found in output:\n{text}")
    val = int(m.group(1), 16)
    if eq_val is not None and val != eq_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} == 0x{eq_val:x}, got 0x{val:x}:\n{text}")
    if min_val is not None and val < min_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} >= 0x{min_val:x}, got 0x{val:x}:\n{text}")
    if max_val is not None and val > max_val:
        raise AssertionError(f"[{ctx}] Expected {pattern!r} <= 0x{max_val:x}, got 0x{val:x}:\n{text}")
    return val


def parse_kv_tokens(text: str) -> dict[str, str]:
    kv: dict[str, str] = {}
    for k, v in re.findall(r"([A-Za-z0-9_+.-]+)=([^\s\)\]]+)", text):
        kv[k] = v
    return kv


def must_pass(text: str, tag: str, ctx: str) -> None:
    must_parse_int(text, rf"\[{re.escape(tag)}\] rc=(\d+)", ctx, eq_val=0)


def must_parse_kv(
    text: str,
    tag: str,
    ctx: str,
    *,
    eq: dict[str, str] | None = None,
    min_ints: dict[str, int] | None = None,
    eq_ints: dict[str, int] | None = None,
    require_keys: list[str] | tuple[str, ...] | None = None,
) -> dict[str, str]:
    matches = re.findall(rf"(?m)^\s*\[{re.escape(tag)}\]\s+(.+)$", text)
    if not matches:
        raise AssertionError(f"[{ctx}] Expected [{tag}] line in output:\n{text}")
    kv: dict[str, str] = {}
    for body in matches:
        for k, v in re.findall(r"([A-Za-z0-9_+.-]+)=([^\s]+)", body):
            kv[k] = v
    if require_keys:
        missing = [k for k in require_keys if k not in kv]
        if missing:
            raise AssertionError(f"[{ctx}] [{tag}] missing keys {missing} in {kv}")
    if eq:
        for k, want in eq.items():
            if kv.get(k) != want:
                raise AssertionError(f"[{ctx}] [{tag}] expected {k}={want!r}, got {kv.get(k)!r} (kv={kv})")
    if eq_ints:
        for k, want in eq_ints.items():
            raw = kv.get(k, "")
            m_int = re.match(r"^(-?\d+)", raw)
            if not m_int or int(m_int.group(1), 10) != want:
                raise AssertionError(f"[{ctx}] [{tag}] expected {k}=={want}, got {raw!r} (kv={kv})")
    if min_ints:
        for k, lo in min_ints.items():
            raw = kv.get(k, "")
            m_int = re.match(r"^(-?\d+)", raw)
            if not m_int or int(m_int.group(1), 10) < lo:
                raise AssertionError(f"[{ctx}] [{tag}] expected {k}>={lo}, got {raw!r} (kv={kv})")
    return kv
