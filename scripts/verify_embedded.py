#!/usr/bin/env python3
"""Run the XuOS boot, 32-bit native .xex PMP/MPU execution, and scheduling checks on both supported QEMU boards."""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys


ROOT = Path(__file__).resolve().parent.parent
MACHINES = (
    ("RV32 virt", ["qemu-system-riscv32", "-M", "virt", "-bios", "none"], "rv32"),
    ("Cortex-M4 AN386", ["qemu-system-arm", "-M", "mps2-an386"], "thumb"),
)
PASS_XEX = b"XUOS32 XEX PASS"
PASS_COW = b"shm_ring=8x8 xunp=24x24_FULL_PROTO crc32c=RFC3720_OK json_swar=OK hex_swar=OK b64_swar=OK adler32_utf8=OK xxh_swar=OK chacha20_swar=OK poly1305_swar=OK blake3_swar=OK x25519_ecdh=OK ed25519_sig=OK aes128gcm=OK sha3=OK mlkem=OK mldsa=OK sm3_sm4=OK zuc=OK sm2=OK secp256k1=OK p256=OK p384=OK p521=OK x448=OK ed448=OK ristretto255=OK blake2b=OK xchacha20=OK hkdf_pbkdf2=OK cshake_kmac=OK cmac_siv=OK gcmsiv_kw=OK blake2s_ocb3=OK siphash_eax=OK ascon=OK xts_rmd160=OK xsalsa_sha512t=OK kt128_drbg=OK tuple_ff1=OK kt256_ff3=OK aegis_drbg=OK hashdrbg_kbkdf=OK asconcxof_kdm56c=OK h2c9380_hpkekdf=OK cow=OK swar_scan=OK cap=OK"
PASS_SCHED = b"XUOS32 SCHEDULER PASS"


def verify(machine):
    name, command, target = machine
    elf = ROOT / "build" / "qemu32" / f"{target}.elf"
    args = [*command, "-display", "none", "-serial", "stdio", "-monitor", "none", "-kernel", str(elf)]
    try:
        completed = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=12)
    except subprocess.TimeoutExpired as error:
        output = error.stdout or b""
        lines = output.splitlines()
        ok = any(PASS_XEX in ln and PASS_COW in ln for ln in lines) and (PASS_SCHED in lines)
        return name, ok, output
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
