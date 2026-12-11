#!/usr/bin/env bash
# Repository checks: host build, C tests, progress manifest and Doxygen.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

cmake -S cpu -B cpu/build -DCMAKE_BUILD_TYPE=Debug >/dev/null
cmake --build cpu/build
ctest --test-dir cpu/build --output-on-failure

# The gxToGx2 submodule is optional for the host VM; run its decoder tests
# whenever it is initialized.
if [ -f gxToGx2/CMakeLists.txt ]; then
	cmake -S gxToGx2 -B gxToGx2/build -DCMAKE_BUILD_TYPE=Debug >/dev/null
	cmake --build gxToGx2/build
	ctest --test-dir gxToGx2/build --output-on-failure
fi

python3 tools/progress.py --check
python3 -m unittest discover -s tools/tests

if command -v doxygen >/dev/null 2>&1; then
	doxygen Doxyfile
	echo "doxygen: docs/doxygen/html/index.html"
else
	echo "doxygen not found; skipping API docs" >&2
fi
