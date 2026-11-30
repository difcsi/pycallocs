"""Calls into native code repeatedly and runs to completion: for checking that
debugger commands (finish, up + finish, ...) leave the program intact.
Usage: loop.py VARIANT"""
import sys
import pyshim

native = getattr(pyshim, sys.argv[1] if len(sys.argv) > 1 else 'call_native_cpython')


def pyfoo(n):
    if n:
        return pyfoo(n - 1)
    return native()


for i in range(3):
    pyfoo(2)
print("loop.py finished normally")
