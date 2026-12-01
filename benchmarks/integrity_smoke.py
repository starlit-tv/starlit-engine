"""Fail closed if a completely corrupt head piece is exposed to a verified reader."""
import argparse
import json
import pathlib

from compare import candidate_url, launch_candidate, request, stop_process
from fixture import Fixture


class CorruptHeadFixture(Fixture):
    def block_payload(self, offset, count):
        data = super().block_payload(offset, count)
        if offset < self.piece_size:
            # All requested bytes in the first piece differ from the
            # published hashes. No other peer can provide a valid copy.
            return bytes(byte ^ 0xff for byte in data)
        return data


def check(binary, root, storage, mode):
    root.mkdir()
    with CorruptHeadFixture(8, 8) as fixture, (root / "engine.log").open("w") as log:
        process, lines = launch_candidate(binary, root, storage, fixture, log, mode)
        try:
            url = candidate_url(process, lines)
            end = fixture.piece_size - 1
            with request(url, headers={"Range": f"bytes=0-{end}"}, timeout=5) as response:
                if response.status != 206:
                    raise RuntimeError("verified reader did not accept the requested range")
                try:
                    data = response.read(1)
                except TimeoutError:
                    data = b""
            if data:
                raise RuntimeError("unverified head bytes reached the HTTP reader")
            if "head_piece_sent" not in fixture.startup_times:
                raise RuntimeError("fixture did not send the complete corrupt head piece")
            if process.poll() is not None:
                raise RuntimeError("engine exited while handling corrupted data")
            return {"storage": storage, "mode": mode, "ok": True,
                    "corrupt_head_bytes_sent": fixture.head_bytes_sent,
                    "body_bytes_received": 0}
        finally:
            stop_process(process)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir()
    binary = args.candidate.resolve(strict=True)
    results = []
    for storage, mode in (("memory", "playback"), ("disk", "verified")):
        try:
            results.append(check(binary, output / storage, storage, mode))
        except (OSError, EOFError, RuntimeError) as error:
            results.append({"storage": storage, "mode": mode, "ok": False,
                            "reason": str(error)})
    (output / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    print(json.dumps(results, indent=2))
    return 0 if all(row["ok"] for row in results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
