#!/usr/bin/env python3
"""Build-time layering & release-composition check for XuOS."""

import glob
import os
import re
import sys

LAYERS = {
    "kconfig": 0,
    "hal/cpu": 1,
    "hal/mm": 1,
    "drivers": 2,
    "fs": 3,
    "net": 3,
    "proc": 4,
    "bridge": 5,
    "shell": 6,
    "main": 7,
}

# Tracked P4 debt: `proc -> bridge` direct references to be retired when
# personality syscalls/loaders register via syscall tables/traits in P4.
ALLOWED_PROC_TO_BRIDGE = {
    ("proc/exec_vfs.xu", "nt_env_ensure_init"),
    ("proc/user_core.xu", "COMMPAGE_SIZE"),
    ("proc/user_core.xu", "COMMPAGE_VA"),
    ("proc/user_core.xu", "USER_PE_BASE"),
    ("proc/user_core.xu", "USER_PE_LIMIT"),
    ("proc/user_loader.xu", "COMMPAGE_VA"),
    ("proc/user_loader.xu", "commpage_boot_sec"),
    ("proc/user_loader.xu", "commpage_boot_tsc"),
    ("proc/user_loader.xu", "commpage_refresh_timebase"),
    ("proc/user_loader.xu", "commpage_tsc_khz"),
    ("proc/user_loader.xu", "load_pe_binary"),
    ("proc/user_syscall.xu", "MACH_TRAP_CLASS"),
    ("proc/user_syscall.xu", "MACH_TRAP_MASK"),
    ("proc/user_syscall.xu", "WINDRV_SYS_CLASS"),
    ("proc/user_syscall.xu", "WINDRV_SYS_MASK"),
    ("proc/user_syscall.xu", "WIN_SYS_CLASS"),
    ("proc/user_syscall.xu", "WIN_SYS_MASK"),
    ("proc/user_syscall.xu", "cs_syscall_csops"),
    ("proc/user_syscall.xu", "mach_trap_dispatch"),
    ("proc/user_syscall.xu", "sandbox_mac_syscall"),
    ("proc/user_syscall.xu", "sandbox_reset_process"),
    ("proc/user_syscall.xu", "win_syscall_dispatch"),
    ("proc/user_syscall.xu", "windrv_syscall_dispatch"),
    ("proc/user_vfs_mm.xu", "Kevent64"),
    ("proc/user_vfs_mm.xu", "apfs_self_test"),
    ("proc/user_vfs_mm.xu", "codesign_self_test"),
    ("proc/user_vfs_mm.xu", "commpage_sysctl_query"),
    ("proc/user_vfs_mm.xu", "darwin_notify_self_test"),
    ("proc/user_vfs_mm.xu", "gcd_self_test"),
    ("proc/user_vfs_mm.xu", "iokit_format_proc"),
    ("proc/user_vfs_mm.xu", "kqueue_alloc_slot"),
    ("proc/user_vfs_mm.xu", "kqueue_apply_change_kernel"),
    ("proc/user_vfs_mm.xu", "kqueue_close_slot"),
    ("proc/user_vfs_mm.xu", "kqueue_poll_events_kernel"),
    ("proc/user_vfs_mm.xu", "launchd_self_test"),
    ("proc/user_vfs_mm.xu", "mach_cleanup_user_ports"),
    ("proc/user_vfs_mm.xu", "mach_format_proc"),
    ("proc/user_vfs_mm.xu", "oslog_format_proc"),
    ("proc/user_vfs_mm.xu", "oslog_unfair_lock_self_test"),
    ("proc/user_vfs_mm.xu", "sandbox_self_test"),
    ("proc/user_xapp.xu", "cs_sha256"),
}


def bucket_of(path: str):
    if path == "main.xu":
        return "main"
    for prefix in ("kconfig", "hal/cpu", "hal/mm", "drivers", "fs", "net", "proc", "bridge", "shell"):
        if path.startswith(prefix + "/"):
            return prefix
    return None


def strip_comments_and_strings(src: str) -> str:
    src = re.sub(r"//.*", "", src)
    return re.sub(r'"(?:\\.|[^"\\])*"', '""', src)


def parse_makefile_vars(path: str) -> dict:
    vars_map = {}
    with open(path, "r", encoding="utf-8") as f:
        for raw in f:
            m = re.match(r"^([A-Za-z0-9_]+)\s*[:?]?=\s*(.*)$", raw.rstrip("\n"))
            if m:
                vars_map[m.group(1)] = m.group(2).strip()
    return vars_map


def expand_make_var(vars_map: dict, name: str, seen=None) -> str:
    if seen is None:
        seen = set()
    if name in seen:
        return ""
    seen.add(name)
    val = vars_map.get(name, "")

    def repl_filter_out(m):
        pat_set = set(m.group(1).strip().split())
        items = m.group(2).strip().split()
        return " ".join(x for x in items if x not in pat_set)

    prev = None
    while prev != val:
        prev = val
        val = re.sub(r"\$\(([A-Za-z0-9_]+)\)", lambda m: expand_make_var(vars_map, m.group(1), seen.copy()), val)
        val = re.sub(r"\$\(filter-out\s+([^,]+),([^)]+)\)", repl_filter_out, val)
    return val


def main() -> int:
    root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    os.chdir(root)
    errors = []

    # 1. Verify hal/fs and hal/net no longer exist
    for forbidden_dir in ("hal/fs", "hal/net"):
        if glob.glob(f"{forbidden_dir}/**/*.xu", recursive=True) or glob.glob(f"{forbidden_dir}/*.xu"):
            errors.append(f"non-HAL files remain under {forbidden_dir}/")

    # 2. Scan all @main kernel sources for upward dependencies & surface coupling
    main_files = []
    for path in sorted(glob.glob("**/*.xu", recursive=True)):
        if path.startswith(("build/", "arch/", "apps/", "userprog/", "idf/")):
            continue
        with open(path, "r", encoding="utf-8") as f:
            txt = f.read()
        if txt.startswith("@main"):
            b = bucket_of(path)
            if b:
                main_files.append((path, b, txt))

    defs = {}
    for path, bucket, txt in main_files:
        for m in re.finditer(r"^(?:pub\s+)?(?:fn|struct|const|static\s+\$?)\s*([A-Za-z_][A-Za-z0-9_]*)", txt, re.M):
            sym = m.group(1)
            if sym != "main":
                defs[sym] = (bucket, path)

    proc_bridge_seen = set()
    for path, src_bucket, txt in main_files:
        # No #xuos/surfaces imports outside shell/diag_cmds.xu
        if src_bucket in ("main", "kconfig", "hal/cpu", "hal/mm", "drivers", "fs", "net", "proc", "bridge") or path in ("shell/shell.xu", "shell/diag_stub.xu"):
            if re.search(r"^\s*#xuos/surfaces\b", txt, re.M):
                errors.append(f"forbidden #xuos/surfaces import in {path}")

        code = strip_comments_and_strings(txt)
        for sym in sorted(set(re.findall(r"(?<!\.)\b([A-Za-z_][A-Za-z0-9_]*)\b", code))):
            if sym not in defs:
                continue
            dst_bucket, dst_path = defs[sym]
            if dst_bucket == src_bucket:
                continue
            if LAYERS[src_bucket] < LAYERS[dst_bucket]:
                if src_bucket == "proc" and dst_bucket == "bridge":
                    proc_bridge_seen.add((path, sym))
                    if (path, sym) not in ALLOWED_PROC_TO_BRIDGE:
                        errors.append(f"new proc->bridge debt {path}: {sym} ({dst_path})")
                else:
                    errors.append(f"layering inversion {src_bucket}(L{LAYERS[src_bucket]})->{dst_bucket}(L{LAYERS[dst_bucket]}): {path} references {sym} ({dst_path})")

    # Check arch/arm64/proc_arm64.xu stays decoupled from #xuos/surfaces
    if os.path.exists("arch/arm64/proc_arm64.xu"):
        with open("arch/arm64/proc_arm64.xu", "r", encoding="utf-8") as f:
            if re.search(r"^\s*#xuos/surfaces\b", f.read(), re.M):
                errors.append("forbidden #xuos/surfaces import in arch/arm64/proc_arm64.xu")

    # 3. Verify release build excludes diag_cmds / user_selftest / sim_fixture / surfaces/*
    mk_vars = parse_makefile_vars("Makefile")
    rel_main = set(expand_make_var(mk_vars, "KERNEL_RELEASE_SRCS").split())
    rel_all = set(expand_make_var(mk_vars, "XU_RELEASE_SRCS").split())
    for forbidden_file in ("shell/diag_cmds.xu", "shell/user_selftest.xu", "shell/sim_fixture.xu", "surfaces/mod.xu"):
        if forbidden_file in rel_main or forbidden_file in rel_all:
            errors.append(f"release build unexpectedly includes {forbidden_file}")

    if errors:
        print("LAYERING CHECK FAILED:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print(
        f"LAYERING CHECK OK (main_files={len(main_files)}, "
        f"lower_inversions=0, surface_leaks=0, release_stripped=yes, "
        f"tracked_p4_proc_bridge={len(proc_bridge_seen)}/{len(ALLOWED_PROC_TO_BRIDGE)})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
