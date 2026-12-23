#!/usr/bin/env python3
"""Test modules for tests/loader (loader, runtime API, fault handling), built
with the isolator's tiny module builder (tools/isolator/wasmgen.py). The
resulting .wasm files are committed; re-run after editing:

    python3 tests/loader/data/gen_modules.py
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "tools", "isolator"))
import wasmgen  # noqa: E402
from wasmgen import Module, I32, I64  # noqa: E402

# wasmgen's body encoder leaves the memory index off memory.grow (0x40 0x00)
_orig_encode_body = wasmgen.encode_body


def _encode_body_fixed(items):
    out = bytearray()
    for it in items:
        if it == "memory.grow":
            out += b"\x40\x00"
        else:
            out += _orig_encode_body([it])[:-1]  # drop the appended end
    out.append(0x0B)
    return bytes(out)


wasmgen.encode_body = _encode_body_fixed

OUT = HERE


def write(name, data):
    with open(os.path.join(OUT, name + ".wasm"), "wb") as f:
        f.write(data)
    print(f"tests/loader/data/{name}.wasm: {len(data)} bytes")


def hello_module():
    """Runtime API smoke test: logs two lines, yields, sleeps 30 ms, grows
    the memory by one page and returns 7 when every call behaved (the grow
    is checked with memory.size, KST-104)."""
    m = Module()
    log = m.import_func("kestrel.krt", "krt_log", [I32, I32])
    yld = m.import_func("kestrel.krt", "krt_yield", [])
    now = m.import_func("kestrel.krt", "krt_now_ms", [], I64)
    sleep = m.import_func("kestrel.krt", "krt_sleep_ms", [I64])
    m.memory = (1, 16)
    m.datas.append((0, b"hello from a Kestrel domain\n\0"))
    body = [
        "i32.const 0", "i32.const 0", f"call {log}",
        "i32.const 2", "i32.const 0", f"call {log}",
        f"call {yld}",
        f"call {now}", "local.set 0",
        "i64.const 30", f"call {sleep}",
        f"call {now}", "local.get 0", "i64.sub", "local.set 1",
        "block i32", "block",
        "local.get 1", "i64.const 30", "i64.lt_u", "br_if 0",
        "i32.const 1", "memory.grow", "i32.const 1", "i32.ne", "br_if 0",
        "memory.size", "i32.const 2", "i32.ne", "br_if 0",
        "i32.const 7", "br 1",
        "end", "i32.const 99", "end",
    ]
    m.func([], [I64, I64], body, result=I32, export="main")
    return m.encode()


def fs_module():
    """File access through kestrel.fs: reads secret.txt, logs what it read,
    then rewrites it with "written by a domain\n" (20 bytes). Exit code: the
    open error (negative) or 1000 + bytes written."""
    m = Module()
    log = m.import_func("kestrel.krt", "krt_log", [I32, I32])
    op = m.import_func("kestrel.fs", "open", [I32, I32], I32)
    rd = m.import_func("kestrel.fs", "read", [I32, I32, I32], I32)
    wr = m.import_func("kestrel.fs", "write", [I32, I32, I32], I32)
    cl = m.import_func("kestrel.fs", "close", [I32], I32)
    m.memory = (1, 16)
    m.datas.append((0, b"secret.txt\0"))  # relative: the current folder (its data folder)
    m.datas.append((64, b"written by a domain\n\0"))
    body = [
        "i32.const 0", "i32.const 0", f"call {op}", "local.set 0",
        "block i32",                       # the exit code
        "block",                          # the error path leaves here
        "local.get 0", "i32.const 0", "i32.lt_s", "br_if 0",
        "local.get 0", "i32.const 256", "i32.const 64", f"call {rd}", "local.set 1",
        "local.get 0", f"call {cl}",
        "i32.const 1", "i32.const 256", f"call {log}",
        "i32.const 0", "i32.const 13", f"call {op}", "local.set 0",
        "local.get 0", "i32.const 0", "i32.lt_s", "br_if 0",
        "local.get 0", "i32.const 64", "i32.const 20", f"call {wr}", "local.set 1",
        "local.get 0", f"call {cl}",
        "i32.const 1000", "local.get 1", "i32.add", "br 1",  # br with a value after nested br_ifs
        "end",
        "local.get 0",                    # fallthrough: the open/write error
        "end",
    ]
    m.func([], [I32, I32, I32], body, result=I32, export="main")
    return m.encode()


def crash_module():
    """Faults: main (like `guard`) reads 1 MiB into a 64 KiB memory and is
    killed (KST-109); `trap` executes ud2 (unreachable), `div` divides by
    zero (SIGFPE), `guard` reads out of bounds."""
    m = Module()
    m.memory = (1, 16)
    m.func([], [], ["i32.const 1000000", "i32.load 2 0"], result=I32, export="main")
    m.func([], [], ["unreachable"], export="trap")
    m.func([], [], ["i32.const 1", "i32.const 0", "i32.div_s"], result=I32, export="div")
    m.func([], [], ["i32.const 1000000", "i32.load 2 0"], result=I32, export="guard")
    return m.encode()


def branch_module():
    """KST-104 regression: `br` / `br_if` with a value must move it into the
    target block's slot (the value may sit deeper on the operand stack, the
    function may have locals, the branch may follow nested br_ifs)."""
    m = Module()
    m.func([], [I32], [
        "block i32", "block",
        "i32.const 0", "br_if 0",        # nested br_if, not taken
        "i32.const 5",                  # stays below the branch value
        "i32.const 7", "br 1",          # value at slot 1 -> target slot 0
        "end", "i32.const 0", "end",
    ], result=I32, export="nested")
    m.func([], [I32], [
        "block i32", "block",
        "i32.const 1", "br_if 0",        # taken: the fallthrough value
        "i32.const 5", "i32.const 7", "br 1",
        "end", "i32.const 0", "end",
    ], result=I32, export="nested_taken")
    m.func([], [I32, I32], [
        "i32.const 9",                  # below the block: the target slot is 1, not 0
        "block i32", "i32.const 4", "i32.const 6", "br 0", "end",
        "i32.add",                       # 9 + 6
    ], result=I32, export="under")
    m.func([], [I32], [
        "i32.const 5", "block i32", "i32.const 7", "i32.const 1", "br_if 0", "end",  # br_if with a value, taken
        "i32.mul",                       # 5 * 7
    ], result=I32, export="brif_taken")
    m.func([], [I32], [
        "i32.const 5", "block i32", "i32.const 7", "i32.const 0", "br_if 0",
        "drop", "i32.const 1",          # not taken: the value stays on the stack, fall through with 1
        "end", "i32.mul",                # 5 * 1
    ], result=I32, export="brif_fall")
    m.func([], [I32], [
        "i32.const 1", "if i32", "i32.const 3", "i32.const 8", "br 0", "else", "i32.const 0", "end",
    ], result=I32, export="if_br")
    m.memory = (1, 16)
    m.func([], [I32], [
        "i32.const 1", "memory.grow", "memory.size", "i32.add",  # 1 + 2 pages
    ], result=I32, export="grow_size")
    return m.encode()


def args_module():
    """KST-105: main(argc, argv). Logs argv[0], argv[1] and argv[2] (as far as
    they exist) and returns argc. The isolator's entry fetches the argument
    block through kestrel.mem.grow + kestrel.args.load."""
    m = Module()
    log = m.import_func("kestrel.krt", "krt_log", [I32, I32])
    m.memory = (1, 16)
    body = [
        "i32.const 0", "local.get 1", "i32.load 2 0", f"call {log}",
        "block",
        "local.get 0", "i32.const 1", "i32.le_s", "br_if 0",
        "i32.const 1", "local.get 1", "i32.load 2 4", f"call {log}",
        "block",
        "local.get 0", "i32.const 2", "i32.le_s", "br_if 0",
        "i32.const 2", "local.get 1", "i32.load 2 8", f"call {log}",
        "end",
        "end",
        "local.get 0",
    ]
    m.func([I32, I32], [], body, result=I32, export="main")
    return m.encode()


for name, fn in [("args", args_module), ("hello", hello_module), ("fs", fs_module), ("crash", crash_module), ("branch", branch_module)]:
    write(name, fn())
