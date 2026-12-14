#!/usr/bin/env python3
"""Run the XuOS boot, 32-bit native .xex PMP/MPU execution, and scheduling checks on both supported QEMU boards."""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import subprocess
import sys

from verify_helpers import parse_kv_tokens, scaled_timeout


ROOT = Path(__file__).resolve().parent.parent
MACHINES = (
    ("RV32 virt", ["qemu-system-riscv32", "-M", "virt", "-bios", "none"], "rv32"),
    ("Cortex-M4 AN386", ["qemu-system-arm", "-M", "mps2-an386"], "thumb"),
)

REQUIRED_XEX_OK_KEYS = (
    "json_swar", "hex_swar", "b64_swar", "adler32_utf8", "xxh_swar",
    "chacha20_swar", "poly1305_swar", "blake3_swar", "x25519_ecdh", "ed25519_sig",
    "aes128gcm", "sha3", "mlkem", "mldsa", "sm3_sm4", "zuc", "sm2",
    "secp256k1", "p256", "p384", "p521", "x448", "ed448", "ristretto255",
    "blake2b", "xchacha20", "hkdf_pbkdf2", "cshake_kmac", "cmac_siv",
    "gcmsiv_kw", "blake2s_ocb3", "siphash_eax", "ascon", "xts_rmd160",
    "xsalsa_sha512t", "kt128_drbg", "tuple_ff1", "kt256_ff3", "aegis_drbg",
    "hashdrbg_kbkdf", "asconcxof_kdm56c", "h2c9380_hpkekdf",
    "cow", "swar_scan", "cap",
)


def verify_embedded_output(text: str) -> bool:
    m_xex = re.search(r"(?m)^XUOS32\s+XEX\s+PASS\b([^\r\n]*)$", text)
    if not m_xex:
        return False
    kv = parse_kv_tokens(m_xex.group(1))
    if kv.get("shm_ring") != "8x8" or kv.get("xunp") != "24x24_FULL_PROTO" or kv.get("crc32c") != "RFC3720_OK":
        return False
    if any(kv.get(k) != "OK" for k in REQUIRED_XEX_OK_KEYS):
        return False
    if not re.search(r"(?m)^XUOS32\s+SCHEDULER\s+PASS\s*$", text):
        return False
    return True


def verify(machine):
    name, command, target = machine
    elf = ROOT / "build" / "qemu32" / f"{target}.elf"
    args = [*command, "-display", "none", "-serial", "stdio", "-monitor", "none", "-kernel", str(elf)]
    try:
        completed = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=scaled_timeout(12))
    except subprocess.TimeoutExpired as error:
        output = error.stdout or b""
        text = output.decode("utf-8", errors="replace")
        return name, verify_embedded_output(text), output
    except OSError as error:
        return name, False, str(error).encode()
    return name, False, completed.stdout


def main():
    passed = True
    with ThreadPoolExecutor(max_workers=len(MACHINES)) as pool:
        for name, ok, output in pool.map(verify, MACHINES):
            print(f"{name}: {'PASS' if ok else 'FAIL'}")
            if not ok:
                print(output.decode(errors="replace").strip())
                passed = False
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
