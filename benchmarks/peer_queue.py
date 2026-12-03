"""Bounded per-peer send queue for cancellation-aware benchmark seeds."""
from collections import deque
from threading import Condition, Event


class PeerRequestQueue:
    def __init__(self, maximum=4096):
        self.maximum = maximum
        self.pending = deque()
        self.ready = Condition()
        self.closed = Event()

    def put(self, request):
        with self.ready:
            if self.closed.is_set():
                return False
            if len(self.pending) >= self.maximum:
                raise ValueError("peer request queue limit exceeded")
            self.pending.append(request)
            self.ready.notify()
            return True

    def cancel(self, request):
        # A block already dequeued by the sender can still be in flight.
        with self.ready:
            before = len(self.pending)
            self.pending = deque(item for item in self.pending if item != request)
            return before - len(self.pending)

    def get(self):
        with self.ready:
            self.ready.wait_for(lambda: self.pending or self.closed.is_set())
            return None if self.closed.is_set() else self.pending.popleft()

    def close(self):
        with self.ready:
            self.closed.set()
            self.pending.clear()
            self.ready.notify_all()
