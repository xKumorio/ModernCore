# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Stage 4: prove that a regression test catches a bug on the base and passes on the fix.

For one test file the tool makes two detached worktrees under build/regress/ (the main checkout is
never touched): one at the base ref, one at the head ref. The test file is taken from head and
copied into both trees, so the base run uses the test as written for the fix. The command runs in
each tree; {tree} in the command is replaced by the tree path. Exit code 0 means the test passed.

Verdicts:
  proven          base fails, head passes: the test reproduces the bug and the fix clears it.
  not-reproduced  base passes: the test does not catch the bug.
  both-fail       base fails and head fails: the fix does not clear it, or the command is broken.
Only "proven" exits 0. Every run is written to build/automation-history/regress/ (one JSON per run
and an index.jsonl). Nothing is committed, pushed, merged or commented.
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import shlex
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TAIL = 4000
DEFAULT_TIMEOUT = 1800


def git(repo, *args, check=True):
    return subprocess.run(["git", "-C", str(repo), *args], capture_output=True, text=True, check=check)


def resolve(repo, ref):
    return git(repo, "rev-parse", "--verify", f"{ref}^{{commit}}").stdout.strip()


def split_command(command, windows=None):
    """Split the command into argv. On Windows, backslashes in paths are kept and outer quotes are removed."""
    windows = (os.name == "nt") if windows is None else windows
    if not windows:
        return shlex.split(command)
    parts = shlex.split(command, posix=False)
    return [p[1:-1] if len(p) >= 2 and p[0] == p[-1] == '"' else p for p in parts]


def _tail(text):
    return (text or "")[-TAIL:]


def run_in_tree(repo, sha, test_rel, test_source, command, timeout, work_root):
    """Run the command in a detached worktree of sha with the test file in place; always clean up."""
    tree = work_root / sha[:12]
    if tree.exists():
        git(repo, "worktree", "remove", "--force", str(tree), check=False)
        shutil.rmtree(tree, ignore_errors=True)
    git(repo, "worktree", "add", "--detach", str(tree), sha)
    try:
        target = tree / test_rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(test_source, encoding="utf-8")
        argv = [part.replace("{tree}", str(tree)) for part in split_command(command)]
        started = time.monotonic()
        try:
            proc = subprocess.run(argv, cwd=tree, capture_output=True, text=True, timeout=timeout)
            code, output = proc.returncode, (proc.stdout or "") + (proc.stderr or "")
        except subprocess.TimeoutExpired as exc:
            partial = exc.stdout.decode("utf-8", "replace") if isinstance(exc.stdout, bytes) else (exc.stdout or "")
            code, output = 124, partial + "\n[timeout]"
        except FileNotFoundError as exc:
            code, output = 127, f"[missing program] {exc}"
        return {"sha": sha, "exit_code": code, "seconds": round(time.monotonic() - started, 2),
                "output_tail": _tail(output)}
    finally:
        git(repo, "worktree", "remove", "--force", str(tree), check=False)
        shutil.rmtree(tree, ignore_errors=True)


def verdict_for(base_code, head_code):
    """base must fail (the test catches the bug) and head must pass (the fix clears it)."""
    if base_code == 0:
        return "not-reproduced"
    if head_code == 0:
        return "proven"
    return "both-fail"


def check(repo, test_rel, base_ref, head_ref, command, timeout=DEFAULT_TIMEOUT, history=None, stamp=None):
    repo = Path(repo)
    history = Path(history) if history else repo / "build" / "automation-history" / "regress"
    stamp = stamp or dt.datetime.now(dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    base_sha, head_sha = resolve(repo, base_ref), resolve(repo, head_ref)
    test_source = git(repo, "show", f"{head_sha}:{test_rel}").stdout
    work_root = repo / "build" / "regress"
    work_root.mkdir(parents=True, exist_ok=True)
    base = run_in_tree(repo, base_sha, test_rel, test_source, command, timeout, work_root)
    head = run_in_tree(repo, head_sha, test_rel, test_source, command, timeout, work_root)
    record = {
        "test": test_rel, "command": command, "stamp": stamp,
        "base": {"ref": base_ref, **base}, "head": {"ref": head_ref, **head},
        "verdict": verdict_for(base["exit_code"], head["exit_code"]),
    }
    history.mkdir(parents=True, exist_ok=True)
    name = test_rel.replace("/", "_")
    (history / f"{stamp}-{name}.json").write_text(json.dumps(record, indent=2, ensure_ascii=False) + "\n",
                                                  encoding="utf-8")
    with open(history / "index.jsonl", "a", encoding="utf-8") as fh:
        fh.write(json.dumps({"stamp": stamp, "test": test_rel, "verdict": record["verdict"],
                             "base": base_sha[:12], "head": head_sha[:12]}) + "\n")
    return record


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--test", required=True, help="test file path relative to the repo root")
    parser.add_argument("--base", required=True, help="ref where the bug exists")
    parser.add_argument("--head", required=True, help="ref with the fix; the test file is taken from here")
    parser.add_argument("--command", required=True, help="command run in each tree; {tree} = tree path")
    parser.add_argument("--timeout", type=int, default=DEFAULT_TIMEOUT)
    parser.add_argument("--repo", default=str(ROOT))
    args = parser.parse_args(argv)
    record = check(args.repo, args.test, args.base, args.head, args.command, args.timeout)
    print(json.dumps({"test": record["test"], "verdict": record["verdict"],
                      "base_exit": record["base"]["exit_code"], "head_exit": record["head"]["exit_code"]}))
    return 0 if record["verdict"] == "proven" else 1


if __name__ == "__main__":
    sys.exit(main())
