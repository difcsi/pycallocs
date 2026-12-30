from __future__ import annotations

from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from lib.types import Handler, Request


class Point:
    x: int
    y: float

    def __init__(self, x, y):
        self.x = x
        self.y = y


def by_hints(request: Request, times: int) -> bytes:
    path, number = request
    return f"{path}{number}".encode() * times


application: Handler = lambda request, times: b"variable" * times


def make(times: int) -> Handler:
    return lambda request, more: b"made" * (times + more)


def add(a: int, b: int) -> int:
    return a + b


def moved(p: Point, by: int) -> Point:
    return Point(p.x + by, p.y + by)


def unhinted(a, b):
    return a + b
