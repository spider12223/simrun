#!/bin/sh
# Builds simrun and runs every test on Linux or macOS.   ./build.sh [unix-release|unix-asan] [jobs]
# BUILD_ROOT picks another build folder.
set -e
cd "$(dirname "$0")"
preset=${1:-unix-release}
jobs=${2:-$(getconf _NPROCESSORS_ONLN)}
dir=${BUILD_ROOT:-build}/$preset
cmake --preset "$preset" -B "$dir" --log-level=WARNING
cmake --build "$dir" -j "$jobs" -- --quiet
ctest --test-dir "$dir" --output-on-failure -j "$((jobs / 2 + 1))"
echo "Built: $dir/simrun"
