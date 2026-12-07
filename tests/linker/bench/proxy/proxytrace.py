# gdb -x proxytrace.py --args prog ...: trace base-proxy life cycles and
# liballocs queries in a pycallocs process without stopping it.
#   request  = a Proxy_GetOrCreateBase call: hit (a live base proxy existed),
#              create (a new base proxy was registered) or fail (NULL)
#   create   = first (address never proxied before), reproxy (same object,
#              its previous base proxy died) or reused (address freed since:
#              a new object at an old address)
#   death    = a registered base proxy deallocated
#   queries  = liballocs get_info calls, by the first vmextensions/ frame
#              above them (or the liballocs entry point when there is none)
# Env: PT_OUT=file (json), PT_START=function that opens the window (default:
# count from the first request).
import gdb, os, json, collections
for s in ('SIGBUS', 'SIGILL', 'SIGUSR1', 'SIGUSR2', 'SIGSEGV', 'SIGPIPE'):
    gdb.execute(f'handle {s} nostop noprint pass')
gdb.execute('set pagination off'); gdb.execute('set confirm off')
gdb.execute('set disable-randomization off'); gdb.execute('set breakpoint pending on')
gdb.execute('set print thread-events off')
S = collections.Counter(); Q = collections.Counter(); Qexit = collections.Counter()
reg = {}                       # base proxy object -> p_ptr
proxied = set(); died = set(); freed = set(); creations = collections.Counter()
inreq = []                     # stack of flags: did this request register?
window = [os.environ.get('PT_START') is None]
exiting = [False]
def ptr(expr):
    return int(gdb.parse_and_eval(expr).cast(gdb.lookup_type('unsigned long')))
class Start(gdb.Breakpoint):
    def stop(self):
        window[0] = True; return False
class Exit(gdb.Breakpoint):
    def stop(self):
        exiting[0] = True; return False
class ReqEnd(gdb.FinishBreakpoint):
    def stop(self):
        flag = inreq.pop() if inreq else False
        rv = int(self.return_value.cast(gdb.lookup_type('unsigned long'))) if self.return_value is not None else 0
        if window[0]:
            S['request'] += 1
            S['request_' + ('fail' if rv == 0 else 'create' if flag else 'hit')] += 1
        return False
    def out_of_scope(self):
        if inreq: inreq.pop()
class Req(gdb.Breakpoint):
    def stop(self):
        inreq.append(False)
        try: ReqEnd(gdb.newest_frame(), internal=True)
        except Exception: inreq.pop()
        return False
class Register(gdb.Breakpoint):
    def stop(self):
        p = ptr('proxy->p_ptr'); obj = ptr('proxy')
        reg[obj] = p
        if inreq: inreq[-1] = True
        if window[0]:
            if p not in proxied: S['create_first'] += 1
            elif p in freed: S['create_reused_address'] += 1
            elif p in died: S['create_reproxy'] += 1
            else: S['create_other'] += 1
        proxied.add(p); died.discard(p); freed.discard(p); creations[p] += 1
        return False
class Dealloc(gdb.Breakpoint):
    def stop(self):
        obj = ptr('self')
        if obj in reg:
            p = reg.pop(obj); died.add(p)
            if window[0]: S['death'] += 1
        return False
class Free(gdb.Breakpoint):
    def __init__(self, spec, arg):
        super().__init__(spec, internal=True); self.arg = arg
    def stop(self):
        try: p = ptr(self.arg)
        except gdb.error: return False
        if p in proxied: freed.add(p)
        return False
PUBLIC = ('__liballocs_get_alloc_info', '__liballocs_attach_lifetime_policy',
          '__liballocs_detach_lifetime_policy', '__notify_free', '__notify_ptr_write',
          '__notify_copy', '__liballocs_get_alloc_type', 'alloc_get_type')
class Query(gdb.Breakpoint):
    def stop(self):
        if not window[0]: return False
        f = gdb.newest_frame(); entry = None; site = None; n = 0
        while f is not None and n < 40:
            name = f.name() or '??'
            if entry is None and name in PUBLIC: entry = name
            sal = f.find_sal()
            fn = sal.symtab.filename if sal and sal.symtab else ''
            if 'vmextensions/' in fn:
                site = f'{name} ({os.path.basename(fn)}:{sal.line}) via {entry or "?"}'; break
            f = f.older(); n += 1
        key = site or f'no extension frame, via {entry or "?"}'
        (Qexit if exiting[0] else Q)[key] += 1
        return False
if os.environ.get('PT_START'): Start(os.environ['PT_START'], internal=True)
Exit('Py_FinalizeEx', internal=True)
Req('Proxy_GetOrCreateBase', internal=True)
Register('Proxy_Register_To_Dict', internal=True)
Dealloc('proxy_dealloc', internal=True)
Free('__liballocs_malloc_pre_nonnull_free', '$rdi')
Free('hfree', '$rdi')
Query('get_info', internal=True)
gdb.execute('run')
res = {'stats': dict(S), 'distinct_addresses_proxied': len(proxied),
       'max_creations_one_address': max(creations.values()) if creations else 0,
       'queries': dict(Q.most_common()), 'queries_during_exit': sum(Qexit.values())}
out = os.environ.get('PT_OUT')
if out: json.dump(res, open(out, 'w'), indent=1)
print('PROXYTRACE ' + json.dumps(res))
