"""Deterministic private torrent and controlled loopback BitTorrent seeds."""
import hashlib
import http.server
import socket
import struct
import threading
import time
import urllib.parse

from peer_queue import PeerRequestQueue

MIB = 1024 * 1024


def bencode(value):
    if isinstance(value, bytes):
        return str(len(value)).encode() + b":" + value
    if isinstance(value, int):
        return b"i" + str(value).encode() + b"e"
    if isinstance(value, dict):
        return b"d" + b"".join(bencode(k) + bencode(value[k]) for k in sorted(value)) + b"e"
    raise TypeError(type(value))


def read_exact(sock, count):
    result = bytearray()
    while len(result) < count:
        chunk = sock.recv(count - len(result))
        if not chunk:
            raise EOFError("peer disconnected")
        result.extend(chunk)
    return bytes(result)


def message(sock, kind, body=b""):
    sock.sendall(struct.pack(">IB", len(body) + 1, kind) + body)


class Fixture:
    def __init__(self, size_mib, rate_mib, piece_kib=256, peer_count=1, peer_mode="fifo"):
        if peer_mode not in ("fifo", "cancel-aware"):
            raise ValueError("unknown peer mode")
        self.peer_mode = peer_mode
        # Distinct SHA-1 hashes for each piece; no identical zero-filled pieces.
        size = size_mib * MIB
        self.payload = hashlib.shake_256(b"starlit-engine-benchmark-v1").digest(size)
        self.piece_size = piece_kib * 1024
        self.peer_count = peer_count
        self.rate = rate_mib * MIB / peer_count
        self.info = bencode({
            b"length": size, b"name": b"fixture.mp4", b"piece length": self.piece_size,
            b"pieces": b"".join(hashlib.sha1(self.payload[i:i + self.piece_size]).digest()
                                for i in range(0, size, self.piece_size)), b"private": 1,
        })
        self.info_hash = hashlib.sha1(self.info).digest()
        self.stopped = threading.Event()
        self.lock = threading.Lock()
        self.sockets = set()
        self.active_ports = set()
        self.workers = []
        self.bytes_sent = 0
        self.duplicate_block_bytes = 0
        self.cancel_messages = 0
        self.cancelled_bytes = 0
        self.cancelled_pending_bytes = 0
        self.sent_blocks = set()
        self.serving_peers = set()
        self.failures = []
        self.startup_times = {}
        self.head_bytes_sent = 0
        fixture = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_GET(self):
                url = urllib.parse.urlsplit(self.path)
                peer_port = None
                if url.path == "/fixture.torrent":
                    body = fixture.torrent
                elif url.path == "/announce":
                    query = urllib.parse.parse_qs(url.query)
                    port = int(query.get("port", ["0"])[0])
                    body = b"d8:intervali60e5:peers0:e"
                    if query.get("event") != ["stopped"] and 0 < port < 65536:
                        fixture.mark_startup("first_announce")
                        peer_port = port
                else:
                    self.send_error(404)
                    return
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Content-Type", "application/x-bittorrent")
                self.end_headers()
                self.wfile.write(body)
                self.wfile.flush()
                if peer_port is not None:
                    fixture.connect(peer_port)

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.base = f"http://127.0.0.1:{self.server.server_port}"
        self.torrent = b"d8:announce" + bencode((self.base + "/announce").encode()) + b"4:info" + self.info + b"e"
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    @property
    def url(self):
        return self.base + "/fixture.torrent"

    def connect(self, port):
        with self.lock:
            if self.stopped.is_set():
                return
            for peer in range(self.peer_count):
                key = (port, peer)
                if key in self.active_ports:
                    continue
                self.active_ports.add(key)
                worker = threading.Thread(target=self._serve, args=key, daemon=True)
                self.workers.append(worker)
                worker.start()

    def _serve(self, port, peer):
        try:
            # Distinct loopback IPs avoid per-IP peer deduplication.
            with socket.create_connection(("127.0.0.1", port), timeout=5,
                                          source_address=(f"127.0.0.{peer + 1}", 0)) as sock:
                sock.settimeout(60)
                sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                with self.lock:
                    self.sockets.add(sock)
                self._exchange(sock, peer)
        except (OSError, EOFError, ValueError) as error:
            if not self.stopped.is_set():
                with self.lock:
                    self.failures.append(str(error))
        finally:
            with self.lock:
                self.active_ports.discard((port, peer))
                self.sockets = {item for item in self.sockets if item.fileno() != -1}

    def _exchange(self, sock, peer):
        peer_id = f"-SLTEST-{peer:012d}".encode()
        sock.sendall(b"\x13BitTorrent protocol" + bytes(8) + self.info_hash + peer_id)
        handshake = read_exact(sock, 68)
        if handshake[0] != 19 or handshake[28:48] != self.info_hash:
            raise ValueError("unexpected peer handshake")
        self.mark_startup("first_handshake")
        pieces = (len(self.payload) + self.piece_size - 1) // self.piece_size
        bitfield = bytes((0xff << (8 - min(8, pieces - i))) & 255 for i in range(0, pieces, 8))
        message(sock, 5, bitfield)
        message(sock, 1)
        if self.peer_mode == "cancel-aware":
            self._exchange_queued(sock, peer)
        else:
            next_send = time.perf_counter()
            for block in self._requests(sock):
                next_send = self._send_block(sock, peer, block, next_send, self.stopped)
                if next_send is None:
                    return

    def _requests(self, sock, pending=None):
        while not self.stopped.is_set():
            length = struct.unpack(">I", read_exact(sock, 4))[0]
            if length == 0:
                continue
            if length > MIB:
                raise ValueError("oversized peer message")
            request = read_exact(sock, length)
            if request[0] == 8:
                if len(request) != 13:
                    raise ValueError("invalid cancel message")
                block = struct.unpack(">III", request[1:])
                removed = pending.cancel(block) if pending is not None else 0
                with self.lock:
                    self.cancel_messages += 1
                    self.cancelled_bytes += block[2]
                    self.cancelled_pending_bytes += removed * block[2]
                continue
            if request[0] != 6:
                continue
            if len(request) != 13:
                raise ValueError("invalid block request")
            piece, start, count = struct.unpack(">III", request[1:])
            offset = piece * self.piece_size + start
            if not (0 < count <= 16384 and start + count <= self.piece_size and offset + count <= len(self.payload)):
                raise ValueError("out-of-range block request")
            if "first_request" not in self.startup_times:
                self.mark_startup("first_request")
            yield (piece, start, count)

    def _exchange_queued(self, sock, peer):
        pending = PeerRequestQueue()
        errors = []

        def send_pending():
            next_send = time.perf_counter()
            try:
                while (block := pending.get()) is not None:
                    next_send = self._send_block(sock, peer, block, next_send, pending.closed)
                    if next_send is None:
                        return
            except (OSError, EOFError, ValueError) as error:
                errors.append(error)
                try:
                    sock.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass

        sender = threading.Thread(target=send_pending, daemon=True)
        sender.start()
        try:
            for block in self._requests(sock, pending):
                if not pending.put(block):
                    break
        finally:
            pending.close()
            # Interrupt a blocked socket write before joining the sender.
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            sender.join(timeout=2)
        if errors and not self.stopped.is_set():
            raise errors[0]

    def _send_block(self, sock, peer, block, next_send, stop):
        piece, start, count = block
        offset = piece * self.piece_size + start
        if self.rate:
            next_send = max(next_send, time.perf_counter()) + count / self.rate
            if stop.wait(max(0, next_send - time.perf_counter())):
                return None
        if stop.is_set() or self.stopped.is_set():
            return None
        message(sock, 7, struct.pack(">II", piece, start) + self.block_payload(offset, count))
        with self.lock:
            self.bytes_sent += count
            if "first_block_sent" not in self.startup_times:
                self.startup_times["first_block_sent"] = time.perf_counter()
            if block in self.sent_blocks:
                self.duplicate_block_bytes += count
            elif (piece == 0 and start % 16384 == 0 and
                  count == min(16384, self.piece_size - start, len(self.payload) - offset)):
                self.head_bytes_sent += count
                if self.head_bytes_sent == min(self.piece_size, len(self.payload)):
                    self.startup_times["head_piece_sent"] = time.perf_counter()
            self.sent_blocks.add(block)
            self.serving_peers.add(peer)
        return next_send

    def block_payload(self, offset, count):
        return self.payload[offset:offset + count]

    def mark_startup(self, event):
        with self.lock:
            self.startup_times.setdefault(event, time.perf_counter())

    def startup_stats(self, launch_time):
        with self.lock:
            return {
                "launch_to_" + event + "_ms": (timestamp - launch_time) * 1000
                for event, timestamp in self.startup_times.items()
            }

    def transfer_stats(self):
        with self.lock:
            return {
                "seed_bytes": self.bytes_sent,
                "duplicate_block_bytes": self.duplicate_block_bytes,
                "cancel_messages": self.cancel_messages,
                "cancelled_bytes": self.cancelled_bytes,
                "cancelled_pending_bytes": self.cancelled_pending_bytes,
                "serving_peers": len(self.serving_peers),
            }

    def close(self):
        self.stopped.set()
        self.server.shutdown()
        self.server.server_close()
        with self.lock:
            sockets = list(self.sockets)
        for sock in sockets:
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            sock.close()
        self.thread.join(timeout=2)
        for worker in self.workers:
            worker.join(timeout=2)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()
