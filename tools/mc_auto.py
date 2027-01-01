#!/usr/bin/env python3
"""One entry point for the checks the repository already has.

    python tools/mc_auto.py run                  quick profile: gates that run on any OS
    python tools/mc_auto.py run --profile full   adds check.bat fast, analyze and the full gate (Windows)
    python tools/mc_auto.py run --require-all    a skipped step counts as a failure
    python tools/mc_auto.py status               last runs from the local history

Every step calls an existing script and records its exit code. A step that cannot run on this
machine is "skipped" with a reason, never "passed". Nothing is edited, committed, pushed, merged,
published or written into a baseline. Each run is kept under build/automation-history/.
"""
from __future__ import annotations

import argparse
import json
import platform
import subprocess
import sys
import time
from dataclasses import asdict, dataclass, field
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HISTORY = ROOT / "build" / "automation-history"
PASSED, FAILED, SKIPPED = "passed", "failed", "skipped"
OUTPUT_TAIL = 4000
TIMEOUT_EXIT = 124


@dataclass
class Step:
    name: str
    status: str = SKIPPED
    exit_code: int | None = None
    duration: float = 0.0
    command: list[str] = field(default_factory=list)
    reason: str = ""
    output: str = ""
    needs: str = ""  # a file that must exist when the step starts; otherwise the step is skipped


def git_read(*args: str) -> tuple[int, str]:
    """Read-only git query. Never writes to the repository."""
    try:
        r = subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired) as e:
        return 127, str(e)
    return r.returncode, r.stdout.strip()


def repo_state() -> dict:
    _, branch = git_read("rev-parse", "--abbrev-ref", "HEAD")
    _, commit = git_read("rev-parse", "HEAD")
    _, status = git_read("status", "--porcelain")
    return {
        "branch": branch or None,
        "commit": commit or None,
        "dirty": bool(status),
        "dirty_paths": status.splitlines()[:50],
    }


def run_command(command: list[str], timeout: int) -> tuple[int, str, float]:
    started = time.monotonic()
    try:
        r = subprocess.run(command, cwd=ROOT, stdin=subprocess.DEVNULL, capture_output=True,
                           text=True, timeout=timeout, shell=False)
        out = (r.stdout or "") + (r.stderr or "")
        code = r.returncode
    except subprocess.TimeoutExpired as e:
        out = (e.stdout or "") if isinstance(e.stdout, str) else ""
        out += "\n[TIMEOUT]"
        code = TIMEOUT_EXIT
    except OSError as e:
        out, code = f"[EXECUTION ERROR] {e}", 127
    return code, out, round(time.monotonic() - started, 2)


def plan(profile: str, windows: bool, stamp: str = "latest") -> list[Step]:
    """The steps for a profile, in order. Existing scripts only; reports go to the history folder."""
    py = sys.executable
    static = [py, str(ROOT / "tools" / "mc_static.py"), "--root", str(ROOT), "--base", "origin/main"]
    steps = [
        Step("loc-limit", command=[py, str(ROOT / "tools" / "audit_repo.py"), "--root", str(ROOT), "--limit", "1500"]),
        Step("readme-sync", command=[py, str(ROOT / "tools" / "update_readme.py"), "--check"]),
        Step("python-tools", command=[py, "-m", "unittest", "discover", "-s", str(ROOT / "tools"), "-p", "test_*.py"]),
        Step("static-analysis", command=static + ["--json", str(HISTORY / f"static-{stamp}.json")]),
    ]
    if profile == "full":
        steps.append(Step("python-visual-audit", command=[
            py, "-m", "unittest", "discover", "-s", str(ROOT / "tools" / "visual_audit"), "-p", "test_*.py"]))
    check = ROOT / "check.bat"
    gate_modes = ["fast"] if profile == "quick" else ["fast", "analyze", ""]
    for mode in gate_modes:
        name = "check-" + (mode or "full")
        command = ["cmd.exe", "/d", "/c", str(check)] + ([mode] if mode else [])
        if not windows:
            steps.append(Step(name, reason="needs Windows and MSVC (check.bat)"))
        elif not check.exists():
            steps.append(Step(name, reason="check.bat not found"))
        else:
            steps.append(Step(name, command=command))
        if mode == "analyze":
            steps.append(msvc_step(windows, static, stamp))
    return steps


def msvc_step(windows: bool, static: list[str], stamp: str) -> Step:
    """Reads the /analyze log that check.bat analyze leaves behind. Needs that run first."""
    log = ROOT / "build" / "static_analysis.log"
    if not windows:
        return Step("static-msvc", reason="needs the /analyze log from Windows")
    return Step("static-msvc", command=static + ["--msvc-log", str(log), "--json", str(HISTORY / f"msvc-{stamp}.json")],
                needs=str(log), reason="no build/static_analysis.log (run check.bat analyze first)")


def execute(steps: list[Step], timeout: int) -> list[Step]:
    for step in steps:
        if not step.command:
            continue
        if step.needs and not Path(step.needs).exists():
            step.status = SKIPPED
            step.reason = f"missing {shown(Path(step.needs))}"
            continue
        code, out, duration = run_command(step.command, timeout)
        step.exit_code, step.duration = code, duration
        step.status = PASSED if code == 0 else FAILED
        step.output = out[-OUTPUT_TAIL:]
    return steps


def verdict(steps: list[Step], require_all: bool) -> tuple[str, int]:
    if any(s.status == FAILED for s in steps):
        return FAILED, 1
    if require_all and any(s.status == SKIPPED for s in steps):
        return "incomplete", 1
    if all(s.status == SKIPPED for s in steps):
        return "incomplete", 1
    return PASSED, 0


def shown(path: Path) -> str:
    try:
        return path.relative_to(ROOT).as_posix()
    except ValueError:
        return str(path)


def save(record: dict) -> Path:
    HISTORY.mkdir(parents=True, exist_ok=True)
    short = (record["repo"]["commit"] or "unknown")[:7]
    stamp = record["started_utc"].replace(":", "").replace("-", "")
    path = HISTORY / f"{stamp}-{short}.json"
    path.write_text(json.dumps(record, ensure_ascii=False, indent=2), encoding="utf-8")
    with (HISTORY / "index.jsonl").open("a", encoding="utf-8") as index:
        index.write(json.dumps({
            "started_utc": record["started_utc"], "profile": record["profile"],
            "commit": record["repo"]["commit"], "dirty": record["repo"]["dirty"],
            "verdict": record["verdict"], "file": path.name,
        }, ensure_ascii=False) + "\n")
    return path


def build_record(profile: str, steps: list[Step], overall: str, started: str) -> dict:
    return {
        "tool": "tools/mc_auto.py",
        "profile": profile,
        "started_utc": started,
        "platform": platform.system(),
        "python": platform.python_version(),
        "repo": repo_state(),
        "verdict": overall,
        "counts": {s: sum(1 for x in steps if x.status == s) for s in (PASSED, FAILED, SKIPPED)},
        "steps": [asdict(s) for s in steps],
    }


def run(profile: str, require_all: bool, timeout: int, windows: bool | None = None) -> int:
    started = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H-%M-%SZ")
    is_windows = platform.system() == "Windows" if windows is None else windows
    steps = execute(plan(profile, is_windows, started), timeout)
    overall, code = verdict(steps, require_all)
    record = build_record(profile, steps, overall, started)
    path = save(record)
    for s in steps:
        detail = f"exit {s.exit_code}, {s.duration}s" if s.exit_code is not None else s.reason
        print(f"[{s.status.upper():7}] {s.name}: {detail}")
    print(f"[VERDICT] {overall}  ({shown(path)})")
    return code


def status(limit: int) -> int:
    index = HISTORY / "index.jsonl"
    if not index.exists():
        print("no runs yet")
        return 0
    lines = index.read_text(encoding="utf-8").splitlines()[-limit:]
    for line in lines:
        row = json.loads(line)
        dirty = " dirty" if row["dirty"] else ""
        print(f"{row['started_utc']}  {row['profile']:5}  {(row['commit'] or '?')[:7]}{dirty}  {row['verdict']}")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run", help="run a profile and keep the result")
    r.add_argument("--profile", choices=["quick", "full"], default="quick")
    r.add_argument("--require-all", action="store_true", help="count skipped steps as a failure")
    r.add_argument("--timeout", type=int, default=3600, help="seconds per step")
    s = sub.add_parser("status", help="show the last runs")
    s.add_argument("--limit", type=int, default=10)
    args = ap.parse_args(argv)
    if args.cmd == "run":
        return run(args.profile, args.require_all, args.timeout)
    return status(args.limit)


if __name__ == "__main__":
    raise SystemExit(main())
