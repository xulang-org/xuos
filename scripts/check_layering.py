#!/usr/bin/env python3
"""Build-time physical Xu package DAG, cross-arch isolation, and release-composition check for XuOS."""

import glob
import os
import re
import sys

# Strict kernel layer ranks (L0 -> L7 + optional L6-only surfaces)
LAYERS = {
    "xuos/kconfig": 0,
    "xuos/kmeta": 0,
    "xuos/hal": 0,
    "xuos/hal/pmm": 1,
    "xuos/xkernel": 1,
    "xuos/drivers": 1,
    "xuos/embedded": 2,
    "xuos/hal/x64": 2,
    "xuos/arch/arm64/hal": 2,
    "xuos/arch/riscv64/hal": 2,
    "xuos/arch/esp32p4/hal": 2,
    "xuos/drivers/net": 3,
    "xuos/drivers/bus": 3,
    "xuos/drivers/storage": 3,
    "xuos/drivers/input": 3,
    "xuos/drivers/entropy": 3,
    "xuos/drivers/fs": 3,
    "xuos/arch/esp32p4/bus": 3,
    "xuos/arch/esp32p4/input": 3,
    "xuos/drivers/display": 4,
    "xuos/drivers/audio": 4,
    "xuos/arch/esp32p4/disp": 4,
    "xuos/arch/esp32p4/storage": 4,
    "xuos/arch/esp32p4/wireless": 4,
    "xuos/arch/esp32p4/xunp": 4,
    "xuos/drivers/board_x64": 5,
    "xuos/arch/arm64/drivers": 5,
    "xuos/arch/riscv64/drivers": 5,
    "xuos/arch/esp32p4/usb": 5,
    "xuos/fs": 6,
    "xuos/net": 6,
    "xuos/xucore": 7,
    "xuos/proc": 8,
    "xuos/arch/arm64/proc": 8,
    "xuos/arch/riscv64/proc": 8,
    "xuos/arch/qemu32/xex": 8,
    "xuos/bridge/linux": 9,
    "xuos/bridge/macos": 9,
    "xuos/bridge/windows": 9,
    "xuos/arch/esp32p4/bridge": 9,
    "xuos/surfaces": 10,
    "xuos/surfaces/embedded_ui": 10,
    "xuos/surfaces/mobile_ui": 10,
    "xuos/surfaces/desktop_ui": 10,
    "xuos/surfaces/server_ui": 10,
    "xuos/arch/esp32p4/legacy": 10,
    "xuos/shell": 11,
    "xuos/arch/arm64/shell": 11,
    "xuos/arch/riscv64/shell": 11,
    "xuos/arch/esp32p4/diag": 11,
    "main": 12,
}

# Permitted intra-layer edges (directed DAG within the same layer rank)
ALLOWED_SAME_LAYER_EDGES = {
    ("xuos/drivers/display", "xuos/drivers/input"),
    ("xuos/drivers/audio", "xuos/drivers/bus"),
}

SHARED_CROSS_ARCH_PKGS = {
    "xuos/kconfig",
    "xuos/kmeta",
    "xuos/hal",
    "xuos/hal/pmm",
    "xuos/xkernel",
    "xuos/drivers",
    "xuos/drivers/net",
    "xuos/fs",
    "xuos/net",
    "xuos/xucore",
    "xuos/embedded",
}

X64_ONLY_PKGS = {
    "xuos/hal/x64",
    "xuos/drivers/bus",
    "xuos/drivers/storage",
    "xuos/drivers/input",
    "xuos/drivers/display",
    "xuos/drivers/audio",
    "xuos/drivers/entropy",
    "xuos/drivers/fs",
    "xuos/drivers/board_x64",
    "xuos/proc",
    "xuos/bridge/linux",
    "xuos/bridge/macos",
    "xuos/bridge/windows",
    "xuos/shell",
}

ARM64_ONLY_PKGS = {
    "xuos/arch/arm64/hal",
    "xuos/arch/arm64/drivers",
    "xuos/arch/arm64/proc",
    "xuos/arch/arm64/shell",
}

RISCV64_ONLY_PKGS = {
    "xuos/arch/riscv64/hal",
    "xuos/arch/riscv64/drivers",
    "xuos/arch/riscv64/proc",
    "xuos/arch/riscv64/shell",
}

QEMU32_ONLY_PKGS = {
    "xuos/arch/qemu32/xex",
}

ESP32P4_ONLY_PKGS = {
    "xuos/arch/esp32p4/hal",
    "xuos/arch/esp32p4/bus",
    "xuos/arch/esp32p4/input",
    "xuos/arch/esp32p4/disp",
    "xuos/arch/esp32p4/storage",
    "xuos/arch/esp32p4/wireless",
    "xuos/arch/esp32p4/xunp",
    "xuos/arch/esp32p4/usb",
    "xuos/arch/esp32p4/bridge",
    "xuos/arch/esp32p4/legacy",
    "xuos/arch/esp32p4/diag",
}

ALL_ARCH_SPECIFIC_PKGS = X64_ONLY_PKGS | ARM64_ONLY_PKGS | RISCV64_ONLY_PKGS | QEMU32_ONLY_PKGS | ESP32P4_ONLY_PKGS

def arch_group_of(pkg: str, path: str) -> str:
    if pkg == "main":
        if path == "main.xu":
            return "x64"
        if path == "arch/arm64/main.xu":
            return "arm64"
        if path == "arch/riscv64/main.xu":
            return "riscv64"
        if path == "arch/qemu32/main.xu":
            return "qemu32"
        if path == "arch/esp32p4/main.xu":
            return "esp32p4"
    if pkg in X64_ONLY_PKGS:
        return "x64"
    if pkg in ARM64_ONLY_PKGS:
        return "arm64"
    if pkg in RISCV64_ONLY_PKGS:
        return "riscv64"
    if pkg in QEMU32_ONLY_PKGS:
        return "qemu32"
    if pkg in ESP32P4_ONLY_PKGS:
        return "esp32p4"
    return "shared"

RELEASE_EXCLUDED_DIAG_FILES = {
    "kconfig/diag_on.xu",
    "drivers/dma_fence.xu",
    "drivers/suspend_dirty.xu",
    "drivers/qos_telemetry.xu",
    "drivers/clk_ras.xu",
    "drivers/pmu_opp.xu",
    "drivers/pcie_sriov.xu",
    "drivers/cxl_mem.xu",
    "drivers/ufshci_mcq.xu",
    "drivers/nvme_zns.xu",
    "drivers/virtio_fs.xu",
    "drivers/virtio_vsock.xu",
    "drivers/virtio_iommu.xu",
    "drivers/virtio_crypto.xu",
    "drivers/virtio_mem.xu",
    "drivers/virtio_pmem.xu",
    "drivers/virtio_snd.xu",
    "drivers/virtio_gpio.xu",
    "drivers/virtio_i2c.xu",
    "drivers/virtio_can.xu",
    "drivers/virtio_spi.xu",
    "drivers/virtio_rtc.xu",
    "drivers/virtio_scmi.xu",
    "drivers/z_sim_arena_x64.xu",
    "drivers/z_sim_arena_static.xu",
    "drivers/z_sim_hooks_on.xu",
    "xkernel/selftest.xu",
    "xkernel/z_selftest_subsys.xu",
    "shell/diag_cmds.xu",
    "shell/user_selftest.xu",
    "shell/sim_fixture.xu",
    "arch/arm64/shell/diag_arm64.xu",
    "arch/arm64/shell/xex_arm64.xu",
    "arch/riscv64/shell/diag_rv64.xu",
    "arch/esp32p4/diag/diag_p4.xu",
}

RELEASE_ONLY_STUB_FILES = {
    "kconfig/diag_off.xu",
    "drivers/z_sim_hooks_off.xu",
    "shell/diag_stub.xu",
    "arch/arm64/shell/diag_stub_arm64.xu",
    "arch/riscv64/shell/diag_stub_rv64.xu",
    "arch/esp32p4/diag/diag_stub_p4.xu",
}


def expected_pkg_of(path: str) -> str | None:
    if path in ("main.xu", "arch/arm64/main.xu", "arch/riscv64/main.xu", "arch/qemu32/main.xu", "arch/esp32p4/main.xu"):
        return "main"
    if path == "hal/arch.xu":
        return "xuos/hal"
    if path.startswith("arch/embedded/") and path.count("/") == 2:
        return "xuos/embedded"
    if path.startswith("drivers/") and path.count("/") == 1:
        return "xuos/drivers"
    if path.startswith("surfaces/") and path.count("/") == 1:
        return "xuos/surfaces"
    for prefix in (
        "kconfig/",
        "kmeta/",
        "hal/pmm/",
        "hal/x64/",
        "xkernel/",
        "drivers/net/",
        "drivers/bus/",
        "drivers/storage/",
        "drivers/input/",
        "drivers/display/",
        "drivers/audio/",
        "drivers/entropy/",
        "drivers/fs/",
        "drivers/board_x64/",
        "fs/",
        "net/",
        "xucore/",
        "proc/",
        "bridge/linux/",
        "bridge/macos/",
        "bridge/windows/",
        "shell/",
        "surfaces/embedded_ui/",
        "surfaces/mobile_ui/",
        "surfaces/desktop_ui/",
        "surfaces/server_ui/",
        "arch/arm64/hal/",
        "arch/arm64/drivers/",
        "arch/arm64/proc/",
        "arch/arm64/shell/",
        "arch/riscv64/hal/",
        "arch/riscv64/drivers/",
        "arch/riscv64/proc/",
        "arch/riscv64/shell/",
        "arch/qemu32/xex/",
        "arch/esp32p4/hal/",
        "arch/esp32p4/bus/",
        "arch/esp32p4/input/",
        "arch/esp32p4/disp/",
        "arch/esp32p4/storage/",
        "arch/esp32p4/wireless/",
        "arch/esp32p4/xunp/",
        "arch/esp32p4/usb/",
        "arch/esp32p4/bridge/",
        "arch/esp32p4/legacy/",
        "arch/esp32p4/diag/",
    ):
        if path.startswith(prefix):
            return "xuos/" + prefix.rstrip("/")
    return None


def parse_file_header(src: str) -> tuple[str | None, list[str], list[str]]:
    """Return (pkg_decl, compile_tags, imported_pkgs) from a .xu file."""
    pkg_decl: str | None = None
    tags: list[str] = []
    imports: list[str] = []
    for raw in src.splitlines():
        s = raw.strip()
        if not s or s.startswith("//"):
            continue
        if s.startswith("@"):
            if s == "@main" or s.startswith("@xuos/"):
                pkg_decl = s[1:]
            continue
        if s.startswith("$"):
            tags.extend(tok.strip() for tok in s.split("$") if tok.strip())
            continue
        m = re.match(
            r"^(?:[A-Za-z_][A-Za-z0-9_]*\s+)?#([A-Za-z0-9_/.-]+)(?:\s+as\s+[A-Za-z_][A-Za-z0-9_]*)?$",
            s,
        )
        if m:
            imports.append(m.group(1))
            continue
        break
    return pkg_decl, tags, imports


def strip_comments_and_strings(src: str) -> str:
    src = re.sub(r"//.*", "", src)
    return re.sub(r'"(?:\\.|[^"\\])*"', '""', src)


def tarjan_cycles(adj: dict[str, set[str]]) -> list[list[str]]:
    idx = 0
    stack: list[str] = []
    onstack: set[str] = set()
    indices: dict[str, int] = {}
    low: dict[str, int] = {}
    sccs: list[list[str]] = []

    def strong(v: str) -> None:
        nonlocal idx
        indices[v] = low[v] = idx
        idx += 1
        stack.append(v)
        onstack.add(v)
        for w in sorted(adj.get(v, ())):
            if w not in indices:
                strong(w)
                low[v] = min(low[v], low[w])
            elif w in onstack:
                low[v] = min(low[v], indices[w])
        if low[v] == indices[v]:
            comp: list[str] = []
            while True:
                w = stack.pop()
                onstack.remove(w)
                comp.append(w)
                if w == v:
                    break
            if len(comp) > 1 or (len(comp) == 1 and v in adj.get(v, ())):
                sccs.append(sorted(comp))

    for node in sorted(adj):
        if node not in indices:
            strong(node)
    return sccs


def parse_makefile_vars(path: str) -> dict[str, str]:
    vars_map: dict[str, str] = {}
    with open(path, "r", encoding="utf-8") as f:
        for raw in f:
            m = re.match(r"^([A-Za-z0-9_]+)\s*[:?]?=\s*(.*)$", raw.rstrip("\n"))
            if m:
                vars_map[m.group(1)] = m.group(2).strip()
    return vars_map


def expand_make_var(vars_map: dict[str, str], name: str, seen=None) -> str:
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
        val = re.sub(
            r"\$\(wildcard\s+([^)]+)\)",
            lambda m: " ".join(sorted(glob.glob(m.group(1).strip()))),
            val,
        )
        val = re.sub(
            r"\$\(([A-Za-z0-9_]+)\)",
            lambda m: expand_make_var(vars_map, m.group(1), seen.copy()),
            val,
        )
        val = re.sub(r"\$\(filter-out\s+([^,]+),([^)]+)\)", repl_filter_out, val)
    return val


def main() -> int:
    root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    os.chdir(root)
    errors: list[str] = []

    # 1. Verify legacy flat directories remain empty/removed
    for forbidden_dir in ("hal/fs", "hal/net", "hal/cpu", "hal/mm"):
        if glob.glob(f"{forbidden_dir}/**/*.xu", recursive=True) or glob.glob(f"{forbidden_dir}/*.xu"):
            errors.append(f"legacy flat files remain under {forbidden_dir}/")

    # 2. Enforce physical @xuos/* package identity and strict DAG over actual #xuos/* imports
    main_files: list[str] = []
    pkg_adj: dict[str, set[str]] = {}
    discovered_pkgs: set[str] = set()
    surface_leaks = 0
    cross_arch_leaks = 0
    lower_inversions = 0

    for path in sorted(glob.glob("**/*.xu", recursive=True)):
        if path.startswith(("build/", "apps/", "userprog/", "idf/", "sys/", "sysd/", "xdf/", "libxudf/", "compositor/", "services/", "shells/", "xunp/", "pkg/", "netstack/", "audio/")):
            continue
        with open(path, "r", encoding="utf-8") as f:
            txt = f.read()
        pkg_decl, tags, imports = parse_file_header(txt)

        if pkg_decl == "main":
            main_files.append(path)

        exp_pkg = expected_pkg_of(path)
        if exp_pkg is None:
            errors.append(f"unexpected kernel source location outside declared package tree: {path}")
            continue

        if pkg_decl != exp_pkg:
            errors.append(f"package mismatch in {path}: expected @{exp_pkg}, found @{pkg_decl}")
            continue

        discovered_pkgs.add(pkg_decl)
        src_arch = arch_group_of(pkg_decl, path)
        node_key = f"main:{src_arch}" if pkg_decl == "main" else pkg_decl
        pkg_adj.setdefault(node_key, set())

        # Release and 2D profile compile-tag hygiene across all architectures
        if path in RELEASE_EXCLUDED_DIAG_FILES and "!cfg(release)" not in tags:
            errors.append(f"{path} must declare $!cfg(release) tag")
        if path in RELEASE_ONLY_STUB_FILES and "cfg(release)" not in tags:
            errors.append(f"{path} must declare $cfg(release) tag")
        if path == "kconfig/profile_desktop.xu" and ("!cfg(profile_mobile)" not in tags or "!cfg(profile_embedded)" not in tags):
            errors.append(f"{path} must declare $!cfg(profile_mobile) and $!cfg(profile_embedded)")
        if path == "kconfig/profile_mobile.xu" and ("cfg(profile_mobile)" not in tags or "!cfg(profile_embedded)" not in tags):
            errors.append(f"{path} must declare $cfg(profile_mobile) and $!cfg(profile_embedded)")
        if path == "kconfig/profile_embedded.xu" and ("cfg(profile_embedded)" not in tags or "!cfg(profile_mobile)" not in tags):
            errors.append(f"{path} must declare $cfg(profile_embedded) and $!cfg(profile_mobile)")
        if path == "arch/arm64/proc/guest_arm64.xu" and "!cfg(profile_mobile)" not in tags:
            errors.append(f"{path} must declare $!cfg(profile_mobile) tag")
        if path == "arch/arm64/proc/guest_stub_arm64.xu" and "cfg(profile_mobile)" not in tags:
            errors.append(f"{path} must declare $cfg(profile_mobile) tag")

        # Kernel files must never import userland packages
        for imp in imports:
            if imp in ("xuos/sys", "xuos/xdf", "xuos/compositor", "xuos/pkg", "xuos/netstack", "xuos/audio"):
                errors.append(f"forbidden #{imp} user-pkg import in kernel {path}")
                continue
            if not imp.startswith("xuos/"):
                continue

            # Surface import restriction: only surfaces/* or $!cfg(release) diag/shell files may import xuos/surfaces*
            if imp == "xuos/surfaces" or imp.startswith("xuos/surfaces/"):
                allowed_surface_consumer = (
                    pkg_decl == "xuos/surfaces"
                    or pkg_decl.startswith("xuos/surfaces/")
                    or (pkg_decl in ("xuos/shell", "xuos/arch/arm64/shell", "xuos/arch/riscv64/shell", "xuos/arch/esp32p4/diag") and "!cfg(release)" in tags)
                    or (pkg_decl == "main" and src_arch == "qemu32")
                )
                if not allowed_surface_consumer:
                    surface_leaks += 1
                    errors.append(f"forbidden #{imp} import in {path}")

            if imp not in LAYERS:
                errors.append(f"unknown kernel package import #{imp} in {path}")
                continue

            if imp == pkg_decl:
                continue

            pkg_adj[node_key].add(imp)
            pkg_adj.setdefault(imp, set())

            dst_arch = arch_group_of(imp, "")

            # Cross-arch isolation:
            # 1) Shared packages must never depend on any arch-specific package
            if src_arch == "shared" and imp in ALL_ARCH_SPECIFIC_PKGS:
                cross_arch_leaks += 1
                errors.append(f"cross-arch leak: shared @{pkg_decl} imports {dst_arch}-only #{imp} in {path}")
            # 2) Arch-specific packages / entrypoints must never import another arch's packages
            elif src_arch != "shared" and dst_arch != "shared" and src_arch != dst_arch:
                cross_arch_leaks += 1
                errors.append(f"cross-arch leak: {src_arch} @{pkg_decl} imports {dst_arch} #{imp} in {path}")
            # 3) xuos/embedded is strictly forbidden in x64 and in non-diag ARM64 core/release paths
            if imp == "xuos/embedded":
                if src_arch == "x64":
                    cross_arch_leaks += 1
                    errors.append(f"cross-arch leak: x64 {path} imports #xuos/embedded")
                elif src_arch in ("arm64", "riscv64") and "!cfg(release)" not in tags:
                    surface_leaks += 1
                    errors.append(f"forbidden #xuos/embedded import in non-diag {src_arch} {path}")

            # Strict topological layering
            src_layer = LAYERS[pkg_decl]
            dst_layer = LAYERS[imp]
            if dst_layer > src_layer:
                lower_inversions += 1
                errors.append(
                    f"layering inversion @{pkg_decl}(L{src_layer}) -> #{imp}(L{dst_layer}) in {path}"
                )
            elif dst_layer == src_layer and (pkg_decl, imp) not in ALLOWED_SAME_LAYER_EDGES:
                lower_inversions += 1
                errors.append(
                    f"unapproved same-layer edge @{pkg_decl}(L{src_layer}) -> #{imp} in {path}"
                )

    expected_mains = ["arch/arm64/main.xu", "arch/esp32p4/main.xu", "arch/qemu32/main.xu", "arch/riscv64/main.xu", "main.xu"]
    if sorted(main_files) != expected_mains:
        errors.append(f"expected sole per-arch @main files {expected_mains}, found {sorted(main_files)}")

    cycles = tarjan_cycles(pkg_adj)
    for comp in cycles:
        errors.append(f"package import cycle detected: {' <-> '.join(comp)}")

    # 3. Check arch/arm64 & arch/esp32p4 core/release-stub files for P5 fork/sim regressions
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

    cross_arch_forks = 0
    forked_defs = {
        "arch/arm64/hal/uart_mmu.xu": ("pmm_alloc_frame", "pmm_free_frame", "pmm_ref_inc", "g_pmm_refs"),
        "arch/arm64/proc/vfs_arm64.xu": (
            "a64_export_blk_io",
            "a64_export_vfs_read_at",
            "a64_export_vfs_write_at",
            "a64_export_net_tcp_io",
            "a64_export_ui_step",
            "a64_list_xapps",
        ),
        "arch/arm64/proc/proc_arm64.xu": (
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
                    cross_arch_forks += 1
                    errors.append(f"forked arch symbol {sym} returned in {fpath}")

    if os.path.exists("arch/arm64/drivers/virtio_arm64.xu"):
        with open("arch/arm64/drivers/virtio_arm64.xu", "r", encoding="utf-8") as f:
            if "global_drvhost_register" in strip_comments_and_strings(f.read()):
                errors.append("simulated global_drvhost_register call remains in arch/arm64/drivers/virtio_arm64.xu")

    if os.path.exists("arch/esp32p4/main.xu"):
        with open("arch/esp32p4/main.xu", "r", encoding="utf-8") as f:
            p4_code = strip_comments_and_strings(f.read())
            for sim_call in ("global_drvhost_register", "global_create_iommu_domain", "global_register_opp_domain"):
                if sim_call in p4_code:
                    errors.append(f"simulated {sim_call} call remains in arch/esp32p4/main.xu")

    # 4. Verify Makefile single-entry and release stripping rules across x86_64, arm64, and esp32p4
    mk_vars = parse_makefile_vars("Makefile")
    main_cli = set(expand_make_var(mk_vars, "KERNEL_MAIN_SRCS").split())
    rel_cli = set(expand_make_var(mk_vars, "KERNEL_RELEASE_SRCS").split())
    if main_cli != {"main.xu"}:
        errors.append(f"KERNEL_MAIN_SRCS must be {{'main.xu'}}, got {sorted(main_cli)}")
    if rel_cli != {"main.xu"}:
        errors.append(f"KERNEL_RELEASE_SRCS must be {{'main.xu'}}, got {sorted(rel_cli)}")

    rel_diag_forbidden = sorted(RELEASE_EXCLUDED_DIAG_FILES - {"kconfig/diag_on.xu"})

    rel_all = set(expand_make_var(mk_vars, "XU_RELEASE_SRCS").split())
    for forbidden_file in [*rel_diag_forbidden, "surfaces/mod.xu", "surfaces/perception_ring.xu"]:
        if forbidden_file in rel_all:
            errors.append(f"XU_RELEASE_SRCS unexpectedly includes {forbidden_file}")

    arm64_rel_cli = set(expand_make_var(mk_vars, "ARM64_RELEASE_XU_SRCS").split())
    if arm64_rel_cli != {"arch/arm64/main.xu"}:
        errors.append(f"ARM64_RELEASE_XU_SRCS must be {{'arch/arm64/main.xu'}}, got {sorted(arm64_rel_cli)}")

    arm64_rel_deps = set(expand_make_var(mk_vars, "ARM64_RELEASE_DEPS").split()) | set(expand_make_var(mk_vars, "ARM64_PKG_CORE_SRCS").split()) | set(expand_make_var(mk_vars, "ARM64_PKG_STUB_SRCS").split())
    for req_shared in ("hal/arch.xu", "hal/pmm/pmm.xu", "xucore/xucore_vfs.xu", "xucore/xucore_sys.xu"):
        if req_shared not in arm64_rel_deps:
            errors.append(f"ARM64_RELEASE_DEPS missing shared {req_shared}")
    for forbidden_arm in (*rel_diag_forbidden, "arch/arm64/shell/diag_arm64.xu", "arch/arm64/shell/xex_arm64.xu", "arch/embedded/hal.xu", "surfaces/mod.xu", "surfaces/perception_ring.xu"):
        if forbidden_arm in arm64_rel_deps:
            errors.append(f"ARM64 release deps unexpectedly include {forbidden_arm}")

    arm64_mobile_core = set(expand_make_var(mk_vars, "ARM64_PKG_MOBILE_CORE_SRCS").split())
    if "arch/arm64/proc/guest_arm64.xu" in arm64_mobile_core or "arch/arm64/proc/guest_stub_arm64.xu" not in arm64_mobile_core:
        errors.append(f"ARM64_PKG_MOBILE_CORE_SRCS must strip guest_arm64.xu and include guest_stub_arm64.xu, got {sorted(arm64_mobile_core)}")

    p4_rel_cli = set(expand_make_var(mk_vars, "ESP32P4_RELEASE_XU_SRCS").split())
    if p4_rel_cli != {"arch/esp32p4/main.xu"}:
        errors.append(f"ESP32P4_RELEASE_XU_SRCS must be {{'arch/esp32p4/main.xu'}}, got {sorted(p4_rel_cli)}")

    p4_rel_deps = set(expand_make_var(mk_vars, "ESP32P4_RELEASE_DEPS").split()) | set(expand_make_var(mk_vars, "EMBEDDED_CORE_XU_SRCS").split())
    for forbidden_p4 in (*rel_diag_forbidden, "arch/esp32p4/diag/diag_p4.xu", "arch/embedded/selftest.xu", "surfaces/mod.xu", "surfaces/perception_ring.xu"):
        if forbidden_p4 in p4_rel_deps:
            errors.append(f"ESP32-P4 release build unexpectedly includes {forbidden_p4}")

    rv64_rel_cli = set(expand_make_var(mk_vars, "RISCV64_RELEASE_XU_SRCS").split())
    if rv64_rel_cli != {"arch/riscv64/main.xu"}:
        errors.append(f"RISCV64_RELEASE_XU_SRCS must be {{'arch/riscv64/main.xu'}}, got {sorted(rv64_rel_cli)}")

    rv64_rel_deps = (
        set(expand_make_var(mk_vars, "RISCV64_RELEASE_DEPS").split())
        | set(expand_make_var(mk_vars, "RISCV64_PKG_CORE_SRCS").split())
        | set(expand_make_var(mk_vars, "RISCV64_PKG_STUB_SRCS").split())
    )
    for req_shared in ("hal/arch.xu", "hal/pmm/pmm.xu", "xucore/xucore_vfs.xu", "xucore/xucore_sys.xu"):
        if req_shared not in rv64_rel_deps:
            errors.append(f"RISCV64_RELEASE_DEPS missing shared {req_shared}")
    for forbidden_rv64 in (*rel_diag_forbidden, "arch/riscv64/shell/diag_rv64.xu", "arch/embedded/hal.xu", "surfaces/mod.xu", "surfaces/perception_ring.xu"):
        if forbidden_rv64 in rv64_rel_deps:
            errors.append(f"RISCV64 release deps unexpectedly include {forbidden_rv64}")

    # 5. Enforce userland compositor/sysd, service, and cross-shell isolation (0 kernel imports, 0 cross-shell/service leaks)
    shell_leaks = 0
    for kpath in sorted(glob.glob("**/*.xu", recursive=True)):
        if kpath.startswith(("build/", "apps/", "userprog/", "idf/", "sys/", "sysd/", "xdf/", "libxudf/", "compositor/", "services/", "shells/", "xunp/", "pkg/", "netstack/", "audio/")):
            continue
        with open(kpath, "r", encoding="utf-8") as kf:
            _, _, kimps = parse_file_header(kf.read())
        if "xuos/sysd" in kimps or "xuos/compositor" in kimps or "xuos/xunp" in kimps or "xuos/pkg" in kimps or "xuos/netstack" in kimps or "xuos/audio" in kimps:
            shell_leaks += 1
            errors.append(f"kernel file {kpath} imported userland package {kimps}")

    userland_roots = (
        ("compositor", "xuos/compositor", None),
        ("sysd", "xuos/sysd", None),
        ("xunp", "xuos/xunp", None),
        ("pkg", "xuos/pkg", None),
        ("netstack", "xuos/netstack", None),
        ("audio", "xuos/audio", None),
        ("services/displayd", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/herald", "services/lifecycled", "services/powerd", "services/portald", "services/displayd", "services/xunpd", "services/pkgd", "services/netd", "services/audiod", "services/keychaind", "services/secagentd"}),
        ("services/herald", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/lifecycled", "services/powerd", "services/portald", "services/displayd", "services/xunpd", "services/pkgd", "services/netd", "services/audiod", "services/keychaind", "services/secagentd"}),
        ("services/lifecycled", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/herald", "services/powerd", "services/portald", "services/displayd", "services/xunpd", "services/pkgd", "services/netd", "services/audiod", "services/keychaind", "services/secagentd"}),
        ("services/powerd", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/herald", "services/lifecycled", "services/portald", "services/displayd", "services/xunpd", "services/pkgd", "services/netd", "services/audiod", "services/keychaind", "services/secagentd"}),
        ("services/portald", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/herald", "services/lifecycled", "services/powerd", "services/displayd", "services/xunpd", "services/pkgd", "services/netd", "services/audiod", "services/keychaind", "services/secagentd"}),
        ("services/xunpd", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/herald", "services/lifecycled", "services/powerd", "services/portald", "services/displayd", "services/pkgd", "services/netd", "services/audiod", "services/keychaind", "services/secagentd"}),
        ("services/pkgd", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/herald", "services/lifecycled", "services/powerd", "services/portald", "services/displayd", "services/xunpd", "services/netd", "services/audiod", "services/keychaind", "services/secagentd"}),
        ("services/netd", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/herald", "services/lifecycled", "services/powerd", "services/portald", "services/displayd", "services/xunpd", "services/pkgd", "services/audiod", "services/keychaind", "services/secagentd"}),
        ("services/audiod", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/herald", "services/lifecycled", "services/powerd", "services/portald", "services/displayd", "services/xunpd", "services/pkgd", "services/netd", "services/keychaind", "services/secagentd"}),
        ("services/keychaind", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/herald", "services/lifecycled", "services/powerd", "services/portald", "services/displayd", "services/xunpd", "services/pkgd", "services/netd", "services/audiod", "services/secagentd"}),
        ("services/secagentd", None, {"shells/mobile", "shells/embedded", "apps/desktop", "services/herald", "services/lifecycled", "services/powerd", "services/portald", "services/displayd", "services/xunpd", "services/pkgd", "services/netd", "services/audiod", "services/keychaind"}),
        ("apps/desktop", None, {"shells/mobile", "shells/embedded", "desktop", "mobile", "embedded"}),
        ("shells/mobile", None, {"apps/desktop", "shells/embedded", "desktop", "mobile", "embedded"}),
        ("shells/embedded", None, {"apps/desktop", "shells/mobile", "desktop", "mobile", "embedded"}),
    )
    for udir, exp_upkg, forbidden_siblings in userland_roots:
        for upath in sorted(glob.glob(f"{udir}/**/*.xu", recursive=True)):
            with open(upath, "r", encoding="utf-8") as uf:
                upkg, _, uimps = parse_file_header(uf.read())
            if exp_upkg is not None and upkg != exp_upkg:
                errors.append(f"userland package mismatch in {upath}: expected @{exp_upkg}, found @{upkg}")
            for uimp in uimps:
                if udir in ("compositor", "sysd", "xunp", "pkg", "netstack", "audio"):
                    if uimp.startswith("xuos/") and uimp != "xuos/sys":
                        shell_leaks += 1
                        errors.append(f"{udir} {upath} must only import #xuos/sys, found #{uimp}")
                else:
                    if uimp.startswith("xuos/") and uimp not in ("xuos/sys", "xuos/xdf", "xuos/compositor", "xuos/sysd", "xuos/xunp", "xuos/pkg", "xuos/netstack", "xuos/audio"):
                        shell_leaks += 1
                        errors.append(f"userland {upath} imported kernel/forbidden package #{uimp}")
                    if forbidden_siblings is not None and any(tok in uimp for tok in forbidden_siblings):
                        shell_leaks += 1
                        errors.append(f"cross-shell/service import #{uimp} in {upath}")

    if errors:
        print("LAYERING CHECK FAILED:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print(
        f"LAYERING CHECK OK (main_files={len(main_files)}, packages={len(discovered_pkgs)}, "
        f"cycles={len(cycles)}, lower_inversions={lower_inversions}, cross_arch_leaks={cross_arch_leaks}, "
        f"surface_leaks={surface_leaks}, cross_arch_forks={cross_arch_forks}, shell_leaks={shell_leaks}, release_stripped=yes)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
