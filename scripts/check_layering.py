#!/usr/bin/env python3
"""Build-time layering & release-composition check for XuOS."""

import glob
import os
import re
import sys

LAYERS = {
    "kconfig": 0,
    "hal/arch": 1,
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

# All proc -> bridge layering inversions retired via Personality/BridgeOps hooks in P4.
ALLOWED_PROC_TO_BRIDGE = set()


def bucket_of(path: str):
    if path == "main.xu":
        return "main"
    if path == "hal/arch.xu":
        return "hal/arch"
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
        val = re.sub(r"\$\(wildcard\s+([^)]+)\)", lambda m: " ".join(sorted(glob.glob(m.group(1).strip()))), val)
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
        # No #xuos/surfaces, #xuos/sys, or #xuos/xdf imports outside permitted boundaries
        if src_bucket in ("main", "kconfig", "hal/arch", "hal/cpu", "hal/mm", "drivers", "fs", "net", "proc", "bridge") or path in ("shell/shell.xu", "shell/diag_stub.xu"):
            if re.search(r"^\s*#xuos/surfaces\b", txt, re.M):
                errors.append(f"forbidden #xuos/surfaces import in {path}")
        if re.search(r"^\s*#xuos/(?:sys|xdf)\b", txt, re.M):
            errors.append(f"forbidden #xuos/sys or #xuos/xdf user-pkg import in kernel {path}")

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

    # Check arch/arm64 & arch/esp32p4 core/release-stub files for surface/embedded/sim/fork leaks (P5)
    for arm_core_file in (
        "arch/arm64/main.xu",
        "arch/arm64/shell_arm64.xu",
        "arch/arm64/proc_arm64.xu",
        "arch/arm64/virtio_arm64.xu",
        "arch/arm64/vfs_arm64.xu",
        "arch/arm64/diag_stub_arm64.xu",
    ):
        if os.path.exists(arm_core_file):
            with open(arm_core_file, "r", encoding="utf-8") as f:
                txt = f.read()
            if re.search(r"^\s*#xuos/(?:surfaces|embedded|sys|xdf)\b", txt, re.M):
                errors.append(f"forbidden #xuos/(surfaces|embedded|sys|xdf) import in {arm_core_file}")

    for p4_core_file in ("arch/esp32p4/main.xu", "arch/esp32p4/diag_stub_p4.xu"):
        if os.path.exists(p4_core_file):
            with open(p4_core_file, "r", encoding="utf-8") as f:
                if re.search(r"^\s*#xuos/(?:surfaces|sys|xdf)\b", f.read(), re.M):
                    errors.append(f"forbidden #xuos/(surfaces|sys|xdf) import in {p4_core_file}")

    for dup_app_file in (
        "apps/desktop/xdf_sw.xu",
        "apps/atelier/xdf_sw.xu",
        "apps/atelier/fb_xuos.xu",
        "apps/folio/fb_xuos.xu",
        "apps/forge/fb_xuos.xu",
        "apps/hallmark/fb_xuos.xu",
        "apps/prompt/fb_xuos.xu",
        "apps/scope/fb_xuos.xu",
    ):
        if os.path.exists(dup_app_file):
            errors.append(f"duplicated user wrapper returned: {dup_app_file}")

    forked_defs = {
        "arch/arm64/uart_mmu.xu": ("pmm_alloc_frame", "pmm_free_frame", "pmm_ref_inc", "g_pmm_refs"),
        "arch/arm64/vfs_arm64.xu": (
            "a64_export_blk_io",
            "a64_export_vfs_read_at",
            "a64_export_vfs_write_at",
            "a64_export_net_tcp_io",
            "a64_export_ui_step",
            "a64_list_xapps",
        ),
        "arch/arm64/proc_arm64.xu": (
            "a64_export_map_vmo_page",
            "a64_export_vmar_ctl",
            "a64_map_coalesced_ring",
            "a64_prewarm_xex_session",
            "a64_parse_xapp_bundle",
        ),
    }
    for fpath, forbidden_syms in forked_defs.items():
        if os.path.exists(fpath):
            with open(fpath, "r", encoding="utf-8") as f:
                ftxt = f.read()
            for sym in forbidden_syms:
                if re.search(rf"^(?:pub\s+)?(?:fn|struct|const|static\s+\$?)\s*{sym}\b", ftxt, re.M):
                    errors.append(f"forked arch symbol {sym} returned in {fpath}")

    if os.path.exists("arch/arm64/virtio_arm64.xu"):
        with open("arch/arm64/virtio_arm64.xu", "r", encoding="utf-8") as f:
            if "global_drvhost_register" in strip_comments_and_strings(f.read()):
                errors.append("simulated global_drvhost_register call remains in arch/arm64/virtio_arm64.xu")

    if os.path.exists("arch/esp32p4/main.xu"):
        with open("arch/esp32p4/main.xu", "r", encoding="utf-8") as f:
            p4_code = strip_comments_and_strings(f.read())
            for sim_call in ("global_drvhost_register", "global_create_iommu_domain", "global_register_opp_domain"):
                if sim_call in p4_code:
                    errors.append(f"simulated {sim_call} call remains in arch/esp32p4/main.xu")

    # 3. Verify release build excludes diag_cmds / user_selftest / sim_fixture / surfaces/* across x86_64, arm64, and esp32p4
    mk_vars = parse_makefile_vars("Makefile")
    rel_main = set(expand_make_var(mk_vars, "KERNEL_RELEASE_SRCS").split())
    rel_all = set(expand_make_var(mk_vars, "XU_RELEASE_SRCS").split())
    for forbidden_file in ("shell/diag_cmds.xu", "shell/user_selftest.xu", "shell/sim_fixture.xu", "surfaces/mod.xu"):
        if forbidden_file in rel_main or forbidden_file in rel_all:
            errors.append(f"release build unexpectedly includes {forbidden_file}")

    arm64_rel = set(expand_make_var(mk_vars, "ARM64_RELEASE_XU_SRCS").split())
    for req_shared in ("hal/arch.xu", "hal/mm/pmm.xu", "proc/xucore_vfs.xu", "proc/xucore_sys.xu"):
        if req_shared not in arm64_rel:
            errors.append(f"ARM64_RELEASE_XU_SRCS missing shared {req_shared}")
    for forbidden_arm in ("arch/arm64/diag_arm64.xu", "arch/arm64/xex_arm64.xu", "arch/embedded/hal.xu", "surfaces/mod.xu"):
        if forbidden_arm in arm64_rel:
            errors.append(f"ARM64_RELEASE_XU_SRCS unexpectedly includes {forbidden_arm}")

    p4_rel = set(expand_make_var(mk_vars, "ESP32P4_RELEASE_XU_SRCS").split()) | set(expand_make_var(mk_vars, "EMBEDDED_CORE_XU_SRCS").split())
    for forbidden_p4 in ("arch/esp32p4/diag_p4.xu", "arch/embedded/selftest.xu", "surfaces/mod.xu"):
        if forbidden_p4 in p4_rel:
            errors.append(f"ESP32-P4 release build unexpectedly includes {forbidden_p4}")

    if errors:
        print("LAYERING CHECK FAILED:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print(
        f"LAYERING CHECK OK (main_files={len(main_files)}, "
        f"lower_inversions=0, surface_leaks=0, cross_arch_forks=0, release_stripped=yes, "
        f"tracked_p4_proc_bridge={len(proc_bridge_seen)}/{len(ALLOWED_PROC_TO_BRIDGE)})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
