#!/usr/bin/env python3
"""Static audit of the src/ tree: file size, include cycles, layer violations, raw addresses.

Read-only. Prints a report and exits 1 when a hard rule fails (over-size file, include cycle,
forbidden layer include). Raw GTA-like address literals are reported as warnings only.

Usage: python tools/audit_repo.py [--root PATH] [--limit 1500]
"""
import argparse
import re
import sys
from pathlib import Path

SRC_EXTS = {".cpp", ".h", ".hpp", ".cc", ".c"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
# GTA code/data addresses in the 0x00400000..0x00CFFFFF range (game image and data sections).
ADDR_RE = re.compile(r"\b0x00[4-9A-Ca-c][0-9A-Fa-f]{5}u?\b")
ADDR_HEADER = Path("src/core/gta_addrs.h")

# A layer may not include from the layers listed for it.
FORBIDDEN = {
    "core": {"gfx", "input", "sim", "retained", "ui"},
}


def iter_sources(src: Path):
    for p in sorted(src.rglob("*")):
        if p.is_file() and p.suffix in SRC_EXTS:
            yield p


def layer_of(path: Path, src: Path) -> str:
    rel = path.relative_to(src)
    return rel.parts[0] if len(rel.parts) > 1 else ""


def resolve_include(target: str, owner: Path, src: Path):
    src_resolved = src.resolve()
    for base in (owner.parent, src):
        cand = (base / target).resolve()
        if cand.is_file():
            try:
                cand.relative_to(src_resolved)
            except ValueError:
                continue
            return cand
    return None


def find_cycles(graph: dict) -> list:
    cycles, state, stack = [], {}, []

    def visit(node):
        state[node] = 1
        stack.append(node)
        for nxt in graph.get(node, ()):
            if state.get(nxt) == 1:
                i = stack.index(nxt)
                cycles.append(stack[i:] + [nxt])
            elif nxt not in state:
                visit(nxt)
        stack.pop()
        state[node] = 2

    for n in list(graph):
        if n not in state:
            visit(n)
    return cycles


def audit(root: Path, limit: int) -> dict:
    src = (root / "src").resolve()
    root_resolved = root.resolve()
    result = {"oversize": [], "cycles": [], "layer": [], "addresses": []}
    if not src.is_dir():
        raise SystemExit(f"no src/ directory under {root}")
    graph = {}
    for path in iter_sources(src):
        text = path.read_text(encoding="utf-8", errors="replace")
        rel = path.relative_to(root_resolved).as_posix()
        loc = sum(1 for line in text.splitlines() if line.strip())
        if loc > limit:
            result["oversize"].append((rel, loc))
        layer = layer_of(path, src)
        deps = set()
        for inc in INCLUDE_RE.findall(text):
            target = resolve_include(inc, path, src)
            if target is None:
                continue
            deps.add(target)
            tgt_layer = layer_of(target, src)
            if tgt_layer in FORBIDDEN.get(layer, ()):
                result["layer"].append((rel, inc))
        graph[path.resolve()] = sorted(deps)
        if path.resolve() != (root_resolved / ADDR_HEADER).resolve():
            hits = ADDR_RE.findall(text)
            if hits:
                result["addresses"].append((rel, len(hits)))
    for cyc in find_cycles(graph):
        result["cycles"].append([p.relative_to(root_resolved).as_posix() for p in cyc])
    return result


def report(result: dict, limit: int) -> int:
    fails = 0
    print(f"[hard] files over {limit} non-blank lines: {len(result['oversize'])}")
    for rel, loc in result["oversize"]:
        print(f"  {rel}: {loc}")
    fails += len(result["oversize"])
    print(f"[hard] include cycles: {len(result['cycles'])}")
    for cyc in result["cycles"]:
        print("  " + " -> ".join(cyc))
    fails += len(result["cycles"])
    print(f"[hard] forbidden layer includes: {len(result['layer'])}")
    for rel, inc in result["layer"]:
        print(f"  {rel}: #include \"{inc}\"")
    fails += len(result["layer"])
    total = sum(n for _, n in result["addresses"])
    print(f"[warn] raw address literals outside {ADDR_HEADER.as_posix()}: {total} in {len(result['addresses'])} files")
    for rel, n in sorted(result["addresses"], key=lambda x: -x[1])[:10]:
        print(f"  {rel}: {n}")
    return 1 if fails else 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--root", default=".", help="repository root (contains src/)")
    ap.add_argument("--limit", type=int, default=1500)
    args = ap.parse_args(argv)
    return report(audit(Path(args.root).resolve(), args.limit), args.limit)


if __name__ == "__main__":
    sys.exit(main())
