// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Tests for tools/triage_rules.h. Run: test_triage_rules

#include <map>
#include <string>
#include "mc_common.h"
#include "triage_rules.h"

static std::string form(const std::string& project = "Arizona RP",
                        const std::string& summary = "Пропал туман при большой прорисовке, стабильно на 1.4",
                        const std::string& report = "report #765",
                        const std::string& media = "https://github.com/user-attachments/assets/9db3593a-0ba2-49b4",
                        const std::string& log = "") {
    std::vector<std::string> lines{
        "### 1. Проект / сборка", "", project, "",
        "### 2. Суть бага", "", summary, "",
        "### 3. Номер дебаг-репорта", "", report.empty() ? "_No response_" : report, "",
        "### 4. Видео или скрин", "", media.empty() ? "_No response_" : media, "",
        "### 5. Лог (если игра крашнулась или репорт не отправился)", "", log.empty() ? "_No response_" : log,
    };
    return mc::join(lines, "\n");
}

static const std::string kCrashLog = "SA-MP 0.3.7\nException At Address: 0x007580A0\nEAX: 0x00000000";
static const std::string kCrashBody = form(
    "Arizona RP",
    "Краш при входе в интерьер на ОГ, остальные интерьеры заходят нормально",
    "",
    "",
    kCrashLog);

TEST(sections_from_form) {
    auto sections = mc::parse_sections(form());
    CHECK_EQ(sections["проект"], "Arizona RP");
}

TEST(report_number_forms) {
    CHECK_EQ(mc::report_number(mc::parse_sections(form())).value(), "765");
    CHECK_EQ(mc::report_number(mc::parse_sections(form("Arizona RP", "Пропал туман при большой прорисовке, стабильно на 1.4", "#2041"))).value(), "2041");
    CHECK(!mc::report_number(mc::parse_sections(form("Arizona RP", "Пропал туман при большой прорисовке, стабильно на 1.4", "№ 88"))).has_value());
    CHECK(!mc::report_number(mc::parse_sections(form("Arizona RP", "Пропал туман при большой прорисовке, стабильно на 1.4", ""))).has_value());
}

TEST(log_needs_an_attachment) {
    CHECK(!mc::has_log(mc::parse_sections(form())));
    auto attached = form("Arizona RP", "Пропал туман при большой прорисовке, стабильно на 1.4", "report #765", "", "![log](https://github.com/user-attachments/assets/aaaa-1111)");
    CHECK(mc::has_log(mc::parse_sections(attached)));
}

TEST(crash_address_parses) {
    CHECK_EQ(mc::crash_address(kCrashLog).value(), 0x007580A0);
    CHECK(!mc::crash_address("просто текст без формы, крашит иногда").has_value());
}

TEST(text_without_form_has_no_sections) {
    CHECK_EQ(mc::parse_sections("просто текст").size(), 0);
}

TEST(short_summary_is_useless) {
    CHECK(mc::summary_is_useless(mc::parse_sections(form("Arizona RP", "не работает"))));
    CHECK(mc::summary_is_useless(mc::parse_sections(form("Arizona RP", "ниче не работает"))));
}

TEST(normal_summary_passes) {
    std::string text = "После Alt+Tab лок держится на 60 FPS и не отпускает";
    CHECK(!mc::summary_is_useless(mc::parse_sections(form("Arizona RP", text))));
}

TEST(complete_report_gets_no_comment) {
    auto verdict = mc::judge(7, form());
    CHECK(verdict.labels.empty());
    CHECK_EQ(verdict.comment, "");
}

TEST(missing_report_and_log_asks_for_command) {
    auto verdict = mc::judge(8, form("Arizona RP", "Крашит при входе в интерьер, только на ОГ", "", "", ""));
    CHECK_EQ(verdict.labels.size(), 1);
    CHECK_EQ(verdict.labels[0], "needs-report");
    CHECK_CONTAINS(verdict.comment, "/mc debug 20");
}

TEST(attached_log_replaces_report_number) {
    auto attached = form("Arizona RP", "Крашит при входе в интерьер, только на ОГ", "", "", "![x](https://github.com/user-attachments/assets/bbbb-2222)");
    auto verdict = mc::judge(9, attached);
    CHECK(std::find(verdict.labels.begin(), verdict.labels.end(), "needs-report") == verdict.labels.end());
}

TEST(bad_summary_and_missing_project) {
    auto verdict = mc::judge(10, form("Arizona RP", "ниче не работает"));
    CHECK(std::find(verdict.labels.begin(), verdict.labels.end(), "needs-info") != verdict.labels.end());
    auto missing = form("", "Крашит при входе в интерьер, только на ОГ");
    CHECK(std::find(mc::judge(11, missing).labels.begin(), mc::judge(11, missing).labels.end(), "needs-info") != mc::judge(11, missing).labels.end());
}

TEST(duplicate_by_address_and_project) {
    std::vector<mc::Report> others{
        {193, "crash при заходе на ОГ", kCrashBody},
        {5, "другое", "Exception At Address: 0x0055AA10"}
    };
    auto verdict = mc::judge(188, kCrashBody, others);
    CHECK_EQ(verdict.duplicates.size(), 1);
    CHECK_EQ(verdict.duplicates[0].first, 193);
    CHECK(verdict.duplicates[0].second);
    CHECK_CONTAINS(verdict.comment, "#193");
    CHECK_CONTAINS(verdict.comment, "kD3D9DefaultInstance");
    CHECK_CONTAINS(verdict.comment, "хукает");
}

TEST(other_address_is_not_a_duplicate) {
    std::vector<mc::Report> others{{5, "другое", "Exception At Address: 0x0055AA10"}};
    auto verdict = mc::judge(188, kCrashBody, others);
    CHECK(verdict.duplicates.empty());
}

TEST(unknown_address_stays_quiet) {
    auto quiet = form("Arizona RP", "Мерцание текстур на Arizona при большом онлайне", "report #33", "", "Exception At Address: 0x00123456");
    auto verdict = mc::judge(20, quiet);
    CHECK(verdict.labels.empty());
    CHECK_EQ(verdict.comment, "");
}

TEST(free_text_is_left_alone) {
    auto verdict = mc::judge(12, "просто текст без формы, крашит иногда");
    CHECK(verdict.labels.empty());
    CHECK_EQ(verdict.comment, "");
}

TEST(one_header_per_comment) {
    auto verdict = mc::judge(14, form("Arizona RP", "Тряска моделей персонажей на высокой скорости в машине", "", "", ""));
    int header_count = 0;
    std::string header = "Автоматическая проверка";
    size_t pos = 0;
    while ((pos = verdict.comment.find(header, pos)) != std::string::npos) {
        ++header_count;
        pos += header.size();
    }
    CHECK_EQ(header_count, 1);
    CHECK_EQ(verdict.labels.size(), 1);
    CHECK_EQ(verdict.labels[0], "needs-report");
}

int main() { return mc::run_all(); }
