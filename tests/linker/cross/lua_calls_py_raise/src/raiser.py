# An odd n raises; the host catches it and calls again.


def halve(n: int) -> int:
    if n % 2:
        raise ValueError("boom")
    return n // 2
