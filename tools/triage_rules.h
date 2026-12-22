// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Decide what an incoming bug report is missing and whether it duplicates a known one.
// Pure text rules: no network, no GitHub objects, no dates. tools/triage_sweep.cpp
// feeds them a body and the list of open reports, tools/test_triage_rules.cpp feeds
// them the cases we already have in the tracker.
//
// Library, no own CLI.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <vector>
#include "mc_common.h"
#include "crash_symbols.h"

namespace mc {

// Section headings the issue form renders, matched by their Russian keyword.
inline const std::string kTriageProject = "проект";
inline const std::string kTriageSummary = "суть";
inline const std::string kTriageReport = "дебаг";
inline const std::string kTriageMedia = "видео";
inline const std::string kTriageLog = "лог";
inline const std::vector<std::string> kTriageSectionKeys{kTriageProject, kTriageSummary, kTriageReport, kTriageMedia, kTriageLog};

inline const char* const kHeadingPrefix = "###";

// "report #765", "report #224370", "репорт #765", bare "#765" in the report section.
// The text is folded to lowercase before matching, so no icase flag.
inline const std::regex kTriageReportNumber{R"((report|репорт)\s*#?\s*(\d{1,8})|#\s*(\d{3,8}))"};
// Fault address from a pasted crash log.
inline const std::regex kCrashAddress{R"((Exception At Address|exception at address)\s*:?\s*0x([0-9A-Fa-f]{6,8}))"};
// An attachment that actually carries data.
inline const std::regex kAttachment{R"(https://github\.com/user-attachments/assets/[0-9a-f-]{8,}|!\[[^\]]*\]\(https?://[^)]+\))"};

inline const std::vector<std::string> kEmptyValues{"", "_no response_", "-", "нет", "no", "не знаю", "нету"};

inline int utf8_char_count(const std::string& s) {
    int count = 0;
    size_t i = 0;
    while (i < s.size()) {
        auto c = (unsigned char)s[i];
        if (c < 0x80) { ++count; ++i; continue; }
        if (c >= 0xC2 && c <= 0xDF) { ++count; i += 2; continue; }
        if (c >= 0xE0 && c <= 0xEF) { ++count; i += 3; continue; }
        if (c >= 0xF0 && c <= 0xF4) { ++count; i += 4; continue; }
        ++count; ++i;
    }
    return count;
}

inline bool is_empty_value(const std::string& value) {
    return std::find(kEmptyValues.begin(), kEmptyValues.end(), fold_lower(trim(value))) != kEmptyValues.end();
}

// Split a form-generated issue body into {keyword: text} without the headings.
inline std::map<std::string, std::string> parse_sections(const std::string& body) {
    std::map<std::string, std::string> sections;
    std::string current;  // empty == no section yet (None in Python)
    std::vector<std::string> buffer;
    auto flush = [&]() {
        if (!current.empty()) sections[current] = trim(join(buffer, "\n"));
    };
    for (const auto& line : splitlines(body)) {
        auto stripped = trim(line);
        if (stripped.rfind(kHeadingPrefix, 0) == 0) {
            // "### 1. Проект / сборка" -> "Проект / сборка"
            auto rest = trim(stripped.substr(3));
            std::regex number_prefix{R"(^\d{1,3}\.\s*)"};
            rest = std::regex_replace(rest, number_prefix, "");
            rest = trim(rest);
            if (rest.empty()) {
                // Not a matchable heading: a "###" line with nothing after it.
                if (!current.empty()) buffer.push_back(line);
                continue;
            }
            flush();
            std::string lowered = fold_lower(rest);
            current = lowered;
            for (const auto& key : kTriageSectionKeys) {
                if (lowered.find(key) != std::string::npos) { current = key; break; }
            }
            buffer.clear();
            continue;
        }
        if (!current.empty()) buffer.push_back(line);
    }
    flush();
    return sections;
}

inline bool filled(const std::map<std::string, std::string>& sections, const std::string& key) {
    auto it = sections.find(key);
    return it != sections.end() && !is_empty_value(it->second);
}

inline std::optional<std::string> report_number(const std::map<std::string, std::string>& sections) {
    auto it = sections.find(kTriageReport);
    if (it == sections.end()) return std::nullopt;
    std::string text = trim(fold_lower(it->second));
    if (is_empty_value(text)) return std::nullopt;
    std::smatch match;
    if (!std::regex_search(text, match, kTriageReportNumber)) return std::nullopt;
    if (match[2].matched) return match[2].str();
    if (match[3].matched) return match[3].str();
    return std::nullopt;
}

inline bool has_log(const std::map<std::string, std::string>& sections) {
    auto it = sections.find(kTriageLog);
    return it != sections.end() && std::regex_search(it->second, kAttachment);
}

inline std::optional<uint32_t> crash_address(const std::string& text) {
    std::smatch match;
    if (!std::regex_search(text, match, kCrashAddress)) return std::nullopt;
    try { return (uint32_t)std::stoul(match[2].str(), nullptr, 16); }
    catch (const std::exception&) { return std::nullopt; }
}

inline bool summary_is_useless(const std::map<std::string, std::string>& sections) {
    auto it = sections.find(kTriageSummary);
    std::string text = it == sections.end() ? "" : it->second;
    text = trim(text);
    if (is_empty_value(text)) return true;
    // split on any whitespace
    std::vector<std::string> words;
    std::string current;
    for (unsigned char c : fold_lower(text)) {
        if (std::isspace(c)) {
            if (!current.empty()) { words.push_back(current); current.clear(); }
        } else current.push_back((char)c);
    }
    if (!current.empty()) words.push_back(current);
    if (utf8_char_count(text) < 25 || words.size() < 4) return true;
    return std::all_of(words.begin(), words.end(), [](const std::string& w) { return utf8_char_count(w) <= 4; });
}

struct Report {
    int number;
    std::string title;
    std::string body;
    std::string project() const {
        auto sections = parse_sections(body);
        auto it = sections.find(kTriageProject);
        return it == sections.end() ? "" : fold_lower(trim(it->second));
    }
    std::optional<uint32_t> address() const { return crash_address(body); }
};

struct Verdict {
    std::vector<std::string> labels;
    std::string comment;
    std::vector<std::pair<int, bool>> duplicates;
};

inline std::vector<std::pair<int, bool>> duplicates_for(const std::string& body, const std::vector<Report>& others, int number) {
    auto sections = parse_sections(body);
    auto project_it = sections.find(kTriageProject);
    std::string project = project_it == sections.end() ? "" : fold_lower(trim(project_it->second));
    auto address = crash_address(body);
    if (!address.has_value()) return {};
    std::vector<std::pair<int, bool>> found;
    for (const auto& other : others) {
        if (other.number == number) continue;
        auto other_addr = other.address();
        if (!other_addr.has_value() || other_addr.value() != address.value()) continue;
        found.push_back({other.number, other.project() == project});
    }
    return found;
}

inline Verdict judge(int number, const std::string& body, const std::vector<Report>& others = {}) {
    auto sections = parse_sections(body);
    if (sections.empty()) {
        // Not a form-generated report: no project and no build to ask about, so ask nothing.
        return {std::vector<std::string>(), "", std::vector<std::pair<int, bool>>()};
    }
    auto address = crash_address(body);
    auto duplicates = duplicates_for(body, others, number);
    std::vector<std::string> lines;
    std::vector<std::string> labels;

    if (summary_is_useless(sections)) {
        labels.push_back("needs-info");
        lines.push_back("В поле про суть бага нужен конкретный симптом и момент, когда он проявляется: "
                        "по описанию вида «не работает» баг не найти и не проверить фикс.");
    }

    if (!filled(sections, kTriageProject)) {
        labels.push_back("needs-info");
        lines.push_back("Укажите проект, на котором это воспроизводится: на Arizona, Evolve и обычном SA-MP "
                        "одно и то же поведение может приходить из разных мест.");
    }

    if (!report_number(sections).has_value() && !has_log(sections)) {
        labels.push_back("needs-report");
        lines.push_back("Нет ни номера дебаг-репорта, ни файла ModernCore.log. Одно из двух нужно: "
                        "во время бага пропишите в чат `/mc debug 20`, подождите двадцать секунд и пришлите "
                        "номер из чата, либо приложите `ModernCore.log` из папки с игрой. Без этого в логе "
                        "нечего смотреть, и фикс приходится угадывать.");
    }

    if (address.has_value()) {
        const auto& symbols = crash_symbols_table();
        mc::CrashHit hit;
        if (symbolize(address.value(), symbols, hit)) {
            if (hit.near()) {
                if (hit.hooked()) {
                    lines.push_back("Адрес " + hit.describe() + " — это символ, который ModernCore хукает. Значит вызов "
                                    "шёл через нашу подмену, и в логе будет видно, чем она закончилась.");
                } else {
                    lines.push_back("Адрес " + hit.describe() + ".");
                }
            }
        }
    }

    if (!duplicates.empty()) {
        std::vector<std::string> same;
        for (const auto& kv : duplicates) {
            std::ostringstream ss; ss << "#" << kv.first; same.push_back(ss.str());
        }
        lines.push_back("Такой же адрес краша уже есть в " + join(same, ", ") +
                        ". Дубликат лучше закрыть и дописывать всё туда, чтобы не разбирать два раза одно и то же.");
    }

    if (lines.empty()) return {std::vector<std::string>(), "", duplicates};

    std::vector<std::string> unique_labels;
    for (const auto& label : labels) {
        if (std::find(unique_labels.begin(), unique_labels.end(), label) == unique_labels.end()) unique_labels.push_back(label);
    }
    std::string header = "Автоматическая проверка заявки. По пунктам:";
    std::string comment = header + "\n\n" + join(lines, "\n\n");
    return {unique_labels, comment, duplicates};
}

}  // namespace mc
