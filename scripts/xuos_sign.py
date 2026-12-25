#!/usr/bin/env python3
"""Offline host-only signer for XuOS `.xex` executables and `@xuos/pkg` fixtures.

Zero third-party Python dependencies: compiles a tiny cached Pure-Xu crypto helper
under `build/host_signer/xuos_sign_bin` using `$(XU)` stdlib (`#crypto/ed25519`,
`#crypto/mldsa`, `#crypto/sha256`).

Private key seeds live strictly on the host in `$XUOS_SIGNING_KEY_DIR`
(default `build/signing_keys/`) and are NEVER embedded in runtime binaries or
packed into disk images.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import struct
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
HOST_SIGNER_DIR = os.path.join(ROOT, "build", "host_signer")
HOST_SIGNER_SRC = os.path.join(HOST_SIGNER_DIR, "main.xu")
HOST_SIGNER_BIN = os.path.join(HOST_SIGNER_DIR, "xuos_sign_bin")

XEX_MAGIC = 0x00584558
XEX_VERSION = 1
XEX_FLAG_SIGNED = 4
XEX_FLAG_ASYM_SIGNED = 16
XEX_SIG_MAGIC = 0x47495358  # "XSIG" LE
XEX_SIG_VERSION = 1
XEX_SIG_ALG_ED25519 = 1
XEX_SIG_KEY_ROOT_V2 = 2
XEX_SIG_KEY_ROOT_V3 = 3
XEX_SIG_TRAILER_BYTES = 80

# Rotated Wave 19 dev-only offline seed labels (distinct from retired v0.78.0 runtime labels;
# used ONLY when $XUOS_SIGNING_KEY_DIR does not already provide production seed files).
_DEV_SEED_LABELS = {
    "root_v2_ed25519.seed": b"XUOS-OFFLINE-DEV-V19-ROOT-V2-ED25519-SEED",
    "root_v3_ed25519.seed": b"XUOS-OFFLINE-DEV-V19-ROOT-V3-ED25519-SEED",
    "root_v2_mldsa65.seed": b"XUOS-OFFLINE-DEV-V19-ROOT-V2-MLDSA65-SEED",
    "root_v3_mldsa65.seed": b"XUOS-OFFLINE-DEV-V19-ROOT-V3-MLDSA65-SEED",
}

_HELPER_XU = r"""@main

#os
#crypto/ed25519
#crypto/mldsa

fn hex_val(c int) int {
    if c >= 48 && c <= 57 { << c - 48 }
    if c >= 97 && c <= 102 { << c - 87 }
    if c >= 65 && c <= 70 { << c - 55 }
    << -1
}

fn hex_nib(n int) string {
    if n < 10 {
        $s := make_string(1)
        s[0] = 48 + n
        << s
    }
    $s := make_string(1)
    s[0] = 87 + n
    << s
}

fn to_hex(b &string) string {
    $out := make_string(b.len * 2)
    for i in 0:b.len {
        v := b[i] & 255
        nh := (v >> 4) & 15
        nl := v & 15
        if nh < 10 { out[i * 2] = 48 + nh } else { out[i * 2] = 87 + nh }
        if nl < 10 { out[i * 2 + 1] = 48 + nl } else { out[i * 2 + 1] = 87 + nl }
    }
    << out
}

fn from_hex(h &string) string {
    n := h.len >> 1
    $out := make_string(n)
    for i in 0:n {
        hi := hex_val(h[i * 2] & 255)
        lo := hex_val(h[i * 2 + 1] & 255)
        out[i] = (hi << 4) | lo
    }
    << out
}

fn main() int {
    args := os.args()
    if args.len < 3 {
        println("usage: xuos_sign_bin <op> <seed_path> [msg_path_or_hex] [ctx_str]")
        << 2
    }
    op := args[1]
    seed_path := args[2]
    seed := os.read(seed_path) >>> (err) {
        _ := err
        println("ERR read seed")
        << 3
    }
    if seed.len != 32 {
        println("ERR seed len")
        << 3
    }
    if op == "ed-pub" {
        priv := ed25519.new_key_from_seed(seed) >>> (err) {
            _ := err
            << 4
        }
        pubk := ed25519.public(&priv) >>> (err) {
            _ := err
            << 4
        }
        println(to_hex(&pubk))
        << 0
    }
    if op == "ed-sign" {
        msg := os.read(args[3]) >>> (err) {
            _ := err
            << 4
        }
        priv := ed25519.new_key_from_seed(seed) >>> (err) {
            _ := err
            << 4
        }
        sig := ed25519.sign(&priv, &msg) >>> (err) {
            _ := err
            << 4
        }
        println(to_hex(&sig))
        << 0
    }
    if op == "pq-pub" {
        sk := mldsa.new_private_key_from_seed(&seed) >>> (err) {
            _ := err
            << 4
        }
        pk := sk.public_key()
        pkb := pk.bytes()
        println(to_hex(&pkb))
        << 0
    }
    if op == "pq-sign" {
        msg := os.read(args[3]) >>> (err) {
            _ := err
            << 4
        }
        ctx := args[4]
        sk := mldsa.new_private_key_from_seed(&seed) >>> (err) {
            _ := err
            << 4
        }
        sig := sk.sign_deterministic(&msg, &ctx) >>> (err) {
            _ := err
            << 4
        }
        println(to_hex(&sig))
        << 0
    }
    if op == "ed-verify" {
        pub_h := args[2]
        msg := os.read(args[3]) >>> (err) {
            _ := err
            << 4
        }
        sig_h := args[4]
        pub_b := from_hex(&pub_h)
        sig_b := from_hex(&sig_h)
        if ed25519.verify_strict(&pub_b, &msg, &sig_b) {
            println("OK")
            << 0
        }
        println("FAIL")
        << 1
    }
    println("ERR unknown op")
    << 2
}
"""


def _find_xu() -> str:
    env_xu = os.environ.get("XU")
    if env_xu and os.path.exists(env_xu):
        return env_xu
    for var in ("XU_ROOT", "HOST_XU_ROOT"):
        root = os.environ.get(var)
        if root:
            cand = os.path.join(root, "bin", "xu")
            if os.path.exists(cand):
                return cand
    local_xu = os.path.abspath(os.path.join(ROOT, "..", "xu", "bin", "xu"))
    if os.path.exists(local_xu):
        return local_xu
    return "xu"


def _xu_env() -> dict[str, str]:
    env = os.environ.copy()
    xu_root = env.get("XU_ROOT") or env.get("HOST_XU_ROOT") or os.path.abspath(os.path.join(ROOT, "..", "xu"))
    if os.path.isdir(os.path.join(xu_root, "src")):
        env.setdefault("XU_ROOT", xu_root)
        env.setdefault("XU_STDLIB_ROOT", os.path.join(xu_root, "src"))
        env.setdefault("XUPATH", os.path.join(xu_root, "src"))
    return env


def ensure_host_signer() -> str:
    os.makedirs(HOST_SIGNER_DIR, exist_ok=True)
    need_src = True
    if os.path.exists(HOST_SIGNER_SRC):
        with open(HOST_SIGNER_SRC, "r", encoding="utf-8") as f:
            if f.read() == _HELPER_XU:
                need_src = False
    if need_src:
        with open(HOST_SIGNER_SRC, "w", encoding="utf-8") as f:
            f.write(_HELPER_XU)
    if need_src or not os.path.exists(HOST_SIGNER_BIN):
        xu = _find_xu()
        res = subprocess.run(
            [xu, "build", HOST_SIGNER_SRC, "-o", HOST_SIGNER_BIN],
            env=_xu_env(),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
        )
        if res.returncode != 0:
            sys.stderr.write(res.stdout)
            raise RuntimeError(f"failed to build host signer: rc={res.returncode}")
    return HOST_SIGNER_BIN


def ensure_keys() -> str:
    key_dir = os.environ.get("XUOS_SIGNING_KEY_DIR")
    if not key_dir:
        key_dir = os.path.join(ROOT, "build", "signing_keys")
    os.makedirs(key_dir, exist_ok=True)
    for fname, label in _DEV_SEED_LABELS.items():
        fpath = os.path.join(key_dir, fname)
        if not os.path.exists(fpath):
            seed = hashlib.sha256(label).digest()
            with open(fpath, "wb") as f:
                f.write(seed)
            os.chmod(fpath, 0o600)
    return key_dir


def _run_helper(args: list[str]) -> str:
    bin_path = ensure_host_signer()
    res = subprocess.run(
        [bin_path, *args],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if res.returncode != 0:
        raise RuntimeError(f"xuos_sign_bin {args[0]} failed ({res.returncode}): {res.stdout} {res.stderr}")
    return res.stdout.strip()


def _sign_ed25519_bytes(seed_path: str, msg: bytes) -> bytes:
    os.makedirs(HOST_SIGNER_DIR, exist_ok=True)
    msg_path = os.path.join(HOST_SIGNER_DIR, f"_tmp_msg_{os.getpid()}.bin")
    try:
        with open(msg_path, "wb") as f:
            f.write(msg)
        sig_hex = _run_helper(["ed-sign", seed_path, msg_path])
        sig = bytes.fromhex(sig_hex)
        assert len(sig) == 64
        return sig
    finally:
        if os.path.exists(msg_path):
            os.unlink(msg_path)


def _sign_mldsa65_bytes(seed_path: str, msg: bytes, ctx: str) -> bytes:
    os.makedirs(HOST_SIGNER_DIR, exist_ok=True)
    msg_path = os.path.join(HOST_SIGNER_DIR, f"_tmp_pq_{os.getpid()}.bin")
    try:
        with open(msg_path, "wb") as f:
            f.write(msg)
        sig_hex = _run_helper(["pq-sign", seed_path, msg_path, ctx])
        sig = bytes.fromhex(sig_hex)
        assert len(sig) == 3309
        return sig
    finally:
        if os.path.exists(msg_path):
            os.unlink(msg_path)


def xex_canonical_sig_msg(buf: bytes | bytearray) -> bytes:
    if len(buf) < 128:
        raise ValueError("XEX buffer shorter than 128-byte header")
    magic, ver = struct.unpack_from("<IH", buf, 0)
    if magic != XEX_MAGIC or ver != XEX_VERSION:
        raise ValueError(f"invalid XEX header magic={magic:#x} ver={ver}")
    hash_off, hash_page_count = struct.unpack_from("<II", buf, 60)
    hash_end = hash_off + hash_page_count * 32
    if hash_off < 128 or hash_end > len(buf):
        raise ValueError(f"invalid XEX hash table range [{hash_off}, {hash_end}) in len={len(buf)}")
    hdr72 = bytearray(buf[0:72])
    flags = struct.unpack_from("<I", hdr72, 12)[0]
    flags &= ~XEX_FLAG_ASYM_SIGNED
    struct.pack_into("<I", hdr72, 12, flags)
    h = hashlib.sha256()
    h.update(b"XUOS-XEX-ASYM-V1\x00")
    h.update(hdr72)
    h.update(buf[128:hash_end])
    return b"XUOS-XEX-SIG-V1:" + h.digest()


def sign_xex_file(path: str, key_dir: str, key_id: int = XEX_SIG_KEY_ROOT_V3) -> None:
    with open(path, "rb") as f:
        data = bytearray(f.read())
    if len(data) < 128:
        raise ValueError(f"{path}: file too small ({len(data)} bytes)")
    magic, ver = struct.unpack_from("<IH", data, 0)
    if magic != XEX_MAGIC or ver != XEX_VERSION:
        raise ValueError(f"{path}: not a valid XEX v1 image")
    flags = struct.unpack_from("<I", data, 12)[0]
    if (flags & XEX_FLAG_SIGNED) == 0:
        raise ValueError(f"{path}: XEX_FLAG_SIGNED is not set")

    # Idempotent re-sign: strip previous trailer if present
    old_sig_off = struct.unpack_from("<I", data, 72)[0]
    if (flags & XEX_FLAG_ASYM_SIGNED) != 0 and old_sig_off >= 128 and old_sig_off + XEX_SIG_TRAILER_BYTES == len(data):
        t_magic = struct.unpack_from("<I", data, old_sig_off)[0]
        if t_magic == XEX_SIG_MAGIC:
            del data[old_sig_off:]
            # Keep clean alignment relative to end of last segment
            seg_off, seg_cnt = struct.unpack_from("<IH", data, 40)
            max_end = 128
            for si in range(seg_cnt):
                _k, _fl, _va, _ms, foff, fsz, _al = struct.unpack_from("<IIQQQQQ", data, seg_off + si * 48)
                if foff + fsz > max_end:
                    max_end = foff + fsz
            hash_off, hash_cnt = struct.unpack_from("<II", data, 60)
            hash_end = hash_off + hash_cnt * 32
            if hash_end > max_end:
                max_end = hash_end
            if max_end <= len(data) <= max_end + 3:
                del data[max_end:]

    pad = (-len(data)) & 3
    if pad:
        data.extend(b"\x00" * pad)
    sig_off = len(data)

    seed_name = "root_v2_ed25519.seed" if key_id == XEX_SIG_KEY_ROOT_V2 else "root_v3_ed25519.seed"
    seed_path = os.path.join(key_dir, seed_name)
    msg48 = xex_canonical_sig_msg(data)
    sig64 = _sign_ed25519_bytes(seed_path, msg48)

    trailer = struct.pack(
        "<IHHHHI",
        XEX_SIG_MAGIC,
        XEX_SIG_VERSION,
        XEX_SIG_ALG_ED25519,
        key_id,
        0,
        0,
    ) + sig64
    assert len(trailer) == XEX_SIG_TRAILER_BYTES

    data.extend(trailer)
    struct.pack_into("<I", data, 12, flags | XEX_FLAG_ASYM_SIGNED)
    struct.pack_into("<IHH", data, 72, sig_off, XEX_SIG_ALG_ED25519, key_id)

    tmp_path = path + ".sigtmp"
    with open(tmp_path, "wb") as f:
        f.write(data)
    os.replace(tmp_path, path)


def pkg_canonical(key_id: str, pkg_id: str, version: str, entry: str, bin_sha_hex: str) -> bytes:
    if key_id == "root-v3":
        s = f"XUOS-PKG-TRUST-V2:key=root-v3:{pkg_id}@{version}:{entry}:{bin_sha_hex}"
    else:
        s = f"XUOS-PKG-TRUST-V2:{pkg_id}@{version}:{entry}:{bin_sha_hex}"
    return s.encode("ascii")


def gen_pkg_fixtures(xex_path: str, entry_name: str, out_path: str, key_dir: str) -> None:
    with open(xex_path, "rb") as f:
        xex_bytes = f.read()
    bsha = hashlib.sha256(xex_bytes).hexdigest()
    specs = [
        ("root-v2", "org.xulang.pkgd", "0.1.0", "bin/main.xex"),
        ("root-v3", "org.xulang.pkgd", "0.1.0", "bin/main.xex"),
        ("root-v3", "org.xulang.pkgdemo", "0.1.0", entry_name),
        ("root-v3", "org.xulang.pkgdemo", "0.2.0", entry_name),
    ]
    ent_b = entry_name.encode("ascii")
    if len(ent_b) > 30:
        raise ValueError(f"entry_name too long: {entry_name}")
    ent_field = struct.pack("<H", len(ent_b)) + ent_b + b"\x00" * (30 - len(ent_b))
    out = bytearray()
    out.extend(b"XPKGF001")
    out.extend(bsha.encode("ascii"))
    out.extend(ent_field)
    for key_id, pkg_id, ver, ent in specs:
        msg = pkg_canonical(key_id, pkg_id, ver, ent, bsha)
        ktag = "root_v2" if key_id == "root-v2" else "root_v3"
        ed_sig = _sign_ed25519_bytes(os.path.join(key_dir, f"{ktag}_ed25519.seed"), msg)
        pq_sig = _sign_mldsa65_bytes(os.path.join(key_dir, f"{ktag}_mldsa65.seed"), msg, "XUOS-PKG-PQ-V2")
        out.extend(ed_sig.hex().encode("ascii"))
        out.extend(pq_sig)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(out)


def export_pubkeys(key_dir: str) -> None:
    for tag in ("root_v2", "root_v3"):
        ed_pub = _run_helper(["ed-pub", os.path.join(key_dir, f"{tag}_ed25519.seed")])
        pq_pub = _run_helper(["pq-pub", os.path.join(key_dir, f"{tag}_mldsa65.seed")])
        print(f"{tag}_ed25519_pub={ed_pub}")
        print(f"{tag}_mldsa65_pub_len={len(pq_pub) // 2}")
        print(f"{tag}_mldsa65_pub={pq_pub}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Offline host signer for XuOS .xex and @xuos/pkg fixtures")
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("export-pubkeys", help="Print public keys derived from offline seed files")

    p_xex = sub.add_parser("sign-xex", help="Idempotently append XexSigTrailer (Ed25519) to .xex files")
    p_xex.add_argument("--key-id", type=int, default=XEX_SIG_KEY_ROOT_V3, choices=[2, 3])
    p_xex.add_argument("files", nargs="+")

    p_fix = sub.add_parser("gen-pkg-fixtures", help="Generate offline XPKGF001 fixture for XuPkgD & XuHerald")
    p_fix.add_argument("xex_path")
    p_fix.add_argument("entry_name")
    p_fix.add_argument("out_path")

    p_msg = sub.add_parser("sign-raw-msg", help="Sign a raw binary file with root-v3 or root-v2 Ed25519")
    p_msg.add_argument("--key-id", type=int, default=XEX_SIG_KEY_ROOT_V3, choices=[2, 3])
    p_msg.add_argument("msg_path")

    args = ap.parse_args()
    key_dir = ensure_keys()

    if args.cmd == "export-pubkeys":
        export_pubkeys(key_dir)
        return 0
    if args.cmd == "sign-xex":
        for fp in args.files:
            sign_xex_file(fp, key_dir, key_id=args.key_id)
        return 0
    if args.cmd == "gen-pkg-fixtures":
        gen_pkg_fixtures(args.xex_path, args.entry_name, args.out_path, key_dir)
        return 0
    if args.cmd == "sign-raw-msg":
        with open(args.msg_path, "rb") as f:
            msg = f.read()
        seed_name = "root_v2_ed25519.seed" if args.key_id == XEX_SIG_KEY_ROOT_V2 else "root_v3_ed25519.seed"
        sig = _sign_ed25519_bytes(os.path.join(key_dir, seed_name), msg)
        print(sig.hex())
        return 0
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
