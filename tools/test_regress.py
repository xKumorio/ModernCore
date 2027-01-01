# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Stage 4 tests: a throwaway git repo with an artificial bug on a branch, not on main."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import regress  # noqa: E402

CHECK = '''import pathlib, sys
value = pathlib.Path(sys.argv[1]).read_text().strip() if len(sys.argv) > 1 else ""
'''
TEST = '''import pathlib, sys
ok = pathlib.Path("src/value.txt").read_text().strip() == "2"
sys.exit(0 if ok else 1)
'''


def git(repo, *args):
    return subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True, text=True).stdout


class RegressTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self.tmp.name) / "repo"
        self.repo.mkdir()
        git(self.repo, "init", "-q", "-b", "main")
        git(self.repo, "config", "user.email", "t@t")
        git(self.repo, "config", "user.name", "t")
        (self.repo / "src").mkdir()
        (self.repo / "src" / "value.txt").write_text("1\n")
        git(self.repo, "add", "-A")
        git(self.repo, "commit", "-qm", "bug: value is 1")
        git(self.repo, "checkout", "-q", "-b", "fixture-bug")
        (self.repo / "src" / "value.txt").write_text("2\n")
        git(self.repo, "commit", "-qam", "fix: value is 2")
        git(self.repo, "checkout", "-q", "main")
        # The test lives only on the fix branch, like a regression test added with its fix.
        git(self.repo, "checkout", "-q", "fixture-bug")
        (self.repo / "tests").mkdir()
        (self.repo / "tests" / "check_value.py").write_text(TEST)
        git(self.repo, "add", "-A")
        git(self.repo, "commit", "-qm", "test: value must be 2")
        git(self.repo, "checkout", "-q", "main")
        self.history = Path(self.tmp.name) / "history"
        self.command = f'"{sys.executable}" "{{tree}}/tests/check_value.py"'

    def tearDown(self):
        self.tmp.cleanup()

    def check(self, base="main", head="fixture-bug"):
        return regress.check(self.repo, "tests/check_value.py", base, head, self.command,
                             timeout=60, history=self.history, stamp="20260101T000000Z")

    def test_bug_on_base_fixed_on_head_is_proven(self):
        record = self.check()
        self.assertEqual(record["verdict"], "proven")
        self.assertEqual((record["base"]["exit_code"], record["head"]["exit_code"]), (1, 0))

    def test_test_that_passes_on_base_is_not_reproduced(self):
        record = self.check(base="fixture-bug", head="fixture-bug")
        self.assertEqual(record["verdict"], "not-reproduced")

    def test_command_that_fails_everywhere_is_both_fail(self):
        self.command = f'"{sys.executable}" -c "import sys; sys.exit(3)"'
        self.assertEqual(self.check()["verdict"], "both-fail")

    def test_missing_program_is_reported_not_crashing(self):
        self.command = "definitely-not-a-real-program-xyz {tree}"
        record = self.check()
        self.assertEqual(record["base"]["exit_code"], 127)
        self.assertEqual(record["verdict"], "both-fail")

    def test_history_is_written_and_indexed(self):
        self.check()
        files = list(self.history.glob("20260101T000000Z-*.json"))
        self.assertEqual(len(files), 1)
        saved = json.loads(files[0].read_text(encoding="utf-8"))
        self.assertEqual(saved["verdict"], "proven")
        lines = (self.history / "index.jsonl").read_text(encoding="utf-8").splitlines()
        self.assertEqual(json.loads(lines[-1])["verdict"], "proven")

    def test_main_checkout_is_not_changed(self):
        before = git(self.repo, "rev-parse", "HEAD").strip()
        self.check()
        self.assertEqual(git(self.repo, "rev-parse", "HEAD").strip(), before)
        self.assertEqual(git(self.repo, "status", "--porcelain").strip(), "")
        self.assertEqual(len(git(self.repo, "worktree", "list").splitlines()), 1, "only the main worktree remains")

    def test_windows_command_keeps_backslashes_and_drops_quotes(self):
        argv = regress.split_command('"C:\\Program Files\\Python\\python.exe" "{tree}\\tests\\check.py"',
                                     windows=True)
        self.assertEqual(argv, ["C:\\Program Files\\Python\\python.exe", "{tree}\\tests\\check.py"])

    def test_posix_command_is_split_as_shell_words(self):
        self.assertEqual(regress.split_command("python3 '{tree}/a b.py'", windows=False),
                         ["python3", "{tree}/a b.py"])

    def test_cli_exit_codes(self):
        common = ["--test", "tests/check_value.py", "--command", self.command,
                  "--repo", str(self.repo), "--timeout", "60"]
        self.assertEqual(regress.main(["--base", "main", "--head", "fixture-bug", *common]), 0)
        self.assertEqual(regress.main(["--base", "fixture-bug", "--head", "fixture-bug", *common]), 1)

if __name__ == "__main__":
    unittest.main()
