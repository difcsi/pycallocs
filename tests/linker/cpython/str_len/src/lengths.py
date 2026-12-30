def show(*args): return ", ".join(map(repr, args)).encode("latin-1")
show_table = show_names = show

def show_utf8(two): return ascii((two.text, two.more)).encode()

def wide(which): return ("abc", "\xe9\u0151\u20ac\U0001f600", "", b"by\xff", "\ud800", bytearray(b"x"), 5)[which]
wide_copy = wide

def use_utf8(write):
    return "\n".join([ascii(write("\u0151" * 3)), ascii(write("")), ascii(write("a\0b")), outcome(write, b"a"), outcome(write, "\ud800"), outcome(write, bytearray(b"x"))]).encode()

def show_line(l): return show(l.number, l.text, [(p.x, p.y) for p in l.points], l.weight, sorted(vars(l)))

def outcome(f, *args):
    try: return f(*args)
    except Exception as e: return f"{type(e).__name__}: {e}"

class Line:
    number, text, points, weight = 4, "\xe9t\xe9", [(1, 2), (3, 4)], 0.5

def use(write, join, add, take, make):
    line = make("made")
    return repr([write(b"some bytes"), write(b""), join("a", 2, "\xe9"), join("", 0, b"bytes"), add([(1, 2), (3, 4)]), add((), 5), take(Line), take((4, "\xe9t\xe9", [], 1)),
                 (line.number, line.text, line.points, line.weight)]).encode("latin-1")

def misuse(write, join, add, take):
    return "\n".join([outcome(write), outcome(write, "text"), outcome(write, b"a", 1), outcome(join, "a", 1), outcome(join, "a", 1, 3), outcome(join, "đ", 1, "b"), outcome(add, [(1,)]), outcome(add, 3),
                      outcome(take, (1, "a", []))]).encode()
