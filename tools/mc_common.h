// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Shared helpers for the ModernCore tools.
//
// Each tool is an executable built with the same MSVC one-off pattern as
// gen_shaders.cpp and mc_bench.cpp (cl /std:c++20 /W4 /WX). These tools are
// read-only maintenance scripts, so the header only carries the small pieces
// that a tool would otherwise duplicate.
//
// Tests are executables built from test_<tool>.cpp; they include the same
// logic header as the tool itself, never a copy of it.

#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace mc {

// ---------------------------------------------------------------------------
// repo root: walk up from the working directory until we find the project
// marker (src/ + tests/). Falls back to the working directory so callers
// fail with useful file-not-found errors.
// ---------------------------------------------------------------------------
inline std::string find_repo_root() {
    namespace fs = std::filesystem;
    std::string dir = fs::current_path().string();
    for (int i = 0; i < 8; ++i) {
        if (fs::is_directory(dir + "/src") && fs::is_directory(dir + "/tests")) return dir;
        auto parent = fs::path(dir).parent_path();
        if (parent.empty()) break;
        std::string next = parent.string();
        if (next == dir) break;
        dir = next;
    }
    return fs::current_path().string();
}

// ---------------------------------------------------------------------------
// file IO
// ---------------------------------------------------------------------------
inline std::string read_text(const std::string& path, std::string* error = nullptr) {
    try {
        std::ifstream in(path, std::ios::in | std::ios::binary | std::ios::ate);
        if (!in) {
            if (error) *error = "cannot open " + path;
            return "";
        }
        auto size = in.tellg();
        in.seekg(0);
        std::string out(size, '\0');
        if (size > 0) in.read(out.data(), size);
        return out;
    } catch (const std::exception& e) {
        if (error) *error = std::string("cannot read ") + path + ": " + e.what();
        return "";
    }
}

inline bool write_text(const std::string& path, const std::string& content) {
    std::ofstream out(path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << content;
    return out.good();
}

// ---------------------------------------------------------------------------
// subprocess capture (for the curl fetch: GitHub API). Returns the command
// output plus its exit code (POSIX popen semantics, cross-platform).
// ---------------------------------------------------------------------------
inline std::pair<int, std::string> popen_capture(const std::string& cmd) {
#if defined(_MSC_VER) || defined(_WIN32)
    FILE* f = _popen(cmd.c_str(), "r");
#else
    FILE* f = popen(cmd.c_str(), "r");
#endif
    if (!f) return {-1, ""};
    std::string out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
#if defined(_MSC_VER) || defined(_WIN32)
    int code = _pclose(f);
#else
    int code = pclose(f);
#endif
    return {code, out};
}

// ---------------------------------------------------------------------------
// strings
// ---------------------------------------------------------------------------
inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

inline std::vector<std::string> split(const std::string& s, const std::string& delim) {
    std::vector<std::string> out;
    size_t pos = 0;
    for (;;) {
        auto next = s.find(delim, pos);
        if (next == std::string::npos) { out.push_back(s.substr(pos)); break; }
        out.push_back(s.substr(pos, next - pos));
        pos = next + delim.size();
    }
    return out;
}

inline std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < s.size()) {
        while (pos < s.size() && std::isspace((unsigned char)s[pos])) ++pos;
        if (pos >= s.size()) break;
        size_t next = pos;
        while (next < s.size() && !std::isspace((unsigned char)s[next])) ++next;
        out.push_back(s.substr(pos, next - pos));
        pos = next;
    }
    return out;
}

inline std::string join(const std::vector<std::string>& parts, const std::string& delim) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += delim;
        out += parts[i];
    }
    return out;
}

inline std::vector<std::string> splitlines(const std::string& s) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < s.size()) {
        size_t nl = s.find('\n', pos);
        std::string line;
        if (nl == std::string::npos) {
            line = s.substr(pos);
            pos = s.size();
        } else {
            line = s.substr(pos, nl - pos);
            pos = nl + 1;
        }
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
    }
    return out;
}

// ---------------------------------------------------------------------------
// text folding and decoding (for label()-style reads and .ide/.fx helpers)
// ---------------------------------------------------------------------------
inline unsigned char to_lower_ascii(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + 32) : c;
}

// Lowercase a UTF-8 string, including Cyrillic. Python str.lower() folds
// the whole character; the tracker only uses ASCII and Cyrillic letters,
// which this table covers exactly.
inline std::string fold_lower(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { out.push_back((char)to_lower_ascii(c)); ++i; continue; }
        uint32_t cp = 0; int extra = 0;
        if (c >= 0xE0 && c <= 0xEF) { extra = 2; cp = c & 0x0F; }
        else if (c >= 0xC0 && c <= 0xDF) { extra = 1; cp = c & 0x1F; }
        else { out.push_back((char)c); ++i; continue; }
        if (i + extra >= s.size()) { out.push_back((char)c); ++i; continue; }
        for (int k = 1; k <= extra; ++k) {
            unsigned char cc = (unsigned char)s[i + k];
            if (cc < 0x80 || cc >= 0xC0) { cp = 0; break; }
            cp = (cp << 6) + (cc & 0x3F);
        }
        if (cp == 0) { out.push_back((char)c); ++i; continue; }
        // Cyrillic uppercase -> lowercase: (0x0400..0x042F) + 0x20
        if (cp >= 0x0400 && cp <= 0x042F) cp += 0x20;
        // Re-encode as UTF-8.
        if (cp < 0x80) out.push_back((char)cp);
        else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
        i += extra + 1;
    }
    return out;
}

// Decode a Windows-1251 byte string as UTF-8, replacing anything unknown
// with the U+FFFD replacement character.
inline std::string decode_cp1251(const std::string& bytes) {
    std::string out;
    for (unsigned char c : bytes) {
        uint32_t cp;
        if (c < 0x80) cp = c;
        else if (c >= 0xC0) cp = 0x0410 + (c - 0xC0);
        else cp = 0xFFFD;
        if (cp < 0x80) out.push_back((char)cp);
        else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

// Decode UTF-8 with replacement for invalid bytes (like Python's
// errors="replace"). Used for the log/asset text paths.
inline std::string decode_utf8_lossy(const std::string& bytes) {
    std::string out;
    size_t i = 0;
    while (i < bytes.size()) {
        unsigned char c = (unsigned char)bytes[i];
        if (c < 0x80) { out.push_back((char)c); ++i; continue; }
        int extra = 0;
        uint32_t cp = 0;
        if (c >= 0xC2 && c <= 0xDF) { extra = 1; cp = c & 0x1F; }
        else if (c >= 0xE0 && c <= 0xEF) { extra = 2; cp = c & 0x0F; }
        else if (c >= 0xF0 && c <= 0xF4) { extra = 3; cp = c & 0x07; }
        else { out.push_back((char)0xEF); out.push_back((char)0xBF); out.push_back((char)0xBD); ++i; continue; }
        if (i + extra >= bytes.size()) { out.push_back((char)0xEF); out.push_back((char)0xBF); out.push_back((char)0xBD); ++i; continue; }
        for (int k = 1; k <= extra; ++k) {
            unsigned char cc = (unsigned char)bytes[i + k];
            if (cc < 0x80 || cc >= 0xC0) { extra = 0; break; }
            cp = (cp << 6) + (cc & 0x3F);
        }
        if (extra == 0) { out.push_back((char)0xEF); out.push_back((char)0xBF); out.push_back((char)0xBD); ++i; continue; }
        // reject overlongs and >U+10FFFF
        if ((extra == 1 && cp < 0x80) || (extra == 2 && cp < 0x800) || (extra == 3 && cp < 0x10000) || cp > 0x10FFFF) {
            out.push_back((char)0xEF); out.push_back((char)0xBF); out.push_back((char)0xBD); ++i; continue;
        }
        if (cp < 0x80) out.push_back((char)cp);
        else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
        i += extra + 1;
    }
    return out;
}

// Lowercase-and-strip the label() helper's behavior: decode cp1251 up to the
// first NUL, trim, fold, return.
inline std::string label(const std::string& bytes) {
    size_t nul = bytes.find('\0');
    std::string head = nul == std::string::npos ? bytes : bytes.substr(0, nul);
    return fold_lower(trim(decode_cp1251(head)));
}

// ---------------------------------------------------------------------------
// JSON writer (for the tools that print a report). Values are plain trees:
// null, bool, number, string, array, object (keeps insertion order).
// ---------------------------------------------------------------------------
struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    double number = 0.0;
    std::string raw;
    std::string string;
    std::vector<Json> array;
    std::vector<std::pair<std::string, Json>> object;

    static Json str(const std::string& s) { Json j; j.type = Type::String; j.string = s; return j; }
    static Json num(double n) { Json j; j.type = Type::Number; j.number = n; return j; }
    static Json num_raw(const std::string& raw) { Json j; j.type = Type::Number; j.raw = raw; return j; }

    // Insert-or-replace: keeps the original position of a key when overwritten.
    void set(const std::string& key, const Json& value) {
        for (auto& kv : object) if (kv.first == key) { kv.second = value; return; }
        object.emplace_back(key, value);
    }
    const Json* find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& kv : object) if (kv.first == key) return &kv.second;
        return nullptr;
    }
    static Json boolean(bool v) { Json j; j.type = Type::Bool; j.b = v; return j; }
    static Json arr() { Json j; j.type = Type::Array; return j; }
    static Json obj() { Json j; j.type = Type::Object; return j; }
};

// Python's json.dumps(..., ensure_ascii=True): escape control chars, quotes
// and any non-ASCII code point as \uXXXX.
inline std::string json_escape(const std::string& s) {
    std::string out = "\"";
    for (size_t i = 0; i < s.size();) {
        auto c = (unsigned char)s[i];
        if (c == '"') { out += "\\\""; ++i; continue; }
        if (c == '\\') { out += "\\\\"; ++i; continue; }
        if (c == '\b') { out += "\\b"; ++i; continue; }
        if (c == '\f') { out += "\\f"; ++i; continue; }
        if (c == '\n') { out += "\\n"; ++i; continue; }
        if (c == '\r') { out += "\\r"; ++i; continue; }
        if (c == '\t') { out += "\\t"; ++i; continue; }
        if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", c);
            out += buf;
            ++i;
            continue;
        }
        if (c < 0x7F) { out.push_back((char)c); ++i; continue; }
        else {
            // Decode the UTF-8 code point and escape non-ASCII as \uXXXX (or \uFFFF for
            // lone bytes), matching Python's json.dumps(ensure_ascii=True).
            int extra = 0;
            uint32_t cp = 0;
            if (c >= 0xC2 && c <= 0xDF) { extra = 1; cp = c & 0x1F; }
            else if (c >= 0xE0 && c <= 0xEF) { extra = 2; cp = c & 0x0F; }
            else if (c >= 0xF0 && c <= 0xF4) { extra = 3; cp = c & 0x07; }
            else { out += "\\ufffd"; ++i; continue; }
            bool ok = true;
            for (int k = 1; k <= extra; ++k) {
                unsigned char cc = (k <= (int)(s.size() - i - 1)) ? (unsigned char)s[i + k] : 0;
                if (cc < 0x80 || cc >= 0xC0) { ok = false; break; }
                cp = (cp << 6) + (cc & 0x3F);
            }
            if (ok && !(extra == 1 && cp < 0x80) && !(extra == 2 && cp < 0x800) && !(extra == 3 && cp < 0x10000) && cp <= 0x10FFFF) {
                char buf[16];
                if (cp > 0xFFFF) {
                    // BMP does not exist above U+FFFF; Python emits surrogate pairs.
                    unsigned long high = 0xD800 + ((cp - 0x10000) >> 10);
                    unsigned long low = 0xDC00 + ((cp - 0x10000) & 0x3FF);
                    char buf2[32];
                    std::snprintf(buf2, sizeof(buf2), "\\u%04x\\u%04x", (unsigned)high, (unsigned)low);
                    out += buf2;
                } else {
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)cp);
                    out += buf;
                }
                i += extra + 1;
            } else {
                out += "\\ufffd";
                ++i;
            }
        }
    }
    out += "\"";
    return out;
}

inline std::string json_write(const Json& j, int indent, int depth) {
    std::ostringstream out;
    if (j.type == Json::Type::Null) out << "null";
    else if (j.type == Json::Type::Bool) out << (j.b ? "true" : "false");
    else if (j.type == Json::Type::Number) {
        if (!j.raw.empty()) {
            out << j.raw;
        } else {
            double n = j.number;
            if (n == std::floor(n) && std::abs(n) < 1e15) {
                std::ostringstream ss;
                ss << std::fixed << std::setprecision(0) << n;
                out << ss.str();
            } else {
                out << std::setprecision(17) << n;
            }
        }
    } else if (j.type == Json::Type::String) out << json_escape(j.string);
    else if (j.type == Json::Type::Array) {
        if (j.array.empty()) { out << "[]"; return out.str(); }
        if (indent <= 0) {
            out << "[";
            for (size_t i = 0; i < j.array.size(); ++i) {
                if (i) out << ", ";
                out << json_write(j.array[i], 0, depth);
            }
            out << "]";
            return out.str();
        }
        std::string pad = std::string((depth + 1) * indent, ' ');
        std::string close = std::string(depth * indent, ' ');
        out << "[\n";
        for (size_t i = 0; i < j.array.size(); ++i) {
            out << pad << json_write(j.array[i], indent, depth + 1);
            if (i + 1 < j.array.size()) out << ",";
            out << "\n";
        }
        out << close << "]";
    } else if (j.type == Json::Type::Object) {
        if (j.object.empty()) { out << "{}"; return out.str(); }
        if (indent <= 0) {
            out << "{";
            for (size_t i = 0; i < j.object.size(); ++i) {
                if (i) out << ", ";
                out << json_escape(j.object[i].first) << ": " << json_write(j.object[i].second, 0, depth);
            }
            out << "}";
            return out.str();
        }
        std::string pad = std::string((depth + 1) * indent, ' ');
        std::string close = std::string(depth * indent, ' ');
        out << "{\n";
        for (size_t i = 0; i < j.object.size(); ++i) {
            out << pad << json_escape(j.object[i].first) << ": ";
            out << json_write(j.object[i].second, indent, depth + 1);
            if (i + 1 < j.object.size()) out << ",";
            out << "\n";
        }
        out << close << "}";
    }
    return out.str();
}

inline std::string to_json(const Json& j) { return json_write(j, 2, 0); }

// ---------------------------------------------------------------------------
// test harness
// ---------------------------------------------------------------------------
struct FailInfo { std::string location; std::string message; };
struct Fails { std::vector<FailInfo> v; };

inline Fails& pending() { static Fails f; return f; }

struct Suite { std::vector<std::pair<std::string, std::function<void()>>> tests; };
inline Suite& suite() { static Suite s; return s; }
struct Register {
    Register(const std::string& name, const std::function<void()>& fn) {
        suite().tests.push_back({name, fn});
    }
};

inline void note_fail(const char* expr, const char* file, int line) {
    pending().v.push_back({std::string(file) + ":" + std::to_string(line), expr});
}

inline void check(bool cond, const char* expr, const char* file, int line) {
    if (!cond) note_fail(expr, file, line);
}

template<typename T> std::string to_str(const T& v) { std::stringstream ss; ss << v; return ss.str(); }
inline std::string to_str(const std::string& s) { return s; }
inline std::string to_str(const char* s) { return s ? s : "(null)"; }

inline void check_eq(const std::string& a, const std::string& b, const char* expr, const char* file, int line) {
    if (a != b) {
        std::stringstream ss;
        ss << expr << " — got '" << a << "', want '" << b << "'";
        pending().v.push_back({std::string(file) + ":" + std::to_string(line), ss.str()});
    }
}

inline void check_approx(double got, double want, const char* expr, const char* file, int line, double tol = 1e-9) {
    if (std::abs(got - want) > tol) {
        std::stringstream ss;
        ss << expr << " — got " << got << ", want " << want;
        pending().v.push_back({std::string(file) + ":" + std::to_string(line), ss.str()});
    }
}

inline void check_contains(const std::string& hay, const std::string& needle, const char* expr, const char* file, int line) {
    if (hay.find(needle) == std::string::npos) {
        std::stringstream ss;
        ss << expr << " — string is missing '" << needle << "'";
        pending().v.push_back({std::string(file) + ":" + std::to_string(line), ss.str()});
    }
}

inline int run_all() {
    int failed = 0;
    int passed = 0;
    for (const auto& t : suite().tests) {
        pending().v.clear();
        t.second();
        if (pending().v.empty()) {
            ++passed;
            std::cout << "PASS  " << t.first << "\n";
        } else {
            ++failed;
            std::cout << "FAIL  " << t.first << "\n";
            for (const auto& f : pending().v) std::cout << "      " << f.location << "  " << f.message << "\n";
        }
    }
    std::cout << "\n" << passed << " passed, " << failed << " failed (" << (passed + failed) << " tests)\n";
    return failed == 0 ? 0 : 1;
}



// ---------------------------------------------------------------------------
// test macros (wire the harness functions above together)
// ---------------------------------------------------------------------------
#define TEST(name) \
    static void test_##name(); \
    static ::mc::Register register_##name(#name, test_##name); \
    static void test_##name()

#define CHECK(cond) ::mc::check((cond), #cond, __FILE__, __LINE__)
#define CHECK_EQ(a, b) ::mc::check_eq(::mc::to_str(a), ::mc::to_str(b), #a " == " #b, __FILE__, __LINE__)
#define CHECK_CONTAINS(hay, needle) ::mc::check_contains(::mc::to_str(hay), ::mc::to_str(needle), #hay " contains " #needle, __FILE__, __LINE__)
#define CHECK_APPROX(a, b) ::mc::check_approx((double)(a), (double)(b), #a " ~= " #b, __FILE__, __LINE__)

// ---------------------------------------------------------------------------
// floating-point formatting matching Python's json.dumps. Shortest round-trip,
// fixed notation up to exponent 16 (with ".0" left intact) like CPython.
// ---------------------------------------------------------------------------
inline std::string python_repr_float(double v) {
    if (std::isnan(v) || std::isinf(v)) return "0.0";
    if (v == 0.0) return std::signbit(v) ? "-0.0" : "0.0";
    int exp = (int)std::floor(std::log10(std::abs(v)));
    if (exp < -4 || exp >= 16) {
        for (int precision = 1; precision <= 17; ++precision) {
            char buf[64];
            int w = std::snprintf(buf, sizeof(buf), "%.*e", precision - 1, v);
            if (w <= 0 || w >= (int)sizeof(buf)) continue;
            std::string s(buf, w);
            double parsed;
            size_t idx;
            try { parsed = std::stod(s, &idx); } catch (const std::exception&) { continue; }
            if (parsed == v && idx == s.size()) {
                auto pos = s.find('e');
                auto mantissa = s.substr(0, pos);
                int expo = std::stoi(s.substr(pos + 1));
                auto dot = mantissa.find('.');
                if (dot != std::string::npos) {
                    while (!mantissa.empty() && mantissa.back() == '0') mantissa.pop_back();
                    if (!mantissa.empty() && mantissa.back() == '.') mantissa.pop_back();
                }
                char expBuf[16];
                std::snprintf(expBuf, sizeof(expBuf), "%+03d", expo);
                return mantissa + "e" + expBuf;
            }
        }
        return "0.0";
    }
    for (int precision = 1; precision <= 17; ++precision) {
        char buf[128];
        int w = std::snprintf(buf, sizeof(buf), "%.*f", precision, v);
        if (w <= 0 || w >= (int)sizeof(buf)) continue;
        std::string s(buf, w);
        double parsed;
        size_t idx;
        try { parsed = std::stod(s, &idx); } catch (const std::exception&) { continue; }
        if (parsed == v && idx == s.size()) {
            auto dot = s.find('.');
            if (dot != std::string::npos) {
                while (!s.empty() && s.back() == '0') s.pop_back();
                if (!s.empty() && s.back() == '.') s.pop_back();
            }
            if (s.find('.') == std::string::npos) s += ".0";
            return s;
        }
    }
    return "0.0";
}

}  // namespace mc
