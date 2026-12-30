import sys


class Module:
    __file__ = __file__

    def f(self, a):
        return a + 3


sys.modules[__name__] = Module()
