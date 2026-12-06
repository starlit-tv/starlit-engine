#!/usr/bin/env python3
"""Verify the built sidecar's actual control protocol and parent lifetime."""

import json
from pathlib import Path
import queue
import secrets
import subprocess
import sys
import threading
import urllib.error
import urllib.request


def smoke(binary: Path) -> None:
    token = secrets.token_hex(24)
    with subprocess.Popen(
        [str(binary.resolve(strict=True))],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        text=True,
    ) as child:
        try:
            child.stdin.write(json.dumps({"token": token, "memoryMiB": 128}) + "\n")
            child.stdin.flush()
            ready = queue.Queue()
            threading.Thread(target=lambda: ready.put(child.stdout.readline()),
                             daemon=True).start()
            record = json.loads(ready.get(timeout=20))
            assert record["protocol"] == 1
            assert 0 < record["port"] <= 65535
            base = f"http://127.0.0.1:{record['port']}"
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
            try:
                opener.open(base + "/health", timeout=5)
            except urllib.error.HTTPError as error:
                assert error.code == 401
            else:
                raise AssertionError("unauthenticated control request accepted")
            request = urllib.request.Request(
                base + "/health", headers={"Authorization": "Bearer " + token},
            )
            with opener.open(request, timeout=5) as response:
                assert json.load(response) == {"protocol": 1, "ready": True}
            child.stdin.close()
            assert child.wait(timeout=10) == 0
        finally:
            if child.poll() is None:
                child.kill()
                child.wait(timeout=10)


if __name__ == "__main__":
    smoke(Path(sys.argv[1]))
    print("Sidecar readiness, bearer authentication and EOF shutdown passed.")
