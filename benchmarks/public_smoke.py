#!/usr/bin/env python3
"""Bounded public-swarm diagnostic using an official freely distributed ISO."""
import argparse
import hashlib
import json
import pathlib
import time
import urllib.request

from compare import launch_candidate, candidate_url, request, stop_process

TORRENT_URL = "https://releases.ubuntu.com/26.04/ubuntu-26.04.1-live-server-amd64.iso.torrent"
MAX_METADATA = 1024 * 1024
MAX_PIECE = 4 * 1024 * 1024


def decode(data, pos=0, depth=0):
    """Read bencoded metadata with strict bounds; never extract file paths."""
    if depth > 16 or pos >= len(data):
        raise ValueError("invalid metadata nesting")
    tag = data[pos:pos + 1]
    if tag == b"i":
        end = data.index(b"e", pos + 1)
        return int(data[pos + 1:end]), end + 1
    if tag in (b"l", b"d"):
        values = [] if tag == b"l" else {}
        pos += 1
        while data[pos:pos + 1] != b"e":
            item, pos = decode(data, pos, depth + 1)
            if tag == b"l":
                values.append(item)
            else:
                value, pos = decode(data, pos, depth + 1)
                values[item] = value
        return values, pos + 1
    sep = data.index(b":", pos)
    length = int(data[pos:sep])
    end = sep + 1 + length
    if length < 0 or end > len(data):
        raise ValueError("invalid metadata string")
    return data[sep + 1:end], end


class OfficialTorrent:
    def __init__(self):
        with urllib.request.urlopen(TORRENT_URL, timeout=20) as response:
            self.torrent = response.read(MAX_METADATA + 1)
        if len(self.torrent) > MAX_METADATA:
            raise ValueError("official metadata exceeds size cap")
        metadata, end = decode(self.torrent)
        if end != len(self.torrent):
            raise ValueError("unexpected trailing torrent data")
        info = metadata[b"info"]
        self.size = info[b"length"]
        self.piece = info[b"piece length"]
        self.hashes = info[b"pieces"]
        if not 0 < self.piece <= MAX_PIECE or self.size < self.piece * 4:
            raise ValueError("unexpected fixture dimensions")
        if len(self.hashes) != 20 * ((self.size + self.piece - 1) // self.piece):
            raise ValueError("invalid piece hash count")

    def read(self, url, piece):
        start = piece * self.piece
        end = min(start + self.piece, self.size) - 1
        began = time.perf_counter()
        with request(url, headers={"Range": f"bytes={start}-{end}"}, timeout=30) as response:
            if response.status != 206 or response.headers.get("Content-Range") != f"bytes {start}-{end}/{self.size}":
                raise ValueError("invalid public range response")
            first = response.read1(min(65536, end - start + 1))
            first_ms = (time.perf_counter() - began) * 1000
            rest = response.read(end - start + 1 - len(first))
        data = first + rest
        if len(data) != end - start + 1 or hashlib.sha1(data).digest() != self.hashes[piece * 20:piece * 20 + 20]:
            raise ValueError("public torrent piece did not match official hash")
        return {"piece": piece, "bytes": len(data), "first_byte_ms": first_ms,
                "elapsed_ms": (time.perf_counter() - began) * 1000}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()
    args.output = args.output.resolve()
    args.output.mkdir()
    result = {"source": TORRENT_URL, "status": "unavailable", "ranges": []}
    process = None
    with (args.output / "engine.log").open("w") as log:
        try:
            fixture = OfficialTorrent()
            process, lines = launch_candidate(args.candidate.resolve(strict=True),
                                              args.output, "memory", fixture, log)
            url = candidate_url(process, lines)
            for piece in (0, fixture.size // fixture.piece // 2):
                result["ranges"].append(fixture.read(url, piece))
            result["status"] = "passed"
        except (OSError, EOFError, RuntimeError) as error:
            result["reason"] = str(error)
        except (ValueError, KeyError, TypeError) as error:
            result["status"] = "failed"
            result["reason"] = str(error)
        finally:
            if process:
                stop_process(process)
    (args.output / "results.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result, indent=2))
    if result["status"] == "unavailable":
        print("::warning::Public network diagnostic unavailable; controlled tests remain authoritative")
    return 1 if result["status"] == "failed" else 0


if __name__ == "__main__":
    raise SystemExit(main())
