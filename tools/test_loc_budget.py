# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
"""Enforces the release LOC gate while the branch is still a PR.

The 1500-LOC ceiling lives in two places - Gate 1 of tools/check_pipeline.ps1 and the "Check src/ file size
limit" step of .github/workflows/release.yml - and it is only evaluated in full when a release tag is pushed.
src/gfx/d3d9_bridge.cpp sits one line under it, so a two-line patch to the bridge turns into a failed release
build hours later instead of a failed PR now. These checks run in the same `unittest discover -s tools` step
every PR already goes through.
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
RELEASE = ROOT / ".github" / "workflows" / "release.yml"
CHECK = ROOT / "tools" / "check_pipeline.ps1"
WARN_HEADROOM = 25


def release_limit():
    text = RELEASE.read_text(encoding="utf-8")
    m = re.search(r"\$limit\s*=\s*(\d+)", text)
    if not m:
        raise AssertionError("release.yml no longer sets $limit for the src/ LOC gate")
    return int(m.group(1))


def pipeline_limit():
    text = CHECK.read_text(encoding="utf-8")
    m = re.search(r"\$LocLimit\s*=\s*(\d+)", text)
    if not m:
        raise AssertionError("check_pipeline.ps1 no longer sets $LocLimit for Gate 1")
    return int(m.group(1))


def src_sizes():
    """Same rule as release.yml: every file under src/, any extension, counted with Get-Content semantics."""
    sizes = {}
    for path in sorted(SRC.rglob("*")):
        if path.is_file():
            sizes[path.relative_to(ROOT).as_posix()] = len(path.read_text(encoding="utf-8", errors="replace").splitlines())
    return sizes


class TestLocBudget(unittest.TestCase):

    def test_the_two_gates_use_the_same_limit(self):
        self.assertEqual(release_limit(), pipeline_limit(),
                         "Gate 1 and the release workflow disagree about the LOC ceiling")

    def test_no_file_in_src_exceeds_the_limit(self):
        limit = release_limit()
        over = {name: n for name, n in src_sizes().items() if n > limit}
        self.assertEqual(over, {}, f"files over the {limit}-LOC release gate: {over}")

    def test_headroom_report(self):
        limit = release_limit()
        near = {name: n for name, n in src_sizes().items() if limit - WARN_HEADROOM < n <= limit}
        if near:
            detail = "\n".join(f"  {name}: {n} lines, {limit - n} left" for name, n in
                               sorted(near.items(), key=lambda kv: -kv[1]))
            print(f"\n[loc-budget] within {WARN_HEADROOM} lines of the {limit}-LOC gate:\n{detail}")
        self.assertTrue(True)  # informational: a refactor decision, not a test failure


if __name__ == "__main__":
    unittest.main()
