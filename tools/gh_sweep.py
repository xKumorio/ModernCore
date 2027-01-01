# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Stage 6: read-only sweep of issues and pull requests, compared with the previous sweep.

Makes GET requests only (the code refuses any other method). Output:
  - a Markdown summary on stdout (and in build/automation-history/sweep/<stamp>.md);
  - a JSON record (same folder), and build/automation-history/sweep/last.json for the next comparison.

Sections: issues without any comment, issues with a log or attachment in the body, new or updated
issues since the last sweep, open draft and ready PRs, and PRs merged or closed since the last sweep.

The token is read from the GITHUB_TOKEN environment variable only. It is never written to a file or
to the output. Without a token the API allows few requests per hour; the tool then stops with a
message instead of retrying.

Limits: "no comment" means the issue's comment counter is zero; it does not read who replied.
Comment bodies are not fetched, so an attachment that appears only in a comment is not seen.
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import re
import sys
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
API = "https://api.github.com"
ATTACHMENT = re.compile(r"https://github\.com/user-attachments/|\.log\b|\.zip\b|\.txt\b|!\[", re.IGNORECASE)
DEFAULT_REPO = "xKumorio/ModernCore"
PAGES = 5


class RateLimited(RuntimeError):
    pass


def http_get(path, token):
    """One GET request. Refuses anything that is not a GET."""
    request = urllib.request.Request(API + path, method="GET")
    request.add_header("Accept", "application/vnd.github+json")
    request.add_header("User-Agent", "moderncore-automation")
    if token:
        request.add_header("Authorization", f"Bearer {token}")
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            return json.load(response)
    except urllib.error.HTTPError as exc:
        if exc.code in (403, 429):
            raise RateLimited(f"GitHub answered {exc.code}; set GITHUB_TOKEN or try later") from exc
        raise


def paged(fetch, path, params):
    items = []
    for page in range(1, PAGES + 1):
        query = "&".join(f"{k}={v}" for k, v in {**params, "per_page": 100, "page": page}.items())
        batch = fetch(f"{path}?{query}")
        items.extend(batch)
        if len(batch) < 100:
            break
    return items


def sweep(repo, fetch, previous=None, now=None):
    issues_raw = paged(fetch, f"/repos/{repo}/issues", {"state": "open"})
    pulls_open = paged(fetch, f"/repos/{repo}/pulls", {"state": "open"})
    pulls_closed = paged(fetch, f"/repos/{repo}/pulls", {"state": "closed", "sort": "updated", "direction": "desc"})
    issues = [i for i in issues_raw if "pull_request" not in i]
    prev_seen = {i["number"]: i["updated_at"] for i in (previous or {}).get("issues", [])}
    prev_pulls = {p["number"]: p["state"] for p in (previous or {}).get("pulls", [])}

    rows = []
    for issue in issues:
        row = {"number": issue["number"], "title": issue["title"], "updated_at": issue["updated_at"],
               "comments": issue.get("comments", 0), "author": (issue.get("user") or {}).get("login", "?"),
               "has_attachment": bool(ATTACHMENT.search(issue.get("body") or "")),
               "is_new": issue["number"] not in prev_seen,
               "changed": issue["number"] in prev_seen and prev_seen[issue["number"]] != issue["updated_at"]}
        rows.append(row)

    open_pulls = [{"number": p["number"], "title": p["title"], "draft": bool(p.get("draft")),
                   "head": p["head"]["ref"], "updated_at": p["updated_at"]} for p in pulls_open]
    closed_now = [{"number": p["number"], "title": p["title"],
                   "state": "merged" if p.get("merged_at") else "closed", "closed_at": p.get("closed_at")}
                  for p in pulls_closed]
    # A PR is "finished since last sweep" when it was open then and is closed now, or when it is
    # closed now and the last sweep did not know it at all.
    finished = [p for p in closed_now if prev_pulls.get(p["number"]) in ("open", None) and (
        prev_pulls.get(p["number"]) == "open" or (previous is not None and p["number"] not in prev_pulls))]
    states = [{"number": p["number"], "state": "open"} for p in open_pulls] + \
             [{"number": p["number"], "state": p["state"]} for p in closed_now]
    return {
        "repo": repo,
        "stamp": (now or dt.datetime.now(dt.timezone.utc)).strftime("%Y%m%dT%H%M%SZ"),
        "issues": rows,
        "pulls": states,
        "open_pulls": open_pulls,
        "finished_since_last": finished,
        "without_comment": [r for r in rows if r["comments"] == 0],
        "with_attachment": [r for r in rows if r["has_attachment"]],
        "new_or_changed": [r for r in rows if r["is_new"] or r["changed"]],
    }


def markdown(result):
    def line(row):
        return f"- #{row['number']} {row['title']}"
    out = [f"# Sweep of {result['repo']} ({result['stamp']})", "", "Read-only. Nothing was posted or changed.", ""]
    sections = [
        ("Issues without any comment", result["without_comment"]),
        ("Issues with a log or attachment in the body", result["with_attachment"]),
        ("New or updated since the last sweep", result["new_or_changed"]),
    ]
    for title, rows in sections:
        out.append(f"## {title} ({len(rows)})")
        out.extend(line(r) for r in rows[:50]) if rows else out.append("- none")
        out.append("")
    out.append(f"## Open pull requests ({len(result['open_pulls'])})")
    for p in result["open_pulls"]:
        out.append(f"- #{p['number']} {'[draft] ' if p['draft'] else ''}{p['title']} (`{p['head']}`)")
    if not result["open_pulls"]:
        out.append("- none")
    out.append("")
    out.append(f"## Merged or closed since the last sweep ({len(result['finished_since_last'])})")
    out.extend(f"- #{p['number']} {p['state']}: {p['title']}" for p in result["finished_since_last"]) \
        if result["finished_since_last"] else out.append("- none")
    return "\n".join(out) + "\n"


def run(repo, token, folder, fetch=None, now=None):
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    last = folder / "last.json"
    previous = json.loads(last.read_text(encoding="utf-8")) if last.exists() else None
    fetch = fetch or (lambda path: http_get(path, token))
    result = sweep(repo, fetch, previous, now)
    text = markdown(result)
    (folder / f"{result['stamp']}.md").write_text(text, encoding="utf-8")
    (folder / f"{result['stamp']}.json").write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n",
                                                    encoding="utf-8")
    last.write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return result, text


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--repo", default=DEFAULT_REPO)
    parser.add_argument("--folder", type=Path, default=ROOT / "build" / "automation-history" / "sweep")
    args = parser.parse_args(argv)
    try:
        _, text = run(args.repo, os.environ.get("GITHUB_TOKEN", ""), args.folder)
    except RateLimited as exc:
        print(f"stopped: {exc}", file=sys.stderr)
        return 2
    except urllib.error.URLError as exc:
        print(f"stopped: network error ({exc.reason})", file=sys.stderr)
        return 2
    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
