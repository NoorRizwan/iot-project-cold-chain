"""Bounded offline buffer (store-and-forward) used while the WAN/broker is unreachable.

Policy: drop-oldest when full (newest data is most valuable for a live cold chain), FIFO
replay on reconnect so InfluxDB receives points in order with their ORIGINAL timestamps.
Mirrors firmware/lib/coldchain_core/ring_buffer.h.
"""
from __future__ import annotations

from collections import deque
from typing import Generic, Iterator, TypeVar

T = TypeVar("T")


class RingBuffer(Generic[T]):
    def __init__(self, capacity: int) -> None:
        if capacity <= 0:
            raise ValueError("capacity must be > 0")
        self._q: deque[T] = deque(maxlen=capacity)
        self.capacity = capacity
        self.dropped = 0

    def push(self, item: T) -> None:
        if len(self._q) == self.capacity:
            self.dropped += 1
        self._q.append(item)

    def pop(self) -> T:
        return self._q.popleft()

    def peek(self) -> T:
        return self._q[0]

    def __len__(self) -> int:
        return len(self._q)

    def drain(self) -> Iterator[T]:
        while self._q:
            yield self._q.popleft()
