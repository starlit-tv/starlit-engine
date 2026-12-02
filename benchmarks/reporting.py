"""Small, dependency-free benchmark reporting helpers."""
import itertools
import os
import pathlib
import platform
import statistics
import time

TRIAL_METRICS = (
    "ready_ms", "launch_to_first_byte_ms", "workload_elapsed_ms", "workload_mib_per_s",
    "peak_sampled_rss_mib",
    "cpu_seconds", "seed_bytes", "duplicate_block_bytes", "serving_peers",
    "cancel_messages", "cancelled_bytes", "cancelled_pending_bytes",
    "launch_to_first_announce_ms", "launch_to_first_handshake_ms",
    "launch_to_first_request_ms", "launch_to_first_block_sent_ms",
    "launch_to_head_piece_sent_ms",
)
RANGE_METRICS = (
    "first_byte_ms", "elapsed_ms", "mib_per_s", "max_gap_ms",
    "stalls_over_50_ms", "stalled_ms", "seed_bytes", "duplicate_block_bytes",
    "cancel_messages", "cancelled_bytes", "cancelled_pending_bytes",
)


def round_order(engines, index):
    # All six orderings occur once every six rounds with three engines.
    # This balances position and carry-over effects, not only first place.
    names = tuple(engines)
    if len(names) == 4:
        # Four-engine Williams design: each engine occurs in every position
        # and precedes every other engine exactly once per four rounds.
        offsets = (0, 1, 3, 2)
        return tuple(names[(offset + index) % 4] for offset in offsets)
    rotations = [names[i:] + names[:i] for i in range(len(names))]
    orders = rotations + [order for order in itertools.permutations(names) if order not in rotations]
    return orders[index % len(orders)]


def host_metadata():
    cpu = platform.processor()
    try:
        for line in pathlib.Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                cpu = line.split(":", 1)[1].strip()
                break
    except OSError:
        pass
    return {
        "os": platform.system(), "kernel": platform.release(),
        "arch": platform.machine(), "cpu": cpu, "logical_cpus": os.cpu_count(),
        "available_cpus": len(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else os.cpu_count(),
        "load_average": list(os.getloadavg()) if hasattr(os, "getloadavg") else None,
        "clock_resolution_seconds": time.get_clock_info("perf_counter").resolution,
        "python": platform.python_version(),
    }


def distribution(values):
    if not values:
        return None
    median = statistics.median(values)
    return {
        "n": len(values), "min": min(values), "median": median,
        "max": max(values),
        "mad": statistics.median(abs(value - median) for value in values),
    }


def _metrics(group, aggregate):
    result = {
        name: aggregate([row[name] for row in group if row.get(name) is not None])
        for name in TRIAL_METRICS
    }
    for label in dict.fromkeys(item["label"] for row in group for item in row["ranges"]):
        ranges = [item for row in group for item in row["ranges"] if item["label"] == label]
        result[label] = {
            name: aggregate([item[name] for item in ranges if item.get(name) is not None])
            for name in RANGE_METRICS
        }
    return result


def summarize_distribution(rows):
    return {
        engine: _metrics([row for row in rows if row["engine"] == engine and row["ok"]], distribution)
        for engine in dict.fromkeys(row["engine"] for row in rows)
    }


def summarize(rows):
    def median(values):
        return statistics.median(values) if values else None
    result = {}
    for engine in dict.fromkeys(row["engine"] for row in rows):
        group = [row for row in rows if row["engine"] == engine]
        good = [row for row in group if row["ok"]]
        result[engine] = {
            "successes": len(good), "trials": len(group),
            **_metrics(good, median),
        }
    return result
