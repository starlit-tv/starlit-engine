#!/usr/bin/env python3
"""Compare exact range delivery on a private, controlled torrent."""
import argparse
import hashlib
import json
import math
import os
import pathlib
import queue
import socket
import statistics
import subprocess
import threading
import time
import urllib.parse
import urllib.request

from fixture import Fixture, MIB

try:
    import psutil
except ImportError:
    psutil = None

OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def request(url, data=None, headers=None, timeout=30):
    body = None if data is None else json.dumps(data).encode()
    return OPENER.open(urllib.request.Request(url, body, headers or {}), timeout=timeout)


def post(url, data):
    with request(url, data, {"Content-Type": "application/json"}) as response:
        return json.load(response)


def wait_until(fn, process, timeout=30):
    deadline = time.perf_counter() + timeout
    last_error = None
    while time.perf_counter() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"engine exited: {process.returncode}")
        try:
            result = fn()
            if result:
                return result
        except (OSError, ValueError) as error:
            last_error = error
        time.sleep(0.01)
    raise RuntimeError(f"engine readiness timed out: {last_error}")


def baseline_settings(storage, root):
    disk = storage == "disk"
    return {"BitTorr": {
        "CacheSize": 256 * MIB, "UseDisk": disk, "StoreSettingsInJson": True,
        "TorrentsSavePath": str(root / "cache") if disk else "",
        "RemoveCacheOnDrop": True, "PreloadCache": 25 if disk else 50,
        "ConnectionsLimit": 100, "RetrackersMode": 0, "TorrentDisconnectTimeout": 120,
        "ReaderReadAHead": 95, "ResponsiveMode": True, "ShowFSActiveTorr": True,
        "DisableUpload": True, "DisableDHT": True, "DisableUPNP": True,
        "DisablePEX": True, "EnableLPD": False, "EnableDLNA": False,
    }}


def launch_baseline(binary, root, storage, fixture, log):
    port = free_port()
    peer = free_port()
    (root / "settings.json").write_text(json.dumps(baseline_settings(storage, root)), encoding="utf-8")
    (root / "cache").mkdir()
    return subprocess.Popen(
        [str(binary), "--port", str(port), "--ip", "127.0.0.1",
         "--torrentaddr", f":{peer}", "--path", str(root)],
        cwd=root, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
    ), f"http://127.0.0.1:{port}"


def baseline_url(base, process, fixture):
    def health():
        with request(base + "/echo", timeout=1) as response:
            return response.status == 200
    wait_until(health, process)
    active = post(base + "/settings", {"action": "get"})
    if active.get("CacheSize") != 256 * MIB:
        raise RuntimeError("baseline rejected the required cache setting")
    result = post(base + "/torrents", {"action": "add", "link": fixture.url, "save_to_db": False})
    torrent_hash = result["hash"]
    if torrent_hash.lower() != fixture.info_hash.hex():
        raise RuntimeError("baseline torrent hash mismatch")

    def get_file():
        value = post(base + "/torrents", {"action": "get", "hash": torrent_hash})
        return next((entry for entry in value.get("file_stats", [])
                     if entry["length"] == len(fixture.payload)), None)

    entry = wait_until(get_file, process)
    magnet = urllib.parse.quote("magnet:?xt=urn:btih:" + torrent_hash, safe="")
    return base + f"/stream?link={magnet}&index={entry.get('id', 1)}&play"


def launch_candidate(binary, root, storage, fixture, log):
    path = root / "fixture.torrent"
    path.write_bytes(fixture.torrent)
    process = subprocess.Popen(
        [str(binary), str(path), str(root), storage, "playback"],
        cwd=root, stdout=subprocess.PIPE, stderr=log, stdin=subprocess.PIPE, text=True,
    )
    lines = queue.Queue()

    def drain():
        for line in process.stdout:
            lines.put(line.strip())

    threading.Thread(target=drain, daemon=True).start()
    return process, lines


def candidate_url(process, lines):
    def ready():
        try:
            line = lines.get_nowait()
        except queue.Empty:
            return None
        return line[6:] if line.startswith("READY ") else None
    return wait_until(ready, process)


def read_range(url, fixture, offset, count, label):
    before = fixture.transfer_stats()
    end = offset + count - 1
    start = time.perf_counter()
    first = None
    last = start
    max_gap = 0
    received = 0
    with request(url, headers={"Range": f"bytes={offset}-{end}", "Accept-Encoding": "identity"}) as response:
        if response.status != 206 or response.headers.get("Content-Range") != f"bytes {offset}-{end}/{len(fixture.payload)}":
            raise RuntimeError(f"{label}: invalid HTTP range response")
        while received < count:
            chunk = response.read1(min(65536, count - received))
            if not chunk:
                break
            now = time.perf_counter()
            if first is None:
                first = now
            else:
                max_gap = max(max_gap, now - last)
            last = now
            if chunk != fixture.payload[offset + received:offset + received + len(chunk)]:
                raise RuntimeError(f"{label}: corrupt payload at {received}")
            received += len(chunk)
    if received != count or first is None:
        raise RuntimeError(f"{label}: incomplete payload ({received}/{count})")
    after = fixture.transfer_stats()
    return {"label": label, "bytes": count, "first_byte_ms": (first - start) * 1000,
            "elapsed_ms": (last - start) * 1000, "mib_per_s": count / MIB / max(last - start, 1e-6),
            "max_gap_ms": max_gap * 1000,
            "seed_bytes": after["seed_bytes"] - before["seed_bytes"],
            "duplicate_block_bytes": after["duplicate_block_bytes"] - before["duplicate_block_bytes"]}


class Resources:
    def __init__(self, pid):
        self.done = threading.Event()
        self.rss = []
        self.cpu = []
        self.pid = pid
        self.process = psutil.Process(pid) if psutil else None
        self.thread = threading.Thread(target=self.sample, daemon=True)
        self.thread.start()

    def sample(self):
        while not self.done.is_set():
            try:
                if self.process is not None:
                    self.rss.append(self.process.memory_info().rss / MIB)
                    cpu = self.process.cpu_times()
                    self.cpu.append(cpu.user + cpu.system)
                elif os.path.isdir("/proc"):
                    proc = pathlib.Path("/proc") / str(self.pid)
                    fields = (proc / "stat").read_text().rsplit(")", 1)[1].split()
                    self.cpu.append((int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK"))
                    rss = next(line for line in (proc / "status").read_text().splitlines()
                               if line.startswith("VmRSS:"))
                    self.rss.append(int(rss.split()[1]) / 1024)
                else:
                    return
            except (OSError, ValueError, IndexError, StopIteration):
                return
            except Exception as error:
                if psutil is not None and isinstance(error, psutil.Error):
                    return
                raise
            self.done.wait(0.05)

    def finish(self):
        self.done.set()
        self.thread.join(timeout=1)
        return {"peak_sampled_rss_mib": max(self.rss) if self.rss else None,
                "cpu_seconds": self.cpu[-1] - self.cpu[0] if self.cpu else None}


def stop_process(process):
    if process.poll() is not None:
        return
    if process.stdin:
        process.stdin.close()
        try:
            process.wait(timeout=15)
            return
        except subprocess.TimeoutExpired:
            pass
    process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=5)


def trial(engine, binary, root, args):
    root.mkdir()
    with Fixture(args.size_mib, args.rate_mib, args.piece_kib, args.peer_count) as fixture, \
            (root / "engine.log").open("w") as log:
        process = None
        resources = None
        rows = []
        stage = "launch"
        ready_ms = None
        try:
            start = time.perf_counter()
            if engine == "baseline":
                process, locator = launch_baseline(binary, root, args.storage, fixture, log)
            else:
                process, locator = launch_candidate(binary, root, args.storage, fixture, log)
            resources = Resources(process.pid)
            stage = "prepare"
            url = baseline_url(locator, process, fixture) if engine == "baseline" else candidate_url(process, locator)
            ready_ms = (time.perf_counter() - start) * 1000
            count = args.sample_mib * MIB
            seek = len(fixture.payload) - count
            for label, offset in (("start", 0), ("seek", seek), ("warm", 0)):
                stage = label
                rows.append(read_range(url, fixture, offset, count, label))
            if args.long_read_mib:
                stage = "long"
                rows.append(read_range(url, fixture, 0, args.long_read_mib * MIB, stage))
            if fixture.bytes_sent < count:
                raise RuntimeError("no real BitTorrent peer transfer")
            return {"engine": engine, "ok": True, "ready_ms": ready_ms, "ranges": rows,
                    "launch_to_first_byte_ms": ready_ms + rows[0]["first_byte_ms"],
                    **fixture.transfer_stats(), **resources.finish()}
        except Exception as error:
            return {"engine": engine, "ok": False, "stage": stage, "error": str(error),
                    "ready_ms": ready_ms, "ranges": rows, "seed_bytes": fixture.bytes_sent,
                    "seed_errors": fixture.failures}
        finally:
            if resources:
                resources.finish()
            if process:
                stop_process(process)


def summary(rows):
    result = {}
    for engine in dict.fromkeys(row["engine"] for row in rows):
        group = [row for row in rows if row["engine"] == engine]
        good = [row for row in group if row["ok"]]
        if not group:
            continue
        value = {"successes": len(good), "trials": len(group)}
        for name in ("ready_ms", "launch_to_first_byte_ms", "peak_sampled_rss_mib", "cpu_seconds",
                     "seed_bytes", "duplicate_block_bytes", "serving_peers"):
            values = [row[name] for row in good if row[name] is not None]
            value[name] = statistics.median(values) if values else None
        for label in dict.fromkeys(item["label"] for row in good for item in row["ranges"]):
            ranges = [item for row in good for item in row["ranges"] if item["label"] == label]
            value[label] = {name: statistics.median(item[name] for item in ranges) if ranges else None
                            for name in ("first_byte_ms", "elapsed_ms", "mib_per_s", "max_gap_ms",
                                         "seed_bytes", "duplicate_block_bytes")}
        result[engine] = value
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=pathlib.Path)
    parser.add_argument("--candidate", type=pathlib.Path)
    parser.add_argument("--previous", type=pathlib.Path,
                        help="optional previous native engine driver built with identical settings")
    parser.add_argument("--output", type=pathlib.Path, required=True, help="new directory for trials and JSON")
    parser.add_argument("--size-mib", type=int, default=64)
    parser.add_argument("--sample-mib", type=int, default=8)
    parser.add_argument("--rate-mib", type=float, default=16, help="aggregate peer cap; 0 means uncapped")
    parser.add_argument("--peer-count", type=int, default=1, choices=range(1, 5))
    parser.add_argument("--piece-kib", type=int, default=256, choices=(16, 64, 256, 1024, 4096))
    parser.add_argument("--long-read-mib", type=int, default=0,
                        help="additional sequential read, optionally larger than cache capacity")
    parser.add_argument("--storage", choices=("memory", "disk"), default="memory")
    parser.add_argument("--repeat", type=int, default=3)
    args = parser.parse_args()
    binaries = {name: path.resolve(strict=True) for name, path in
                (("baseline", args.baseline), ("previous", args.previous),
                 ("candidate", args.candidate)) if path}
    if (not binaries or not 1 <= args.repeat <= 20 or not 1 <= args.sample_mib <= 64
            or not 2 * args.sample_mib <= args.size_mib <= 512
            or not 0 <= args.long_read_mib <= args.size_mib
            or not math.isfinite(args.rate_mib) or args.rate_mib < 0):
        parser.error("invalid benchmark size, rate, repetition or missing engine")
    args.output = args.output.resolve()
    args.output.mkdir()
    rows = []
    for index in range(args.repeat):
        names = list(binaries)
        rotation = index % len(names)
        names = names[rotation:] + names[:rotation]
        for name in names:
            row = trial(name, binaries[name], args.output / f"{index + 1}-{name}", args)
            rows.append(row)
            print(json.dumps(row), flush=True)
    report = {"configuration": {"size_mib": args.size_mib, "sample_mib": args.sample_mib,
              "rate_mib": args.rate_mib, "storage": args.storage, "repeat": args.repeat,
              "peer_count": args.peer_count, "piece_kib": args.piece_kib,
              "long_read_mib": args.long_read_mib},
              "binary_sha256": {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in binaries.items()},
              "summary": summary(rows), "trials": rows}
    (args.output / "results.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report["summary"], indent=2))
    return 0 if all(row["ok"] for row in rows) else 1


if __name__ == "__main__":
    raise SystemExit(main())
