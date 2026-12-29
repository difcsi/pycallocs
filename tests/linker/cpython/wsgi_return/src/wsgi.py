import threading
import time

started = []
count = 0

def tick():
    global count
    while True:
        count += 1
        time.sleep(0.001)

threading.Thread(target=tick, daemon=True).start()

def ticks():
    return count

def start_response(status, headers, exc_info=None):
    started.append(status)

def plain_list(environ, start_response):
    start_response("200 OK", [])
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

APPS = [plain_list, generator, whole, failing, cut_off]

def py_call(req, meta):
    return APPS[req]({"REQUEST_METHOD": meta.method, "PATH_INFO": meta.path}, start_response)
