#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Repository checks: host build, C tests, progress manifest and Doxygen.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

cmake -S cpu -B cpu/build -DCMAKE_BUILD_TYPE=Debug >/dev/null
cmake --build cpu/build
ctest --test-dir cpu/build --output-on-failure

# The GX to GX2 library also builds and tests on its own.
cmake -S gxToGx2 -B gxToGx2/build -DCMAKE_BUILD_TYPE=Debug >/dev/null
cmake --build gxToGx2/build
ctest --test-dir gxToGx2/build --output-on-failure

# The launcher's menu, and the 2D drawing in lib/ it uses.
cmake -S tools/wiiuprogs/launcher/tests -B tools/wiiuprogs/launcher/tests/build \
	-DCMAKE_BUILD_TYPE=Debug >/dev/null
cmake --build tools/wiiuprogs/launcher/tests/build
ctest --test-dir tools/wiiuprogs/launcher/tests/build --output-on-failure

# The file manager's screens and file operations.
cmake -S tools/wiiprogs/file_manager/tests -B tools/wiiprogs/file_manager/tests/build \
	-DCMAKE_BUILD_TYPE=Debug >/dev/null
cmake --build tools/wiiprogs/file_manager/tests/build
ctest --test-dir tools/wiiprogs/file_manager/tests/build --output-on-failure

python3 tools/progress.py --check
python3 -m unittest discover -s tools/tests

if command -v doxygen >/dev/null 2>&1; then
	doxygen Doxyfile
	echo "doxygen: docs/doxygen/html/index.html"
else
	echo "doxygen not found; skipping API docs" >&2
fi
