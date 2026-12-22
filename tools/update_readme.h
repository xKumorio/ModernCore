// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regenerate auto-managed blocks in README.md / README_RU.md.
//
// Blocks are wrapped in <!-- AUTO:name --> ... <!-- /AUTO:name --> markers, which
// are invisible when rendered. The tool only touches the content between the markers
// and leaves everything outside it alone. Three blocks are supported:
//   version  - latest release tag from git, e.g. `ModernCore v1.5`
//   lines    - total source lines across src/, e.g. 86,007 lines
//   tree     - the src/ directory listing with per-directory file/line counts
//
// Library for the CLI executable in tools/update_readme.cpp.
#pragma once

#include <filesystem>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "mc_common.h"

namespace mc {

inline const std::vector<std::string> kReadmeFiles{"README.md", "README_RU.md"};
inline const std::set<std::string> kReadmeSupportedExts{".cpp", ".h", ".hlsl"};

struct ReadmeText {
    // Nouns: EN uses a plain noun (file/line) plus "s" suffix; RU uses three forms.
    std::string file_one, file_few, file_many;
    std::string line_one, line_few, line_many;
    std::string total;
    std::string tests;
};

inline ReadmeText text_for(const std::string& name) {
    if (name == "README_RU.md") {
        return {"файл", "файла", "файлов", "строка", "строки", "строк", "Всего", "Тесты"};
    }
    return {"file", "", "", "line", "", "", "Total", "Tests"};
}

// Russian declension: 11-19 -> many; n%10=1 -> one; n%10 2..4 -> few; else many.
inline std::string plural_ru(int n, const std::string& one, const std::string& few, const std::string& many) {
    int m = std::abs(n) % 100;
    if (m >= 11 && m <= 19) return many;
    m = m % 10;
    if (m == 1) return one;
    if (m >= 2 && m <= 4) return few;
    return many;
}

inline std::string plural_lines(int n, const ReadmeText& text) {
    if (!text.line_few.empty()) return plural_ru(n, text.line_one, text.line_few, text.line_many);
    return text.line_one + (n == 1 ? "" : "s");
}

inline std::string plural_files(int n, const ReadmeText& text) {
    if (!text.file_few.empty()) return plural_ru(n, text.file_one, text.file_few, text.file_many);
    return text.file_one + (n == 1 ? "" : "s");
}

inline std::string file_label(const ReadmeText& text, int n) {
    return std::to_string(n) + " " + plural_files(n, text);
}

inline std::string line_label(const ReadmeText& text, int n) {
    std::stringstream ss;
    // thousands separator kept ASCII for the Russian text as well, matching the Python tool.
    auto s = std::to_string(n);
    std::string spaced;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i > 0 && (s.size() - i) % 3 == 0) spaced += ",";
        spaced += s[i];
    }
    ss << spaced << " " << plural_lines(n, text);
    return ss.str();
}

inline std::string run_git(const std::string& repo_root, const std::vector<std::string>& args) {
    std::string cmd = "git -C \"" + repo_root + "\"";
    for (const auto& arg : args) {
        // args are literal tokens without shell metacharacters; wrap anyway
        cmd += " \"" + arg + "\"";
    }
    auto [code, out] = popen_capture(cmd);
    return code == 0 ? trim(out) : "";
}

inline std::string latest_tag(const std::string& repo_root) {
    auto out = run_git(repo_root, {"tag", "--sort=-v:refname"});
    std::string first;
    for (const auto& line : splitlines(out)) {
        auto v = trim(line);
        if (!v.empty()) { first = v; break; }
    }
    return first.empty() ? "unknown" : first;
}

inline int count_lines(const std::string& path) {
    namespace fs = std::filesystem;
    std::ifstream in(path);
    if (!in) return 0;
    std::string text;
    std::ostringstream ss; ss << in.rdbuf();
    text = ss.str();
    return (int)splitlines(text).size();
}

inline std::map<std::string, std::pair<int, int>> dir_counts(const std::string& repo_root) {
    namespace fs = std::filesystem;
    std::map<std::string, std::pair<int, int>> out;
    std::string src = repo_root + "/src";
    std::vector<std::string> dirs;
    for (const auto& entry : fs::directory_iterator(src)) {
        if (!entry.is_directory()) continue;
        dirs.push_back(entry.path().string());
    }
    std::sort(dirs.begin(), dirs.end(), [](const std::string& a, const std::string& b) {
        return fs::path(a).filename() < fs::path(b).filename();
    });
    for (const auto& dir : dirs) {
        int files = 0, lines = 0;
        for (const auto& entry : fs::recursive_directory_iterator(dir)) {
            if (!entry.is_regular_file()) continue;
            auto ext = entry.path().extension().string();
            for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
            if (kReadmeSupportedExts.find(ext) == kReadmeSupportedExts.end()) continue;
            ++files;
            lines += count_lines(entry.path().string());
        }
        out[fs::path(dir).filename().string()] = {files, lines};
    }
    return out;
}

inline std::pair<int, int> count_root_files(const std::string& repo_root) {
    namespace fs = std::filesystem;
    int files = 0, lines = 0;
    std::string src = repo_root + "/src";
    for (const auto& entry : fs::directory_iterator(src)) {
        if (!entry.is_regular_file()) continue;
        auto ext = entry.path().extension().string();
        for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
        if (kReadmeSupportedExts.find(ext) == kReadmeSupportedExts.end()) continue;
        ++files;
        lines += count_lines(entry.path().string());
    }
    return {files, lines};
}

inline int test_file_count(const std::string& repo_root) {
    namespace fs = std::filesystem;
    int count = 0;
    std::string tests = repo_root + "/tests";
    for (const auto& entry : fs::directory_iterator(tests)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() == ".cpp") ++count;
    }
    return count;
}

// "core/  config, logging  (55 files, 14,282 lines)" -> "config, logging"
inline std::map<std::string, std::string> parse_descriptions(const std::string& block_text) {
    std::regex dir_line{R"(^\s*([a-zA-Z_][\w-]*)/(.*)$)"};
    std::regex suffix_re{R"(\s*\([0-9][0-9,.]*\s*[^)]*,\s*[0-9][0-9,.]*\s*[^)]*\)\s*$)"};
    std::map<std::string, std::string> descriptions;
    for (const auto& line : splitlines(block_text)) {
        auto trimmed = trim(line);
        std::smatch match;
        if (trimmed.empty()) continue;
        if (!std::regex_match(trimmed, match, dir_line)) continue;
        auto desc = std::regex_replace(match[2].str(), suffix_re, "");
        descriptions[match[1].str()] = trim(desc);
    }
    return descriptions;
}

inline std::string render_tree(const std::map<std::string, std::pair<int, int>>& counts_by_dir,
                               const std::pair<int, int>& root_files_total,
                               const std::string& old_block_text,
                               int tests,
                               const std::string& name) {
    auto descriptions = parse_descriptions(old_block_text);
    auto text = text_for(name);
    std::vector<std::string> lines{"src/"};
    for (const auto& kv : counts_by_dir) {
        std::string desc;
        if (auto it = descriptions.find(kv.first); it != descriptions.end()) desc = it->second;
        auto line = "  " + kv.first + "/";
        if (!desc.empty()) line += "  " + desc;
        line += "  (" + file_label(text, kv.second.first) + ", " + line_label(text, kv.second.second) + ")";
        lines.push_back(line);
    }
    int files_total = root_files_total.first;
    int lines_total = root_files_total.second;
    for (const auto& kv : counts_by_dir) {
        files_total += kv.second.first;
        lines_total += kv.second.second;
    }
    auto total_line = "  " + text.total + ": " + file_label(text, files_total) + ", " + line_label(text, lines_total);
    lines.push_back(total_line);
    auto tests_line = "  " + text.tests + ": " + std::to_string(tests);
    lines.push_back(tests_line);
    return join(lines, "\n") + "\n";
}

inline std::string block_content(const std::string& text, const std::string& marker) {
    auto open = text.find("<!-- AUTO:" + marker + " -->");
    if (open == std::string::npos) return "";
    open += std::string("<!-- AUTO:" + marker + " -->").size();
    auto close = text.find("<!-- /AUTO:" + marker + " -->", open);
    if (close == std::string::npos) return "";
    return text.substr(open, close - open);
}

inline std::string replace_block(const std::string& text, const std::string& marker, const std::string& content) {
    auto open = text.find("<!-- AUTO:" + marker + " -->");
    if (open == std::string::npos) return text;
    open += std::string("<!-- AUTO:" + marker + " -->").size();
    auto close = text.find("<!-- /AUTO:" + marker + " -->", open);
    if (close == std::string::npos) return text;
    return text.substr(0, open) + content + text.substr(close);
}

inline std::string render_readme(const std::string& path, const std::string& tags,
                                 const std::map<std::string, std::pair<int, int>>& counts_by_dir,
                                 const std::pair<int, int>& root_total,
                                 int tests,
                                 const std::string& name) {
    auto text = read_text(path);
    int total_lines = root_total.second;
    for (const auto& kv : counts_by_dir) total_lines += kv.second.second;
    auto readme_text = text_for(name);
    text = replace_block(text, "version", "`ModernCore " + tags + "`");
    text = replace_block(text, "lines", line_label(readme_text, total_lines));
    text = replace_block(text, "tree", "\n" + render_tree(counts_by_dir, root_total, block_content(text, "tree"), tests, name));
    return text;
}

// Re-render one file at a time. Returns a tuple (new content, changed flag).
inline std::pair<std::string, bool> render_one(const std::string& root, const std::string& name,
                                               const std::string& tags,
                                               const std::map<std::string, std::pair<int, int>>& counts_by_dir,
                                               const std::pair<int, int>& root_total,
                                               int tests) {
    auto path = root + "/" + name;
    if (!std::filesystem::exists(path)) return {"", false};
    auto fresh = render_readme(path, tags, counts_by_dir, root_total, tests, name);
    auto current = read_text(path);
    return {fresh, fresh != current};
}

// Returns the list of files that are out of sync with the tree (empty == OK).
inline std::vector<std::string> check_stale(const std::string& root) {
    auto counts_by_dir = dir_counts(root);
    auto root_total = count_root_files(root);
    auto tests = test_file_count(root);
    auto tags = latest_tag(root);
    std::vector<std::string> stale;
    for (const auto& name : kReadmeFiles) {
        auto [fresh, changed] = render_one(root, name, tags, counts_by_dir, root_total, tests);
        if (changed) stale.push_back(name);
    }
    return stale;
}

// Default-arg version of the check, used by the CLI.
inline std::string check_message(const std::string& name) {
    return "FAIL: " + name + " is stale (run tools/update_readme)";
}

}  // namespace mc
