# Starlit Engine

Starlit Engine provides native streaming backends. Its C++20 torrent engine is based on [Nuvio Engine](https://github.com/NuvioMedia/nuvio-engine) and uses the pinned libtorrent backend. The separate [Usenet engine](usenet/README.md) is based on [Nuvio Usenet Engine](https://github.com/NuvioMedia/nuvio-usenet-engine).

> [!IMPORTANT]
> Starlit 2.0.0 desktop and Android use the torrent backend. The Usenet module is experimental and is not yet enabled in the applications. Existing torrent ABI and wrapper package names are unchanged.

## Usenet

The Go/CGO sidecar turns NZB sources into seekable loopback HTTP streams. It has its own connection and cache budgets and is built separately from the torrent library. See [build instructions and protocol](usenet/README.md), [upstream provenance](usenet/NOTICE.md), and [controlled comparison results](usenet/benchmarks/starlit-comparison.md).

## Capabilities

- Android, iOS, macOS, Windows, and Linux targets inherited from upstream; platform qualification is ongoing.
- Playback-aware piece scheduling, local HTTP range streaming, file selection, and bounded disk or memory storage.
- Stream policies: playback (default), verified playback (wait for piece hash verification), and bulk download (verified bytes, sequential consumption, no time-critical deadlines for bulk-only torrents).
- Playback of one torrent takes priority over bulk-only transfers of other torrents.
- Reduced idle polling and bounded slow HTTP clients.

The current engine supports one prepared stream per torrent. Preparing another stream for the same torrent replaces the previous route. Download clients must check HTTP status, content range, expected length, and completion before treating a file as complete. No comparative performance or device qualification is claimed.

Cold magnets keep discovering peers while other torrents are added. When several requests share a pending magnet, each receives its own completion event and newly supplied trackers and peers join the same lookup. Pending metadata is limited to 32 cold torrents per engine and 32 requests per pending torrent. Remove a torrent to cancel its outstanding requests.

### Stream policies

| Mode | C flags | Android / JVM | Swift |
| --- | --- | --- | --- |
| Playback | `0` | `PLAYBACK` | `.playback` |
| Verified playback | `NUVIO_ENGINE_STREAM_FLAG_VERIFIED_ONLY` | `VERIFIED_PLAYBACK` | `.verifiedPlayback` |
| Download | `NUVIO_ENGINE_STREAM_FLAG_BULK` | `DOWNLOAD` | `.download` |

Initialize every C request with `nuvio_engine_stream_request_init` before setting `flags`. Bulk mode implies verified-only delivery. The default playback mode may deliver finished blocks before their complete piece hash is verified in disk storage; use verified mode when integrity is required. Memory-only storage waits for verification.

## Development

From the repository root, use CMake 3.24+, Ninja, and a C++20 compiler. The quick development preset uses the stub protocol backend; it tests common native code, not actual torrent streaming.

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

For the actual torrent backend on Linux, also install OpenSSL development headers, Git, and standard build tools. CMake fetches the pinned Boost and libtorrent sources and applies the engine's patches.

```sh
cmake -S . -B build/native -G Ninja -DCMAKE_BUILD_TYPE=Release -DNUVIO_ENGINE_ENABLE_LIBTORRENT=ON -DNUVIO_ENGINE_BUILD_TESTS=ON
cmake --build build/native --parallel 3
ctest --test-dir build/native --output-on-failure
```

For JVM wrapper unit tests, run the Gradle wrapper in `platform/jvm`. Platform packaging and device-level streaming must be qualified separately before adoption.

## Benchmarks

Pending torrent-add and stream-preparation operations and HTTP readers waiting for piece data receive prompt alert processing; idle and background alerts retain batching. Verified pieces retain their completed native read buffers without an additional full-piece copy. For v1-only torrents in memory storage, the bridge can instead retain the exact immutable storage snapshot whose already-computed SHA-1 matches the expected piece hash after libtorrent reports possession. Writes invalidate its digest and use copy-on-write if readers still own the old buffer. V2 and hybrid torrents retain the native verified read path. Verified readers track block progress without waking the HTTP worker until the piece is ready or its progress deadline must be checked. Memory retention checks use resident-byte accounting every 250 ms, scanning only above budget. Memory eviction releases storage on the native session thread while invalidating possession, avoiding delayed release races; physical disk storage keeps its resume and grace barriers. Small-piece v1 memory reads can reuse a bounded batch of contiguous verified snapshots, stopping at the first missing piece. The urgent frontier remains byte- and piece-bounded, with up to 12 following small pieces within 768 KiB rather than only three. Cold verified tail reads defer speculative head downloads until the requested data is ready. Warm deadline transitions preserve queued requests for pieces still admitted to the playback window, while cold seeks retain preemptive cancellation. The native sequential picker orders urgent pieces by file position before speculative work. Sequential reads keep a bounded urgent frontier after the reader advances, including while serving cached pieces. The selected playback window is filled in physical piece order, while actual blocked readers retain urgency. Speculative metadata-tail requests stay below the blocking frontier. Verified read completion is independent of deadline retirement. Cold verified readers keep the first piece urgent until it is readable, rather than widening the urgent window on an unverified block. Direct TCP and TLS peer sockets and loopback HTTP sockets request immediate TCP delivery for small protocol messages. File selection retains the asynchronous storage-priority completion path. Verified-only and memory-storage integrity policies are unchanged.

Ready v1 memory snapshots are collected under one storage lock in batches limited to sixteen pieces and 1 MiB, stopping at the first missing or mismatched digest. Each snapshot still requires libtorrent possession and an exact SHA-1 match. Cached verified disk pieces can be served in the same bounded contiguous batches; bulk streams retain per-piece cursor updates. Late read completions with no active recipient are not admitted to the cache.

For a latency-sensitive playback route, a peer with measured stable block delivery uses a shorter adaptive outstanding-request window. This reduces data already queued ahead of an HTTP seek when a peer processes requests in FIFO order. Fast peers, uncertain delivery conditions, and pure bulk downloads retain the original pipeline. Cold tail probes defer speculative head downloads while preserving explicitly blocked concurrent readers. Verification and cache-integrity policies remain unchanged.

See [the reproducible engine comparison](benchmarks/README.md) for private-torrent range delivery, throughput, memory, and CPU measurement. A `benchmark`-labeled pull request compares the candidate against a hash-pinned bundled desktop TorrServer binary and an isolated, pinned original Nuvio Engine build on two Linux runners.

## License

Derived from Nuvio Engine, licensed under the [GNU General Public License v3.0 or later](LICENSE). See [third-party notices](THIRD_PARTY_NOTICES.md) for dependency licensing.

### Client resource limits and cache-only reads

Clients may set `nuvio_engine_config.connection_limit` (0 for profile default, 1?200 to lower it); the size-versioned configuration keeps older callers compatible. The JVM binding exposes `connectionLimit`. The cap applies to the whole native session and is never higher than its selected profile.

A prepared loopback stream also accepts `GET <stream-url>/cache` with an explicit byte range. It returns at most 1 MiB of contiguous, already hash-verified data (206), or 416 when no requested prefix is available. The read never schedules new pieces, changes playback priorities, or advances delivery counters. Only one cache reader runs at once; a concurrent cache request receives 503. The route shares the original stream token and is retired with it. This is intended for opportunistic local fingerprinting, not general downloads.

### Waiting for events

`nuvio_engine_wait_event` blocks until an event can be polled or its timeout expires, so a client does not have to poll on a timer. It does not consume the event. `nuvio_engine_cancel_wait` ends the current wait and every later one; call it before `nuvio_engine_destroy` and make sure no thread is still waiting. `nuvio_engine_poll_event` is unchanged, and clients that poll keep working. The Android and JVM wrappers use the blocking wait on their own daemon thread; the Apple wrapper still polls.

### Finding metadata and closing quickly

Host names are resolved in parallel, up to 24 at a time, so trackers whose names do not resolve no longer delay the others. A lookup cannot be interrupted and may outlive the engine that started it, so the shared library stays loaded once an engine was created. While a torrent waits for metadata, new peers are tried at a higher rate within the session's connection limit, except on Apple platforms, where file descriptors are scarce. Closing sends the final tracker announcements without waiting for UDP replies, which cannot arrive once the sockets are closed; HTTP trackers get up to two seconds.

Metadata of the 128 most recently used torrents is kept across restarts until the torrent is removed. Reclaiming the disk cache deletes payload data but not saved metadata.
