#!/usr/bin/env python3
"""The runtime's import table (module, name, signature), read from its source
(runtime/*/*.c: every API table), for kestrel-cc's linker step (KST-88):
  imports.py > build/kcc/imports.tsv"""
import glob
import os
import re
K = os.path.dirname(os.path.abspath(__file__)) + '/../..'
rows = []
for f in sorted(glob.glob(K + '/runtime/*/*.c')):
    src = open(f).read()
    macros = dict(re.findall(r'#define (\w+) "([^"]+)"', src))
    for m in re.finditer(r'\{\s*("[\w.]+"|\w+)\s*,\s*"([\w-]+)"\s*,\s*"([^"]*)"\s*,', src):
        mod = m.group(1).strip('"') if m.group(1).startswith('"') else macros.get(m.group(1))
        if mod and (mod.startswith('kestrel.') or mod.startswith('wasi')):
            rows.append((mod, m.group(2), m.group(3)))
for r in rows:
    print('\t'.join(r))
