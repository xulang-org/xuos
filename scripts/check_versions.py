#!/usr/bin/env python3
"""Single-source version and toolchain consistency gate for xuos."""

from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys

SEMVER_RE = re.compile(r"^\d+\.\d+\.\d+(?:[-+][0-9A-Za-z.-]+)?$")
STALE_XU_RE = re.compile(r"\bXu\s+v?(?:0\.(?:16|17)\.\d+)\b")


def parse_manifest(path: pathlib.Path) -> tuple[str | None, str | None, dict[str, str]]:
    version: str | None = None
    xu_ver: str | None = None
    requires: dict[str, str] = {}
    in_require = False

    for raw in path.read_text(encoding="utf-8").splitlines():
        stripped = raw.strip()
        if not stripped or stripped.startswith("#"):
            continue
        if in_require:
            if not raw.startswith((" ", "\t")):
                in_require = False
            else:
                m = re.match(r'^([A-Za-z0-9_-]+)\s*:\s*"?([^"#\s]+)"?', stripped)
                if m:
                    requires[m.group(1)] = m.group(2)
                continue
        if stripped == "require:":
            in_require = True
            continue
        m_ver = re.match(r"^version:\s*!ver\s+([^\s#]+)", stripped)
        if m_ver:
            version = m_ver.group(1)
            continue
        m_xu = re.match(r"^xu:\s*!ver\s+([^\s#]+)", stripped)
        if m_xu:
            xu_ver = m_xu.group(1)
            continue

    return version, xu_ver, requires


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify xuos version single source of truth.")
    parser.add_argument(
        "--check-tag",
        nargs="?",
        const="__GIT_HEAD__",
        default=None,
        help="Optionally verify an explicit tag string or git HEAD exact tag matches root xu.xun version.",
    )
    args = parser.parse_args()

    repo_root = pathlib.Path(__file__).resolve().parent.parent
    root_manifest = repo_root / "xu.xun"
    errors: list[str] = []

    if not root_manifest.exists():
        print(f"ERROR: missing root manifest {root_manifest}", file=sys.stderr)
        return 1

    root_ver, root_xu, _ = parse_manifest(root_manifest)
    if not root_ver or not SEMVER_RE.match(root_ver):
        errors.append(f"xu.xun: invalid or missing version: {root_ver!r}")
    if not root_xu or not SEMVER_RE.match(root_xu):
        errors.append(f"xu.xun: invalid or missing xu toolchain version: {root_xu!r}")

    app_manifests = sorted(
        p
        for pat in ("apps/*/xu.xun", "services/*/xu.xun", "shells/*/xu.xun")
        for p in repo_root.glob(pat)
    )
    if not app_manifests:
        errors.append("apps|services|shells/*/xu.xun: no userland manifests found")

    for manifest in app_manifests:
        rel = manifest.relative_to(repo_root)
        app_ver, app_xu, reqs = parse_manifest(manifest)
        if not app_ver or not SEMVER_RE.match(app_ver):
            errors.append(f"{rel}: invalid or missing version: {app_ver!r}")
        if root_xu and app_xu != root_xu:
            errors.append(f"{rel}: xu version mismatch ({app_xu!r} != {root_xu!r})")
        if reqs.get("xuos") != "file:../..":
            errors.append(f"{rel}: expected require.xuos == 'file:../..', got {reqs.get('xuos')!r}")

    readme_path = repo_root / "README.md"
    if readme_path.exists() and root_xu:
        readme = readme_path.read_text(encoding="utf-8")
        stale = STALE_XU_RE.findall(readme)
        if stale:
            errors.append(f"README.md: stale Xu compiler version reference(s): {stale}")
        if f"Xu v{root_xu}+" not in readme and f"Xu {root_xu}" not in readme:
            errors.append(f"README.md: missing expected compiler reference 'Xu v{root_xu}+' or 'Xu {root_xu}'")

    if root_ver and root_xu:
        embedded_ver_checks = [
            ("kmeta/mod.xu", f'kernel_ver_tag [8]u8 = "v{root_ver}"'),
            ("arch/arm64/shell/shell_arm64.xu", f"XUOS v{root_ver} aarch64"),
            ("arch/riscv64/shell/shell_rv64.xu", f"XUOS v{root_ver} riscv64"),
            ("apps/installer/main.xu", f"Welcome to XUOS v{root_ver} Installation"),
            ("site/site.json", f"XUOS v{root_ver}"),
            (".github/workflows/release-images.yml", f'default: "{root_xu}"'),
        ]
        for rel_p, needle in embedded_ver_checks:
            fp = repo_root / rel_p
            if fp.exists():
                content = fp.read_text(encoding="utf-8")
                if needle not in content:
                    errors.append(f"{rel_p}: missing expected version string {needle!r}")

    if args.check_tag is not None and root_ver:
        tag = args.check_tag
        if tag == "__GIT_HEAD__":
            proc = subprocess.run(
                ["git", "-C", str(repo_root), "describe", "--tags", "--exact-match", "HEAD"],
                capture_output=True,
                text=True,
                check=False,
            )
            if proc.returncode != 0:
                errors.append(f"--check-tag requested, but HEAD has no exact git tag ({proc.stderr.strip()})")
            else:
                tag = proc.stdout.strip()
        if tag != "__GIT_HEAD__" and tag not in (f"v{root_ver}", f"xuos-v{root_ver}", root_ver):
            errors.append(f"tag {tag!r} does not match xu.xun version {root_ver!r}")

    if errors:
        for err in errors:
            print(f"VERSION ERROR: {err}", file=sys.stderr)
        return 1

    print(f"VERSION CHECK OK (xuos={root_ver}, xu={root_xu}, app_manifests={len(app_manifests)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
