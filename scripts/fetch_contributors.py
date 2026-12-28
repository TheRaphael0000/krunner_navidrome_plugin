#!/usr/bin/env python3
"""Update plugin metadata Authors from GitHub API contributors.

Fetches contributors of TheRaphael0000/krunner_navidrome_plugin via
https://api.github.com/repos/TheRaphael0000/krunner_navidrome_plugin/contributors
and writes them (login as Name, sorted by contribution count) into the
"KPlugin.Authors" list of src/navidrome.json and
src/kcm_krunner_navidrome.json, which is what the Plasma plugin info /
About pages display. Existing authors are kept first; a GitHub login
that obviously matches an existing author name is not duplicated.

Usage:
    scripts/fetch_contributors.py [--print] [--repo OWNER/NAME]

Set GITHUB_TOKEN for higher rate limits (or private repos).
"""

import argparse
import json
import os
import sys
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
METADATA_FILES = [
    ROOT / "src" / "navidrome.json",
    ROOT / "src" / "kcm_krunner_navidrome.json",
]
DEFAULT_REPO = "TheRaphael0000/krunner_navidrome_plugin"


def _api_headers():
    headers = {"Accept": "application/vnd.github+json", "User-Agent": "krunner-navidrome-contributors"}
    token = os.environ.get("GITHUB_TOKEN")
    if token:
        headers["Authorization"] = f"Bearer {token}"
    return headers


def _get_pages(url, repo):
    headers = _api_headers()
    items = []
    while url:
        request = urllib.request.Request(url, headers=headers)
        try:
            with urllib.request.urlopen(request) as response:
                page = json.load(response)
                link = response.headers.get("Link", "")
        except urllib.error.HTTPError as e:
            sys.exit(f"error: GitHub API returned {e.code} {e.reason} for {repo}\n"
                     "hint: is the repo public? Set GITHUB_TOKEN to authenticate.")
        except urllib.error.URLError as e:
            sys.exit(f"error: could not reach GitHub API: {e.reason}")

        items.extend(page)
        url = None
        for part in link.split(","):
            if 'rel="next"' in part:
                url = part.split(";")[0].strip().strip("<>")
    return items


def fetch_contributors(repo):
    contributors = _get_pages(f"https://api.github.com/repos/{repo}/contributors?per_page=100", repo)
    # Bots are not listed as authors; API order is by contributions.
    contributors = [c for c in contributors if c.get("type") != "Bot"]
    if contributors:
        return contributors
    # The contributors endpoint lags behind pushes/history rewrites and can
    # return [] even though commits are attributed. Fall back to aggregating
    # the commits API by GitHub login (or author email/name if unlinked).
    print("contributors endpoint empty, falling back to commits API", file=sys.stderr)
    counts = {}
    for commit in _get_pages(f"https://api.github.com/repos/{repo}/commits?per_page=100", repo):
        author = commit.get("author") or {}
        if author.get("type") == "Bot" or str(author.get("login", "")).endswith("[bot]"):
            continue
        login = author.get("login") or commit["commit"]["author"].get("email") or commit["commit"]["author"].get("name")
        counts[login] = counts.get(login, 0) + 1
    return [{"login": login, "contributions": n} for login, n in sorted(counts.items(), key=lambda kv: -kv[1])]


def merge_authors(existing, contributors):
    merged = [dict(a) for a in existing]
    known = [a.get("Name", "").lower() for a in merged]
    for contributor in contributors:
        login = contributor["login"]
        lowered = login.lower()
        # Skip duplicates, including obvious matches (e.g. "Raphael" vs login "TheRaphael0000").
        if any(name and (name in lowered or lowered in name) for name in known):
            continue
        merged.append({"Name": login})
        known.append(lowered)
    return merged


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--repo", default=DEFAULT_REPO, help=f"OWNER/NAME (default: {DEFAULT_REPO})")
    parser.add_argument("--print", action="store_true", help="only print contributors, do not modify files")
    args = parser.parse_args()

    contributors = fetch_contributors(args.repo)
    if not contributors:
        print("warning: GitHub API returned no contributors - commits may not be "
              "pushed yet, or their author email is not linked to a GitHub account. "
              "Existing Authors are kept unchanged.", file=sys.stderr)
    print(f"{len(contributors)} contributor(s) for {args.repo}:")
    for c in contributors:
        print(f"  {c['login']} ({c.get('contributions', '?')} commits)")

    if args.print:
        return

    for path in METADATA_FILES:
        data = json.loads(path.read_text())
        authors = merge_authors(data.get("KPlugin", {}).get("Authors", []), contributors)
        data.setdefault("KPlugin", {})["Authors"] = authors
        path.write_text(json.dumps(data, indent=4, ensure_ascii=False) + "\n")
        print(f"updated {path.relative_to(ROOT)}: Authors={[a.get('Name') for a in authors]}")


if __name__ == "__main__":
    main()
