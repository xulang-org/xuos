#!/usr/bin/env python3
"""Audit literal-substring assertions across all scripts/verify_*.py scripts against .xu string literals."""

from __future__ import annotations

import argparse
import ast
import glob
import json
import os
import re
import sys

XU_STRING_RE = re.compile(r'"((?:[^"\\]|\\.)*)"')
RAW_OUT_NAMES = {"out", "boot_out", "sh_out", "text", "log_text", "ln", "lines", "output"}


def is_raw_out_name(node: ast.AST) -> bool:
    return isinstance(node, ast.Name) and (node.id in RAW_OUT_NAMES or node.id.startswith("out_"))


def as_str_const(node: ast.AST) -> str | None:
    if isinstance(node, ast.Constant) and isinstance(node.value, (str, bytes)):
        return node.value.decode("utf-8", "replace") if isinstance(node.value, bytes) else node.value
    return None


def if_body_fails_on_hit(if_node: ast.If) -> bool:
    for sub in ast.walk(ast.Module(body=if_node.body, type_ignores=[])):
        if isinstance(sub, ast.Raise):
            return True
        if isinstance(sub, ast.Return) and sub.value is not None:
            if isinstance(sub.value, ast.Constant) and sub.value.value is False:
                return True
            if isinstance(sub.value, ast.Tuple) and any(
                isinstance(e, ast.Constant) and e.value is False for e in sub.value.elts
            ):
                return True
    return False


def extract_verify_checks(verify_path: str) -> tuple[list[dict], int]:
    with open(verify_path, "r", encoding="utf-8") as f:
        src = f.read()
    tree = ast.parse(src, filename=verify_path)

    parent: dict[int, ast.AST] = {}
    for node in ast.walk(tree):
        for ch in ast.iter_child_nodes(node):
            parent[id(ch)] = node

    # Collect top-level / local literal string or list/tuple-of-string assignments
    var_lits: dict[str, list[tuple[int, str]]] = {}
    for node in ast.walk(tree):
        if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name):
            name = node.targets[0].id
            s = as_str_const(node.value)
            if s is not None:
                var_lits[name] = [(node.lineno, s)]
            elif isinstance(node.value, (ast.List, ast.Tuple)):
                items: list[tuple[int, str]] = []
                for elt in node.value.elts:
                    es = as_str_const(elt)
                    if es is not None:
                        items.append((elt.lineno, es))
                if items:
                    var_lits[name] = items

    results: list[dict] = []
    computed_checks = 0

    for node in ast.walk(tree):
        if isinstance(node, ast.Call):
            if isinstance(node.func, ast.Name):
                fn = node.func.id
                if fn == "must_contain":
                    if len(node.args) >= 2:
                        s = as_str_const(node.args[1])
                        if s is not None:
                            ctx = as_str_const(node.args[2]) if len(node.args) >= 3 else ""
                            results.append({"line": node.lineno, "needle": s, "ctx": f"must_contain:{ctx or ''}"})
                elif fn in ("must_parse_int", "must_parse_hex", "must_pass", "must_parse_kv", "must_match_regex", "parse_kv_tokens"):
                    computed_checks += 1
            elif isinstance(node.func, ast.Attribute):
                if node.func.attr in ("search", "findall", "match", "fullmatch"):
                    if isinstance(node.func.value, ast.Name) and node.func.value.id == "re":
                        computed_checks += 1
                elif node.func.attr in ("count", "find", "index") and is_raw_out_name(node.func.value):
                    if node.args:
                        s = as_str_const(node.args[0])
                        if s is not None:
                            results.append({"line": node.lineno, "needle": s, "ctx": f"raw_{node.func.attr}"})

        elif isinstance(node, ast.Compare) and len(node.ops) == 1:
            op = node.ops[0]
            if isinstance(op, (ast.In, ast.NotIn)) and is_raw_out_name(node.comparators[0]):
                is_neg_guard = False
                if isinstance(op, ast.In):
                    cur: ast.AST | None = node
                    while cur is not None:
                        p = parent.get(id(cur))
                        if isinstance(p, ast.If) and cur in ast.walk(p.test):
                            if if_body_fails_on_hit(p):
                                is_neg_guard = True
                            break
                        cur = p
                if not is_neg_guard:
                    s = as_str_const(node.left)
                    if s is not None:
                        results.append({"line": node.lineno, "needle": s, "ctx": type(op).__name__})
                    elif isinstance(node.left, ast.Name) and node.left.id in var_lits:
                        for lno, vs in var_lits[node.left.id]:
                            results.append({"line": lno, "needle": vs, "ctx": f"const:{node.left.id}"})

        elif isinstance(node, ast.For) and isinstance(node.target, ast.Name):
            tname = node.target.id
            targets_raw_notin = any(
                isinstance(sub, ast.Compare)
                and len(sub.ops) == 1
                and isinstance(sub.ops[0], ast.NotIn)
                and isinstance(sub.left, ast.Name)
                and sub.left.id == tname
                and is_raw_out_name(sub.comparators[0])
                for sub in ast.walk(node)
            )
            if targets_raw_notin:
                if isinstance(node.iter, (ast.List, ast.Tuple)):
                    for elt in node.iter.elts:
                        es = as_str_const(elt)
                        if es is not None:
                            results.append({"line": elt.lineno, "needle": es, "ctx": "for_notin"})
                elif isinstance(node.iter, ast.Name) and node.iter.id in var_lits:
                    for lno, vs in var_lits[node.iter.id]:
                        results.append({"line": lno, "needle": vs, "ctx": f"for_notin:{node.iter.id}"})

        elif isinstance(node, ast.ListComp) and len(node.generators) == 1:
            gen = node.generators[0]
            if isinstance(gen.target, ast.Name):
                tname = gen.target.id
                targets_raw_notin = any(
                    isinstance(sub, ast.Compare)
                    and len(sub.ops) == 1
                    and isinstance(sub.ops[0], ast.NotIn)
                    and isinstance(sub.left, ast.Name)
                    and sub.left.id == tname
                    and is_raw_out_name(sub.comparators[0])
                    for cond in gen.ifs
                    for sub in ast.walk(cond)
                )
                if targets_raw_notin:
                    if isinstance(gen.iter, (ast.List, ast.Tuple)):
                        for elt in gen.iter.elts:
                            es = as_str_const(elt)
                            if es is not None:
                                results.append({"line": elt.lineno, "needle": es, "ctx": "comp_notin"})
                    elif isinstance(gen.iter, ast.Name) and gen.iter.id in var_lits:
                        for lno, vs in var_lits[gen.iter.id]:
                            results.append({"line": lno, "needle": vs, "ctx": f"comp_notin:{gen.iter.id}"})

    # Deduplicate by (line, needle)
    dedup: list[dict] = []
    seen: set[tuple[int, str]] = set()
    for item in sorted(results, key=lambda x: (x["line"], x["needle"])):
        k = (item["line"], item["needle"])
        if k not in seen:
            seen.add(k)
            dedup.append(item)
    return dedup, computed_checks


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


def audit(root_dir: str, only_files: list[str] | None = None) -> dict:
    if only_files:
        verify_paths = [os.path.join(root_dir, f) if not os.path.isabs(f) else f for f in only_files]
    else:
        verify_paths = [
            p
            for p in sorted(glob.glob(os.path.join(root_dir, "scripts", "verify_*.py")))
            if os.path.basename(p) != "verify_helpers.py"
        ]
    literals = collect_xu_string_literals(root_dir)

    total_assertions = 0
    total_computed = 0
    all_hits: list[dict] = []
    per_file: dict[str, dict] = {}

    for verify_path in verify_paths:
        rel_verify = os.path.relpath(verify_path, root_dir)
        assertions, computed_checks = extract_verify_checks(verify_path)
        file_hits: list[dict] = []
        for item in assertions:
            needle = item["needle"]
            if not needle or len(needle) < 2:
                continue
            matched_locs = []
            for rel, lineno, lit in literals:
                if needle in lit:
                    matched_locs.append(f"{rel}:{lineno}")
            if matched_locs:
                hit = {
                    "file": rel_verify,
                    "verify_line": item["line"],
                    "ctx": item["ctx"],
                    "needle": needle,
                    "locations": matched_locs[:5],
                    "total_locations": len(matched_locs),
                }
                file_hits.append(hit)
                all_hits.append(hit)
        total_assertions += len(assertions)
        total_computed += computed_checks
        per_file[rel_verify] = {
            "raw_assertions": len(assertions),
            "literal_hit_count": len(file_hits),
            "computed_checks": computed_checks,
        }

    return {
        "files_audited": len(verify_paths),
        "total_assertions": total_assertions,
        "literal_hit_count": len(all_hits),
        "computed_checks": total_computed,
        "per_file": per_file,
        "top_hits": all_hits[:50],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Audit literal-substring checks in scripts/verify_*.py against .xu string literals.")
    parser.add_argument("--json", action="store_true", help="Output JSON report")
    parser.add_argument("--max-literal-hits", type=int, default=None, help="Fail if literal-substring hits exceed N")
    parser.add_argument("--file", action="append", default=None, help="Specific verify script(s) relative to repo root")
    args = parser.parse_args()

    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    report = audit(root_dir, args.file)

    if args.json:
        print(json.dumps(report, indent=2, ensure_ascii=False))
    else:
        print(f"Audited verify scripts: {report['files_audited']}")
        for fn, info in report["per_file"].items():
            print(f"  {fn}: literal_hits={info['literal_hit_count']}, computed={info['computed_checks']}, raw={info['raw_assertions']}")
        print(f"Total raw-literal assertions: {report['total_assertions']}")
        print(f"Total literal-substring hits: {report['literal_hit_count']}")
        print(f"Total computed regex/numeric/kv checks: {report['computed_checks']}")
        if report["top_hits"]:
            print("Top literal hits:")
            for idx, h in enumerate(report["top_hits"], 1):
                locs = ", ".join(h["locations"])
                print(f"  {idx:2d}. [{h['file']}:L{h['verify_line']} {h['ctx']}] {h['needle']!r} -> {locs}")

    if args.max_literal_hits is not None and report["literal_hit_count"] > args.max_literal_hits:
        print(
            f"AUDIT ERROR: literal_hit_count {report['literal_hit_count']} > max {args.max_literal_hits}",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
