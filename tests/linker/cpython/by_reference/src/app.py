import gc
import sys
import types


class Thing:
    pass


the_thing = Thing()
kept = []


def thing():
    return the_thing


def show(environ, p):
    assert isinstance(environ, dict) and type(environ) is not dict
    assert list(environ) == ["text", "number", "version", "object", "call", "input", "point", "none"]
    assert environ["text"] == "caf\xe9" and isinstance(environ["text"], str)
    assert environ["number"] == -5
    assert environ["version"] == (3, "x") and type(environ["version"]) is tuple
    assert environ["object"] is the_thing
    assert environ["call"](4) == 41
    assert environ["input"].name() == "in" and environ["input"].add(2) == 102
    assert environ["point"]["x"] == 1
    assert environ["none"] is None
    assert "nothing" not in environ and environ.get("nothing", 1) == 1
    environ["mine"] = environ
    assert environ["mine"] is environ and len(environ) == 9
    environ["point"].x += 1
    p["y"] = 0.5
    return 1


def read_point(p):
    assert not isinstance(p, types.SimpleNamespace)
    assert (p.x, p.y, p.f, p.small, p.c, p.on, p.big) == (1, 2.5, 0.25, 200, 65, True, 2**64 - 1), p
    assert p["x"] == 1 and p["on"] is True
    assert p.name == b"ab\0\0" and p.label == "ő" and p.color == 7
    assert p["in"].a == -1 and p["in"]["b"] == 2**40
    assert p.next.x == 10 and p.next.next is None and p.next.label is None
    assert p.body == b"\0\1\2" and bytes(p.body) == b"\0\1\2" and p.next.body == b""
    assert [i.b for i in p.inners] == [0, 1, 2] and len(p.next.inners) == 0
    assert not hasattr(p, "len") and not hasattr(p, "count")
    p.x = 5
    p["small"] = 6
    p.on = False
    p["in"].a = 7
    p.inners[1]["b"] = 8
    for wrong in (lambda: setattr(p.next, "x", 1), lambda: setattr(p, "label", "x"), lambda: setattr(p, "color", 0)):
        try:
            wrong()
        except TypeError:
            continue
        raise AssertionError("assigned")
    return p.x


def pairs(first, data, inners, last):
    assert (first, last) == (1, 2)
    if data == b"":
        return len(inners)
    assert data == b"a\0b" and data[1] == 0 and inners[1].b == 1
    return len(data) + len(inners)


def one_value(v):
    if v is None:
        return 0
    return v if isinstance(v, int) else v["x"]


def change(p):
    p.x += 1


def plain(p):
    return 0 if p is None else p.x


def fails(p):
    kept.append(p)
    p.x = 99
    raise ValueError("on purpose")


def make():
    def with_both(p, data):
        p.x = len(data)
        return p.x
    return with_both


def one_point(p):
    p.x += 1
    return p.x


def outer(environ, p):
    before = environ["text"]
    assert environ["call"](p.x) == 7
    assert before == "caf\xe9" and environ["text"] == before
    kept.append(environ)
    return p.x


def after():
    environ = kept.pop()
    assert environ["text"] == "caf\xe9" and environ["version"] == (3, "x")
    p = kept.pop()
    assert p.x == 6 and p.next is None
    assert environ["point"].x == 6
    return 1


def blocks():
    gc.collect()
    return sys.getallocatedblocks()


def bodies(r):
    body = r.read()
    size = len(body)
    assert isinstance(body, bytes) and type(body) is not bytes
    assert bytes(body) == b"a" * size and size in (60000, 70000)
    assert len(r.read(10)) == 10 and r.read(0) == b""
    try:
        r.read(-1)
    except RuntimeError as e:
        assert str(e) == "no"
    else:
        raise AssertionError("no exception")
    assert r.read(-2) is None
    lines = r.lines(3)
    assert type(lines) is list and [len(line) for line in lines] == [size] * 3
    assert r.lines(0) == []
    assert [bytes(line) for line in r] == [b"a", b"aa", b"aaa"]
    return size


def writes(r, write, environ):
    body = r.read()
    text = environ["text"]
    assert write("200 OK", body, "name") == 6 + 97 * len(body) + 4
    assert write(text, b"", text) == 4 + 5
    assert write(b"x", b"\1", None) == 1 + 1
    for wrong in (lambda: write(1, b"", None), lambda: write("", text, None), lambda: write("", "x", None), lambda: write("", b"", body)):
        try:
            wrong()
        except TypeError:
            continue
        raise AssertionError("taken")
    return 1


def echo(r):
    return r.read()


def echo_again(r):
    if not kept:
        kept.append(r.read())
    return kept[0]


def echo_pieces(r):
    yield r.read()
    yield b"b"
    yield r.read(0)
    yield r.read()


def echo_wrong(r):
    return "text"


def drop():
    kept.clear()
    return 1


def status_of(environ, which):
    return (environ["text"], environ["empty"], "caf\xe9", b"404", "ő", 5)[which]
