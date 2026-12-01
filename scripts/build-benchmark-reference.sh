#!/usr/bin/env bash
# Build the trusted base revision; reuse native objects only for identical dependency configuration.
set -euo pipefail

reference=${REFERENCE_SHA:?Missing comparison base commit}
[[ "$reference" =~ ^[0-9a-f]{40}$ ]]
candidate=$(git rev-parse HEAD)
git fetch --no-tags --depth=1 origin "$reference"

mkdir -p build/benchmark-reference

# A dependency or build-configuration change requires a clean reference
# build. Never compare two executables linked to the candidate's patches.
if ! git diff --quiet "$reference" "$candidate" -- cmake CMakeLists.txt; then
    reference_root="$(realpath build/benchmark-reference)"
    git worktree add --detach "$reference_root/source" "$reference"
    trap 'git worktree remove "$reference_root/source"' EXIT
    cmake -S "$reference_root/source" -B "$reference_root/native" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DNUVIO_ENGINE_ENABLE_LIBTORRENT=ON \
        -DNUVIO_ENGINE_BUILD_TESTS=ON -DNUVIO_ENGINE_BUILD_BENCHMARK_DRIVER=ON
    cmake --build "$reference_root/native" --target starlit_benchmark_driver --parallel 3
    cp "$reference_root/native/starlit_benchmark_driver" "$reference_root/previous"
    exit 0
fi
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
