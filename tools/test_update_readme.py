# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import update_readme

ROOT = Path(__file__).resolve().parent.parent


class TestUpdateReadme(unittest.TestCase):

    def test_tag_sort_prefers_stable_over_prerelease(self):
        tags = ["v1.4-beta", "v1.4", "v1.3-beta-unstable", "v1.2", "v1.10-beta"]
        self.assertEqual(max(["v1.4-beta", "v1.4"], key=update_readme._tag_sort_key), "v1.4")
        self.assertEqual(max(tags, key=update_readme._tag_sort_key), "v1.10-beta")

    def test_version_label_differs_from_tag(self):
        self.assertTrue(update_readme.label_differs_from_tag("v1.4", "1.5"),
                        "a build that calls itself 1.5 must warn while the newest tag is v1.4")
        self.assertFalse(update_readme.label_differs_from_tag("v1.5", "1.5"))
        self.assertFalse(update_readme.label_differs_from_tag("v1.4-beta", "1.4"),
                         "a prerelease tag still names the right version")
        self.assertFalse(update_readme.label_differs_from_tag("unknown", "1.5"),
                         "no tags yet is not a mismatch")

    def test_latest_tag_returns_known_tag(self):
        tags = [t.strip() for t in update_readme.run_git(["tag"]).splitlines() if t.strip()]
        if tags:
            self.assertIn(update_readme.latest_tag(), tags)

    def test_block_replace_roundtrip(self):
        text = (
            "hello <!-- AUTO:version -->`stale v0.0`<!-- /AUTO:version --> world\n"
            "second line 1\n"
        )
        out = update_readme.replace_block(text, "version", "`ModernCore v9.9`")
        self.assertIn("<!-- AUTO:version -->`ModernCore v9.9`<!-- /AUTO:version -->", out)
        self.assertIn("second line 1", out)
        self.assertNotIn("v0.0", out)

    def test_parse_descriptions_strips_suffix(self):
        block = "```text\nsrc/\n  core/  config and logging  (55 files, 14,282 lines)\n  gfx/  D3D9Bridge  (81 files, 42,043 lines)\n```\n"
        descriptions = update_readme.parse_descriptions(block)
        self.assertEqual(descriptions["core"], "config and logging")
        self.assertEqual(descriptions["gfx"], "D3D9Bridge")

    def test_render_tree_wraps_code_fence_inside_markers(self):
        old = "```text\nsrc/\n  core/  config  (1 file, 10 lines)\n```\n"
        rendered = update_readme.render_tree({"core": (2, 20)}, (1, 5), old, 42, update_readme.TEXT["README.md"])
        self.assertTrue(rendered.startswith("```text\nsrc/\n"))
        self.assertTrue(rendered.rstrip("\n").endswith("```"))
        self.assertIn("core/  config  (2 files, 20 lines)", rendered)
        self.assertIn("Total: 3 files, 25 lines", rendered)
        self.assertIn("Tests: 42", rendered)

    def test_readme_markers_exist_and_render_cleanly(self):
        counts_by_dir = update_readme.dir_counts(ROOT)
        root_total = update_readme.count_root_files(ROOT)
        tests = update_readme.test_file_count(ROOT)
        tag = update_readme.latest_tag()
        for name in ("README.md", "README_RU.md"):
            with self.subTest(name=name):
                rendered = update_readme.render_readme(ROOT / name, tag, counts_by_dir, root_total, tests, update_readme.TEXT[name])
                self.assertIn("<!-- AUTO:tree -->\n```text\nsrc/\n", rendered)
                self.assertIn("```\n<!-- /AUTO:tree -->", rendered)
                self.assertIn(f"`ModernCore {tag}`", rendered)

    def test_pluralization_english(self):
        self.assertEqual(update_readme.plural(1, "file"), "file")
        self.assertEqual(update_readme.plural(2, "file"), "files")
        self.assertEqual(update_readme.plural(1, "line"), "line")

    def test_pluralization_russian(self):
        files = ("файл", "файла", "файлов")
        self.assertEqual(update_readme.plural(1, files), "файл")
        self.assertEqual(update_readme.plural(2, files), "файла")
        self.assertEqual(update_readme.plural(5, files), "файлов")
        self.assertEqual(update_readme.plural(11, files), "файлов")
        self.assertEqual(update_readme.plural(21, files), "файл")
        lines = ("строка", "строки", "строк")
        self.assertEqual(update_readme.plural(2, lines), "строки")
        self.assertEqual(update_readme.plural(5, lines), "строк")

    def test_tree_contains_all_src_dirs(self):
        counts_by_dir = update_readme.dir_counts(ROOT)
        for d in ("core", "gfx", "input", "retained", "sim", "ui"):
            self.assertIn(d, counts_by_dir)
            self.assertGreater(counts_by_dir[d][0], 0)


if __name__ == "__main__":
    unittest.main()
