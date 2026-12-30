import types


class Dict(dict):
    pass


def refuses(kind, says, f, *args):
    try:
        f(*args)
    except kind as e:
        text = str(e) + " ".join(getattr(e, "__notes__", []))
        assert says in text, text
    else:
        raise AssertionError(f"not refused: {args}")


def poke(f):
    if callable(f):
        f()
    return 1


def run(send, move):
    def sent(m):
        return send(m).decode()
    assert sent({"type": "a"}) == "a"
    assert sent({"type": "a", "status": 200, "unknown": 3}) == "a status=200"
    assert sent({"type": "a", "status": None, "headers": None, "body": None, "more_body": None, "text": None, "extra": None}) == "a"
    assert sent({"type": "a", "body": b"", "more_body": False, "text": "ő", "extra": 1}) == "a body= more=0 text=ő extra"
    assert sent(Dict(type="a", body=b"x\0y", more_body=True)) == "a body=x.y more=1"
    pairs = [(b"n", b"v"), [b"m", b""]]
    for headers in (pairs, tuple(pairs), (p for p in pairs), iter(pairs), dict.fromkeys(map(tuple, pairs)).keys()):
        assert sent({"type": "a", "headers": headers}) == "a n:v m:"
    assert sent({"type": "a", "headers": []}) == "a none"
    assert sent(types.SimpleNamespace(type="a", status=1, headers=[], body=b"", more_body=True, text="", extra=None)) \
        == "a status=1 none body= more=1 text="

    assert move({"x": 1, "y": 2}) == 3 and move((1, 2)) == 3
    refuses(TypeError, "argument 1: the key 'y' is missing", move, {"x": 1})
    refuses(TypeError, "argument 1, key 'y': expected int, not NoneType", move, {"x": 1, "y": None})
    refuses(TypeError, "argument 1: expected a tuple of 2 items or an object with attribute 'x', not list", move, [1, 2])
    refuses(TypeError, "argument 1: the key 'type' is missing", send, {})
    refuses(TypeError, "argument 1, key 'status': expected int, not str", send, {"type": "a", "status": "200"})
    refuses(TypeError, "argument 1, key 'body': expected bytes, not str", send, {"type": "a", "body": "x"})
    refuses(TypeError, "argument 1, key 'headers', item 0: expected a tuple of 2 items", send, {"type": "a", "headers": [(b"n",)]})
    refuses(TypeError, "argument 1, key 'headers', item 0: expected a tuple of 2 items", send, {"type": "a", "headers": [b"nv"]})
    refuses(TypeError, "argument 1, key 'headers', item 0, member '_1': expected bytes, not int", send, {"type": "a", "headers": [(b"n", 1)]})
    for wrong in ("nv", b"nv", bytearray(b"nv"), {b"n": b"v"}, 5):
        refuses(TypeError, f"key 'headers': expected a list or tuple, not {type(wrong).__name__}", send, {"type": "a", "headers": wrong})

    def failing():
        yield b"n", b"v"
        raise ValueError("mine")
    refuses(ValueError, "mine", send, {"type": "a", "headers": failing()})

    class Raising(Dict):
        def __hash__(self):
            return 1
    refuses(TypeError, "argument 1", send, Raising())

    # C has what was in the message, whatever happens to it meanwhile.
    m = {"type": "".join(["ty", "pe"] * 9), "body": b"".join([b"bo", b"dy"] * 9)}

    def clear():
        m.clear()
        return [str(i) * 36 for i in range(10)], [b"%d" % i * 36 for i in range(10)]
    m["extra"] = clear
    assert sent(m) == "type" * 9 + " body=" + "body" * 9 + " extra"

    def clearing():
        clear()
        yield b"n", b"v"
    m = {"type": "".join(["ty", "pe"] * 9), "body": b"".join([b"bo", b"dy"] * 9), "headers": clearing()}
    assert sent(m) == "type" * 9 + " n:v"

    # C has the bytearray's memory, so that nobody can resize it meanwhile.
    data = bytearray(b"abc")
    assert sent({"type": "a", "body": data, "extra": lambda: refuses(BufferError, "", data.extend, b"d" * 1000)}) == "a body=abc extra"
    data.extend(b"d")
    assert sent({"type": "a", "body": data}) == "a body=abcd"
    return 1
