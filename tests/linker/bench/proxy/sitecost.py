#!/usr/bin/env python3
"""Cycles per iteration spent inside each liballocs query site, from a perf
call-graph profile: a sample counts for a site when its stack holds a liballocs
query entry whose nearest caller is that site. usage: sitecost.py [--inline] DATA CYC_PER_ITER
--inline resolves inlined frames with perf script --inline, which takes 30+ min
on a ~58k-sample profile; the default is --no-inline."""
import subprocess, sys, os, collections, re
args = sys.argv[1:]
inline = '--inline' in args
args = [a for a in args if a != '--inline']
data, cyc = args[0], float(args[1])
p = subprocess.Popen([os.environ.get('PERF', 'perf'), 'script', '-i', data, '-F', 'ip,sym',
                      '--inline' if inline else '--no-inline'],
                     stdout=subprocess.PIPE, text=True, stderr=subprocess.DEVNULL)
ENTRY = ('__liballocs_get_alloc_info', '__liballocs_attach_lifetime_policy', '__liballocs_detach_lifetime_policy')
CALLERS = ('Proxy_GetOrCreateBase', '__fetch_bounds_internal', 'addrproxy_initlength', 'Proxy_Register_To_Dict',
           'Proxy_Unregister_From_Dict')
tot = 0; site = collections.Counter(); stack = []
def flush():
    global tot
    if not stack: return
    tot += 1
    names = [re.sub(r'\+0x[0-9a-f]+$', '', s) for s in stack]
    for i, n in enumerate(names):
        if any(n.startswith(e) for e in ENTRY):
            for m in names[i + 1:]:
                c = next((c for c in CALLERS if m.startswith(c)), None)
                if c: site[f'{n.split()[0]} <- {c}'] += 1; break
            break
for line in p.stdout:
    line = line.rstrip()
    if not line.strip():
        flush(); stack = []; continue
    parts = line.split(None, 1)
    if len(parts) == 2 and re.match(r'^[0-9a-f]+$', parts[0]): stack.append(parts[1])
flush()
for k, v in site.most_common(): print(f'{v/tot*100:6.2f}%  {v/tot*cyc:6.0f} cyc  {k}')
print(f'total {sum(site.values())/tot*cyc:.0f} cyc of {cyc:.0f} ({tot} samples)')
