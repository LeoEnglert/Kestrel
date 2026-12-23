#!/usr/bin/env python3
"""Put a set of kernel drivers into the live stick's start RAM disk, with the
lists the start program needs to load those that match the hardware
(KST-176, KST-179): every module of the given folders (decompressed to
INITRD/m/...), INITRD/modules.dep (module: the modules it needs, in load
order) and INITRD/modules.alias (hardware pattern -> module).

    hwdrivers.py /lib/modules/VERSION INITRD drivers/input drivers/hid ...
"""
import os
import subprocess
import sys


def main(moddir, initrd, *sets):
    kernel = os.path.join(moddir, 'kernel')
    want = set()
    for st in sets:
        root = os.path.join(kernel, st)
        for dp, _, files in os.walk(root):
            for f in files:
                if f.endswith('.ko') or f.endswith('.ko.zst'):
                    want.add(os.path.relpath(os.path.join(dp, f), moddir))
    # modules.dep: "kernel/a.ko.zst: kernel/b.ko.zst ..." (dependencies first needed)
    deps = {}
    for line in open(os.path.join(moddir, 'modules.dep')):
        mod, _, rest = line.partition(':')
        deps[mod.strip()] = rest.split()
    # what we put in: the wanted modules and everything they need
    todo, have = list(want), set()
    while todo:
        m = todo.pop()
        if m in have or m not in deps:
            continue
        have.add(m)
        todo.extend(deps[m])

    def local(m):  # kernel/drivers/x.ko.zst -> m/drivers/x.ko
        rel = m[len('kernel/'):] if m.startswith('kernel/') else m
        return 'm/' + (rel[:-4] if rel.endswith('.zst') else rel)

    def name(m):
        b = os.path.basename(m)
        b = b[:-4] if b.endswith('.zst') else b
        return b[:-3].replace('-', '_')

    names = {}
    for m in sorted(have):
        dst = os.path.join(initrd, local(m))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if not os.path.exists(dst):
            if m.endswith('.zst'):
                with open(dst, 'wb') as out:
                    subprocess.run(['zstd', '-dqc', os.path.join(moddir, m)], stdout=out, check=True)
            else:
                with open(os.path.join(moddir, m), 'rb') as i, open(dst, 'wb') as o:
                    o.write(i.read())
        names[name(m)] = m
    with open(os.path.join(initrd, 'modules.dep'), 'w') as f:
        for m in sorted(have):
            # the kernel's order: the last one is needed first
            f.write(local(m) + ':' + ''.join(' ' + local(d) for d in reversed(deps[m]) if d in have) + '\n')
    n_alias = 0
    with open(os.path.join(initrd, 'modules.alias'), 'w') as f:
        for line in open(os.path.join(moddir, 'modules.alias')):
            p = line.split()
            if len(p) == 3 and p[0] == 'alias' and p[2] in names:
                f.write(f'{p[1]} {local(names[p[2]])}\n')
                n_alias += 1
    print(f'   {len(have)} hardware drivers, {n_alias} hardware patterns')


if __name__ == '__main__':
    main(*sys.argv[1:])
