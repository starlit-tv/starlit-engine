# Starlit Usenet comparison — 2026-12-06

Baseline: unmodified Nuvio Usenet Engine
[`b10299213fa8d9c04bd54c1c7db3250b98ea6d39`](https://github.com/NuvioMedia/nuvio-usenet-engine/tree/b10299213fa8d9c04bd54c1c7db3250b98ea6d39).
Candidate: this module, with the bounded fast scanner, one-article cold
read-ahead and 32 KiB sequential promotion threshold, plus public TLS policy.

Host: Windows amd64, Intel Core i9-10900F, Go 1.27.0, GCC 15.2.0, two Go
scheduler CPUs. Synthetic fixtures, loopback TCP, no live provider, paid
account, or real media. Values below are medians, not best runs.
Raw measurements: [TCP trials](starlit-tcp-2026-12-06.csv) and
[NZB trials](starlit-nzb-2026-12-06.csv).

## Results

| Metric | Upstream | Starlit | Change |
|---|---:|---:|---:|
| Single-file NZB cold startup | 1343.34 ms | 414.12 ms | -69.2% |
| Single-file parse | 1114.0 ms | 189.7 ms | -83.0% |
| Single-file allocated bytes/op | 362587525 | 205477333 | -43.3% |
| Single-file allocations/op | 3017951 | 161002 | -94.7% |
| Season NZB cold startup | 421.03 ms | 379.52 ms | -9.9% |
| Season parse | 183.6 ms | 157.1 ms | -14.4% |
| 100 Mbit/s, 40 ms first read | 294.08 ms | 307.33 ms | +4.5% |
| 100 Mbit/s, 40 ms cold seek | 500.10 ms | 430.76 ms | -13.9% |
| 100 Mbit/s sustained delivery | 10.37 MiB/s | 10.29 MiB/s | -0.8% |
| 400 Mbit/s, 80 ms first read | 319.94 ms | 323.91 ms | +1.2% |
| 400 Mbit/s, 80 ms cold seek | 402.50 ms | 384.46 ms | -4.5% |
| 400 Mbit/s sustained delivery | 25.96 MiB/s | 26.20 MiB/s | +0.9% |
| Connections opened, both links | 33 | 19 | -42.4% |
| Article slabs, both links | 48 MiB | 48 MiB | unchanged |

The TCP fixture has 48 MiB of synthetic data in 64 articles, 16 connections,
pipeline depth four, read-ahead 16 and a 64 MiB cache budget. There are six
trials for each link and configuration. NZB fixtures have 160,000 segments
in one file or 100 files. There are five repetitions of three operations
per fixture. Allocation totals are cumulative allocations, not peak RSS.
Fast scanner buffering remains limited to the existing 64 MiB document
limit; the former fast-element threshold was 32 MiB. Larger/unsupported
elements retain the XML decoder fallback.

## Tuning decisions

- Avoid falling back to the slower general XML parser for a large ordinary
  single-file NZB. Bound actual buffered bytes and allocations; compare
  already-buffered literals directly and normalize message-ID boundaries
  without a second full-string scan.
- Restrict speculative article requests to one during small discontinuous
  probes; restore the configured bounded window after 32 KiB of contiguous
  delivered data. Other readers' leases and integrity checks are unchanged.
- Tested two speculative articles at 64 KiB, zero at 64 KiB, and the final
  one at 32 KiB. Zero caused lower slow-link throughput and a 774 ms seek
  outlier; two gave slower first reads. The selected policy balances these
  tradeoffs. Small first-read regressions and individual outliers remain.
- Larger cancellation-drain thresholds (256 KiB, 768 KiB and 2 MiB) were
  tested against the original. The higher thresholds can reuse sockets
  on the fast link but increased slow-link seeks to about 1.4 seconds.
  Keep the original 64 KiB drain threshold.

## Reproduce

Run the same commands from the pinned upstream repository and from
`starlit-engine/usenet`. Use the same host and Go/C compiler and run the
two builds sequentially without concurrent build workloads.

```sh
NUVIO_BENCHMARK=1 NUVIO_BENCH_CASE=16/4/16 \
  go test ./internal/engine -run '^TestPerformanceMatrix$' -v -count=3 -timeout=10m
go test ./internal/engine -run '^$' -bench BenchmarkNZBColdStartupStages \
  -benchtime=3x -count=5 -benchmem -cpu=2 -timeout=5m
```

Use the platform equivalent for environment variables on Windows. The
measurements used compiled test binaries with the same arguments and the
package directory as their working directory. Real provider behavior, peak
memory on constrained devices, live playback and mobile builds still need
qualification. No universal speed or production-readiness claim is made.
