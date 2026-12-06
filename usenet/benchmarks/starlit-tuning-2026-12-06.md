# Follow-up Starlit Usenet tuning (2026-12-06)

This comparison uses the preceding Starlit import (commit
`45c043eb30674865e25fc64adae500a2f63106f4`) as its baseline. Both versions ran
sequentially on the same Windows x64 i9-10900F host with Go 1.27.0 and MinGW
GCC 15.2.0. No commercial Usenet service or internet link was measured.

## Balanced profile

The TCP fixture has 48 MiB of synthetic payload, 768 KiB articles,
16 connection slots, pipeline depth 4, read-ahead 16 and a 64 MiB cache.
Each reported value is the median of six trials per network.

| Metric | Previous 100 Mbps / 40 ms | Final 100 Mbps / 40 ms | Previous 400 Mbps / 80 ms | Final 400 Mbps / 80 ms |
|---|---:|---:|---:|---:|
| First read (ms) | 295.47 | 276.89 | 314.12 | 308.01 |
| Cold seek (ms) | 429.98 | 428.18 | 384.24 | 382.94 |
| Payload (MiB/s) | 10.37 | 10.19 | 26.79 | 27.15 |
| Connections opened | 19 | 17 | 19 | 17.5 |
| Connections after first read | 16 | 5 | 16 | 5 |
| Connections after seek | 18 | 6 | 18 | 6 |
| Allocation count per MiB | 90.2 | 112.35 | 88.5 | 109.1 |
| Retained slab allocation (MiB) | 48 | 48 | 48 | 48 |

First-read latency improved by 6.3% and 1.9%; throughput is broadly
unchanged (1.8% lower and 1.4% higher). Allocation count increased as more
connections were opened lazily during delivery. Small timing differences
are not evidence of a universal speedup.

The new slab classes allocate 768 KiB rather than 1 MiB for a 768 KiB
article, reducing rounding overhead by 25%. A regression test retains
eight such articles in 6 MiB and reads them again without additional BODY
requests. The full TCP fixture still has 48 MiB allocated at the end;
this is not a measured 25% reduction in total process RSS.

## Other configurations

Intermediate R1 experiments (before the connection-gate cancellation
fix), four trials per network, with the same fixture:

| Connections / pipeline / read-ahead / cache | 100 Mbps MiB/s | 400 Mbps MiB/s |
|---|---:|---:|
| 16 / 4 / 16 / 64 MiB | 10.30 | 26.88 |
| 16 / 4 / 32 / 64 MiB | 10.28 | 28.19 |
| 32 / 4 / 32 / 128 MiB | 10.40 | 28.60 |
| 8 / 4 / 8 / 32 MiB | 10.09 | 20.96 |

Larger windows modestly improve fast-link throughput but increase connection
usage. The balanced default remains 16 slots and read-ahead 16; the existing
throughput profile remains available. The final row is a benchmark
configuration, not the exact low-memory profile.

## Cold NZB metadata

Three benchmark repetitions, each with three operations:

| Fixture | Previous median (ms) | Final median (ms) |
|---|---:|---:|
| Season | 407.27 | 340.85 |
| Single | 355.80 | 409.42 |

The final single-file run included a 1,498.85 ms sample with 1,164 ms
spent binding the cached record. Disk and binding timings vary across runs.
The earlier R1 single-file median was 357.02 ms. The combined varint
write preserves the serialized index and digest format. These results do
not establish a consistent additional cold-NZB speedup.

## Reproduction and limitations

See [the initial comparison](starlit-comparison.md) for the benchmark
commands and network fixture. The raw [TCP trials](starlit-tuning-tcp-2026-12-06.csv)
and [NZB trials](starlit-tuning-nzb-2026-12-06.csv) retain all measurements,
including slower trials. The synthetic TLS fixture checks certificate
validation, authentication, HTTPS NZB retrieval and exact ranged playback.
Cancellation tests cover waiting on the connection gate, seek-window
trimming, and promoting an in-flight speculative article to demand.
No live-provider, mobile-device or Starlit application integration is
claimed.

## Follow-up: cold selected-file metadata

The initial cold-index benchmark stops before loading the selected file.
For a single-file NZB, the preceding implementation decoded that same
segment table from the newly written index during selection. The new
implementation retains the freshly parsed, validated table only after
checking the saved directory generation. Multi-file documents and spilled
files still discard unselected tables. Subsequent cache hits remain lazy
and validate record digests before loading metadata.

Same Windows host, two scheduler CPUs, 160,000 synthetic segments in one
gzip NZB; five repetitions of three operations. This benchmark measures
download, parse, cache write/bind and the selected file's metadata load.
It does not include NNTP transfer or media decoding.

| Metric (median) | Before reuse | After reuse | Change |
|---|---:|---:|---:|
| Cold selected metadata (ms) | 503.30 | 362.97 | -27.9% |
| Cumulative allocated bytes/op | 247831778 | 205476237 | -17.1% |
| Allocations/op | 322998 | 160992 | -50.2% |

Raw results: [cold selected metadata trials](starlit-cold-selection-2026-12-06.csv).
Reproduce with:

```sh
go test ./internal/engine -run '^$' -bench '^BenchmarkNZBColdSelectedMetadata$' \
  -benchtime=3x -count=5 -benchmem -cpu=2 -timeout=5m
```

The baseline and candidate both include the diagnostic timing correction:
keep native monotonic durations until serialization and start the index
interval before the first write, including writes during a large-document
spill. The JSON timing fields still use milliseconds. The repeated Windows
regressions check exact duration containment before serialization.
