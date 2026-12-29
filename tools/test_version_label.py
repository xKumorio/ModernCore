# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
"""Guards src/core/version.h as the single source of the version string.

main shipped "ModernCore 1.4 beta" from thirteen literals in seven files while the v1.5 tag was being prepared,
because the rename commit (2d4e18e) never reached main and nothing failed when the copies drifted. These tests
fail the moment a second copy appears again.
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERSION_H = ROOT / "src" / "core" / "version.h"
SRC = ROOT / "src"
SOURCE_SUFFIXES = {".cpp", ".h", ".hpp", ".c", ".inl"}

DEFINE_RE = re.compile(r'^#define\s+(MC_VERSION_[A-Z_]+)\s+(.+?)\s*$', re.M)
# "ModernCore 1.4", "ModernCore/1.4-beta", "ModernCore-Telem/1.4-beta": any hardcoded major.minor next to the name.
STRAY_RE = re.compile(r'ModernCore[\s/][-A-Za-z]*/?\d+\.\d+')


def defines():
    text = VERSION_H.read_text(encoding="utf-8")
    out = {}
    for name, value in DEFINE_RE.findall(text):
        out[name] = value
    return out


def unquote(value):
    m = re.match(r'^"([^"]*)"$', value)
    return m.group(1) if m else None


class TestVersionLabel(unittest.TestCase):

    def test_header_defines_the_four_labels(self):
        d = defines()
        for name in ("MC_VERSION_LABEL", "MC_VERSION_TITLE", "MC_VERSION_SLUG", "MC_VERSION_SLUG_W"):
            self.assertIn(name, d, f"{name} missing from src/core/version.h")

    def test_label_is_a_version_string(self):
        label = unquote(defines()["MC_VERSION_LABEL"])
        self.assertIsNotNone(label, "MC_VERSION_LABEL must be a plain string literal")
        self.assertRegex(label, r"^\d+\.\d+(-[A-Za-z0-9.]+)?( (beta|alpha|rc)\d*)?$")

    def test_title_derives_from_label(self):
        d = defines()
        self.assertEqual(d["MC_VERSION_TITLE"].strip(), '"ModernCore " MC_VERSION_LABEL')

    def test_slug_matches_label(self):
        d = defines()
        label = unquote(d["MC_VERSION_LABEL"])
        slug = unquote(d["MC_VERSION_SLUG"])
        wide = unquote(d["MC_VERSION_SLUG_W"].lstrip("L"))
        self.assertIsNotNone(slug)
        self.assertIsNotNone(wide)
        expected = label.replace(" ", "-")
        self.assertEqual(slug, expected, "the WinHTTP user agent must not advertise a different version")
        self.assertEqual(wide, expected)

    def test_no_second_copy_of_the_version_in_src(self):
        offenders = []
        for path in sorted(SRC.rglob("*")):
            if not path.is_file() or path.suffix not in SOURCE_SUFFIXES:
                continue
            if path == VERSION_H:
                continue
            for lineno, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
                if STRAY_RE.search(line):
                    offenders.append(f"{path.relative_to(ROOT).as_posix()}:{lineno}: {line.strip()[:100]}")
        self.assertEqual(offenders, [],
                         "version literal outside src/core/version.h:\n" + "\n".join(offenders))


if __name__ == "__main__":
    unittest.main()
