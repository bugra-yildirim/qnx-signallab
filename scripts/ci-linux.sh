#!/bin/sh
# The continuous-integration checks on Linux (the ubuntu job of .github/workflows/ci.yml):
# the portable core (engine, blocks, DSP, ONNX interpreter, runtime) with GCC, without Qt, in a
# fresh build folder, and its unit, parity and runtime tests; then the Python SDK tests when
# Python with NumPy and SciPy is available.
# Needs: cmake (3.21 or later), a C++17 compiler, and ninja or make.
# Usage: sh scripts/ci-linux.sh [build folder]   (default build/ci-linux)
set -e
cd "$(dirname "$0")/.."
B="${1:-build/ci-linux}"
rm -rf "$B"

GEN=""
if command -v ninja >/dev/null 2>&1; then GEN="-G Ninja"; fi

echo "=== core: configure, build, test ($(${CXX:-c++} --version | head -n 1))"
cmake -S . -B "$B" $GEN -DCMAKE_BUILD_TYPE=Release -DSIGNALLAB_BUILD_DESKTOP=OFF -DSIGNALLAB_BUILD_TESTS=ON
cmake --build "$B" --parallel
ctest --test-dir "$B" --output-on-failure

echo "=== Python SDK tests"
if python3 -c "import numpy, scipy, sklearn, pytest" >/dev/null 2>&1; then
    python3 -m pytest python/tests -q
else
    echo "skipped: python3 with numpy, scipy, scikit-learn and pytest not found"
    echo "         (pip install -r python/requirements.txt)"
fi

echo "=== ci-linux: all checks passed"
