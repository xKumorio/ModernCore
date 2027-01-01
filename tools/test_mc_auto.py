"""Tests for tools/mc_auto.py: step planning, verdicts and the kept history. No real gate is run."""
import json
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import mc_auto


class PlanTests(unittest.TestCase):
    def test_quick_profile_on_linux_runs_python_gates_and_skips_windows(self):
        steps = mc_auto.plan("quick", windows=False)
        names = [s.name for s in steps]
        self.assertEqual(names, ["loc-limit", "readme-sync", "python-tools", "static-analysis", "check-fast"])
        self.assertTrue(all(s.command for s in steps[:4]))
        self.assertEqual(steps[4].status, mc_auto.SKIPPED)
        self.assertIn("Windows", steps[4].reason)

    def test_full_profile_on_windows_runs_every_gate_in_order(self):
        with mock.patch.object(Path, "exists", return_value=True):
            steps = mc_auto.plan("full", windows=True)
        names = [s.name for s in steps]
        self.assertEqual(names[-4:], ["check-fast", "check-analyze", "static-msvc", "check-full"])
        self.assertIn("python-visual-audit", names)
        gate = steps[-1].command
        self.assertEqual(gate[:4], ["cmd.exe", "/d", "/c", str(mc_auto.ROOT / "check.bat")])
        self.assertEqual(len(gate), 4, "the full gate takes no mode argument")
        msvc = steps[-2]
        self.assertEqual(msvc.needs, str(mc_auto.ROOT / "build" / "static_analysis.log"))
        self.assertIn("--msvc-log", msvc.command)

    def test_msvc_step_is_skipped_at_run_time_when_its_log_is_missing(self):
        step = mc_auto.Step("static-msvc", command=["python-fake"], needs="no/such/file.log",
                            reason="no build/static_analysis.log")
        with mock.patch.object(mc_auto, "run_command") as run:
            mc_auto.execute([step], timeout=5)
        run.assert_not_called()
        self.assertEqual(step.status, mc_auto.SKIPPED)
        self.assertIn("missing", step.reason)

    def test_static_analysis_runs_with_the_base_ref_and_a_history_file(self):
        steps = mc_auto.plan("quick", windows=False, stamp="20260101T000000Z")
        static = next(s for s in steps if s.name == "static-analysis")
        self.assertIn("origin/main", static.command)
        self.assertTrue(static.command[-1].endswith("static-20260101T000000Z.json"))

    def test_missing_check_bat_is_reported_not_passed(self):
        with mock.patch.object(Path, "exists", return_value=False):
            steps = mc_auto.plan("quick", windows=True)
        self.assertEqual(steps[-1].status, mc_auto.SKIPPED)
        self.assertEqual(steps[-1].reason, "check.bat not found")


class VerdictTests(unittest.TestCase):
    def step(self, status, code=None):
        return mc_auto.Step("x", status=status, exit_code=code)

    def test_all_passed(self):
        self.assertEqual(mc_auto.verdict([self.step(mc_auto.PASSED, 0)], False), (mc_auto.PASSED, 0))

    def test_any_failure_fails_even_with_passes(self):
        steps = [self.step(mc_auto.PASSED, 0), self.step(mc_auto.FAILED, 1)]
        self.assertEqual(mc_auto.verdict(steps, False), (mc_auto.FAILED, 1))

    def test_skipped_is_allowed_unless_required(self):
        steps = [self.step(mc_auto.PASSED, 0), self.step(mc_auto.SKIPPED)]
        self.assertEqual(mc_auto.verdict(steps, False), (mc_auto.PASSED, 0))
        self.assertEqual(mc_auto.verdict(steps, True), ("incomplete", 1))

    def test_nothing_ran_is_never_a_pass(self):
        self.assertEqual(mc_auto.verdict([self.step(mc_auto.SKIPPED)], False), ("incomplete", 1))


class ExecutionTests(unittest.TestCase):
    def test_passing_and_failing_commands_get_their_exit_code(self):
        ok = mc_auto.Step("ok", command=["python-fake"])
        bad = mc_auto.Step("bad", command=["python-fake"])
        with mock.patch.object(mc_auto, "run_command", side_effect=[(0, "fine", 0.1), (3, "broke", 0.2)]):
            mc_auto.execute([ok, bad], timeout=10)
        self.assertEqual((ok.status, ok.exit_code, ok.output), (mc_auto.PASSED, 0, "fine"))
        self.assertEqual((bad.status, bad.exit_code), (mc_auto.FAILED, 3))

    def test_timeout_is_a_failure(self):
        step = mc_auto.Step("slow", command=["python-fake"])
        with mock.patch.object(mc_auto, "run_command", return_value=(mc_auto.TIMEOUT_EXIT, "[TIMEOUT]", 9.0)):
            mc_auto.execute([step], timeout=1)
        self.assertEqual(step.status, mc_auto.FAILED)
        self.assertEqual(step.exit_code, mc_auto.TIMEOUT_EXIT)

    def test_missing_program_is_a_failure_with_message(self):
        code, out, _ = mc_auto.run_command(["definitely-not-a-real-program-xyz"], timeout=5)
        self.assertEqual(code, 127)
        self.assertIn("EXECUTION ERROR", out)

    def test_output_is_kept_as_a_tail(self):
        step = mc_auto.Step("long", command=["python-fake"])
        with mock.patch.object(mc_auto, "run_command", return_value=(0, "x" * 20000, 0.1)):
            mc_auto.execute([step], timeout=5)
        self.assertEqual(len(step.output), mc_auto.OUTPUT_TAIL)


class HistoryTests(unittest.TestCase):
    def test_run_keeps_a_record_and_an_index_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            history = Path(tmp)
            state = {"branch": "main", "commit": "abcdef1234", "dirty": True, "dirty_paths": [" M x.cpp"]}
            with mock.patch.object(mc_auto, "HISTORY", history), \
                 mock.patch.object(mc_auto, "repo_state", return_value=state), \
                 mock.patch.object(mc_auto, "run_command", return_value=(0, "ok", 0.1)):
                code = mc_auto.run("quick", require_all=False, timeout=5, windows=False)
            self.assertEqual(code, 0)
            files = sorted(p.name for p in history.glob("*.json"))
            self.assertEqual(len(files), 1)
            self.assertTrue(files[0].endswith("-abcdef1.json"))
            record = json.loads((history / files[0]).read_text(encoding="utf-8"))
            self.assertEqual(record["repo"]["commit"], "abcdef1234")
            self.assertTrue(record["repo"]["dirty"], "a dirty tree must stay visible in the record")
            self.assertEqual(record["counts"][mc_auto.SKIPPED], 1)
            line = json.loads((history / "index.jsonl").read_text(encoding="utf-8").splitlines()[0])
            self.assertEqual((line["verdict"], line["dirty"]), (mc_auto.PASSED, True))

    def test_failed_run_returns_one_and_is_still_recorded(self):
        with tempfile.TemporaryDirectory() as tmp:
            history = Path(tmp)
            with mock.patch.object(mc_auto, "HISTORY", history), \
                 mock.patch.object(mc_auto, "repo_state", return_value={"branch": "x", "commit": None, "dirty": False, "dirty_paths": []}), \
                 mock.patch.object(mc_auto, "run_command", return_value=(1, "LOC over limit", 0.1)):
                code = mc_auto.run("quick", require_all=False, timeout=5, windows=False)
            self.assertEqual(code, 1)
            self.assertEqual(len(list(history.glob("*.json"))), 1)

    def test_record_holds_no_environment_variables(self):
        with tempfile.TemporaryDirectory() as tmp:
            history = Path(tmp)
            with mock.patch.object(mc_auto, "HISTORY", history), \
                 mock.patch.object(mc_auto, "repo_state", return_value={"branch": "x", "commit": "1", "dirty": False, "dirty_paths": []}), \
                 mock.patch.object(mc_auto, "run_command", return_value=(0, "ok", 0.1)), \
                 mock.patch.dict("os.environ", {"GH_TOKEN": "ghp_should_not_appear"}):
                mc_auto.run("quick", require_all=False, timeout=5, windows=False)
            text = next(history.glob("*.json")).read_text(encoding="utf-8")
            self.assertNotIn("ghp_should_not_appear", text)
            self.assertNotIn("GH_TOKEN", text)


class StatusTests(unittest.TestCase):
    def test_status_lists_the_last_runs(self):
        with tempfile.TemporaryDirectory() as tmp:
            history = Path(tmp)
            (history / "index.jsonl").write_text(json.dumps({
                "started_utc": "2026-12-23T10:00:00Z", "profile": "quick", "commit": "abcdef1",
                "dirty": False, "verdict": "passed", "file": "a.json"}) + "\n", encoding="utf-8")
            with mock.patch.object(mc_auto, "HISTORY", history), mock.patch("builtins.print") as printed:
                self.assertEqual(mc_auto.status(10), 0)
            self.assertIn("passed", printed.call_args[0][0])


if __name__ == "__main__":
    unittest.main()
