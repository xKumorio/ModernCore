#!/usr/bin/env python3
"""Regenerate auto-managed blocks in README.md / README_RU.md.

Usage:
  python tools/update_readme.py           rewrite both READMEs
  python tools/update_readme.py --check   exit 1 if either README is stale (CI gate)

Blocks are wrapped in <!-- AUTO:name --> ... <!-- /AUTO:name --> markers, which are
invisible when rendered. The tool only touches the content between the markers and
leaves everything outside it alone. Three blocks are supported:
  version  - latest release tag from git, e.g. `ModernCore v1.5`
  lines    - total source lines across src/, e.g. 86,007 lines
  tree     - the src/ directory listing with per-directory file/line counts
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
READMES = ["README.md", "README_RU.md"]
VERSION_H = ROOT / "src" / "core" / "version.h"

SUPPORTED_EXTS = {".cpp", ".h", ".hlsl"}
MARKER_OPEN = "<!-- AUTO:{name} -->"
MARKER_CLOSE = "<!-- /AUTO:{name} -->"

TEXT = {
    "README.md": {
        "file_noun": "file",
        "lines_noun": "line",
        "total": "Total",
        "tests": "Tests",
    },
    "README_RU.md": {
        "file_noun": ("файл", "файла", "файлов"),
        "lines_noun": ("строка", "строки", "строк"),
        "total": "Всего",
        "tests": "Тесты",
    },
}


def plural(n, nouns):
    if isinstance(nouns, str):
        return nouns + ("s" if n != 1 else "")
    one, few, many = nouns
    n = abs(n) % 100
    if 11 <= n <= 19:
        return many
    n = n % 10
    if n == 1:
        return one
    if 2 <= n <= 4:
        return few
    return many


def file_label(lang, n):
    return f"{n} {plural(n, lang['file_noun'])}"


def line_label(lang, n):
    return f"{n:,} {plural(n, lang['lines_noun'])}"


def run_git(args):
    proc = subprocess.run(["git", "-C", str(ROOT)] + args,
                          capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        return ""
    return proc.stdout.strip()


def _tag_sort_key(tag):
    m = re.match(r"^v?(\d+(?:\.\d+)*)(?:-(.+))?$", tag.strip())
    if not m:
        return ((), 0, tag)
    nums = tuple(int(p) for p in m.group(1).split("."))
    pre = m.group(2)
    # Stable release (no prerelease suffix) sorts above prereleases of the same version (e.g. v1.4 > v1.4-beta).
    return (nums, 1 if pre is None else 0, pre or "")


def latest_tag():
    tags = [t.strip() for t in run_git(["tag"]).splitlines() if t.strip()]
    if not tags:
        return "unknown"
    return max(tags, key=_tag_sort_key)


def version_label():
    """The major.minor the build identifies itself as, from src/core/version.h."""
    try:
        text = VERSION_H.read_text(encoding="utf-8")
    except OSError:
        return None
    match = re.search(r'#define\s+MC_VERSION_LABEL\s+"(\d+\.\d+)', text)
    return match.group(1) if match else None


def label_differs_from_tag(tag, label=None):
    """True when src/core/version.h and the newest tag name different versions.

    The block is filled from `git tag`, so between "call this build 1.5" and "tag v1.5" the README keeps
    saying v1.4. That is the correct answer for the tags that exist, so --check must not fail on it - but it
    happens silently, which is how main kept advertising 1.4 while the 1.5 release was being prepared.
    """
    label = version_label() if label is None else label
    if not label or not tag:
        return False
    match = re.match(r"^v?(\d+(?:\.\d+)*)", tag.strip())
    return bool(match) and match.group(1) != label


def count_lines(path):
    try:
        return len(path.read_text(encoding="utf-8", errors="replace").splitlines())
    except Exception:
        return 0


def dir_counts(repo):
    src = repo / "src"
    out = {}
    for d in sorted((p for p in src.iterdir() if p.is_dir()), key=lambda p: p.name):
        files = [f for f in d.rglob("*") if f.is_file() and f.suffix.lower() in SUPPORTED_EXTS]
        out[d.name] = (len(files), sum(count_lines(f) for f in files))
    return out


def count_root_files(repo):
    src = repo / "src"
    files = [f for f in src.iterdir() if f.is_file() and f.suffix.lower() in SUPPORTED_EXTS]
    return len(files), sum(count_lines(f) for f in files)


def test_file_count(repo):
    return len(list((repo / "tests").glob("*.cpp")))


SUFFIX_RE = re.compile(r"\s*\([\d,\.]+\s*\w[\w ]*,\s*[\d,\.]+\s*\w[\w ]*\)\s*$")


def parse_descriptions(block_text):
    descriptions = {}
    for line in block_text.splitlines():
        m = re.match(r"^\s*([a-zA-Z_][\w-]*)/(.*)$", line.strip())
        if not m:
            continue
        dirname = m.group(1)
        descriptions[dirname] = SUFFIX_RE.sub("", m.group(2).strip()).strip()
    return descriptions


def render_tree(counts_by_dir, root_files_total, old_block_text, tests, lang):
    descriptions = parse_descriptions(old_block_text)
    lines = ["```text", "src/"]
    for name, (files, ln) in sorted(counts_by_dir.items()):
        desc = descriptions.get(name, "")
        line = f"  {name}/"
        if desc:
            line += f"  {desc}"
        line += f"  ({file_label(lang, files)}, {line_label(lang, ln)})"
        lines.append(line)
    files_total = sum(f for f, _ in counts_by_dir.values()) + root_files_total[0]
    lines_total = sum(l for _, l in counts_by_dir.values()) + root_files_total[1]
    lines.append(f"  {lang['total']}: {file_label(lang, files_total)}, {line_label(lang, lines_total)}")
    lines.append(f"  {lang['tests']}: {tests}")
    lines.append("```")
    return "\n".join(lines) + "\n"


def _block_content(text, name):
    open_marker = MARKER_OPEN.format(name=name)
    close_marker = MARKER_CLOSE.format(name=name)
    start = text.index(open_marker) + len(open_marker)
    end = text.index(close_marker, start)
    return text[start:end]


def replace_block(text, name, content):
    open_marker = MARKER_OPEN.format(name=name)
    close_marker = MARKER_CLOSE.format(name=name)
    start = text.index(open_marker) + len(open_marker)
    end = text.index(close_marker, start)
    return text[:start] + content + text[end:]


def render_readme(path, tags, counts_by_dir, root_total, tests, lang):
    text = path.read_text(encoding="utf-8")
    total_lines = sum(l for _, l in counts_by_dir.values()) + root_total[1]

    text = replace_block(text, "version", f"`ModernCore {tags}`")
    text = replace_block(text, "lines", f"{total_lines:,} {plural(total_lines, lang['lines_noun'])}")
    text = replace_block(text, "tree", "\n" + render_tree(counts_by_dir, root_total, _block_content(text, "tree"), tests, lang))
    return text


def main():
    parser = argparse.ArgumentParser(description="Regenerate auto-managed blocks in the READMEs.")
    parser.add_argument("--check", action="store_true",
                        help="exit 1 if any README is stale instead of rewriting")
    args = parser.parse_args()

    counts_by_dir = dir_counts(ROOT)
    root_total = count_root_files(ROOT)
    tests = test_file_count(ROOT)
    tags = latest_tag()
    label = version_label()
    if label_differs_from_tag(tags, label):
        print(f"WARN: src/core/version.h says {label}, the newest tag is {tags} - the version block keeps "
              f"{tags} until the release tag exists (git tag v{label} <commit> && python tools/update_readme.py)",
              file=sys.stderr)

    changed = []
    for name in READMES:
        path = ROOT / name
        if not path.exists():
            continue
        lang = TEXT[name]
        fresh = render_readme(path, tags, counts_by_dir, root_total, tests, lang)
        if fresh != path.read_text(encoding="utf-8"):
            changed.append(name)
            if not args.check:
                path.write_text(fresh, encoding="utf-8")

    if args.check:
        if changed:
            for name in changed:
                print(f"FAIL: {name} is stale (run tools/update_readme.py)", file=sys.stderr)
            return 1
        print("OK: README files are in sync with the tree.")
        return 0

    if changed:
        for name in changed:
            print(f"updated {name}")
    else:
        print("unchanged")


if __name__ == "__main__":
    sys.exit(main())
