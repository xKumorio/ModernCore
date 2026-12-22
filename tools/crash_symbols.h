// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Turn a crash address from a report into a name from src/core/gta_addrs.h.
// Pure parsing, no game binary and no network: the header already lists every
// address ModernCore knows about, so the nearest entry below the faulting
// address plus the offset is usually enough to tell which function the
// reporter crashed in.
//
// Library, no own CLI: tools/triage_rules.h includes it and
// tools/test_crash_symbols.cpp tests it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>
#include "mc_common.h"

namespace mc {

// constexpr uintptr_t kName = 0x005D9900u;
inline const std::regex kCrashSymbolsEntry{R"(constexpr\s+uintptr_t\s+(k\w+)\s*=\s*(0x[0-9A-Fa-f]+)u?\s*;)"};

// GTA's own image: code starts at the PE base, the last static data sits below 16 MiB.
inline constexpr uint32_t kCrashSymbolsImageMin = 0x00400000u;
inline constexpr uint32_t kCrashSymbolsImageMax = 0x01000000u;
// An offset larger than this means the nearest known name is probably a different function.
inline constexpr uint32_t kCrashSymbolsNearOffset = 0x2000;

// Names ModernCore hooks or reads inside; naming them tells the reader whose code this is.
inline const std::vector<std::string> kCrashSymbolsHooked{
    "kDefaultRenderCB", "kD3D9AtomicAllInOne", "kD3D9DefaultInstance",
    "kD3D9DefaultReinstance", "kCarEnvMapRenderCB"
};

inline bool is_hooked_symbol(const std::string& name) {
    return std::find(kCrashSymbolsHooked.begin(), kCrashSymbolsHooked.end(), name) != kCrashSymbolsHooked.end();
}

struct Symbol { std::string name; uint32_t address; };

// Every code address in the file, sorted, without duplicates (first name wins).
inline std::vector<Symbol> parse_crash_symbols(const std::string& text) {
    std::map<uint32_t, std::string> by_addr;
    auto first = std::sregex_iterator(text.begin(), text.end(), kCrashSymbolsEntry);
    auto last = std::sregex_iterator();
    for (auto it = first; it != last; ++it) {
        auto name = (*it)[1].str();
        uint32_t value = (uint32_t)std::stoul((*it)[2].str(), nullptr, 16);
        if (value < kCrashSymbolsImageMin || value >= kCrashSymbolsImageMax) continue;
        if (by_addr.find(value) == by_addr.end()) by_addr[value] = name;
    }
    std::vector<Symbol> out;
    out.reserve(by_addr.size());
    for (const auto& kv : by_addr) out.push_back({kv.second, kv.first});
    return out;
}

inline std::vector<Symbol> load_crash_symbols(const std::string& path) {
    std::string text = read_text(path);
    if (text.empty()) return {};
    return parse_crash_symbols(text);
}

// The nearest symbol at or below the address. Returned pointer is into the
// caller's vector, or nullptr when nothing is in range.
inline const Symbol* nearest_symbol(uint32_t address, const std::vector<Symbol>& symbols) {
    if (symbols.empty()) return nullptr;
    auto upper = std::upper_bound(symbols.begin(), symbols.end(), address,
                                   [](uint32_t a, const Symbol& s) { return a < s.address; });
    if (upper == symbols.begin()) return nullptr;
    return &(*(upper - 1));
}

struct CrashHit {
    Symbol symbol;
    uint32_t address;
    uint32_t offset() const { return address - symbol.address; }
    bool near() const { return offset() <= kCrashSymbolsNearOffset; }
    bool hooked() const { return is_hooked_symbol(symbol.name); }

    std::string describe() const {
        std::ostringstream ss;
        ss << "`0x" << std::uppercase << std::hex << std::setfill('0') << std::setw(8) << address
           << "` = `" << symbol.name << "` + 0x" << std::hex << address - symbol.address;
        std::string text = ss.str();
        if (!near()) text += " (далеко от имени, возможно другая функция)";
        return text;
    }
};

inline bool symbolize(uint32_t address, const std::vector<Symbol>& symbols, CrashHit& out) {
    const Symbol* best = nearest_symbol(address, symbols);
    if (!best) return false;
    out.symbol = *best;
    out.address = address;
    return true;
}

// Lazy cache of the repository's own table.
struct LazyTable { std::vector<Symbol> symbols; int load_count = 0; bool loaded = false; };
inline LazyTable& crash_symbols_lazy() {
    static LazyTable t;
    return t;
}

inline const std::vector<Symbol>& crash_symbols_table() {
    auto& t = crash_symbols_lazy();
    if (!t.loaded) {
        t.symbols = load_crash_symbols(mc::find_repo_root() + "/src/core/gta_addrs.h");
        t.loaded = true;
        ++t.load_count;
    }
    return t.symbols;
}

inline std::string describe(uint32_t address, const std::vector<Symbol>& symbols) {
    CrashHit hit;
    if (!symbolize(address, symbols, hit)) return "";
    return hit.describe();
}

inline int crash_symbols_load_count() { return crash_symbols_lazy().load_count; }

inline void crash_symbols_reset_cache() {
    auto& t = crash_symbols_lazy();
    t.symbols.clear();
    t.loaded = false;
    t.load_count = 0;
}

}  // namespace mc
