# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Checks for tools/triage_sweep.py. Run: python3 -m unittest tools/test_triage_sweep.py"""

import unittest

from triage_sweep import build_report

CRASH_LOG = ("SA-MP 0.3.7\nException At Address: 0x007580A0\nEAX: 0x00000000\n"
             "![log](https://github.com/user-attachments/assets/cccc-3333)")


def form(project="Arizona RP", summary="Краш при входе в интерьер на ОГ, остальные заходят нормально",
         report="report #765", log=""):
    return "\n".join([
        "### 1. Проект / сборка", "", project, "",
        "### 2. Суть бага", "", summary, "",
        "### 3. Номер дебаг-репорта", "", report or "_No response_", "",
        "### 4. Видео или скрин", "", "https://github.com/user-attachments/assets/9db3593a-0ba2", "",
        "### 5. Лог (если игра крашнулась или репорт не отправился)", "", log or "_No response_",
    ])


ISSUES = [
    {"number": 193, "title": "crash при заходе на ОГ", "body": form(log=CRASH_LOG)},
    {"number": 188, "title": "текстуры + краш", "body": form(report="", log=CRASH_LOG)},
    {"number": 10, "title": "не работает", "body": form(project="Evolve RP", report="", log="")},
    {"number": 12, "title": "просто текст", "body": "крашит иногда на сервере"},
]


class BuildReportTests(unittest.TestCase):
    def setUp(self):
        self.report, self.symbols = build_report("xKumorio/ModernCore", ISSUES)

    def test_counts_on_first_line(self):
        self.assertIn("Всего открытых: 4", self.report)
        self.assertIn("Годных: 3", self.report)
        self.assertIn("Без репорта или лога: 1", self.report)

    def test_duplicate_is_named_against_older_report(self):
        self.assertIn("## Похожие заявки", self.report)
        self.assertIn("* #193 повторяет #188", self.report)

    def test_report_without_data_is_listed(self):
        self.assertIn("## Без номера репорта и без лога", self.report)
        self.assertIn("#10", self.report)
        self.assertIn("Evolve RP", self.report)

    def test_github_file_link_is_not_reported_as_missing(self):
        issue = {"number": 226, "title": "crash", "body": form(
            project="Amazing Online", report="", log=(
                "[ModernCore.log](https://github.com/user-attachments/files/36681303/ModernCore.log)"))}
        report, _ = build_report("xKumorio/ModernCore", [issue])
        self.assertIn("Без репорта или лога: 0", report)
        self.assertIn("С приложенным логом: 1", report)
        self.assertNotIn("## Без номера репорта и без лога", report)

    def test_crash_addresses_are_grouped_by_symbol(self):
        self.assertIn("## Куда чаще всего падает", self.report)
        self.assertIn("`kD3D9DefaultInstance` — 2: #188, #193", self.report)
        self.assertEqual(self.symbols["kD3D9DefaultInstance"], 2)

    def test_free_text_report_is_counted_as_usable(self):
        self.assertNotIn("#12", self.report)

    def test_totals_line(self):
        self.assertIn("С номером репорта: 1. С приложенным логом: 2.", self.report)

    def test_empty_tracker_still_produces_a_report(self):
        report, symbols = build_report("xKumorio/ModernCore", [])
        self.assertIn("Всего открытых: 0", report)
        self.assertEqual(symbols, {})


if __name__ == "__main__":
    unittest.main()
