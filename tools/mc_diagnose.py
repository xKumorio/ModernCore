# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Stage 3: separate what a report proves from what it only suggests, and link a regression test.

Input is one forensic log (the same text tools/inspect_report.py reads). Every finding has
  level "confirmed"  - the log states it directly (a crash address, a refused hook, a local proxy DLL);
  level "hypothesis" - an inference (a name that is far from the address, a co-loaded module that
                        may be the cause of a refused hook).
The verdict is "confirmed" when a confirmed crash or local-proxy finding is present (a fact the log
states, not a proven root cause of a slowdown), "hypothesis" when there are only confirmed refusals or
suspects, "none" otherwise. A cause for an FPS drop still needs the measurement the author did. Each finding lists the tests/ files that mention its keyword, so a
fix can be checked against an existing regression test. Nothing is posted or written to a baseline;
the JSON goes to build/automation-history/ only when asked.
"""

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

import crash_symbols  # noqa: E402
import inspect_report  # noqa: E402
from triage_rules import CRASH_ADDRESS  # noqa: E402

LOCAL_PROXY = re.compile(r"Local (\S+\.dll) detected on disk")
CO_LOADED = re.compile(r"Env: ([^\r\n]+?) co-loaded \(([^)\r\n]*)\)")
TESTS = ROOT / "tests"


def _line(text, needle):
    for line in text.splitlines():
        if needle in line:
            return line.strip()[:240]
    return needle


_TEST_TEXT = None


def _test_sources():
    global _TEST_TEXT
    if _TEST_TEXT is None:
        _TEST_TEXT = {}
        if TESTS.is_dir():
            for path in sorted(TESTS.glob("*.cpp")):
                _TEST_TEXT[path.name] = path.read_text(encoding="utf-8", errors="replace")
    return _TEST_TEXT


def test_links(keywords):
    """Test files under tests/ that mention a keyword (exact text), so a fix can be checked against them."""
    sources = _test_sources()
    return {word: [name for name, body in sources.items() if word in body] for word in keywords}


def diagnose(text, symbols=None):
    text = (text or "").replace("\r\n", "\n")
    findings = []

    def add(kind, level, summary, evidence, keywords):
        findings.append({"id": f"F{len(findings) + 1}", "kind": kind, "level": level, "summary": summary,
                         "evidence": evidence, "tests": test_links(keywords)})

    for match in LOCAL_PROXY.finditer(text):
        dll = match.group(1)
        add("local-proxy", "confirmed", f"local {dll} in the game folder was found and bypassed",
            _line(text, match.group(0)), [dll, "D3D9Bridge"] if "d3d9" in dll.lower() else [dll])

    for match in CRASH_ADDRESS.finditer(text):
        address = int(match.group(1), 16)
        hit = crash_symbols.symbolize(address, symbols)
        if hit is None:
            add("crash", "hypothesis", f"crash at 0x{address:08X}: no known name in gta_addrs.h",
                _line(text, match.group(0)), [])
            continue
        level = "confirmed" if hit.offset <= crash_symbols.NEAR_OFFSET else "hypothesis"
        add("crash", level, f"crash in {hit.symbol.name}+0x{hit.offset:X} (nearest known name)",
            _line(text, match.group(0)), [hit.symbol.name])

    disabled = inspect_report.hooks_disabled(text)
    for site in (disabled or {}).get("sites", []):
        feature = site.get("feature") or "unnamed feature"
        add("hook-refused", "confirmed", f"hook refused at {site['address']}; {feature} is off",
            _line(text, site["address"]), [])

    for match in CO_LOADED.finditer(text):
        add("co-loaded", "hypothesis", f"{match.group(1)} is loaded with another module and may cause the refusals",
            _line(text, match.group(0)), [])

    if any(f["level"] == "confirmed" and f["kind"] in ("crash", "local-proxy") for f in findings):
        verdict = "confirmed"
    elif findings:
        verdict = "hypothesis"
    else:
        verdict = "none"
    return {"verdict": verdict, "publish": False, "findings": findings}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log", type=Path)
    parser.add_argument("--json", type=Path, help="also write the result to this file")
    args = parser.parse_args(argv)
    result = diagnose(args.log.read_text(encoding="utf-8", errors="replace"))
    text = json.dumps(result, indent=2, ensure_ascii=False, allow_nan=False)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(text + "\n", encoding="utf-8")
    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
