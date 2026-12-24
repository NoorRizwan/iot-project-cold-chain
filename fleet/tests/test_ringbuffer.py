import pytest

from coldchain_sim.ringbuffer import RingBuffer
from coldchain_sim.__main__ import expand


def test_fifo_order():
    b = RingBuffer[int](3)
    for i in range(3):
        b.push(i)
    assert list(b.drain()) == [0, 1, 2]


def test_drop_oldest_when_full():
    b = RingBuffer[int](3)
    for i in range(5):
        b.push(i)
    assert b.dropped == 2
    assert list(b.drain()) == [2, 3, 4]


def test_invalid_capacity():
    with pytest.raises(ValueError):
        RingBuffer(0)


def test_expand_ranges():
    assert expand("van-03..van-05") == ["van-03", "van-04", "van-05"]
    assert expand("van-01,van-09") == ["van-01", "van-09"]
