# SPDX-License-Identifier: GPL-2.0-or-later
"""Every reference to the build image must match the pin in env.sh.

The build scripts source tools/container/env.sh, but the CI workflows (static
YAML) and some documentation repeat the image reference. This keeps them all
on the same digest. tools/container/Dockerfile is the exception: its base is
the upstream image the published one is built from, which differs from the
pin once builds use the published image.
"""
import re
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ENV = ROOT / "tools" / "container" / "env.sh"
IMAGE = re.compile(
    r"(?:docker\.io/devkitpro/devkitppc|ghcr\.io/[a-z0-9_.-]+/devkitppc-cafeglsl)"
    r"@sha256:[0-9a-f]{64}"
)
EXEMPT = {"tools/container/Dockerfile"}


def pinned_image():
    match = re.search(r'^TUCUXI_DEVKITPPC_IMAGE="([^"]+)"$', ENV.read_text(), re.M)
    if not match:
        raise AssertionError("TUCUXI_DEVKITPPC_IMAGE not found in env.sh")
    return match.group(1)


def tracked_files():
    names = subprocess.run(
        ["git", "ls-files"], cwd=ROOT, check=True, capture_output=True, text=True
    ).stdout.split()
    return [name for name in names if name not in EXEMPT]


class BuildImageTests(unittest.TestCase):
    def test_pin_is_a_digest(self):
        self.assertRegex(pinned_image(), IMAGE)

    def test_every_reference_matches_the_pin(self):
        pin = pinned_image()
        stale = []
        for name in tracked_files():
            path = ROOT / name
            try:
                text = path.read_text()
            except (UnicodeDecodeError, OSError):
                continue
            for found in IMAGE.findall(text):
                if found != pin:
                    stale.append(f"{name}: {found}")
        self.assertEqual(stale, [], "image references that differ from env.sh")


if __name__ == "__main__":
    unittest.main()
