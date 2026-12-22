# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Checks for tools/triage_rules.py. Run: python3 -m unittest tools/test_triage_rules.py"""

import unittest

from triage_rules import (Report, crash_address, has_log, judge, parse_sections, report_number,
                          summary_is_useless)


def form(project="Arizona RP", summary="Пропал туман при большой прорисовке, стабильно на 1.4",
         report="report #765", media="https://github.com/user-attachments/assets/9db3593a-0ba2-49b4",
         log=""):
    return "\n".join([
        "### 1. Проект / сборка", "", project, "",
        "### 2. Суть бага", "", summary, "",
        "### 3. Номер дебаг-репорта", "", report or "_No response_", "",
        "### 4. Видео или скрин", "", media or "_No response_", "",
        "### 5. Лог (если игра крашнулась или репорт не отправился)", "", log or "_No response_",
    ])


CRASH_LOG = "SA-MP 0.3.7\nException At Address: 0x007580A0\nEAX: 0x00000000"
CRASH_BODY = form(summary="Краш при входе в интерьер на ОГ, остальные интерьеры заходят нормально",
                  report="", log=CRASH_LOG)


class ParseTests(unittest.TestCase):
    def test_sections_from_form(self):
        sections = parse_sections(form())
        self.assertEqual(sections.get("проект"), "Arizona RP")

    def test_report_number_forms(self):
        self.assertEqual(report_number(parse_sections(form())), "765")
        self.assertEqual(report_number(parse_sections(form(report="#2041"))), "2041")
        self.assertIsNone(report_number(parse_sections(form(report="№ 88"))))
        self.assertIsNone(report_number(parse_sections(form(report=""))))

    def test_log_needs_an_attachment(self):
        self.assertFalse(has_log(parse_sections(form())))
        attached = form(log="![log](https://github.com/user-attachments/assets/aaaa-1111)")
        self.assertTrue(has_log(parse_sections(attached)))

    def test_github_file_attachment_is_a_log(self):
        for link in (
            "[ModernCore.log](https://github.com/user-attachments/files/36681303/ModernCore.log)",
            "https://github.com/user-attachments/files/36681236/crashlog.log",
        ):
            with self.subTest(link=link):
                sections = parse_sections(form(report="", log=link))
                self.assertTrue(has_log(sections))

    def test_github_file_attachment_must_be_a_file_url(self):
        for link in (
            "https://github.com/user-attachments/files/",
            "https://github.com/user-attachments/files/not-a-number/log.txt",
            "https://example.com/user-attachments/files/123/log.txt",
        ):
            with self.subTest(link=link):
                self.assertFalse(has_log(parse_sections(form(log=link))))

    def test_crash_address(self):
        self.assertEqual(crash_address(CRASH_LOG), 0x007580A0)
        self.assertIsNone(crash_address("просто текст без формы, крашит иногда"))

    def test_text_without_form_has_no_sections(self):
        self.assertEqual(parse_sections("просто текст"), {})


class SummaryTests(unittest.TestCase):
    def test_short_summary_is_useless(self):
        self.assertTrue(summary_is_useless(parse_sections(form(summary="не работает"))))
        self.assertTrue(summary_is_useless(parse_sections(form(summary="ниче не работает"))))

    def test_normal_summary_passes(self):
        text = "После Alt+Tab лок держится на 60 FPS и не отпускает"
        self.assertFalse(summary_is_useless(parse_sections(form(summary=text))))


class JudgeTests(unittest.TestCase):
    def test_complete_report_gets_no_comment(self):
        verdict = judge(7, form())
        self.assertEqual(verdict.labels, ())
        self.assertEqual(verdict.comment, "")

    def test_missing_report_and_log_asks_for_command(self):
        verdict = judge(8, form(report="", log=""))
        self.assertEqual(verdict.labels, ("needs-report",))
        self.assertIn("/mc debug 20", verdict.comment)

    def test_attached_log_replaces_report_number(self):
        attached = form(report="", log="![x](https://github.com/user-attachments/assets/bbbb-2222)")
        self.assertNotIn("needs-report", judge(9, attached).labels)

    def test_attached_github_file_does_not_request_a_report(self):
        body = form(project="Amazing Online", report="", log=(
            "[ModernCore.log](https://github.com/user-attachments/files/36681303/ModernCore.log)"))
        self.assertNotIn("needs-report", judge(226, body).labels)

    def test_bad_summary_and_missing_project(self):
        self.assertIn("needs-info", judge(10, form(summary="ниче не работает")).labels)
        missing_project = form(project="", summary="Крашит при входе в интерьер, только на ОГ")
        self.assertIn("needs-info", judge(11, missing_project).labels)

    def test_duplicate_by_address_and_project(self):
        others = (Report(193, "crash при заходе на ОГ", CRASH_BODY),
                  Report(5, "другое", "Exception At Address: 0x0055AA10"))
        verdict = judge(188, CRASH_BODY, others)
        self.assertEqual(verdict.duplicates, ((193, True),))
        self.assertIn("#193", verdict.comment)
        self.assertIn("kD3D9DefaultInstance", verdict.comment)
        self.assertIn("хукает", verdict.comment)

    def test_other_address_is_not_a_duplicate(self):
        others = (Report(5, "другое", "Exception At Address: 0x0055AA10"),)
        self.assertEqual(judge(188, CRASH_BODY, others).duplicates, ())

    def test_unknown_address_stays_quiet(self):
        quiet = form(summary="Мерцание текстур на Arizona при большом онлайне", report="report #33",
                     log="Exception At Address: 0x00123456")
        verdict = judge(20, quiet)
        self.assertEqual(verdict.labels, ())
        self.assertEqual(verdict.comment, "")

    def test_free_text_is_left_alone(self):
        verdict = judge(12, "просто текст без формы, крашит иногда")
        self.assertEqual(verdict.labels, ())
        self.assertEqual(verdict.comment, "")

    def test_one_header_per_comment(self):
        verdict = judge(14, form(summary="Тряска моделей персонажей на высокой скорости в машине",
                                 report="", media=""))
        self.assertEqual(verdict.comment.count("Автоматическая проверка"), 1)
        self.assertEqual(verdict.labels, ("needs-report",))


if __name__ == "__main__":
    unittest.main()
