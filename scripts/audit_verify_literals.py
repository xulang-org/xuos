#!/usr/bin/env python3
"""Audit must_contain() assertions in scripts/verify_qemu.py against .xu string literals."""

import argparse
import ast
import json
import os
import re
import sys

XU_STRING_RE = re.compile(r'"((?:[^"\\]|\\.)*)"')


def extract_verify_checks(verify_path: str) -> tuple[list[dict], int]:
    with open(verify_path, "r", encoding="utf-8") as f:
        src = f.read()
    tree = ast.parse(src, filename=verify_path)
    results = []
    computed_checks = 0
    for node in ast.walk(tree):
        if isinstance(node, ast.Call):
            if isinstance(node.func, ast.Name):
                fn = node.func.id
                if fn == "must_contain":
                    if len(node.args) >= 2 and isinstance(node.args[1], ast.Constant) and isinstance(node.args[1].value, str):
                        ctx = ""
                        if len(node.args) >= 3 and isinstance(node.args[2], ast.Constant) and isinstance(node.args[2].value, str):
                            ctx = node.args[2].value
                        results.append({"line": node.lineno, "needle": node.args[1].value, "ctx": ctx})
                elif fn in ("must_parse_int", "must_parse_hex", "must_pass", "must_parse_kv"):
                    computed_checks += 1
            elif isinstance(node.func, ast.Attribute) and node.func.attr in ("search", "findall"):
                if isinstance(node.func.value, ast.Name) and node.func.value.id == "re":
                    computed_checks += 1
    results.sort(key=lambda item: item["line"])
    return results, computed_checks


def collect_xu_string_literals(root_dir: str) -> list[tuple[str, int, str]]:
    literals = []
    for dirpath, dirnames, filenames in os.walk(root_dir):
        dirnames[:] = [d for d in dirnames if d not in ("build", ".git", "__pycache__")]
        for fn in sorted(filenames):
            if not fn.endswith(".xu"):
                continue
            full = os.path.join(dirpath, fn)
            rel = os.path.relpath(full, root_dir)
            with open(full, "r", encoding="utf-8", errors="replace") as f:
                for lineno, line in enumerate(f, 1):
                    for m in XU_STRING_RE.finditer(line):
                        raw_lit = m.group(1)
                        decoded = (
                            raw_lit.replace("\\n", "\n")
                            .replace("\\r", "\r")
                            .replace("\\t", "\t")
                            .replace('\\"', '"')
                            .replace("\\\\", "\\")
                        )
                        literals.append((rel, lineno, decoded))
    return literals


def audit(root_dir: str) -> dict:
    verify_path = os.path.join(root_dir, "scripts", "verify_qemu.py")
    assertions, computed_checks = extract_verify_checks(verify_path)
    literals = collect_xu_string_literals(root_dir)

    hits = []
    for item in assertions:
        needle = item["needle"]
        if not needle:
            continue
        matched_locs = []
        for rel, lineno, lit in literals:
            if needle in lit:
                matched_locs.append(f"{rel}:{lineno}")
        if matched_locs:
            hits.append(
                {
                    "verify_line": item["line"],
                    "ctx": item["ctx"],
                    "needle": needle,
                    "locations": matched_locs[:5],
                    "total_locations": len(matched_locs),
                }
            )
    return {
        "total_assertions": len(assertions),
        "literal_hit_count": len(hits),
        "computed_checks": computed_checks,
        "top_hits": hits[:50],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Audit verify_qemu.py must_contain() needles against .xu string literals.")
    parser.add_argument("--json", action="store_true", help="Output JSON report")
    parser.add_argument("--max-literal-hits", type=int, default=None, help="Fail if literal-substring hits exceed N")
    args = parser.parse_args()

    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    report = audit(root_dir)

    if args.json:
        print(json.dumps(report, indent=2, ensure_ascii=False))
    else:
        print(f"Total must_contain assertions: {report['total_assertions']}")
        print(f"Literal-substring hits: {report['literal_hit_count']}")
        print(f"Computed regex/numeric checks: {report['computed_checks']}")
        print("Top 50 literal hits:")
        for idx, h in enumerate(report["top_hits"], 1):
            locs = ", ".join(h["locations"])
            print(f"  {idx:2d}. [L{h['verify_line']} {h['ctx']}] {h['needle']!r} -> {locs}")

    if args.max_literal_hits is not None and report["literal_hit_count"] > args.max_literal_hits:
        print(
            f"AUDIT ERROR: literal_hit_count {report['literal_hit_count']} > max {args.max_literal_hits}",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
