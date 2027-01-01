# Automation

One entry point runs the checks the repository already has and keeps a record of each run.
It does not replace `check.bat`, `build.bat`, `ci.yml` or `release.yml`: it calls them.

## Quick start

```bat
python tools\mc_auto.py run                  :: quick profile, any OS
python tools\mc_auto.py run --profile full   :: adds check.bat fast, analyze and the full gate (Windows)
python tools\mc_auto.py run --require-all    :: a skipped step counts as a failure
python tools\mc_auto.py status               :: last runs
```

On Linux or macOS the same commands work; the Windows gates are reported as `SKIPPED` with a reason.

## Tools

### `tools/mc_auto.py` - orchestrator (stage 1)

Runs the steps of a profile in order and writes the result.

| Step | Command it calls | Runs on | Profile |
|---|---|---|---|
| `loc-limit` | `tools/audit_repo.py --limit 1500` | any OS | quick, full |
| `readme-sync` | `tools/update_readme.py --check` | any OS | quick, full |
| `python-tools` | `unittest discover -s tools` | any OS | quick, full |
| `static-analysis` | `tools/mc_static.py --base origin/main` (reads `src/`) | any OS | quick, full |
| `python-visual-audit` | `unittest discover -s tools/visual_audit` (needs NumPy) | any OS | full |
| `check-fast` | `check.bat fast` | Windows + MSVC | quick, full |
| `check-analyze` | `check.bat analyze` | Windows + MSVC | full |
| `static-msvc` | `tools/mc_static.py --msvc-log build/static_analysis.log` | any OS (skipped if the log is missing) | full |
| `check-full` | `check.bat` (includes the hardware benchmark) | Windows + GPU | full |

Verdicts:
- `passed` - every step that ran passed and nothing failed.
- `failed` - at least one step exited non-zero or timed out (exit code 124). Exit code 1.
- `incomplete` - nothing ran, or `--require-all` and some step was skipped. Exit code 1.

A skipped step is never shown as passed.

### `tools/mc_static.py` - static checks without MSVC (stage 2)

Reads `src/`, `tests/` and `tools/` and never writes to them. Rules:

Hard (fail the step when they are new compared with the base, default `origin/main`):
- `loc-limit`: a file over 1500 lines.
- `include-cycle`: a cycle between `src/` headers.
- `layer-include`: an include that goes against the layer order of the `src/` folders.
- `core-dx-include`: DirectX headers in `core/`.
- `dx-include`: `d3d11` or `dxgi` headers in `input/` and `sim/`.
- `device-token`: device-object tokens in `input/` and `sim/`.
  (`d3d9.h` is allowed there on purpose.)
- `retained-present-or-window`: `Present` calls or window creation in `retained/`.

Advisory (reported, never fails): counts such as `std_shared_ptr` in `src/`.

MSVC (`--msvc-log`): codes C6011, C6385 and C6387 fail only in files changed against the base.
It reads `build/static_analysis.log`, which `check.bat analyze` writes. It does not run `cl` itself.

Each run writes a JSON report to `build/automation-history/` (`static-<stamp>.json`, and
`msvc-<stamp>.json` when the log is read). Baselines are not touched.

Run: `python tools\mc_static.py --base origin/main`. Exit code 1 when a hard rule fails.

### `tools/mc_diagnose.py` - diagnosis from a log (stage 3)

Reads one forensic log and lists what it states (`confirmed`) apart from what it only suggests
(`hypothesis`). It reuses `inspect_report.py` (refused hooks, co-loaded modules) and
`crash_symbols.py` (a crash address to the nearest name in `src/core/gta_addrs.h`), and lists the
`tests/*.cpp` files that mention each finding's keyword.

Kinds: `crash` (confirmed only within 0x2000 of a known name), `local-proxy` (a `d3d9.dll`-style
file in the game folder that the engine bypassed), `hook-refused` (always a fact; the cause is not
claimed), `co-loaded` (always a hypothesis).

Verdict: `confirmed` when a crash or local-proxy fact is present, `hypothesis` when there are only
refusals or suspects, `none` otherwise. A cause for an FPS drop still needs a measurement.

It writes nothing to GitHub and `"publish"` is always `false`. Run:
`python tools\mc_diagnose.py <log> [--json build\automation-history\diagnose.json]`.

Tests: `python -m unittest discover -s tools -p "test_mc_diagnose.py" -v`.

Tests for stages 4-6: `test_regress.py`, `test_bench_history.py`, `test_gh_sweep.py` (same pattern). One test reads
`uploads/ModernCore-21.log` when it is present (issue #463 case); it is skipped otherwise.

### `tools/regress.py` - regression proof (stage 4)

For one test file: checks out the base ref and the head ref in detached worktrees under
`build/regress/` (the main checkout is not touched), copies the test from head into both, runs the
command in each (`{tree}` is the tree path), and gives a verdict:
- `proven` - base fails, head passes (exit 0 only for this);
- `not-reproduced` - base passes, so the test does not catch the bug;
- `both-fail` - the fix does not clear it, or the command is broken.

Run: `python tools\regress.py --test tests\x.cpp --base <bug ref> --head <fix ref> --command "<cmd with {tree}>"`.
Every run is saved under `build/automation-history/regress/`. Its test uses a throwaway repository
with an artificial bug on a separate branch, never `main`. The real C++ tests need the Windows build.

### `tools/bench_history.py` - benchmark history and gate (stage 5)

- `record NAME FILE --commit SHA [--higher-is-better]` stores one run (one sample per line) under
  `build/automation-history/bench/NAME/`.
- `gate NAME [--min-effect 2]` compares the last two runs with `bench_compare.py`. Exit 1 only when the
  latest run is clearly slower (lower for FPS). Fewer than two runs: "no baseline", exit 0.
- `chart NAME` writes `trend.svg` (median per run).

Numbers must come from the same scene, settings and machine; the tool cannot check that. The real
source is the Windows GPU bench. Linux runs only exercise the tests with synthetic samples.

### `tools/gh_sweep.py` - read-only GitHub sweep (stage 6)

Lists open issues (no comment, with a log or attachment, new or changed since the last sweep) and
open and finished pull requests. It sends GET requests only and posts nothing. The token comes from
the `GITHUB_TOKEN` environment variable and is never written to a file. Output: Markdown and JSON in
`build/automation-history/sweep/`, and `last.json` for the next comparison.

Limits: "no comment" means the comment counter is zero; comment bodies are not read.

### History

Each run writes two things under `build/automation-history/` (ignored by git):
- `<UTC time>-<commit>.json` - the full record: repository state (branch, commit, dirty flag and
  the changed paths), platform, Python version, each step with its command, exit code, duration and
  the last 4000 characters of output, counts and the verdict.
- `index.jsonl` - one line per run, read by `python tools\mc_auto.py status`.

The record never holds environment variables. Tokens are not read by this tool.

## CI: `.github/workflows/automation.yml` (stage 7)

- On a pull request to `main` that touches `tools/`, `docs/automation.md`, `src/` or `tests/`: unit tests of
  all automation tools, `mc_static.py --base origin/main`, and `mc_auto.py run --profile quick`. Ubuntu, read-only
  token. It does not replace `ci.yml` (Windows build, tests, benchmark).
- Manual (`workflow_dispatch`): the same, plus `gh_sweep.py`; its report is kept as the `sweep-report` artifact
  for 14 days. The default `GITHUB_TOKEN` with read-only permissions is the only token used.

## What it does not do

- It does not edit sources, tests or baselines.
- It does not commit, push, tag, merge, publish a release or comment on GitHub.
- It does not run unknown executables.

## Tests

```bat
python -m unittest discover -s tools -p "test_mc_auto.py" -v
python -m unittest discover -s tools -p "test_mc_static.py" -v
```

The tests replace the real commands with fakes. They cover step planning per OS and profile, the
verdict rules, timeouts and missing programs, the history record (including that a dirty tree stays
visible and that no environment variable is stored), and `status`.

## Adding a step

Add a `Step` with an existing script to `plan()` in `tools/mc_auto.py`, then add a test for the
new step's position in the plan and for its skip reason. Do not copy logic from another tool:
call it.
