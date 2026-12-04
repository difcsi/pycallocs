"""The Python side of host.c: handle() is called from C and calls C back."""
import host


def countdown(n):
    if n:
        return countdown(n - 1)
    host.report(42)             # back into the C program


def handle(n):
    countdown(n)
