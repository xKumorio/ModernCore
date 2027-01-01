# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Stage 5: keep benchmark samples per commit, gate the latest run, and draw the trend.

  record NAME FILE --commit SHA [--higher-is-better]   store one run (samples from FILE)
  gate   NAME [--min-effect 2]                          compare the last two runs with bench_compare
  chart  NAME                                           write trend.svg (median per run)

Runs are stored under build/automation-history/bench/NAME/ (git-ignored). The gate exits 1 only when
the latest run is clearly slower (or lower for --higher-is-better) than the run before it, by at least
--min-effect percent and outside the bootstrap 95% interval (see bench_compare.py). With fewer than
two runs it says so and exits 0. Exit 2 means bad input.

The numbers must come from the same scene, settings and machine. The tool cannot check that; the
Windows GPU bench (check.bat bench) is the source, and Linux runs are for tests only.
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import re
import statistics
import sys
from pathlib import Path
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

import bench_compare  # noqa: E402

DEFAULT_HISTORY = ROOT / "build" / "automation-history" / "bench"
NAME = re.compile(r"^[A-Za-z0-9_.-]{1,64}$")


def _dir(history, name):
    if not NAME.match(name):
        raise ValueError(f"bad benchmark name {name!r}: use letters, digits, '.', '_' or '-'")
    return Path(history) / name


def entries(history, name):
    """All stored runs of one benchmark, oldest first."""
    folder = _dir(history, name)
    runs = []
    if folder.is_dir():
        for path in folder.glob("*.json"):
            runs.append(json.loads(path.read_text(encoding="utf-8")))
    return sorted(runs, key=lambda r: (r["stamp"], r["commit"]))


def record(history, name, samples_file, commit, higher_is_better=False, stamp=None):
    samples = bench_compare.read_samples(str(samples_file))
    stamp = stamp or dt.datetime.now(dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    entry = {"name": name, "commit": commit, "stamp": stamp, "higher_is_better": higher_is_better,
             "samples": samples, "median": statistics.median(samples)}
    folder = _dir(history, name)
    folder.mkdir(parents=True, exist_ok=True)
    short = re.sub(r"[^0-9A-Za-z]", "", commit)[:12] or "nocommit"
    (folder / f"{stamp}-{short}.json").write_text(json.dumps(entry, indent=2) + "\n", encoding="utf-8")
    return entry


def gate(history, name, min_effect=2.0):
    runs = entries(history, name)
    if len(runs) < 2:
        return {"verdict": "no baseline", "failed": False, "runs": len(runs)}
    base, new = runs[-2], runs[-1]
    if base["higher_is_better"] != new["higher_is_better"]:
        raise ValueError("the last two runs disagree on --higher-is-better")
    result = bench_compare.compare(base["samples"], new["samples"],
                                   higher_is_better=new["higher_is_better"], min_effect_pct=min_effect)
    worse = result.verdict == "slower"
    return {"verdict": result.verdict, "failed": worse, "runs": len(runs),
            "base": {"commit": base["commit"], "median": result.base_median},
            "new": {"commit": new["commit"], "median": result.new_median},
            "change_pct": round(result.change_pct, 2),
            "ci_pct": [round(result.ci_low_pct, 2), round(result.ci_high_pct, 2)]}


def chart(history, name, width=640, height=240):
    runs = entries(history, name)
    if not runs:
        raise ValueError(f"no runs recorded for {name!r}")
    values = [r["median"] for r in runs]
    low, high = min(values), max(values)
    span = (high - low) or 1.0
    pad, step = 40, (width - 80) / max(1, len(runs) - 1)
    points = []
    for i, value in enumerate(values):
        x = pad + i * step if len(runs) > 1 else width / 2
        y = height - 30 - (value - low) / span * (height - 60)
        points.append((x, y, value, runs[i]["commit"][:7]))
    line = " ".join(f"{x:.1f},{y:.1f}" for x, y, _, _ in points)
    labels = "".join(
        f'<text x="{x:.1f}" y="{height - 10}" font-size="11" text-anchor="middle">{escape(c)}</text>'
        f'<text x="{x:.1f}" y="{y - 8:.1f}" font-size="11" text-anchor="middle">{v:.2f}</text>'
        for x, y, v, c in points)
    svg = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
           f'viewBox="0 0 {width} {height}">'
           f'<rect width="100%" height="100%" fill="white"/>'
           f'<text x="10" y="18" font-size="13">{escape(name)} median per run</text>'
           f'<polyline points="{line}" fill="none" stroke="#2563eb" stroke-width="2"/>'
           + "".join(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="3" fill="#2563eb"/>' for x, y, _, _ in points)
           + labels + "</svg>\n")
    path = _dir(history, name) / "trend.svg"
    path.write_text(svg, encoding="utf-8")
    return path


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--history", type=Path, default=DEFAULT_HISTORY)
    sub = parser.add_subparsers(dest="cmd", required=True)
    rec = sub.add_parser("record")
    rec.add_argument("name")
    rec.add_argument("file", type=Path)
    rec.add_argument("--commit", required=True)
    rec.add_argument("--higher-is-better", action="store_true")
    g = sub.add_parser("gate")
    g.add_argument("name")
    g.add_argument("--min-effect", type=float, default=2.0)
    ch = sub.add_parser("chart")
    ch.add_argument("name")
    args = parser.parse_args(argv)
    try:
        if args.cmd == "record":
            entry = record(args.history, args.name, args.file, args.commit, args.higher_is_better)
            print(json.dumps({"name": entry["name"], "commit": entry["commit"], "median": entry["median"]}))
            return 0
        if args.cmd == "gate":
            result = gate(args.history, args.name, args.min_effect)
            print(json.dumps(result, indent=2))
            return 1 if result["failed"] else 0
        print(chart(args.history, args.name))
        return 0
    except (ValueError, OSError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
