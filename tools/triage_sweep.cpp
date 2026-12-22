// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Read every open report once and write down what each of them is missing.
//
//   triage_sweep.exe --repo xKumorio/ModernCore --out triage-report.md
//   triage_sweep.exe --dry-run          # counts only, no file
//
// Read-only: it posts no comments and adds no labels.

#include <cstdlib>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>
#include "triage_sweep.h"

static const std::regex kRepoFormat{R"(^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$)"};

static std::vector<mc::Issue> open_issues(const std::string& repo, const std::string& token, int pages = 6) {
    std::vector<mc::Issue> issues;
    for (int page = 1; page <= pages; ++page) {
        std::string url = "https://api.github.com/repos/" + repo + "/issues?state=open&per_page=100&page=" + std::to_string(page);
        std::ostringstream cmd;
        cmd << "curl -sS -m 30";
        cmd << " -H \"Accept: application/vnd.github+json\"";
        if (!token.empty()) cmd << " -H \"Authorization: token " << token << "\"";
        cmd << " \"" << url << "\"";
        auto [code, body] = mc::popen_capture(cmd.str());
        if (code != 0) {
            std::cerr << "cannot list issues: HTTP request failed (curl exit " << code << ")\n";
            break;
        }
        std::vector<mc::Issue> batch;
        try {
            batch = mc::json::parse_issues(body);
        } catch (const std::exception& e) {
            std::cerr << "cannot list issues: bad payload: " << e.what() << "\n";
            break;
        }
        for (const auto& item : batch) issues.push_back(item);
        if (batch.size() < 100) break;
    }
    return issues;
}

int main(int argc, char** argv) {
    std::string repo = std::getenv("GITHUB_REPOSITORY") ? std::getenv("GITHUB_REPOSITORY") : "xKumorio/ModernCore";
    std::string out = "triage-report.md";
    bool dry_run = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--dry-run") dry_run = true;
        else if (arg == "--repo" && i + 1 < argc) repo = argv[++i];
        else if (arg == "--out" && i + 1 < argc) out = argv[++i];
        else {
            std::cerr << "usage: triage_sweep [--repo OWNER/REPO] [--out FILE] [--dry-run]\n";
            return 2;
        }
    }
    if (!std::regex_match(repo, kRepoFormat)) {
        std::cerr << "invalid repository name: " << repo << "\n";
        return 2;
    }
    const char* token_env = std::getenv("GH_TOKEN");
    if (!token_env) token_env = std::getenv("GITHUB_TOKEN");
    std::string token = token_env ? token_env : "";

    auto issues = open_issues(repo, token);
    if (issues.empty()) {
        std::cerr << "no open issues read\n";
        return 1;
    }

    std::map<std::string, int> symbols;
    auto report = mc::build_report(repo, issues, symbols);
    std::cout << "read " << issues.size() << " open reports, " << symbols.size() << " crash symbols\n";
    if (dry_run) return 0;

    if (!mc::write_text(out, report)) {
        std::cerr << "cannot write " << out << "\n";
        return 1;
    }
    std::cout << "written " << out << "\n";
    return 0;
}
