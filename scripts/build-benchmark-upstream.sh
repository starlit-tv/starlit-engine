#!/usr/bin/env bash
# Build the original upstream source and its own dependency patches in isolation.
set -euo pipefail

revision=371c9fa4f57cd8f025f3fec69d609fb44fee41c6
root="$(realpath -m build/benchmark-upstream)"
mkdir -p "$root/source" "$root/programs"
git -C "$root/source" init --quiet
git -C "$root/source" fetch --no-tags --depth=1 https://github.com/NuvioMedia/nuvio-engine.git "$revision"
git -C "$root/source" checkout --detach FETCH_HEAD
[[ "$(git -C "$root/source" rev-parse HEAD)" == "$revision" ]]
cmake -S benchmarks/upstream -B "$root/native" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DNUVIO_UPSTREAM_SOURCE="$root/source"
cmake --build "$root/native" --target nuvio_benchmark_driver --parallel 3
cp "$root/native/nuvio_benchmark_driver" "$root/programs/upstream"
cd "$root/programs"
printf '%s\n' "$revision" > upstream-revision.txt
sha256sum upstream > upstream-SHA256SUMS
