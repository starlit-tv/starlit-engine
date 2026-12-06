# Starlit Usenet engine

The Usenet module is a standalone Go/CGO streaming sidecar. It turns NZB
documents and configured NNTP providers into seekable loopback HTTP streams.
It is a separate backend alongside the C++ torrent engine, not a replacement
for it. It is not yet enabled in Starlit applications.

The imported source is pinned to [Nuvio Usenet Engine b102992](https://github.com/NuvioMedia/nuvio-usenet-engine/tree/b10299213fa8d9c04bd54c1c7db3250b98ea6d39).
See [provenance and notices](NOTICE.md), the [GPL license](LICENSE),
and [benchmark results](benchmarks/starlit-comparison.md), including the
[follow-up tuning comparison](benchmarks/starlit-tuning-2026-12-06.md).

## Host build

Run these commands from the `usenet/` directory, using Go 1.27 or newer and
a working CGO C/C++ toolchain (GCC or compatible). On Windows use a compatible
MinGW toolchain, and append `.exe` to the output filename.

```sh
go build -trimpath -buildvcs=false -mod=readonly -o build/starlit-usenet ./cmd/nuvio-usenet
python3 -B tests/sidecar_smoke.py build/starlit-usenet
go test -race ./... github.com/javi11/nntppool/v4 -timeout 10m
go test github.com/javi11/sevenzip/... -timeout 5m
```

The vendored RapidYenc wrapper retains the upstream host archives and their
corresponding native source and licenses. No extra Go dependency or process
is introduced into the torrent library.

## Control protocol

The executable receives one JSON bootstrap record over stdin, containing
a random control token of at least 32 characters, optional CA certificates,
a memory target, and an optional NZB metadata cache directory. It reports
`{"protocol":1,"port":...}` on stdout and binds only to `127.0.0.1`.
Keep stdin open while the engine is needed. EOF stops the sidecar.

Control requests require bearer authentication. `GET /health` checks
readiness, `POST /sessions` opens an NZB, `DELETE /sessions/<id>` releases
it, and `GET /sessions/<id>/diagnostics` reports diagnostics. The player
reads the returned capability URLs with ordinary byte-range requests.
See [bootstrap](cmd/nuvio-usenet/main.go) and [session schema](internal/engine/server.go).

Public provider traffic requires NNTPS with certificate validation; public
NZB downloads require HTTPS. Cleartext is allowed only for explicitly
configured numeric local endpoints with `allowPrivateNetwork: true`.
Never print provider credentials, signed NZB URLs, session URLs or bootstrap
tokens. Treat the optional NZB metadata cache as private app data; omit the
directory to disable persistent metadata caching. There is no remote Starlit
relay in this module.

## Playback tuning

Preferred providers prewarm at most four connection slots and expand on
demand, within the configured connection limits. Backup providers remain
on demand. A small initial article window grows during sequential playback;
seeks immediately release obsolete speculative leases. Article buffers use
bounded size classes with less rounding overhead than powers of two.
The balanced and throughput profile limits are unchanged: the latter can
improve delivery on faster networks at the cost of more connections and
memory. See the follow-up benchmark for the measured trade-offs.

Cold NZBs containing a single valid file reuse the parsed metadata after
the saved index generation is verified. Season packs, spilled documents,
and subsequent cache hits retain lazy record loading and digest validation.
Startup diagnostics use monotonic elapsed times; for spilled documents,
indexing overlaps parsing and these intervals must not be added together.

## Native mobile builds

The inherited Android build helper builds four ABI-specific PIE sidecars
using Go, NDK 29.0.14206865 and CMake 3.22.1. On a supported host, supply the
installed Go 1.27 executable if the system Go launcher uses an older version:

```sh
python3 scripts/build_android.py \
  --ndk "$ANDROID_HOME/ndk/29.0.14206865" \
  --cmake "$ANDROID_HOME/cmake/3.22.1/bin/cmake" \
  --release-repository starlit-tv/starlit-engine
python3 scripts/check_prebuilts.py
```

The outputs in `prebuilt/` are local build artifacts, not published Starlit
release assets. The manifest verifies source and binary correspondence;
its release URL does not imply publication. The executable filename
`libnuvio_usenet.so` and 16 KiB page alignment are retained for Android
compatibility. Launch it as a process, not through JNI.

For iOS, the inherited `scripts/build_ios.sh` builds an XCFramework on
macOS with Xcode, Go and CMake. The static library exports
`nuvio_usenet_start`, `nuvio_usenet_stop` and `nuvio_usenet_free` using
the [upstream C ABI](cmd/nuvio-usenet-ios/nuvio_usenet.h).
Android and iOS builds and application lifecycle integration require separate
platform qualification before release. No native asset publication is enabled.

## Historical upstream references

[NUVIO-INTEGRATION.md](NUVIO-INTEGRATION.md) describes the upstream NuvioTV
application, not Starlit. The imported review and benchmark documents retain
upstream observations; they are not current Starlit validation claims.
Distributions of the sidecar must include its license and dependency notices.
