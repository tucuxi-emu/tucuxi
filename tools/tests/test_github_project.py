# SPDX-License-Identifier: GPL-2.0-or-later
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "github"))

import bootstrap  # noqa: E402


class ProjectFileTests(unittest.TestCase):
    def test_project_json_is_consistent(self):
        self.assertEqual(bootstrap.validate(bootstrap.load()), [])

    def test_every_milestone_has_issues(self):
        project = bootstrap.load()
        used = {issue["milestone"] for issue in project["issues"]}
        for milestone in project["milestones"]:
            self.assertIn(milestone["title"], used)


class ValidateTests(unittest.TestCase):
    def project(self):
        return {
            "labels": [{"name": "area: cpu", "color": "1d76db", "description": "CPU"}],
            "milestones": [{"title": "M1", "description": ""}],
            "issues": [
                {"title": "x", "milestone": "M1", "labels": ["area: cpu"], "body": "b"}
            ],
        }

    def test_valid(self):
        self.assertEqual(bootstrap.validate(self.project()), [])

    def test_unknown_label_and_milestone(self):
        project = self.project()
        project["issues"][0]["labels"] = ["area: nope"]
        project["issues"][0]["milestone"] = "M9"
        problems = bootstrap.validate(project)
        self.assertEqual(len(problems), 2)

    def test_duplicates_and_bad_color(self):
        project = self.project()
        project["issues"].append(dict(project["issues"][0]))
        project["labels"][0]["color"] = "blue"
        problems = bootstrap.validate(project)
        self.assertIn("duplicate issue: x", problems)
        self.assertTrue(any("6 hex digits" in p for p in problems))

    def test_empty_body(self):
        project = self.project()
        project["issues"][0]["body"] = "  "
        self.assertEqual(len(bootstrap.validate(project)), 1)


if __name__ == "__main__":
    unittest.main()
