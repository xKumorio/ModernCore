#!/usr/bin/env python3
"""Architecture and static checks for src/, compared with a base ref.

    python tools/mc_static.py [--root .] [--base origin/main] [--json PATH]
                              [--msvc-log build/static_analysis.log]

Hard rules from AGENTS.md (sections 3-4): file size, include cycles, forbidden layer includes,
DirectX headers and device tokens outside their layer, Present/windowing in retained/. A hard
finding fails the run only when it is not already present in --base, so existing debt is listed
but does not block a change. Advisory matches (std::shared_ptr, std::function, node containers,
streams, threads, TODO) never fail. MSVC /analyze findings C6011, C6385 and C6387 fail the run
when they sit in a file changed since --base. Without --base every hard finding counts.

Comments are stripped before token checks. The checks are text-based: a match is a lead for a
reviewer, not proof of a defect.
"""
from __future__ import annotations

import argparse
import io
import json
import re
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import audit_repo as ar  # noqa: E402

CRITICAL_CODES = {"C6011", "C6385", "C6387"}
DX_INCLUDE = re.compile(r'#\s*include\s*[<"](?:d3d9|d3d11|dxgi)[^>"]*\.h[>"]')
DXGI11_INCLUDE = re.compile(r'#\s*include\s*[<"](?:d3d11|dxgi)[^>"]*\.h[>"]')
DEVICE_TOKEN = re.compile(r"\b(?:ID3D11DeviceContext|IDXGISwapChain)\b")
PRESENT_OR_WINDOW = re.compile(r"(?:->|\.)\s*Present\s*\(|\bCreateWindow(?:Ex)?[AW]?\s*\(|\bIDXGISwapChain\b")
ADVISORY = [
    ("std_shared_ptr", re.compile(r"\bstd::shared_ptr\b")),
    ("std_function", re.compile(r"\bstd::function\b")),
    ("node_container", re.compile(r"\bstd::(?:map|list)\s*<")),
    ("iostream", re.compile(r"\bstd::(?:cout|cin|cerr|clog|stringstream)\b")),
    ("thread_mutex", re.compile(r"\bstd::(?:thread|mutex)\b")),
    ("todo", re.compile(r"\b(?:TODO|FIXME|XXX)\b")),
]
MSVC_LINE = re.compile(
    r"(?P<file>.+?)\((?P<line>\d+)(?:,\d+)?\)\s*:\s*(?:warning|error)\s+(?P<code>C\d+)\s*:\s*(?P<message>.*)",
    re.IGNORECASE,
)


def strip_comments(text: str) -> list[tuple[int, str]]:
    """Lines with their numbers, without // and /* */ comment text."""
    out, in_block = [], False
    for no, raw in enumerate(text.splitlines(), 1):
        line, i, keep = raw, 0, []
        while i < len(line):
            if in_block:
                end = line.find("*/", i)
                if end < 0:
                    i = len(line)
                else:
                    in_block, i = False, end + 2
            elif line.startswith("//", i):
                break
            elif line.startswith("/*", i):
                in_block, i = True, i + 2
            else:
                keep.append(line[i])
                i += 1
        out.append((no, "".join(keep)))
    return out


def finding(rule: str, file: str, line: int | None, detail: str, hard: bool) -> dict:
    return {"rule": rule, "file": file, "line": line, "detail": detail, "hard": hard}


def scan_tree(root: Path, limit: int = 1500) -> list[dict]:
    """Every finding under root/src, hard and advisory."""
    src = root / "src"
    if not src.is_dir():
        return []
    found: list[dict] = []
    audit = ar.audit(root, limit)
    for rel, loc in audit["oversize"]:
        found.append(finding("loc-limit", rel, None, f"{loc} lines > {limit}", True))
    for cycle in audit["cycles"]:
        found.append(finding("include-cycle", cycle[0], None, " -> ".join(cycle), True))
    for rel, inc in audit["layer"]:
        found.append(finding("layer-include", rel, None, f'#include "{inc}"', True))
    for path in ar.iter_sources(src):
        rel = path.relative_to(root).as_posix()
        text = path.read_text(encoding="utf-8", errors="replace")
        layer = ar.layer_of(path, src)
        code = strip_comments(text)
        for no, line in code:
            if layer == "core" and DX_INCLUDE.search(line):
                found.append(finding("core-dx-include", rel, no, line.strip(), True))
            if layer in {"input", "sim"}:
                if DXGI11_INCLUDE.search(line):
                    found.append(finding("dx-include", rel, no, line.strip(), True))
                for m in DEVICE_TOKEN.finditer(line):
                    found.append(finding("device-token", rel, no, m.group(0), True))
            if layer == "retained":
                for m in PRESENT_OR_WINDOW.finditer(line):
                    found.append(finding("retained-present-or-window", rel, no, m.group(0).strip(), True))
            for rule, pattern in ADVISORY:
                if pattern.search(line):
                    found.append(finding(rule, rel, no, rule, False))
    return found


def key(f: dict) -> tuple:
    return (f["rule"], f["file"], f["detail"])


def new_hard(head: list[dict], base: list[dict] | None) -> list[dict]:
    known = {key(f) for f in base} if base is not None else set()
    return [f for f in head if f["hard"] and key(f) not in known]


def read_base(root: Path, ref: str) -> tuple[Path | None, str]:
    """Extracts src/ at ref into a temporary folder. Read-only for the repository."""
    try:
        r = subprocess.run(["git", "archive", "--format=tar", ref, "src"], cwd=root,
                           capture_output=True, timeout=120)
    except (OSError, subprocess.TimeoutExpired) as e:
        return None, str(e)
    if r.returncode != 0:
        return None, r.stderr.decode(errors="replace").strip()
    tmp = Path(tempfile.mkdtemp(prefix="mc-static-base-"))
    dest = tmp.resolve()
    with tarfile.open(fileobj=io.BytesIO(r.stdout)) as tar:
        for member in tar.getmembers():
            if not member.isfile():
                continue
            target = (dest / member.name).resolve()
            if dest not in target.parents or member.name.startswith("/"):
                raise SystemExit(f"unsafe path in archive: {member.name}")
            target.parent.mkdir(parents=True, exist_ok=True)
            with tar.extractfile(member) as fh, open(target, "wb") as out:
                out.write(fh.read())
    return tmp, ""


def changed_files(root: Path, ref: str) -> list[str] | None:
    try:
        r = subprocess.run(["git", "diff", "--name-only", f"{ref}...HEAD"], cwd=root,
                           capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired):
        return None
    if r.returncode != 0:
        return None
    return [p.strip() for p in r.stdout.splitlines() if p.strip()]


def msvc_findings(log: Path) -> list[dict]:
    found = []
    for raw in log.read_text(encoding="utf-8", errors="replace").splitlines():
        m = MSVC_LINE.search(raw)
        if m:
            found.append({"file": m.group("file").replace("\\", "/"), "line": int(m.group("line")),
                          "code": m.group("code").upper(), "message": m.group("message").strip()})
    return found


def in_changed(path: str, changed: list[str] | None) -> bool:
    if changed is None:
        return True
    norm = path.replace("\\", "/")
    return any(norm == c or norm.endswith("/" + c) for c in changed)


def run(root: Path, base: str | None, msvc_log: Path | None, limit: int) -> dict:
    head = scan_tree(root, limit)
    base_findings = None
    base_note = "none"
    tmp = None
    if base:
        tmp, err = read_base(root, base)
        if tmp is None:
            base_note = f"unavailable: {err}"
        else:
            base_findings = scan_tree(tmp, limit)
            base_note = base
    fresh = new_hard(head, base_findings)
    report = {
        "base": base_note,
        "hard_total": sum(1 for f in head if f["hard"]),
        "hard_new": fresh,
        "advisory_counts": {},
        "msvc": None,
        "verdict": "passed",
    }
    for f in head:
        if not f["hard"]:
            report["advisory_counts"][f["rule"]] = report["advisory_counts"].get(f["rule"], 0) + 1
    failed = bool(fresh)
    if msvc_log is not None:
        if msvc_log.exists():
            diags = msvc_findings(msvc_log)
            changed = changed_files(root, base) if base else None
            critical = [d for d in diags if d["code"] in CRITICAL_CODES and in_changed(d["file"], changed)]
            report["msvc"] = {"log": msvc_log.as_posix(), "diagnostics": len(diags),
                              "changed_scope": "unknown (all files)" if changed is None else "changed files",
                              "critical_in_changed": critical}
            failed = failed or bool(critical)
        else:
            report["msvc"] = {"log": msvc_log.as_posix(), "status": "no analyze log"}
    report["verdict"] = "failed" if failed else "passed"
    if tmp is not None:
        for p in sorted(tmp.rglob("*"), reverse=True):
            p.unlink() if p.is_file() else p.rmdir()
        tmp.rmdir()
    return report


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--root", default=".")
    ap.add_argument("--base", default="origin/main", help="ref to compare against; empty string for none")
    ap.add_argument("--json", help="write the full report here")
    ap.add_argument("--msvc-log", help="MSVC /analyze output to read")
    ap.add_argument("--limit", type=int, default=1500)
    args = ap.parse_args(argv)
    root = Path(args.root).resolve()
    report = run(root, args.base or None, Path(args.msvc_log) if args.msvc_log else None, args.limit)
    print(f"[hard] findings: {report['hard_total']}, new against {report['base']}: {len(report['hard_new'])}")
    for f in report["hard_new"][:50]:
        loc = f"{f['file']}:{f['line']}" if f["line"] else f["file"]
        print(f"  [{f['rule']}] {loc}  {f['detail']}")
    print("[advisory] " + (", ".join(f"{k}={v}" for k, v in sorted(report["advisory_counts"].items())) or "none"))
    if report["msvc"]:
        print(f"[msvc] {report['msvc']}")
    print(f"[VERDICT] {report['verdict']}")
    if args.json:
        Path(args.json).parent.mkdir(parents=True, exist_ok=True)
        Path(args.json).write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    return 1 if report["verdict"] == "failed" else 0


if __name__ == "__main__":
    raise SystemExit(main())
