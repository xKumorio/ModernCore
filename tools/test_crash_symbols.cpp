// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Tests for tools/crash_symbols.h. Run: test_crash_symbols

#include <filesystem>
#include "crash_symbols.h"

static const std::string kHeaderText = R"(
constexpr uintptr_t kDefaultRenderCB           = 0x00756DF0u;
constexpr uintptr_t kD3D9AtomicAllInOne        = 0x007575F0u;
constexpr uintptr_t kD3D9DefaultInstance       = 0x007578C0u;
constexpr uintptr_t kD3D9DefaultReinstance     = 0x00758270u;
constexpr uint16_t  kExeCheckVal               = 0x94BFu;
constexpr uint32_t  kProfileImageBase          = 0x00400000u;
constexpr uintptr_t kDuplicate                 = 0x007578C0u;
constexpr uintptr_t kOutsideImage              = 0x7FFE0000u;
)";

TEST(parse_code_addresses_only_in_order) {
    auto symbols = mc::parse_crash_symbols(kHeaderText);
    CHECK(symbols.size() == 4);
    CHECK_EQ(symbols.size() > 0 ? symbols[0].name : "", "kDefaultRenderCB");
    CHECK_EQ(symbols.size() > 1 ? symbols[1].name : "", "kD3D9AtomicAllInOne");
    CHECK_EQ(symbols.size() > 2 ? symbols[2].name : "", "kD3D9DefaultInstance");
    CHECK_EQ(symbols.size() > 3 ? symbols[3].name : "", "kD3D9DefaultReinstance");
    for (const auto& s : symbols) {
        CHECK(s.name != "kExeCheckVal");
        CHECK(s.name != "kOutsideImage");
        CHECK(s.name != "kProfileImageBase");
    }
}

TEST(duplicate_address_keeps_first_name) {
    auto symbols = mc::parse_crash_symbols(kHeaderText);
    int count = 0;
    for (const auto& s : symbols) count += s.name == "kD3D9DefaultInstance";
    CHECK_EQ(count, 1);
    for (const auto& s : symbols) CHECK(s.name != "kDuplicate");
}

TEST(empty_header_gives_no_symbols) {
    CHECK(mc::parse_crash_symbols("").empty());
    CHECK(mc::parse_crash_symbols(std::string()).empty());
}

TEST(nearest_symbol_below_address) {
    auto symbols = mc::parse_crash_symbols(kHeaderText);
    mc::CrashHit hit;
    CHECK(mc::symbolize(0x007580A0, symbols, hit));
    CHECK_EQ(hit.symbol.name, "kD3D9DefaultInstance");
    CHECK_EQ(hit.offset(), 0x007580A0 - 0x007578C0);
    CHECK(hit.near());
}

TEST(far_symbol_is_flagged) {
    auto symbols = mc::parse_crash_symbols(kHeaderText);
    mc::CrashHit hit;
    CHECK(mc::symbolize(0x0075F000, symbols, hit));
    CHECK(!hit.near());
}

TEST(address_below_first_symbol_has_no_name) {
    auto symbols = mc::parse_crash_symbols(kHeaderText);
    mc::CrashHit hit;
    CHECK(!mc::symbolize(0x00300000, symbols, hit));
}

TEST(describe_builds_comment_line) {
    auto symbols = mc::parse_crash_symbols(kHeaderText);
    auto text = mc::describe(0x007580A0, symbols);
    CHECK(text.find("`0x007580A0` = `kD3D9DefaultInstance`") == 0);
    CHECK_CONTAINS(text, "+ 0x7E0");
    CHECK_EQ(mc::describe(0x00300000, symbols), "");
}

TEST(hooked_flag) {
    auto symbols = mc::parse_crash_symbols(kHeaderText);
    mc::CrashHit hit;
    CHECK(mc::symbolize(0x007580A0, symbols, hit));
    CHECK(hit.hooked());
    mc::Symbol plain{"kPlain", 0x00400000};
    mc::CrashHit hit2 = {plain, 0x00400010};
    CHECK(!hit2.hooked());
}

TEST(repository_header_parses) {
    auto table = mc::load_crash_symbols(mc::find_repo_root() + "/src/core/gta_addrs.h");
    CHECK(table.size() > 50);
    bool found = false;
    for (const auto& s : table) found = found || s.name == "kD3D9DefaultInstance";
    CHECK(found);
}

TEST(missing_header_is_not_an_error) {
    auto table = mc::load_crash_symbols("/nonexistent/gta_addrs.h");
    CHECK(table.empty());
    std::string path = mc::find_repo_root() + "/src/core/gta_addrs.h";
    CHECK(std::filesystem::exists(path));
}

TEST(default_table_is_loaded_once) {
    mc::crash_symbols_reset_cache();
    const auto& a = mc::crash_symbols_table();
    CHECK(a.size() > 50);
    int before = mc::crash_symbols_load_count();
    const auto& b = mc::crash_symbols_table();
    CHECK_EQ(mc::crash_symbols_load_count(), before);
    const auto& c = mc::crash_symbols_table();
    CHECK_EQ(&a[0], &c[0]);
    CHECK(b.size() == a.size());
    mc::crash_symbols_reset_cache();
}

int main() { return mc::run_all(); }
