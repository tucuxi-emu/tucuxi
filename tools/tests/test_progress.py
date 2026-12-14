# SPDX-License-Identifier: GPL-2.0-or-later
import argparse
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import progress  # noqa: E402


class SummarizeTests(unittest.TestCase):
    def test_weighted_score(self):
        items = [
            {"name": "done", "status": "done", "weight": 2},
            {"name": "half", "status": "partial", "weight": 2},
            {"name": "todo", "status": "todo", "weight": 4},
        ]
        summary = progress.summarize(items)
        self.assertEqual(summary["counts"], {"done": 1, "partial": 1, "todo": 1})
        self.assertEqual(summary["total_weight"], 8)
        self.assertAlmostEqual(summary["percent"], 37.5)

    def test_empty_is_zero(self):
        summary = progress.summarize([])
        self.assertEqual(summary["percent"], 0.0)


class ManifestTests(unittest.TestCase):
    def write_manifest(self, payload):
        handle = tempfile.NamedTemporaryFile("w", suffix=".json", delete=False)
        json.dump(payload, handle)
        handle.close()
        self.addCleanup(Path(handle.name).unlink)
        return Path(handle.name)

    def base(self):
        return {
            "project": "Test",
            "updated": "2026-12-11",
            "areas": [
                {
                    "id": "a",
                    "name": "Area",
                    "items": [{"name": "x", "status": "done", "weight": 1}],
                }
            ],
        }

    def test_valid_manifest(self):
        data = progress.load_manifest(self.write_manifest(self.base()))
        self.assertEqual(data["project"], "Test")

    def test_bad_status_rejected(self):
        payload = self.base()
        payload["areas"][0]["items"][0]["status"] = "almost"
        with self.assertRaises(SystemExit):
            progress.load_manifest(self.write_manifest(payload))

    def test_bad_weight_rejected(self):
        payload = self.base()
        payload["areas"][0]["items"][0]["weight"] = 0
        with self.assertRaises(SystemExit):
            progress.load_manifest(self.write_manifest(payload))

    def test_duplicate_area_rejected(self):
        payload = self.base()
        payload["areas"].append(payload["areas"][0])
        with self.assertRaises(SystemExit):
            progress.load_manifest(self.write_manifest(payload))

    def test_invalid_field_types_rejected_without_traceback(self):
        cases = (
            ("areas", []),
            ("status", []),
            ("name", {}),
        )
        for field, value in cases:
            with self.subTest(field=field):
                payload = self.base()
                if field == "areas":
                    payload["areas"][0]["id"] = value
                else:
                    payload["areas"][0]["items"][0][field] = value
                with contextlib.redirect_stderr(io.StringIO()):
                    with self.assertRaises(SystemExit):
                        progress.load_manifest(self.write_manifest(payload))

    def test_boolean_weight_rejected(self):
        payload = self.base()
        payload["areas"][0]["items"][0]["weight"] = True
        with contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit):
                progress.load_manifest(self.write_manifest(payload))

    def test_repository_manifest_is_valid(self):
        progress.load_manifest(progress.DEFAULT_MANIFEST)


class PercentageTests(unittest.TestCase):
    def test_valid_percentages(self):
        self.assertEqual(progress.percentage("0"), 0.0)
        self.assertEqual(progress.percentage("37.5"), 37.5)
        self.assertEqual(progress.percentage("100"), 100.0)

    def test_invalid_percentages(self):
        for value in ("nan", "inf", "-inf", "-0.1", "100.1", "nope"):
            with self.subTest(value=value):
                with self.assertRaises(argparse.ArgumentTypeError):
                    progress.percentage(value)


if __name__ == "__main__":
    unittest.main()
