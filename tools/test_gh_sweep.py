# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
import datetime as dt
import json
import sys
import tempfile
import unittest
import urllib.error
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))

import gh_sweep  # noqa: E402


def issue(number, comments=0, body="", updated="2026-12-20T10:00:00Z", title=None):
    return {"number": number, "title": title or f"issue {number}", "comments": comments, "body": body,
            "updated_at": updated, "user": {"login": "reporter"}}


def pull(number, state="open", draft=False, merged=False, title=None):
    return {"number": number, "title": title or f"pr {number}", "state": state, "draft": draft,
            "head": {"ref": f"branch-{number}"}, "updated_at": "2026-12-20T10:00:00Z",
            "merged_at": "2026-12-21T10:00:00Z" if merged else None, "closed_at": "2026-12-21T10:00:00Z"}


def fake_fetch(responses):
    calls = []

    def fetch(path):
        calls.append(path)
        key = path.split("?")[0].split("/repos/")[1]
        kind = key.split("/")[-1]
        if kind == "issues":
            return responses["issues"]
        if "state=open" in path:
            return responses["pulls_open"]
        return responses["pulls_closed"]
    fetch.calls = calls
    return fetch


class SweepTests(unittest.TestCase):
    def setUp(self):
        self.data = {
            "issues": [issue(1, comments=0), issue(2, comments=3, body="see log: https://github.com/user-attachments/files/9/x.log"),
                       issue(3, comments=1, body="plain")],
            "pulls_open": [pull(10, draft=True), pull(11)],
            "pulls_closed": [pull(9, state="closed", merged=True), pull(8, state="closed")],
        }

    def test_sections_are_filled_from_the_api_shape(self):
        result = gh_sweep.sweep("o/r", fake_fetch(self.data), previous=None)
        self.assertEqual([r["number"] for r in result["without_comment"]], [1])
        self.assertEqual([r["number"] for r in result["with_attachment"]], [2])
        self.assertEqual(len(result["new_or_changed"]), 3, "first sweep: everything is new")
        self.assertEqual([p["number"] for p in result["open_pulls"] if p["draft"]], [10])

    def test_pull_requests_are_not_counted_as_issues(self):
        self.data["issues"].append({**issue(50), "pull_request": {"url": "x"}})
        result = gh_sweep.sweep("o/r", fake_fetch(self.data), previous=None)
        self.assertNotIn(50, [r["number"] for r in result["issues"]])

    def test_second_sweep_reports_only_changes(self):
        first = gh_sweep.sweep("o/r", fake_fetch(self.data), previous=None)
        self.data["issues"][0] = issue(1, comments=0, updated="2026-12-23T08:00:00Z")
        self.data["issues"].append(issue(4))
        second = gh_sweep.sweep("o/r", fake_fetch(self.data), previous=first)
        self.assertEqual(sorted(r["number"] for r in second["new_or_changed"]), [1, 4])

    def test_merge_since_last_sweep_is_reported_once(self):
        first = gh_sweep.sweep("o/r", fake_fetch(self.data), previous=None)
        self.data["pulls_open"] = [pull(10, draft=True)]
        self.data["pulls_closed"] = [pull(11, state="closed", merged=True)] + self.data["pulls_closed"]
        second = gh_sweep.sweep("o/r", fake_fetch(self.data), previous=first)
        self.assertEqual([(p["number"], p["state"]) for p in second["finished_since_last"]], [(11, "merged")])
        third = gh_sweep.sweep("o/r", fake_fetch(self.data), previous=second)
        self.assertEqual(third["finished_since_last"], [], "already reported: not reported again")

    def test_markdown_lists_the_sections(self):
        text = gh_sweep.markdown(gh_sweep.sweep("o/r", fake_fetch(self.data), previous=None))
        self.assertIn("Read-only. Nothing was posted or changed.", text)
        self.assertIn("- #1 issue 1", text)
        self.assertIn("[draft] pr 10", text)

    def test_only_get_is_sent(self):
        seen = []

        def fake_urlopen(request, timeout=None):
            seen.append(request.get_method())
            return _Body(b"[]")

        with mock.patch.object(gh_sweep.urllib.request, "urlopen", side_effect=fake_urlopen):
            gh_sweep.http_get("/repos/o/r/issues?state=open", token="")
        self.assertEqual(seen, ["GET"])

    def test_rate_limit_is_a_clear_stop(self):
        err = urllib.error.HTTPError("u", 403, "rate", {}, None)
        with mock.patch.object(gh_sweep.urllib.request, "urlopen", side_effect=err):
            with self.assertRaises(gh_sweep.RateLimited):
                gh_sweep.http_get("/repos/o/r/issues", token="")

    def test_run_writes_files_and_the_token_is_not_in_them(self):
        with tempfile.TemporaryDirectory() as tmp:
            now = dt.datetime(2026, 12, 23, 9, 0, tzinfo=dt.timezone.utc)
            result, text = gh_sweep.run("o/r", "SECRET-TOKEN-VALUE", tmp, fetch=fake_fetch(self.data), now=now)
            folder = Path(tmp)
            self.assertTrue((folder / "last.json").exists())
            self.assertTrue((folder / "20261223T090000Z.md").exists())
            for path in folder.iterdir():
                self.assertNotIn("SECRET-TOKEN-VALUE", path.read_text(encoding="utf-8"))


class _Body:
    def __init__(self, data):
        self.data = data

    def __enter__(self):
        return self

    def __exit__(self, *a):
        return False

    def read(self):
        return self.data


if __name__ == "__main__":
    unittest.main()
