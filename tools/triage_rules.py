# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Decide what an incoming bug report is missing and whether it duplicates a known one.

Pure text rules: no network, no GitHub objects, no dates. tools/triage_issue.py feeds
them a body and the list of open reports, tools/test_triage_rules.py feeds them the
cases we already have in the tracker.
"""

import re
from dataclasses import dataclass

from crash_symbols import symbolize

# Section headings the issue form renders, matched by their Russian keyword.
PROJECT, SUMMARY, REPORT, MEDIA, LOG = "проект", "суть", "дебаг", "видео", "лог"
SECTION_KEYS = (PROJECT, SUMMARY, REPORT, MEDIA, LOG)

HEADING = re.compile(r"^###\s+(?:\d+\.\s*)?(.+?)\s*$", re.MULTILINE)
# "report #765", "report #224370", "репорт #765", bare "#765" in the report section.
REPORT_NUMBER = re.compile(r"(?:report|репорт)\s*#?\s*(\d{1,8})|#\s*(\d{3,8})", re.IGNORECASE)
CRASH_ADDRESS = re.compile(r"(?:Exception At Address|exception at address)\s*:?\s*0x([0-9A-Fa-f]{6,8})")
ATTACHMENT = re.compile(r"https://github\.com/user-attachments/(?:assets/[0-9a-f-]{8,}|files/\d+/[^\s)\]>]+)|!\[[^\]]*\]\(https?://[^)]+\)")
EMPTY_VALUES = {"", "_no response_", "-", "нет", "no", "не знаю", "нету"}

MAX_SEEN_SECTION = 4000


def _normalize_heading(text):
    lowered = text.strip().lower()
    for key in SECTION_KEYS:
        if key in lowered:
            return key
    return lowered


def parse_sections(body):
    """Split a form-generated issue body into {keyword: text} without the headings."""
    sections, current, buffer = {}, None, []
    for line in (body or "").splitlines():
        match = HEADING.match(line.strip())
        if match:
            if current is not None:
                sections[current] = "\n".join(buffer).strip()
            current, buffer = _normalize_heading(match.group(1)), []
        elif current is not None:
            buffer.append(line)
    if current is not None:
        sections[current] = "\n".join(buffer).strip()
    return sections


def _is_empty(value):
    return value.strip().lower() in EMPTY_VALUES


def filled(sections, key):
    return not _is_empty(sections.get(key, ""))


def report_number(sections):
    """The debug report id from the report field, or None when the field is empty."""
    text = sections.get(REPORT, "")
    if _is_empty(text):
        return None
    match = REPORT_NUMBER.search(text)
    if not match:
        return None
    return match.group(1) or match.group(2)


def has_log(sections):
    """A log is attached only when the log section actually carries an attachment."""
    return bool(ATTACHMENT.search(sections.get(LOG, "")))


def crash_address(text):
    """The faulting address from a pasted crash log, as an int, or None."""
    match = CRASH_ADDRESS.search(text or "")
    return int(match.group(1), 16) if match else None


def summary_is_useless(sections):
    """Short or content-free summaries cannot be searched for later, so ask for detail."""
    text = sections.get(SUMMARY, "").strip()
    if _is_empty(text):
        return True
    words = [w for w in re.split(r"\s+", text.lower()) if w]
    if len(text) < 25 or len(words) < 4:
        return True
    return all(len(w) <= 4 for w in words)


@dataclass(frozen=True)
class Report:
    """One open issue as the rules see it: enough to match duplicates."""
    number: int
    title: str
    body: str

    @property
    def project(self):
        return parse_sections(self.body).get(PROJECT, "").strip().lower()

    @property
    def address(self):
        return crash_address(self.body)


@dataclass(frozen=True)
class Verdict:
    labels: tuple
    comment: str
    duplicates: tuple = ()


def _duplicates(body, others, number):
    sections = parse_sections(body)
    project = sections.get(PROJECT, "").strip().lower()
    address = crash_address(body)
    if address is None:
        return ()
    found = []
    for other in others:
        if other.number == number or other.address != address:
            continue
        # Same fault address is enough; same project makes it worth naming in the comment.
        found.append((other.number, other.project == project))
    return tuple(found)


def judge(number, body, others=()):
    """What to do with one report. An empty labels tuple means the report is usable as is."""
    sections = parse_sections(body)
    if not sections:
        # Not a form-generated report: no project and no build to ask about, so ask nothing.
        return Verdict((), "", ())
    addresses = crash_address(body)
    duplicates = _duplicates(body, others, number)
    lines = []

    labels = []
    if summary_is_useless(sections):
        labels.append("needs-info")
        lines.append("В поле про суть бага нужен конкретный симптом и момент, когда он проявляется: "
                     "по описанию вида «не работает» баг не найти и не проверить фикс.")

    if not filled(sections, PROJECT):
        labels.append("needs-info")
        lines.append("Укажите проект, на котором это воспроизводится: на Arizona, Evolve и обычном SA-MP "
                     "одно и то же поведение может приходить из разных мест.")

    if report_number(sections) is None and not has_log(sections):
        labels.append("needs-report")
        lines.append("Нет ни номера дебаг-репорта, ни файла ModernCore.log. Одно из двух нужно: "
                     "во время бага пропишите в чат `/mc debug 20`, подождите двадцать секунд и пришлите "
                     "номер из чата, либо приложите `ModernCore.log` из папки с игрой. Без этого в логе "
                     "нечего смотреть, и фикс приходится угадывать.")

    hit = symbolize(addresses)
    if hit is not None and hit.near:
        if hit.hooked:
            lines.append(f"Адрес {hit.describe()} — это символ, который ModernCore хукает. Значит вызов "
                         "шёл через нашу подмену, и в логе будет видно, чем она закончилась.")
        else:
            lines.append(f"Адрес {hit.describe()}.")

    if duplicates:
        same = [f"#{n}" for n, _ in duplicates]
        lines.append("Такой же адрес краша уже есть в " + ", ".join(same) +
                     ". Дубликат лучше закрыть и дописывать всё туда, чтобы не разбирать два раза одно и то же.")

    if not lines:
        return Verdict((), "", duplicates)

    header = "Автоматическая проверка заявки. По пунктам:"
    return Verdict(tuple(dict.fromkeys(labels)), header + "\n\n" + "\n\n".join(lines), duplicates)
