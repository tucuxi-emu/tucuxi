#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Report WiiToWiiU implementation progress from docs/progress.json.

The manifest is the single source of truth. Each item has a status
(done / partial / todo) and a weight; the score is the weighted fraction of
work completed. The overall score is weighted across every item, so it is not
the average of the area percentages.

Usage:
    python3 tools/progress.py
    python3 tools/progress.py --markdown > docs/progress.md
    python3 tools/progress.py --json
    python3 tools/progress.py --area cpu
    python3 tools/progress.py --check
    python3 tools/progress.py --fail-under 20
"""

from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_MANIFEST = ROOT / "docs" / "progress.json"

STATUS_WEIGHT = {"done": 1.0, "partial": 0.5, "todo": 0.0}
STATUS_ORDER = ("done", "partial", "todo")


def fail(message: str) -> None:
    print(f"error: {message}", file=sys.stderr)
    raise SystemExit(2)


def load_manifest(path: Path) -> dict:
    if not path.is_file():
        fail(f"manifest not found: {path}")

    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        fail(f"{path}: invalid JSON: {exc}")

    if not isinstance(data, dict):
        fail("manifest root must be an object")
    for key in ("project", "updated", "areas"):
        if key not in data:
            fail(f"missing top-level key: {key}")
    if not isinstance(data["project"], str) or not data["project"]:
        fail("project must be a non-empty string")
    if not isinstance(data["updated"], str) or not data["updated"]:
        fail("updated must be a non-empty string")
    if not isinstance(data["areas"], list) or not data["areas"]:
        fail("areas must be a non-empty list")

    seen_ids = set()
    for area in data["areas"]:
        if not isinstance(area, dict):
            fail("area must be an object")
        for key in ("id", "name", "items"):
            if key not in area:
                fail(f"area missing key: {key}")
        if not isinstance(area["id"], str) or not area["id"]:
            fail("area id must be a non-empty string")
        if not isinstance(area["name"], str) or not area["name"]:
            fail(f"area {area['id']}: name must be a non-empty string")
        if area["id"] in seen_ids:
            fail(f"duplicate area id: {area['id']}")
        seen_ids.add(area["id"])
        if not isinstance(area["items"], list) or not area["items"]:
            fail(f"area {area['id']} has no items")

        for item in area["items"]:
            if not isinstance(item, dict):
                fail(f"area {area['id']}: item must be an object")
            for key in ("name", "status", "weight"):
                if key not in item:
                    fail(f"area {area['id']}: item missing key: {key}")
            if not isinstance(item["name"], str) or not item["name"]:
                fail(f"area {area['id']}: item name must be a non-empty string")
            if not isinstance(item["status"], str):
                fail(f"area {area['id']}: status for {item['name']!r} must be a string")
            if item["status"] not in STATUS_WEIGHT:
                fail(f"area {area['id']}: bad status for {item['name']!r}: "
                     f"{item['status']!r} (expected done, partial or todo)")
            if type(item["weight"]) is not int or item["weight"] <= 0:
                fail(f"area {area['id']}: weight for {item['name']!r} must be a positive integer")

    return data


def summarize(items: list[dict]) -> dict:
    counts = {status: 0 for status in STATUS_ORDER}
    total_weight = 0
    earned = 0.0

    for item in items:
        status = item["status"]
        weight = item["weight"]
        counts[status] += 1
        total_weight += weight
        earned += weight * STATUS_WEIGHT[status]

    percent = 100.0 * earned / total_weight if total_weight else 0.0
    return {
        "counts": counts,
        "total_weight": total_weight,
        "earned_weight": earned,
        "percent": percent,
    }


def overall_summary(areas: list[dict]) -> dict:
    items = [item for area in areas for item in area["items"]]
    return summarize(items)


def filter_areas(areas: list[dict], query: str | None) -> list[dict]:
    if not query:
        return areas

    needle = query.lower()
    selected = [
        area for area in areas
        if needle in area["id"].lower() or needle in area["name"].lower()
    ]
    if not selected:
        fail(f"no area matches {query!r}")
    return selected


def print_text(data: dict, areas: list[dict], overall: dict) -> None:
    width = max([len(area["name"]) for area in areas] + [len("Overall")])
    print(f"{data['project']} progress ({data['updated']})")
    print()
    print(f"{'Area':<{width}}  {'Done':>4}  {'Part':>4}  {'Todo':>4}  {'Score':>6}")
    for area in areas:
        summary = summarize(area["items"])
        counts = summary["counts"]
        print(f"{area['name']:<{width}}  {counts['done']:>4}  {counts['partial']:>4}  "
              f"{counts['todo']:>4}  {summary['percent']:>5.1f}%")
    counts = overall["counts"]
    print(f"{'Overall':<{width}}  {counts['done']:>4}  {counts['partial']:>4}  "
          f"{counts['todo']:>4}  {overall['percent']:>5.1f}%")


def print_markdown(data: dict, areas: list[dict], overall: dict) -> None:
    print("# Implementation progress")
    print()
    print(f"Generated from `docs/progress.json` by `tools/progress.py`; "
          f"last manifest update {data['updated']}. Do not edit by hand.")
    print()
    print("| Area | Done | Partial | Todo | Score |")
    print("|---|---:|---:|---:|---:|")
    for area in areas:
        summary = summarize(area["items"])
        counts = summary["counts"]
        print(f"| {area['name']} | {counts['done']} | {counts['partial']} | "
              f"{counts['todo']} | {summary['percent']:.1f}% |")
    counts = overall["counts"]
    print(f"| **Overall** | **{counts['done']}** | **{counts['partial']}** | "
          f"**{counts['todo']}** | **{overall['percent']:.1f}%** |")
    print()
    print("Scores are weighted by item weight; a partial item counts half. "
          "The overall score is weighted across all items, not an average of "
          "the area scores.")


def print_json(data: dict, areas: list[dict], overall: dict) -> None:
    payload = {
        "project": data["project"],
        "updated": data["updated"],
        "overall": {
            "percent": round(overall["percent"], 2),
            "counts": overall["counts"],
            "total_weight": overall["total_weight"],
        },
        "areas": [
            {
                "id": area["id"],
                "name": area["name"],
                **summarize(area["items"]),
            }
            for area in areas
        ],
    }
    print(json.dumps(payload, indent=2))


def percentage(value: str) -> float:
    try:
        result = float(value)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("must be a number") from exc
    if not math.isfinite(result) or not 0.0 <= result <= 100.0:
        raise argparse.ArgumentTypeError("must be a finite percentage from 0 to 100")
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--file", type=Path, default=DEFAULT_MANIFEST,
                        help=f"manifest path (default: {DEFAULT_MANIFEST})")
    parser.add_argument("--area", help="only report areas matching this id/name")
    parser.add_argument("--json", action="store_true", help="machine-readable output")
    parser.add_argument("--markdown", action="store_true", help="markdown report")
    parser.add_argument("--check", action="store_true", help="validate and exit")
    parser.add_argument("--fail-under", type=percentage, metavar="PERCENT",
                        help="exit 1 if the overall score is below PERCENT (0 to 100)")
    args = parser.parse_args()

    data = load_manifest(args.file)
    areas = filter_areas(data["areas"], args.area)
    overall = overall_summary(areas)

    if args.check:
        item_count = sum(len(area["items"]) for area in data["areas"])
        print(f"manifest ok: {len(data['areas'])} areas, {item_count} items")
        return 0

    if args.json:
        print_json(data, areas, overall)
    elif args.markdown:
        print_markdown(data, areas, overall)
    else:
        print_text(data, areas, overall)

    if args.fail_under is not None and overall["percent"] < args.fail_under:
        print(f"error: overall {overall['percent']:.1f}% is below "
              f"{args.fail_under:.1f}%", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
