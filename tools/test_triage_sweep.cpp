// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Tests for tools/triage_sweep.h. Run: test_triage_sweep

#include <map>
#include <string>
#include "mc_common.h"
#include "triage_sweep.h"

static const std::string kCrashLog = ("SA-MP 0.3.7\nException At Address: 0x007580A0\nEAX: 0x00000000\n"
                                      "![log](https://github.com/user-attachments/assets/cccc-3333)");

static std::string form(const std::string& project = "Arizona RP",
                        const std::string& summary = "Краш при входе в интерьер на ОГ, остальные заходят нормально",
                        const std::string& report = "report #765",
                        const std::string& log = "") {
    std::vector<std::string> lines{
        "### 1. Проект / сборка", "", project, "",
        "### 2. Суть бага", "", summary, "",
        "### 3. Номер дебаг-репорта", "", report.empty() ? "_No response_" : report, "",
        "### 4. Видео или скрин", "", "https://github.com/user-attachments/assets/9db3593a-0ba2", "",
        "### 5. Лог (если игра крашнулась или репорт не отправился)", "", log.empty() ? "_No response_" : log,
    };
    return mc::join(lines, "\n");
}

static std::vector<mc::Issue> default_issues() {
    return {
        {193, "crash при заходе на ОГ", form("Arizona RP", "Краш при входе в интерьер на ОГ, остальные заходят нормально", "report #765", kCrashLog)},
        {188, "текстуры + краш", form("Arizona RP", "Краш при входе в интерьер на ОГ, остальные заходят нормально", "", kCrashLog)},
        {10, "не работает", form("Evolve RP", "Крашит при входе в интерьер, только на ОГ", "", "")},
        {12, "просто текст", "крашит иногда на сервере"},
    };
}

static std::map<std::string, int> symbols_out;

TEST(counts_on_first_line) {
    auto issues = default_issues();
    auto report = mc::build_report("xKumorio/ModernCore", issues, symbols_out);
    CHECK_CONTAINS(report, "Всего открытых: 4");
    CHECK_CONTAINS(report, "Годных: 3");
    CHECK_CONTAINS(report, "Без репорта или лога: 1");
}

TEST(duplicate_is_named_against_older_report) {
    auto issues = default_issues();
    auto report = mc::build_report("xKumorio/ModernCore", issues, symbols_out);
    CHECK_CONTAINS(report, "## Похожие заявки");
    CHECK_CONTAINS(report, "* #193 повторяет #188");
}

TEST(report_without_data_is_listed) {
    auto issues = default_issues();
    auto report = mc::build_report("xKumorio/ModernCore", issues, symbols_out);
    CHECK_CONTAINS(report, "## Без номера репорта и без лога");
    CHECK_CONTAINS(report, "#10");
    CHECK_CONTAINS(report, "Evolve RP");
}

TEST(crash_addresses_are_grouped_by_symbol) {
    auto issues = default_issues();
    auto report = mc::build_report("xKumorio/ModernCore", issues, symbols_out);
    CHECK_CONTAINS(report, "## Куда чаще всего падает");
    CHECK_CONTAINS(report, "`kD3D9DefaultInstance` — 2: #188, #193");
    CHECK_EQ(symbols_out["kD3D9DefaultInstance"], 2);
}

TEST(free_text_report_is_counted_as_usable) {
    auto issues = default_issues();
    auto report = mc::build_report("xKumorio/ModernCore", issues, symbols_out);
    CHECK(report.find("#12") == std::string::npos);
}

TEST(totals_line) {
    auto issues = default_issues();
    auto report = mc::build_report("xKumorio/ModernCore", issues, symbols_out);
    CHECK_CONTAINS(report, "С номером репорта: 1. С приложенным логом: 2.");
}

TEST(empty_tracker_still_produces_a_report) {
    auto report = mc::build_report("xKumorio/ModernCore", {}, symbols_out);
    CHECK_CONTAINS(report, "Всего открытых: 0");
    CHECK(symbols_out.empty());
}

int main() { return mc::run_all(); }
