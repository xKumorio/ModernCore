// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regenerate auto-managed blocks in the READMEs.
//
//   update_readme.exe          rewrite README.md / README_RU.md in place
//   update_readme.exe --check  exit 1 if either README is stale (CI gate)

#include "mc_common.h"
#include "update_readme.h"

int main(int argc, char** argv) {
    bool check = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--check") check = true;
        else {
            std::cerr << "usage: update_readme [--check]\n";
            return 2;
        }
    }

    auto root = mc::find_repo_root();
    if (root.empty()) {
        std::cerr << "cannot find repo root\n";
        return 2;
    }

    auto counts_by_dir = mc::dir_counts(root);
    auto root_total = mc::count_root_files(root);
    auto tests = mc::test_file_count(root);
    auto tags = mc::latest_tag(root);

    std::vector<std::string> changed;
    for (const auto& name : mc::kReadmeFiles) {
        auto path = root + "/" + name;
        if (!std::filesystem::exists(path)) continue;
        auto [fresh, is_stale] = mc::render_one(root, name, tags, counts_by_dir, root_total, tests);
        if (is_stale) {
            changed.push_back(name);
            if (!check) {
                if (!mc::write_text(path, fresh)) {
                    std::cerr << "cannot write " << path << "\n";
                    return 1;
                }
            }
        }
    }

    if (check) {
        if (!changed.empty()) {
            for (const auto& name : changed) std::cerr << "FAIL: " << name << " is stale (run tools/update_readme)\n";
            return 1;
        }
        std::cout << "OK: README files are in sync with the tree.\n";
        return 0;
    }

    if (changed.empty()) std::cout << "unchanged\n";
    else for (const auto& name : changed) std::cout << "updated " << name << "\n";
    return 0;
}
