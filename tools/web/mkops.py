#!/usr/bin/env python3
"""mkops.py KGL_OPS.H: its numbers as a script for the page (host.js)."""
import json
import re
import sys

ops, n = {}, 0
for name, value in re.findall(r"^\s*KGL_OP_(\w+)(?: = (\d+))?,", open(sys.argv[1]).read(), re.M):
    n = int(value) if value else n
    ops[name] = n
    n += 1
print("self.KGL_OPS = " + json.dumps(ops) + ";")
