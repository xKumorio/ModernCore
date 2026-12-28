# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
"""Every refusal the bridge logs must be readable by inspect_report.refusals().

This has now been patched by hand twice: #409 covered upload/readback/caps, then 2d7a319 had to add the
`N MB CPU mirror` shape, then the alignment refusal and the arena drop were still missing. Each time the
symptom was the same - a reporter's log contained the line, the summary did not - and nobody noticed until
someone read a real report.

The source is the list of truth, so this reads it: every LogWarn whose text says the bridge declined something
is turned into a sample line and pushed through the same function that reads bug reports. A new refusal message
fails this test until refusals() learns it.
"""
import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
import inspect_report

SRC = ROOT / "src"
TRIGGERS = ("refusing", "refused:", "AllocArena overflow")
LITERAL = re.compile(r'LogWarn\(\s*"((?:[^"\\]|\\.)*)"')
# Plausible stand-ins for the printf specifiers the messages actually use: a size, a format, a name.
SPECIFIERS = (
    (r"%llu", "4096"), (r"%zu", "4096"), (r"%u", "4096"), (r"%d", "4096"),
    (r"%X", "15"), (r"%x", "15"), (r"%s", "texture"), (r"%%", "%"),
)
SIZE_PAIR = re.compile(r"4096x4096")


def refusal_messages():
    """Every format string in src/ that says something was declined."""
    found = []
    for path in sorted(SRC.rglob("*")):
        if path.suffix not in {".cpp", ".h"}:
            continue
        for literal in LITERAL.findall(path.read_text(encoding="utf-8", errors="replace")):
            if any(trigger in literal for trigger in TRIGGERS):
                found.append((path.relative_to(ROOT).as_posix(), literal))
    return found


def sample_line(literal):
    """A line the log could actually contain, for this format string."""
    text = literal.replace("\\n", " ").replace("\\r", " ").replace('\\"', '"')
    # `%ux%u` must become 1234x5678, not 4096x4096 twice - either way it has to look like a size pair.
    text = text.replace("%ux%u", "1234x5678").replace("%ux%u", "1234x5678")
    for spec, value in SPECIFIERS:
        text = text.replace(spec, value)
    if SIZE_PAIR.search(text):
        text = SIZE_PAIR.sub("1234x5678", text)
    return text


class TestRefusalCoverage(unittest.TestCase):

    def test_every_refusal_in_src_is_readable(self):
        messages = refusal_messages()
        self.assertGreaterEqual(len(messages), 5, "the scan stopped finding refusal messages")
        unreadable = [(where, literal) for where, literal in messages
                      if not inspect_report.refusals(sample_line(literal) + "\n")]
        self.assertEqual(unreadable, [],
                         "refusals() cannot read these messages:\n" +
                         "\n".join(f"  {where}: {literal[:90]}" for where, literal in unreadable))

    def test_every_refusal_lands_on_a_known_kind(self):
        known = {kind for kind, _ in inspect_report.REFUSAL_KINDS} | {"other"}
        for where, literal in refusal_messages():
            found = inspect_report.refusals(sample_line(literal) + "\n")
            self.assertTrue(found, f"{where}: not recognized: {literal[:80]}")
            self.assertTrue(set(found["kinds"]) <= known, f"{where}: unexpected kind {found['kinds']}")

    def test_the_shapes_that_needed_a_hand_patch_stay_readable(self):
        for line in (
            "upload of 16384x16384 fmt=0x15 needs a 1024 MB conversion copy with 512 MB of address space left, refusing",
            "readback of 8192x8192 fmt=0x15 needs a 256 MB conversion copy with 128 MB of address space left, refusing",
            "vertex buffer lock: 3584 MB CPU mirror with 512 MB of address space left, refusing",
            "texture refused: 20000x20000 is past the advertised 16384x16384 caps",
            "surface 65535x2 fmt=0x15 has no representable CPU size, refusing the buffer",
            "vertex buffer refused: len=4294967280 does not fit the 16-byte alignment",
            "FrameCmdBuffer::AllocArena overflow (bytes=65536, used=1048576)",
            "CefHostCap: scan: cef_host.exe has two matches of the clamp (bytes=12), refusing to guess which site to patch",
        ):
            self.assertTrue(inspect_report.refusals(line + "\n"), line)


if __name__ == "__main__":
    unittest.main()
