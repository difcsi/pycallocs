def f(a, b):
    return a - b


def other(a, b):
    return a * b


class Thing:
    def method(self):
        return 'method'


thing = Thing()
nothing = None
number = 7
items = [1, 2]


class Body:
    closed = 0

    def __iter__(self):
        return iter([b'one', b'two'])

    def close(self):
        Body.closed += 1


def web(environ, start):
    start('200 ' + environ['PATH'])
    return Body()


def _web_close():
    Body.closed += 100


web.close = _web_close


def make():
    return Thing()


def make_nothing():
    return None


def make_f():
    return f


def boom():
    raise ValueError('boom')
