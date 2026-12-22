// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Read every open report once and write down what each of them is missing.
// Read-only: it posts no comments and adds no labels. The point is one pass over
// the tracker, so duplicates and reports without data can be closed in one sitting.
//
// Pure reporting logic lives here (tested); the curl fetch lives in
// tools/triage_sweep.cpp.
#pragma once

#include <cstdlib>
#include <iomanip>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
#include "mc_common.h"
#include "triage_rules.h"
#include "crash_symbols.h"

namespace mc {

struct Issue {
    int number = 0;
    std::string title;
    std::string body;
};

// ---------------------------------------------------------------------------
// mini JSON parser: objects, arrays, strings (with escapes), numbers,
// booleans and null. Good enough for the GitHub issues API payload.
// ---------------------------------------------------------------------------
namespace json {

struct Value;
using Array = std::vector<Value>;
using Object = std::vector<std::pair<std::string, Value>>;

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    double number = 0.0;
    std::string string = "";
    Array array = Array{};
    Object object = Object{};

    const Value* find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& kv : object) if (kv.first == key) return &kv.second;
        return nullptr;
    }
};

struct Parser {
    const std::string& src;
    size_t pos = 0;

    explicit Parser(const std::string& s) : src(s) {}

    void skip_ws() {
        while (pos < src.size()) {
            auto c = (unsigned char)src[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++pos; else break;
        }
    }

    bool at(char c) { skip_ws(); return pos < src.size() && src[pos] == c; }
    char peek() { skip_ws(); return pos < src.size() ? src[pos] : '\0'; }
    char next() { skip_ws(); return pos < src.size() ? src[pos++] : '\0'; }

    void expect(char c) {
        if (next() != c) throw std::runtime_error(std::string("expected '") + c + "'");
    }

    Value parse_value() {
        char c = peek();
        if (c == '{') return parse_object();
        if (c == '[') return parse_array();
        if (c == '"') { Value v{Value::Type::String}; v.string = parse_string(); return v; }
        if (c == 't' || c == 'f') {
            if (src.substr(pos, 4) == "true") { pos += 4; Value v{Value::Type::Bool}; v.b = true; return v; }
            if (src.substr(pos, 5) == "false") { pos += 5; Value v{Value::Type::Bool}; v.b = false; return v; }
            throw std::runtime_error("bad literal");
        }
        if (c == 'n') {
            if (src.substr(pos, 4) != "null") throw std::runtime_error("bad literal");
            pos += 4;
            return Value{Value::Type::Null};
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
        throw std::runtime_error("unexpected character");
    }

    Value parse_number() {
        skip_ws();
        size_t start = pos;
        if (peek() == '-') ++pos;
        while (pos < src.size()) {
            auto c = src[pos];
            if (std::isdigit((unsigned char)c) || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') ++pos;
            else break;
        }
        auto text = src.substr(start, pos - start);
        if (text.empty()) throw std::runtime_error("bad number");
        try { Value v{Value::Type::Number}; v.number = std::stod(text); return v; }
        catch (const std::exception&) { throw std::runtime_error("bad number: " + text); }
    }

    std::string parse_string() {
        expect('"');
        std::string out;
        for (;;) {
            if (pos >= src.size()) throw std::runtime_error("unterminated string");
            char c = src[pos++];
            if (c == '"') return out;
            if (c == '\\') {
                if (pos >= src.size()) throw std::runtime_error("unterminated escape");
                char e = src[pos++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos + 4 > src.size()) throw std::runtime_error("bad \\u escape");
                        auto hex = src.substr(pos, 4);
                        pos += 4;
                        uint32_t cp = std::stoul(hex, nullptr, 16);
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            // surrogate pair
                            if (src.substr(pos, 6) == "\\u") {
                                auto hex2 = src.substr(pos + 2, 4);
                                try {
                                    uint32_t low = std::stoul(hex2, nullptr, 16);
                                    if (low >= 0xDC00 && low <= 0xDFFF) {
                                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                                        pos += 6;
                                    }
                                } catch (const std::exception&) {}
                            }
                        }
                        if (cp < 0x80) out.push_back((char)cp);
                        else if (cp < 0x800) { out.push_back((char)(0xC0 | (cp >> 6))); out.push_back((char)(0x80 | (cp & 0x3F))); }
                        else if (cp < 0x10000) { out.push_back((char)(0xE0 | (cp >> 12))); out.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); out.push_back((char)(0x80 | (cp & 0x3F))); }
                        else { out.push_back((char)(0xF0 | (cp >> 18))); out.push_back((char)(0x80 | ((cp >> 12) & 0x3F))); out.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); out.push_back((char)(0x80 | (cp & 0x3F))); }
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
    }

    Value parse_array() {
        expect('[');
        Value v{Value::Type::Array};
        if (at(']')) { ++pos; return v; }
        for (;;) {
            v.array.push_back(parse_value());
            if (at(',')) { ++pos; continue; }
            if (at(']')) { ++pos; return v; }
            throw std::runtime_error("expected ',' or ']'");
        }
    }

    Value parse_object() {
        expect('{');
        Value v{Value::Type::Object};
        if (at('}')) { ++pos; return v; }
        for (;;) {
            skip_ws();
            if (peek() != '"') throw std::runtime_error("expected string key");
            auto key = parse_string();
            skip_ws();
            expect(':');
            v.object.push_back({key, parse_value()});
            if (at(',')) { ++pos; continue; }
            if (at('}')) { ++pos; return v; }
            throw std::runtime_error("expected ',' or '}'");
        }
    }
};

inline std::vector<Issue> parse_issues(const std::string& text) {
    Parser parser(text);
    Value root = parser.parse_value();
    std::vector<Issue> issues;
    if (root.type != Value::Type::Array) return issues;
    for (const auto& item : root.array) {
        // Pull requests ride along in the issues list: skip them.
        if (item.find("pull_request")) continue;
        Issue issue;
        if (auto* num = item.find("number"); num && num->type == Value::Type::Number) issue.number = (int)std::round(num->number);
        if (auto* title = item.find("title"); title && title->type == Value::Type::String) issue.title = title->string;
        if (auto* body = item.find("body"); body && body->type == Value::Type::String) issue.body = body->string;
        issues.push_back(issue);
    }
    return issues;
}

}  // namespace json

// ---------------------------------------------------------------------------
// pure reporting
// ---------------------------------------------------------------------------
inline std::string build_report(const std::string& repo, const std::vector<Issue>& issues,
                                std::map<std::string, int>& symbols_out) {
    std::vector<Report> others;
    others.reserve(issues.size());
    for (const auto& item : issues) others.push_back({item.number, item.title, item.body});

    struct Row { int number; std::string title; std::string project; };
    std::vector<Row> missing_report, missing_info, usable;
    symbols_out.clear();
    std::map<std::string, std::vector<int>> by_address;

    for (const auto& item : issues) {
        auto verdict = judge(item.number, item.body, others);
        auto sections = parse_sections(item.body);
        if (auto address = crash_address(item.body); address.has_value()) {
            const auto& symbols = crash_symbols_table();
            mc::CrashHit hit;
            if (symbolize(address.value(), symbols, hit) && hit.near()) {
                symbols_out[hit.symbol.name] += 1;
                by_address[hit.symbol.name].push_back(item.number);
            }
        }
        std::string project;
        if (auto it = sections.find(kTriageProject); it != sections.end()) project = trim(it->second);
        Row row{item.number, item.title, project};
        if (std::find(verdict.labels.begin(), verdict.labels.end(), "needs-report") != verdict.labels.end()) missing_report.push_back(row);
        if (std::find(verdict.labels.begin(), verdict.labels.end(), "needs-info") != verdict.labels.end()) missing_info.push_back(row);
        if (verdict.labels.empty()) usable.push_back(row);
    }

    std::vector<std::string> lines{"# Разбор открытых заявок " + repo, ""};
    {
        std::ostringstream counts;
        counts << "Всего открытых: " << issues.size() << ". Годных: " << usable.size()
               << ". Без репорта или лога: " << missing_report.size()
               << ". Без внятного описания: " << missing_info.size() << ".";
        lines.push_back(counts.str());
    }
    lines.push_back("");

    auto sort_rows = [](const std::vector<Row>& rows) {
        auto copy = rows;
        std::sort(copy.begin(), copy.end(), [](const Row& a, const Row& b) {
            if (a.number != b.number) return a.number < b.number;
            return a.title < b.title;
        });
        return copy;
    };

    if (!by_address.empty()) {
        lines.push_back("## Куда чаще всего падает");
        lines.push_back("");
        std::vector<std::pair<std::string, std::vector<int>>> entries(by_address.begin(), by_address.end());
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
            if (a.second.size() != b.second.size()) return a.second.size() > b.second.size();
            return a.first < b.first;
        });
        for (const auto& entry : entries) {
            auto numbers = entry.second;
            std::sort(numbers.begin(), numbers.end());
            std::vector<std::string> refs;
            for (int n : numbers) { std::ostringstream ss; ss << "#" << n; refs.push_back(ss.str()); }
            std::ostringstream row;
            row << "* `" << entry.first << "` — " << numbers.size() << ": " << join(refs, ", ");
            lines.push_back(row.str());
        }
        lines.push_back("");
    }

    if (!missing_report.empty()) {
        lines.push_back("## Без номера репорта и без лога");
        lines.push_back("");
        for (const auto& row : sort_rows(missing_report)) {
            std::ostringstream line;
            line << "* #" << row.number << " — " << row.title;
            if (!row.project.empty()) line << " (" << row.project << ")";
            lines.push_back(line.str());
        }
        lines.push_back("");
    }

    if (!missing_info.empty()) {
        lines.push_back("## Без внятного описания");
        lines.push_back("");
        for (const auto& row : sort_rows(missing_info)) {
            std::ostringstream line;
            line << "* #" << row.number << " — " << row.title;
            lines.push_back(line.str());
        }
        lines.push_back("");
    }

    std::vector<std::pair<int, std::vector<int>>> duplicates;
    for (const auto& item : issues) {
        auto verdict = judge(item.number, item.body, others);
        std::vector<int> older;
        for (const auto& kv : verdict.duplicates) {
            if (kv.first < item.number) older.push_back(kv.first);
        }
        if (!older.empty()) {
            std::sort(older.begin(), older.end());
            duplicates.push_back({item.number, older});
        }
    }
    if (!duplicates.empty()) {
        std::sort(duplicates.begin(), duplicates.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        lines.push_back("## Похожие заявки");
        lines.push_back("");
        for (const auto& pair : duplicates) {
            std::vector<std::string> refs;
            for (int n : pair.second) { std::ostringstream ss; ss << "#" << n; refs.push_back(ss.str()); }
            std::ostringstream line;
            line << "* #" << pair.first << " повторяет " << join(refs, ", ");
            lines.push_back(line.str());
        }
        lines.push_back("");
    }

    int with_number = 0, with_log = 0;
    for (const auto& item : issues) {
        auto sections = parse_sections(item.body);
        with_number += report_number(sections).has_value() ? 1 : 0;
        with_log += has_log(sections) ? 1 : 0;
    }
    std::ostringstream totals;
    totals << "С номером репорта: " << with_number << ". С приложенным логом: " << with_log << ".";
    lines.push_back(totals.str());

    return join(lines, "\n") + "\n";
}

}  // namespace mc
