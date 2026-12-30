import re
import sys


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
pattern = re.compile('a')


class Node:
    def step(self):
        return Node()


Node.next = Node()
node = Node()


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


def make_items():
    return items


def is_items(o):
    return o is items


def check_all(d):
    return (d['err'] is sys.stderr and d['f'] is f and d['Thing'] is Thing and d['nothing'] is None
            and d['null'] is None and d['text'] == 'text' and d['items'] is items)


class New:
    alive = 0

    def __init__(self):
        self.data = [New.alive] * 100
        New.alive += 1

    def __del__(self):
        New.alive -= 1


def make_new():
    return New()


def visit_new(visitor):
    new = visitor(None)
    right = new.data == [0] * 100 and New.alive == 1 and sys.getrefcount(new) <= 2
    del new
    return right and New.alive == 0


def visit(visitor):
    o = Thing()
    before = sys.getrefcount(o)
    return (visitor(o) is o) + 2 * (sys.getrefcount(o) == before)
