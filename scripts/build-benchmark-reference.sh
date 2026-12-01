#!/usr/bin/env bash
# Build the trusted base revision using the existing native dependency objects.
set -euo pipefail

reference=${REFERENCE_SHA:?Missing comparison base commit}
[[ "$reference" =~ ^[0-9a-f]{40}$ ]]
candidate=$(git rev-parse HEAD)
git fetch --no-tags --depth=1 origin "$reference"

# Do not reuse patched dependency objects across build-configuration changes.
if ! git diff --quiet "$reference" "$candidate" -- cmake CMakeLists.txt; then
    echo "Reference comparison needs an independent native build when dependencies change" >&2
    exit 1
fi

mkdir -p build/benchmark-reference
cp build/native/starlit_benchmark_driver build/benchmark-reference/candidate
trap 'git switch --detach "$candidate"' EXIT
git switch --detach "$reference"
cmake --build build/native --target starlit_benchmark_driver --parallel 3
cp build/native/starlit_benchmark_driver build/benchmark-reference/previous
git switch --detach "$candidate"
trap - EXIT

# Keep the already-tested candidate executable, not the reference rebuilt
# in the shared build tree. No further compilation is performed in this job.
cp build/benchmark-reference/candidate build/native/starlit_benchmark_driver
