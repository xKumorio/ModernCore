#!/usr/bin/env python3
"""Noise-aware comparison of two benchmark runs.

Each input file holds one sample per line (a frame time in ms, or an FPS value). The tool compares
the medians and reports a bootstrap 95% confidence interval for the change. A change is reported
only when that interval excludes zero and the median moved by at least --min-effect percent, so
ordinary run-to-run noise is not read as a regression.

Usage:
    python tools/bench_compare.py base.txt new.txt
    python tools/bench_compare.py base.txt new.txt --higher-is-better --min-effect 2
"""

from __future__ import annotations

import argparse
import math
import random
import statistics
import sys
from dataclasses import dataclass

BOOTSTRAP_ROUNDS = 4000
SEED = 1234  # Fixed, so the same two files always give the same verdict.


@dataclass(frozen=True)
class Comparison:
    base_median: float
    new_median: float
    change_pct: float
    ci_low_pct: float
    ci_high_pct: float
    verdict: str


def read_samples(path: str) -> list[float]:
    values: list[float] = []
    with open(path, encoding="utf-8") as fh:
        for lineno, raw in enumerate(fh, 1):
            text = raw.strip()
            if not text or text.startswith("#"):
                continue
            try:
                val = float(text)
            except ValueError as exc:
                raise ValueError(f"{path}:{lineno}: not a number: {text!r}") from exc
            if not math.isfinite(val):
                raise ValueError(f"{path}:{lineno}: non-finite number: {text!r}")
            values.append(val)
    if len(values) < 5:
        raise ValueError(f"{path}: need at least 5 samples, found {len(values)}")
    return values


def compare(base: list[float], new: list[float], *, higher_is_better: bool = False,
            min_effect_pct: float = 2.0) -> Comparison:
    base_med = statistics.median(base)
    new_med = statistics.median(new)
    if base_med == 0:
        raise ValueError("base median is zero; the change is undefined")
    change = (new_med - base_med) / base_med * 100.0

    rng = random.Random(SEED)
    diffs = []
    for _ in range(BOOTSTRAP_ROUNDS):
        b = statistics.median(rng.choices(base, k=len(base)))
        n = statistics.median(rng.choices(new, k=len(new)))
        if b == 0:
            raise ValueError("bootstrap resample produced a zero base median; the change is undefined")
        diffs.append((n - b) / b * 100.0)
    diffs.sort()
    low = diffs[int(0.025 * BOOTSTRAP_ROUNDS)]
    high = diffs[int(0.975 * BOOTSTRAP_ROUNDS) - 1]

    significant = (low > 0 or high < 0) and abs(change) >= min_effect_pct
    if not significant:
        verdict = "no clear difference"
    else:
        # For frame times, a higher number is worse; for FPS, a higher number is better.
        went_up = change > 0
        better = went_up if higher_is_better else not went_up
        verdict = "faster" if better else "slower"
    return Comparison(base_med, new_med, change, low, high, verdict)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("base")
    parser.add_argument("new")
    parser.add_argument("--higher-is-better", action="store_true", help="for FPS-like values")
    parser.add_argument("--min-effect", type=float, default=2.0, help="smallest median change in percent")
    args = parser.parse_args(argv)
    try:
        result = compare(read_samples(args.base), read_samples(args.new),
                         higher_is_better=args.higher_is_better, min_effect_pct=args.min_effect)
    except ValueError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    print(f"base median {result.base_median:.3f}  new median {result.new_median:.3f}")
    print(f"change {result.change_pct:+.2f}%  95% CI [{result.ci_low_pct:+.2f}%, {result.ci_high_pct:+.2f}%]")
    print(f"verdict: {result.verdict}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
