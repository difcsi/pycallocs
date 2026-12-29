import threading

local = threading.local()
drops = 0

class Count:
    value = 0
    def __del__(self):
        global drops
        drops += 1

def bump():
    if not hasattr(local, "count"):
        local.count = Count()
    local.count.value += 1
    return local.count.value

def dropped():
    return drops
