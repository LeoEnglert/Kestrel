#!/usr/bin/env python3
"""Names a KESTREL_PROF profile: prof.py PROFILE PROGRAM.map [TOP]
Samples in a program's window are named from its .map (the Isolator's
function map: hex code offset, size, index, name); samples in the runtime
from its symbols (nm). Prints the hottest functions, and the threads."""
import bisect, collections, subprocess, sys

prof, mapfile = sys.argv[1], sys.argv[2]
top = int(sys.argv[3]) if len(sys.argv) > 3 else 40
starts, names = [], []
for line in open(mapfile):
    p = line.split(None, 3)
    if len(p) == 4:
        starts.append(int(p[0], 16)); names.append(p[3].strip())
maps, samples = [], []
first = stride = code_off = 0
for line in open(prof):
    if line.startswith('windows '):
        _, a, b, c = line.split(); first, stride, code_off = int(a, 16), int(b, 16), int(c, 16)
    elif line.startswith('map '):
        p = line[4:].split()
        lo, hi = (int(x, 16) for x in p[0].split('-'))
        maps.append((lo, hi, int(p[2], 16), p[5] if len(p) > 5 else ''))
    else:
        p = line.split(); samples.append((int(p[0], 16), int(p[1]), int(p[2], 16) if len(p) > 2 else 0))
syms = {}
def host_syms(path, dyn=False):
    if path not in syms:
        out = subprocess.run(['nm', '-C', '--defined-only'] + (['-D'] if dyn else []) + [path], capture_output=True, text=True).stdout
        s = sorted((int(p[0], 16), p[2]) for p in (l.split(None, 2) for l in out.splitlines()) if len(p) == 3)
        syms[path] = ([a for a, _ in s], [n for _, n in s])
    return syms[path]
def name(rip):
    for lo, hi, foff, path in maps:  # host files first (libc lies right after the windows)
        if lo <= rip < hi and path.startswith('/') and not path.startswith('/memfd'):
            exe = path.endswith('/kestrel')
            a, n = host_syms(path, dyn=not exe)
            i = bisect.bisect_right(a, rip - (lo - foff)) - 1
            return ('runtime: ' if exe else path.rsplit('/', 1)[-1] + ': ') + (n[i] if i >= 0 else '?')
    if first <= rip and (rip - first) % stride < 1 << 32:
        off = (rip - first) % stride - code_off
        if off < 0: return 'window (not code)'
        i = bisect.bisect_right(starts, off) - 1
        return names[i] if i >= 0 else '?'
    return 'other'
c, threads, callers = collections.Counter(), collections.Counter(), collections.defaultdict(collections.Counter)
for r, t, ret in samples:
    k = name(r); c[k] += 1; threads[t] += 1
    if ret: callers[k][name(ret)] += 1
n = len(samples)
print(f'{n} samples ({n} ms CPU)')
print('threads:', ', '.join(f'{t}: {k}' for t, k in threads.most_common(6)))
for k, v in c.most_common(top):
    print(f'{100 * v / n:5.1f}% {v:6d}  {k[:110]}')
    if k.startswith(('libc', 'lib')) or '--callers' in sys.argv:
        for cn, cv in callers[k].most_common(4): print(f'{"":15s}<- {cv:5d} {cn[:100]}')
