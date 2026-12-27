import os
import random
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bench_compare as bc


def noisy(center: float, spread: float, n: int, seed: int) -> list[float]:
    rng = random.Random(seed)
    return [center + rng.uniform(-spread, spread) for _ in range(n)]


class BenchCompareTests(unittest.TestCase):
    def test_same_distribution_is_no_difference(self):
        base = noisy(16.0, 1.0, 200, seed=1)
        new = noisy(16.0, 1.0, 200, seed=2)
        self.assertEqual(bc.compare(base, new).verdict, "no clear difference")

    def test_clear_slowdown_of_frame_time_is_reported(self):
        base = noisy(10.0, 0.3, 200, seed=3)
        new = noisy(11.0, 0.3, 200, seed=4)  # 10% slower frames
        result = bc.compare(base, new)
        self.assertEqual(result.verdict, "slower")
        self.assertGreater(result.ci_low_pct, 0)

    def test_clear_speedup_of_frame_time_is_reported(self):
        base = noisy(10.0, 0.3, 200, seed=5)
        new = noisy(9.0, 0.3, 200, seed=6)
        self.assertEqual(bc.compare(base, new).verdict, "faster")

    def test_higher_is_better_flips_the_verdict(self):
        base = noisy(100.0, 2.0, 200, seed=7)
        new = noisy(110.0, 2.0, 200, seed=8)  # FPS went up
        self.assertEqual(bc.compare(base, new, higher_is_better=True).verdict, "faster")
        self.assertEqual(bc.compare(base, new).verdict, "slower")

    def test_small_real_change_under_min_effect_is_not_reported(self):
        base = noisy(10.0, 0.05, 2000, seed=9)
        new = noisy(10.1, 0.05, 2000, seed=10)  # 1%, below the 2% default
        self.assertEqual(bc.compare(base, new).verdict, "no clear difference")

    def test_noise_too_large_for_the_change_is_not_reported(self):
        base = noisy(10.0, 5.0, 12, seed=11)
        new = noisy(10.4, 5.0, 12, seed=12)
        self.assertEqual(bc.compare(base, new).verdict, "no clear difference")

    def test_result_is_deterministic(self):
        base = noisy(10.0, 0.3, 100, seed=13)
        new = noisy(10.2, 0.3, 100, seed=14)
        self.assertEqual(bc.compare(base, new), bc.compare(base, new))

    def test_file_reading_skips_comments_and_blank_lines(self):
        with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False, encoding="utf-8") as fh:
            fh.write("# run 1\n\n10.0\n10.1\n9.9\n10.2\n10.0\n")
            path = fh.name
        try:
            self.assertEqual(bc.read_samples(path), [10.0, 10.1, 9.9, 10.2, 10.0])
        finally:
            os.unlink(path)

    def test_file_reading_rejects_garbage_and_short_runs(self):
        with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False, encoding="utf-8") as fh:
            fh.write("10.0\nabc\n")
            path = fh.name
        try:
            with self.assertRaisesRegex(ValueError, "not a number"):
                bc.read_samples(path)
        finally:
            os.unlink(path)
        with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False, encoding="utf-8") as fh:
            fh.write("1\n2\n3\n")
            path = fh.name
        try:
            with self.assertRaisesRegex(ValueError, "at least 5"):
                bc.read_samples(path)
        finally:
            os.unlink(path)

    def test_rejects_non_finite_and_zero_bootstrap_medians(self):
        with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False, encoding="utf-8") as fh:
            fh.write("10.0\n10.1\nnan\n10.2\n10.0\n")
            path = fh.name
        try:
            with self.assertRaisesRegex(ValueError, "non-finite"):
                bc.read_samples(path)
        finally:
            os.unlink(path)
        with self.assertRaisesRegex(ValueError, "zero base median"):
            bc.compare([0.0, 0.0, 10.0, 10.0, 10.0], [10.0, 10.0, 10.0, 10.0, 10.0])


if __name__ == "__main__":
    unittest.main()
