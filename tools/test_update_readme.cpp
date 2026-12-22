// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Tests for tools/update_readme.h. Run: test_update_readme

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include "mc_common.h"
#include "update_readme.h"

static std::string make_tree(const std::string& root) {
    namespace fs = std::filesystem;
    fs::remove_all(root);
    fs::create_directories(root + "/src/core");
    fs::create_directories(root + "/src/gfx");
    fs::create_directories(root + "/tests");
    mc::write_text(root + "/src/core/a.cpp", "int one() { return 1; }\nint two() { return 2; }\n");
    mc::write_text(root + "/src/core/b.h", "// b\n");
    mc::write_text(root + "/src/gfx/x.cpp", "int one() { return 1; }\n");
    mc::write_text(root + "/src/notes.txt", "not counted\ntwo lines\n");
    mc::write_text(root + "/tests/t.cpp", "int main() { return 0; }\n");
    mc::write_text(root + "/tests/u.cpp", "int main() { return 0; }\n");
    return root;
}

TEST(plurals_use_russian_forms) {
    CHECK_EQ(mc::plural_ru(1, "файл", "файла", "файлов"), "файл");
    CHECK_EQ(mc::plural_ru(2, "файл", "файла", "файлов"), "файла");
    CHECK_EQ(mc::plural_ru(5, "файл", "файла", "файлов"), "файлов");
    CHECK_EQ(mc::plural_ru(21, "строка", "строки", "строк"), "строка");
    CHECK_EQ(mc::plural_ru(22, "строка", "строки", "строк"), "строки");
    CHECK_EQ(mc::plural_ru(15, "строка", "строки", "строк"), "строк");
    CHECK_EQ(mc::plural_ru(111, "строка", "строки", "строк"), "строк");
}

TEST(english_nouns_get_s_suffix) {
    CHECK_EQ(mc::plural_files(1, mc::text_for("README.md")), "file");
    CHECK_EQ(mc::plural_files(2, mc::text_for("README.md")), "files");
    CHECK_EQ(mc::plural_lines(1, mc::text_for("README.md")), "line");
    CHECK_EQ(mc::plural_lines(7, mc::text_for("README.md")), "lines");
}

TEST(line_label_uses_thousands_separator) {
    CHECK_EQ(mc::line_label(mc::text_for("README.md"), 145509), "145,509 lines");
    CHECK_EQ(mc::line_label(mc::text_for("README_RU.md"), 145509), "145,509 строк");
}

TEST(dir_counts_skips_unsupported_extensions_and_root_files_are_separate) {
    auto root = make_tree("/tmp/update_readme_test_src");
    auto counts = mc::dir_counts(root);
    CHECK_EQ(counts.at("core").first, 2);
    CHECK_EQ(counts.at("core").second, 3);
    CHECK_EQ(counts.at("gfx").first, 1);
    CHECK_EQ(counts.at("gfx").second, 1);
    auto root_total = mc::count_root_files(root);
    CHECK_EQ(root_total.first, 0);  // notes.txt is not a supported ext
    CHECK_EQ(mc::test_file_count(root), 2);
}

TEST(tree_rendering_keeps_descriptions_and_totals) {
    auto root = make_tree("/tmp/update_readme_test_src2");
    auto counts = mc::dir_counts(root);
    auto root_total = mc::count_root_files(root);
    auto text = mc::text_for("README.md");
    auto old = "src/\n  core/  конфиг, логи  (2 files, 3 lines)\n  gfx/  render\n";
    auto tree = mc::render_tree(counts, root_total, old, 2, "README.md");
    CHECK_CONTAINS(tree, "src/");
    CHECK_CONTAINS(tree, "  core/  конфиг, логи  (2 files, 3 lines)");
    CHECK_CONTAINS(tree, "  gfx/  render  (1 file, 1 line)");
    CHECK_CONTAINS(tree, "  Total: 3 files, 4 lines");
    CHECK_CONTAINS(tree, "  Tests: 2");
}

TEST(replacing_tree_block_round_trips) {
    auto text = "# Title\n<!-- AUTO:tree -->\nold\n<!-- /AUTO:tree -->\ntail\n";
    auto fresh = mc::replace_block(text, "tree", "\nnew\n");
    CHECK_CONTAINS(fresh, "<!-- AUTO:tree -->\nnew\n<!-- /AUTO:tree -->");
    CHECK_CONTAINS(fresh, "tail\n");
}

TEST(version_block_renders_latest_tag) {
    auto root = make_tree("/tmp/update_readme_test_src3");
    auto mkreadme = root + "/README.md";
    mc::write_text(mkreadme, "# x\n<!-- AUTO:version -->`v0`<!-- /AUTO:version -->\n<!-- AUTO:lines -->1 line<!-- /AUTO:lines -->\n<!-- AUTO:tree -->\n<!-- /AUTO:tree -->\n");
    auto counts = mc::dir_counts(root);
    auto root_total = mc::count_root_files(root);
    auto fresh = mc::render_readme(mkreadme, "v9.9", counts, root_total, 2, "README.md");
    CHECK_CONTAINS(fresh, "<!-- AUTO:version -->`ModernCore v9.9`<!-- /AUTO:version -->");
    CHECK_CONTAINS(fresh, "<!-- AUTO:lines -->4 lines<!-- /AUTO:lines -->");
}

TEST(render_one_reports_stale_and_unchanged) {
    auto root = make_tree("/tmp/update_readme_test_src4");
    auto mkreadme = root + "/README.md";
    auto counts = mc::dir_counts(root);
    auto root_total = mc::count_root_files(root);
    auto current = mc::read_text(mkreadme);
    // write a stale body
    mc::write_text(mkreadme, current.empty() ? "<!-- AUTO:version -->`v0`<!-- /AUTO:version -->\n" : current);
    auto [fresh, is_stale] = mc::render_one(root, "README.md", "v9.9", counts, root_total, 2);
    CHECK(is_stale);
    mc::write_text(mkreadme, fresh);
    auto [fresh2, is_stale2] = mc::render_one(root, "README.md", "v9.9", counts, root_total, 2);
    CHECK(!is_stale2);
}

int main() { return mc::run_all(); }
