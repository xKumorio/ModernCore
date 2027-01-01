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
| `python-visual-audit` | `unittest discover -s tools/visual_audit` (needs NumPy) | any OS | full |
| `check-fast` | `check.bat fast` | Windows + MSVC | quick, full |
| `check-analyze` | `check.bat analyze` | Windows + MSVC | full |
| `check-full` | `check.bat` (includes the hardware benchmark) | Windows + GPU | full |

Verdicts:
- `passed` - every step that ran passed and nothing failed.
- `failed` - at least one step exited non-zero or timed out (exit code 124). Exit code 1.
- `incomplete` - nothing ran, or `--require-all` and some step was skipped. Exit code 1.

A skipped step is never shown as passed.

### History

Each run writes two things under `build/automation-history/` (ignored by git):
- `<UTC time>-<commit>.json` - the full record: repository state (branch, commit, dirty flag and
  the changed paths), platform, Python version, each step with its command, exit code, duration and
  the last 4000 characters of output, counts and the verdict.
- `index.jsonl` - one line per run, read by `python tools\mc_auto.py status`.

The record never holds environment variables. Tokens are not read by this tool.

## What it does not do

- It does not edit sources, tests or baselines.
- It does not commit, push, tag, merge, publish a release or comment on GitHub.
- It does not run unknown executables.

## Tests

```bat
python -m unittest discover -s tools -p "test_mc_auto.py" -v
```

The tests replace the real commands with fakes. They cover step planning per OS and profile, the
verdict rules, timeouts and missing programs, the history record (including that a dirty tree stays
visible and that no environment variable is stored), and `status`.

## Adding a step

Add a `Step` with an existing script to `plan()` in `tools/mc_auto.py`, then add a test for the
new step's position in the plan and for its skip reason. Do not copy logic from another tool:
call it.
