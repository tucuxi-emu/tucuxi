#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Apply tools/github/project.json (labels, milestones, starter issues) to a
GitHub repository.

    GITHUB_TOKEN=... python3 tools/github/bootstrap.py OWNER/REPO [--dry-run]

The token needs the "Issues: read and write" permission (a fine-grained token)
or the "repo" scope. The script is idempotent: labels are created or updated,
milestones and issues are created only when none with the same title exists
(open or closed), so it is safe to run again after editing project.json.
"""

import argparse
import json
import os
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

API = "https://api.github.com"
PROJECT = Path(__file__).resolve().parent / "project.json"


def load(path=PROJECT):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def validate(project):
    """Return a list of problems; empty when the file is consistent."""
    problems = []
    labels = [label["name"] for label in project.get("labels", [])]
    milestones = [m["title"] for m in project.get("milestones", [])]
    titles = [issue["title"] for issue in project.get("issues", [])]
    for kind, names in (("label", labels), ("milestone", milestones), ("issue", titles)):
        seen = set()
        for name in names:
            if name in seen:
                problems.append(f"duplicate {kind}: {name}")
            seen.add(name)
    for label in project.get("labels", []):
        color = label.get("color", "")
        if len(color) != 6 or any(c not in "0123456789abcdefABCDEF" for c in color):
            problems.append(f"label {label['name']}: color must be 6 hex digits")
        if len(label.get("description", "")) > 100:
            problems.append(f"label {label['name']}: description over 100 characters")
    for issue in project.get("issues", []):
        where = f"issue {issue['title']!r}"
        if issue.get("milestone") not in milestones:
            problems.append(f"{where}: unknown milestone {issue.get('milestone')!r}")
        for label in issue.get("labels", []):
            if label not in labels:
                problems.append(f"{where}: unknown label {label!r}")
        if not issue.get("body", "").strip():
            problems.append(f"{where}: empty body")
    return problems


class GitHub:
    def __init__(self, repo, token, dry_run):
        self.repo = repo
        self.token = token
        self.dry_run = dry_run

    def request(self, method, path, body=None):
        url = path if path.startswith("http") else f"{API}/repos/{self.repo}{path}"
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(url, data=data, method=method)
        req.add_header("Accept", "application/vnd.github+json")
        req.add_header("X-GitHub-Api-Version", "2022-11-28")
        req.add_header("User-Agent", "tucuxi-bootstrap")
        if self.token:
            req.add_header("Authorization", f"Bearer {self.token}")
        try:
            with urllib.request.urlopen(req) as resp:
                text = resp.read().decode()
                return json.loads(text) if text else None, resp.headers
        except urllib.error.HTTPError as err:
            detail = err.read().decode(errors="replace")
            raise SystemExit(f"{method} {url}: HTTP {err.code}: {detail}") from None

    def get_all(self, path):
        items = []
        url = f"{API}/repos/{self.repo}{path}"
        sep = "&" if "?" in path else "?"
        url += f"{sep}per_page=100"
        while url:
            page, headers = self.request("GET", url)
            items.extend(page)
            url = None
            for part in (headers.get("Link") or "").split(","):
                if 'rel="next"' in part:
                    url = part[part.index("<") + 1 : part.index(">")]
        return items

    def write(self, method, path, body, what):
        print(f"{'would ' if self.dry_run else ''}{what}")
        if self.dry_run:
            return {"number": 0}
        return self.request(method, path, body)[0]


def apply(project, gh):
    existing = {label["name"]: label for label in gh.get_all("/labels")}
    for label in project["labels"]:
        current = existing.get(label["name"])
        if current is None:
            gh.write("POST", "/labels", label, f"create label {label['name']}")
        elif (current["color"].lower(), current.get("description") or "") != (
            label["color"].lower(),
            label["description"],
        ):
            name = urllib.parse.quote(label["name"])
            gh.write("PATCH", f"/labels/{name}", label, f"update label {label['name']}")

    milestones = {m["title"]: m["number"] for m in gh.get_all("/milestones?state=all")}
    for milestone in project["milestones"]:
        if milestone["title"] not in milestones:
            created = gh.write(
                "POST", "/milestones", milestone, f"create milestone {milestone['title']}"
            )
            milestones[milestone["title"]] = created["number"]

    titles = {i["title"] for i in gh.get_all("/issues?state=all") if "pull_request" not in i}
    for issue in project["issues"]:
        if issue["title"] in titles:
            continue
        body = {
            "title": issue["title"],
            "body": issue["body"],
            "labels": issue["labels"],
            "milestone": milestones[issue["milestone"]],
        }
        gh.write("POST", "/issues", body, f"create issue {issue['title']}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("repo", help="OWNER/REPO")
    parser.add_argument("--dry-run", action="store_true", help="print what would change")
    parser.add_argument("--project", type=Path, default=PROJECT)
    args = parser.parse_args(argv)

    project = load(args.project)
    problems = validate(project)
    if problems:
        for problem in problems:
            print(f"project.json: {problem}", file=sys.stderr)
        return 1
    token = os.environ.get("GITHUB_TOKEN", "")
    if not token and not args.dry_run:
        print("set GITHUB_TOKEN (or use --dry-run)", file=sys.stderr)
        return 2
    apply(project, GitHub(args.repo, token, args.dry_run))
    return 0


if __name__ == "__main__":
    sys.exit(main())
