# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
import json
import random
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import bench_history  # noqa: E402


def samples(center, spread=0.5, n=60, seed=1):
    rng = random.Random(seed)
    return [round(center + rng.uniform(-spread, spread), 3) for _ in range(n)]


class BenchHistoryTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.hist = self.root / "hist"

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, name, values):
        path = self.root / name
        path.write_text("\n".join(str(v) for v in values) + "\n", encoding="utf-8")
        return path

    def rec(self, stamp, commit, values, higher=False):
        path = self.write(f"{stamp}.txt", values)
        return bench_history.record(self.hist, "scene", path, commit, higher, stamp=stamp)

    def test_slower_frame_time_fails_the_gate(self):
        self.rec("20260101T000000Z", "aaaaaaa1", samples(10.0, seed=1))
        self.rec("20260102T000000Z", "bbbbbbb2", samples(12.0, seed=2))
        result = bench_history.gate(self.hist, "scene")
        self.assertEqual(result["verdict"], "slower")
        self.assertTrue(result["failed"])

    def test_same_speed_passes_the_gate(self):
        self.rec("20260101T000000Z", "aaaaaaa1", samples(10.0, seed=1))
        self.rec("20260102T000000Z", "bbbbbbb2", samples(10.0, seed=3))
        self.assertFalse(bench_history.gate(self.hist, "scene")["failed"])

    def test_higher_fps_is_faster_not_a_failure(self):
        self.rec("20260101T000000Z", "aaaaaaa1", samples(400.0, seed=1), higher=True)
        self.rec("20260102T000000Z", "bbbbbbb2", samples(500.0, seed=2), higher=True)
        result = bench_history.gate(self.hist, "scene")
        self.assertEqual(result["verdict"], "faster")
        self.assertFalse(result["failed"])

    def test_lower_fps_fails_when_higher_is_better(self):
        self.rec("20260101T000000Z", "aaaaaaa1", samples(500.0, seed=1), higher=True)
        self.rec("20260102T000000Z", "bbbbbbb2", samples(400.0, seed=2), higher=True)
        self.assertTrue(bench_history.gate(self.hist, "scene")["failed"])

    def test_one_run_has_no_baseline(self):
        self.rec("20260101T000000Z", "aaaaaaa1", samples(10.0))
        result = bench_history.gate(self.hist, "scene")
        self.assertEqual(result["verdict"], "no baseline")
        self.assertFalse(result["failed"])

    def test_direction_change_between_runs_is_refused(self):
        self.rec("20260101T000000Z", "aaaaaaa1", samples(10.0), higher=False)
        self.rec("20260102T000000Z", "bbbbbbb2", samples(10.0), higher=True)
        with self.assertRaises(ValueError):
            bench_history.gate(self.hist, "scene")

    def test_too_few_samples_is_an_error_not_a_pass(self):
        path = self.write("short.txt", [1.0, 2.0])
        with self.assertRaises(ValueError):
            bench_history.record(self.hist, "scene", path, "aaaaaaa1")

    def test_bad_name_is_refused(self):
        with self.assertRaises(ValueError):
            bench_history.entries(self.hist, "../etc")

    def test_chart_is_valid_svg_with_one_point_per_run(self):
        self.rec("20260101T000000Z", "aaaaaaa1", samples(10.0, seed=1))
        self.rec("20260102T000000Z", "bbbbbbb2", samples(11.0, seed=2))
        self.rec("20260103T000000Z", "ccccccc3", samples(9.0, seed=3))
        path = bench_history.chart(self.hist, "scene")
        root = ET.fromstring(path.read_text(encoding="utf-8"))
        ns = "{http://www.w3.org/2000/svg}"
        self.assertEqual(len(root.findall(f"{ns}circle")), 3)

    def test_cli_gate_exit_codes(self):
        self.rec("20260101T000000Z", "aaaaaaa1", samples(10.0, seed=1))
        self.rec("20260102T000000Z", "bbbbbbb2", samples(12.0, seed=2))
        self.assertEqual(bench_history.main(["--history", str(self.hist), "gate", "scene"]), 1)
        self.assertEqual(bench_history.main(["--history", str(self.hist), "gate", "missing"]), 0)


if __name__ == "__main__":
    unittest.main()
