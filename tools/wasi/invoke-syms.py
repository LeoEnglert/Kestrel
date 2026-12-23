#!/usr/bin/env python3
"""List env.invoke_<sig> names for wasm-ld --allow-undefined-file (KST-148).

The SjLj lowering imports one invoke_<result><params> per call signature it
wraps; the Kestrel runtime serves all of them (kapi.c api_invoke). wasm-ld
needs them named: every result with any parameter mix up to 5 parameters
after the function index, and all-integer lists up to 11."""
import itertools, sys

names = set()
for r in "vijfd":
    for n in range(0, 6):
        for ps in itertools.product("ijfd", repeat=n):
            names.add("invoke_" + r + "i" + "".join(ps))
    for n in range(6, 12):
        names.add("invoke_" + r + "i" * (n + 1))
sys.stdout.write("".join(sorted(n + "\n" for n in names)))
