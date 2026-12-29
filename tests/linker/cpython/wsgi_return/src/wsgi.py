import sys
import threading
import time

late = []
count = 0

def tick():
    global count
    while True:
        count += 1
        time.sleep(0.001)

threading.Thread(target=tick, daemon=True).start()

def ticks():
    return count

def plain_list(environ, start_response):
    start_response("200 OK", [("Content-Type", "text/plain"), ("X-Name", "é")])
    return [b"hello ", b"world"]

def generator(environ, start_response):
    start_response("200 OK", [])
    yield environ["REQUEST_METHOD"].encode()
    yield b" "
    yield environ["PATH_INFO"].encode()

def whole(environ, start_response):
    start_response("200 OK", [])
    return b"plain"

def failing(environ, start_response):
    raise ValueError("app failed")

def cut_off(environ, start_response):
    start_response("200 OK", [])
    yield b"part"
    raise ValueError("app failed midway")

def writing(environ, start_response):
    write = start_response("201 Created", [])
    write(b"first ")
    return [b"then this"]

def bad_header(environ, start_response):
    start_response("200 OK", [("Content-Length", 5)])
    return [b"never"]

def replaced(environ, start_response):
    start_response("200 OK", [("X-Old", "1")])
    try:
        raise ValueError
    except ValueError:
        start_response("500 Oops", [], sys.exc_info())
    return [b"sorry"]

def keeping(environ, start_response):
    late.append(start_response)
    return whole(environ, start_response)

def reading(environ, start_response):
    start_response("200 OK", [])
    body = environ["wsgi.input"]
    first = next(body)
    environ["PATH_INFO"] = "changed"
    return [first.upper(), body.read(2), b"|", *body.readlines()]

APPS = [plain_list, generator, whole, failing, cut_off, writing, bad_header, replaced, keeping, reading]

def py_call(target, environ, start_response):
    return APPS[target](environ, start_response)

def start_late():
    try:
        late[0]("200 OK", [])
    except RuntimeError as e:
        return str(e) == "start_response() is called outside of WSGI request processing"
    return 0
