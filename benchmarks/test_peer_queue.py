"""Deterministic tests for queued peer cancellation and baseline policy."""
import pathlib
import socket
import struct
import threading
import unittest

from compare import baseline_settings
from fixture import Fixture, message, read_exact
from peer_queue import PeerRequestQueue


class PeerQueueTest(unittest.TestCase):
    def test_cancel_drops_only_matching_pending_requests(self):
        pending = PeerRequestQueue()
        first = (0, 0, 16384)
        cancelled = (0, 16384, 16384)
        next_block = (1, 0, 16384)
        for block in (first, cancelled, next_block):
            self.assertTrue(pending.put(block))
        self.assertEqual(pending.get(), first)
        self.assertEqual(pending.cancel(first), 0)
        self.assertEqual(pending.cancel(cancelled), 1)
        self.assertEqual(pending.get(), next_block)
        pending.close()
        self.assertIsNone(pending.get())
        self.assertFalse(pending.put(first))

    def test_queue_limit_and_close(self):
        pending = PeerRequestQueue(maximum=1)
        pending.put((0, 0, 16384))
        with self.assertRaises(ValueError):
            pending.put((0, 16384, 16384))
        pending.close()
        self.assertIsNone(pending.get())

    def test_close_releases_blocked_reader(self):
        pending = PeerRequestQueue()
        results = []
        reader = threading.Thread(target=lambda: results.append(pending.get()))
        reader.start()
        pending.close()
        reader.join(timeout=2)
        self.assertFalse(reader.is_alive())
        self.assertEqual(results, [None])

    def test_verified_baseline_is_opt_in(self):
        root = pathlib.Path(".")
        self.assertTrue(baseline_settings("memory", root)["BitTorr"]["ResponsiveMode"])
        self.assertFalse(baseline_settings("memory", root, True)["BitTorr"]["ResponsiveMode"])

    def test_protocol_cancel_before_send(self):
        # Pause the sender deterministically until the reader has consumed all
        # CANCEL frames, rather than relying on an operating-system sleep.
        with Fixture(1, 0, 64, 1, "cancel-aware") as fixture:
            started = threading.Event()
            release = threading.Event()
            original = fixture._send_block

            def delayed(*args):
                started.set()
                if not release.wait(5):
                    raise ValueError("test sender not released")
                return original(*args)

            fixture._send_block = delayed
            server, client = socket.socketpair()
            errors = []

            def peer():
                try:
                    fixture._exchange(server, 0)
                except (OSError, EOFError) as error:
                    errors.append(error)

            worker = threading.Thread(target=peer, daemon=True)
            with server, client:
                client.settimeout(5)
                worker.start()
                try:
                    read_exact(client, 68)
                    client.sendall(b"\x13BitTorrent protocol" + bytes(8) + fixture.info_hash + b"-SLTEST-123456789012")
                    for _ in range(2):
                        read_exact(client, struct.unpack(">I", read_exact(client, 4))[0])
                    message(client, 6, struct.pack(">III", 0, 0, 16384))
                    self.assertTrue(started.wait(5))
                    message(client, 6, struct.pack(">III", 0, 16384, 16384))
                    message(client, 8, struct.pack(">III", 0, 16384, 16384))
                    message(client, 6, struct.pack(">III", 0, 32768, 16384))
                    # Wait for the receiver to confirm it honoured the cancel.
                    for _ in range(500):
                        if fixture.transfer_stats()["cancelled_pending_bytes"] == 16384:
                            break
                        threading.Event().wait(0.01)
                    self.assertEqual(fixture.transfer_stats()["cancelled_pending_bytes"], 16384)
                    release.set()
                    offsets = []
                    for _ in range(2):
                        payload = read_exact(client, struct.unpack(">I", read_exact(client, 4))[0])
                        self.assertEqual(payload[0], 7)
                        piece, offset = struct.unpack(">II", payload[1:9])
                        self.assertEqual(piece, 0)
                        self.assertEqual(payload[9:], fixture.payload[offset:offset+16384])
                        offsets.append(offset)
                    self.assertEqual(offsets, [0, 32768])
                finally:
                    release.set()
                    client.shutdown(socket.SHUT_RDWR)
                    worker.join(timeout=5)
            self.assertFalse(worker.is_alive())


if __name__ == "__main__":
    unittest.main()
