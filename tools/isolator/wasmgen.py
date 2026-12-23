#!/usr/bin/env python3
"""Tiny WebAssembly module builder and the isolator's test modules (KST-23).

No wasm toolchain is installed on the build host, so the modules used by
`tests/isolator` are assembled by this script from a small stack-machine DSL
and committed under tests/isolator/data/. Re-run after editing:

    python3 tools/isolator/wasmgen.py            # rewrites tests/isolator/data/*.wasm
    python3 tools/isolator/wasmgen.py --hex loop # dumps a module as hex

The DSL is a list of items per function body; an item is
  ('i32.const', 5)  an opcode with immediates (opcodes are spelled as in the
                    text format: block, loop, if, else, end, br, br_if, ...)
  'local.get 0'     the same, as a string
  'i32.add'         a plain opcode name
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT_DIR = os.path.join(HERE, "..", "..", "tests", "isolator", "data")


def leb(n):
    """Unsigned LEB128."""
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def sleb(n):
    """Signed LEB128."""
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if (n == 0 and not b & 0x40) or (n == -1 and b & 0x40):
            out.append(b)
            return bytes(out)
        out.append(b | 0x80)


def name(s):
    b = s.encode()
    return leb(len(b)) + b


def vec(items):
    return leb(len(items)) + b"".join(items)


def section(sid, payload):
    return bytes([sid]) + leb(len(payload)) + payload


I32, I64, F32, F64, VOID = 0x7F, 0x7E, 0x7D, 0x7C, 0x40

# opcode name -> byte; immediates follow as Python values
OPCODES = {
    "unreachable": 0x00, "nop": 0x01, "block": 0x02, "loop": 0x03, "if": 0x04, "else": 0x05,
    "end": 0x0B, "br": 0x0C, "br_if": 0x0D, "br_table": 0x0E, "return": 0x0F, "call": 0x10,
    "call_indirect": 0x11, "drop": 0x1A, "select": 0x1B, "local.get": 0x20, "local.set": 0x21,
    "local.tee": 0x22, "global.get": 0x23, "global.set": 0x24,
    "i32.load": 0x28, "i64.load": 0x29, "f32.load": 0x2A, "f64.load": 0x2B,
    "i32.load8_s": 0x2C, "i32.load8_u": 0x2D, "i32.load16_s": 0x2E, "i32.load16_u": 0x2F,
    "i64.load8_s": 0x30, "i64.load8_u": 0x31, "i64.load16_s": 0x32, "i64.load16_u": 0x33,
    "i64.load32_s": 0x34, "i64.load32_u": 0x35,
    "i32.store": 0x36, "i64.store": 0x37, "f32.store": 0x38, "f64.store": 0x39,
    "i32.store8": 0x3A, "i32.store16": 0x3B, "i64.store8": 0x3C, "i64.store16": 0x3D,
    "i64.store32": 0x3E, "memory.size": 0x3F, "memory.grow": 0x40,
    "i32.const": 0x41, "i64.const": 0x42, "f32.const": 0x43, "f64.const": 0x44,
    "i32.eqz": 0x45, "i64.eqz": 0x50,
    "memory.copy": 0xFC,
}
# numeric opcodes: consecutive names starting at the given byte
_RANGES = [
    (0x46, "i32.eq i32.ne i32.lt_s i32.lt_u i32.gt_s i32.gt_u i32.le_s i32.le_u i32.ge_s i32.ge_u"),
    (0x51, "i64.eq i64.ne i64.lt_s i64.lt_u i64.gt_s i64.gt_u i64.le_s i64.le_u i64.ge_s i64.ge_u"),
    (0x5B, "f32.eq f32.ne f32.lt f32.gt f32.le f32.ge"),
    (0x61, "f64.eq f64.ne f64.lt f64.gt f64.le f64.ge"),
    (0x67, "i32.clz i32.ctz i32.popcnt"),
    (0x6A, "i32.add i32.sub i32.mul i32.div_s i32.div_u i32.rem_s i32.rem_u i32.and i32.or i32.xor i32.shl i32.shr_s i32.shr_u i32.rotl i32.rotr"),
    (0x79, "i64.clz i64.ctz i64.popcnt"),
    (0x7C, "i64.add i64.sub i64.mul i64.div_s i64.div_u i64.rem_s i64.rem_u i64.and i64.or i64.xor i64.shl i64.shr_s i64.shr_u i64.rotl i64.rotr"),
    (0x8B, "f32.abs f32.neg f32.ceil f32.floor f32.trunc f32.nearest f32.sqrt f32.add f32.sub f32.mul f32.div f32.min f32.max f32.copysign"),
    (0x99, "f64.abs f64.neg f64.ceil f64.floor f64.trunc f64.nearest f64.sqrt f64.add f64.sub f64.mul f64.div f64.min f64.max f64.copysign"),
    (0xA7, "i32.wrap_i64 i32.trunc_f32_s i32.trunc_f32_u i32.trunc_f64_s i32.trunc_f64_u "
           "i64.extend_i32_s i64.extend_i32_u i64.trunc_f32_s i64.trunc_f32_u i64.trunc_f64_s i64.trunc_f64_u "
           "f32.convert_i32_s f32.convert_i32_u f32.convert_i64_s f32.convert_i64_u f32.demote_f64 "
           "f64.convert_i32_s f64.convert_i32_u f64.convert_i64_s f64.convert_i64_u f64.promote_f32 "
           "i32.reinterpret_f32 i64.reinterpret_f64 f32.reinterpret_i32 f64.reinterpret_i64"),
]
for base, names in _RANGES:
    for k, n in enumerate(names.split()):
        assert n not in OPCODES, n
        OPCODES[n] = base + k


class Module:
    def __init__(self):
        self.types = []        # (params tuple, result)
        self.imports = []      # (module, name, kind, type_index, extra)
        self.funcs = []        # (type_index, locals list, body items)
        self.exports = []      # (name, func_index_including_imports)
        self.memory = None     # (initial_pages, max_pages or None)
        self.table = None      # (initial, max or None)
        self.globals = []      # (type, mutable, init_bytes)
        self.elems = []        # (offset, [func idx])
        self.datas = []        # (offset, bytes)
        self.start = None

    def type(self, params, result=VOID):
        t = (tuple(params), result)
        if t not in self.types:
            self.types.append(t)
        return self.types.index(t)

    def import_func(self, mod, nm, params, result=VOID):
        ti = self.type(params, result)
        self.imports.append((mod, nm, 0, ti))
        return len([i for i in self.imports if i[2] == 0]) - 1

    def func(self, params, locals_, body, result=VOID, export=None):
        ti = self.type(params, result)
        self.funcs.append((ti, locals_, body))
        idx = len([i for i in self.imports if i[2] == 0]) + len(self.funcs) - 1
        if export:
            self.exports.append((export, idx))
        return idx

    def encode(self):
        out = b"\0asm\x01\0\0\0"
        out += section(1, vec([b"\x60" + vec([bytes([p]) for p in ps]) + leb(0 if r == VOID else 1)
                               + (b"" if r == VOID else bytes([r])) for ps, r in self.types]))
        if self.imports:
            out += section(2, vec([name(m) + name(n) + bytes([k]) + leb(t) for m, n, k, t in self.imports]))
        if self.funcs:
            out += section(3, vec([leb(t) for t, _, _ in self.funcs]))
        if self.table:
            init, mx = self.table
            out += section(4, vec([b"\x70" + leb(1 if mx is not None else 0) + leb(init) + (leb(mx) if mx is not None else b"")]))
        if self.memory:
            init, mx = self.memory
            out += section(5, vec([leb(1 if mx is not None else 0) + leb(init) + (leb(mx) if mx is not None else b"")]))
        if self.globals:
            out += section(6, vec([bytes([t, 1 if mut else 0]) + init for t, mut, init in self.globals]))
        if self.exports:
            out += section(7, vec([name(n) + b"\x00" + leb(i) for n, i in self.exports]))
        if self.start is not None:
            out += section(8, leb(self.start))
        if self.elems:
            out += section(9, vec([leb(0) + b"\x41" + sleb(off) + b"\x0b" + vec([leb(f) for f in fs])
                                   for off, fs in self.elems]))
        bodies = []
        for _, locals_, body in self.funcs:
            groups = []
            for t in locals_:
                if groups and groups[-1][1] == t:
                    groups[-1][0] += 1
                else:
                    groups.append([1, t])
            loc = vec([leb(n) + bytes([t]) for n, t in groups])
            code = loc + encode_body(body)
            bodies.append(leb(len(code)) + code)
        if self.funcs:
            out += section(10, vec(bodies))
        if self.datas:
            out += section(11, vec([leb(0) + b"\x41" + sleb(off) + b"\x0b" + leb(len(b)) + b for off, b in self.datas]))
        return out


def encode_body(items):
    """Items: 'op imm imm' strings or ('op', imm...) tuples. Block types are
    given as 'void', 'i32', 'i64', 'f32', 'f64' or a small integer."""
    BT = {"void": VOID, "i32": I32, "i64": I64, "f32": F32, "f64": F64}
    loads = {n for n in OPCODES if ".load" in n}
    stores = {n for n in OPCODES if ".store" in n}
    out = bytearray()
    for it in items:
        parts = it.split() if isinstance(it, str) else [it[0]] + [str(a) for a in it[1:]]
        opname, args = parts[0], parts[1:]
        out.append(OPCODES[opname])
        if opname in ("block", "loop", "if"):
            out.append(BT[args[0]] if args else VOID)
        elif opname in ("br", "br_if", "call", "local.get", "local.set", "local.tee", "global.get", "global.set"):
            out += leb(int(args[0], 0))
        elif opname == "br_table":
            out += leb(len(args) - 1) + b"".join(leb(int(a, 0)) for a in args)
        elif opname == "call_indirect":
            out += leb(int(args[0], 0)) + b"\x00"
        elif opname in ("i32.const", "i64.const"):
            out += sleb(int(args[0], 0))
        elif opname == "f32.const":
            out += struct.pack("<f", float(args[0]))
        elif opname == "f64.const":
            out += struct.pack("<d", float(args[0]))
        elif opname in loads:
            out += leb(int(args[0], 0) if args else 2) + leb(int(args[1], 0) if len(args) > 1 else 0)
        elif opname in stores:
            out += leb(int(args[0], 0) if args else 2) + leb(int(args[1], 0) if len(args) > 1 else 0)
        elif opname == "memory.size":
            out += b"\x00"
    out.append(0x0B)
    return bytes(out)


# ---------------------------------------------------------------- modules
def loop_module():
    """The demo module: imports krt_log/krt_yield, has linear memory with a
    string and a data-initialised counter, loops with a fuel-checked back
    edge, calls a function through the table and returns the loop count."""
    m = Module()
    log = m.import_func("kestrel.krt", "krt_log", [I32, I32])     # (level, ptr) -> void
    yield_ = m.import_func("kestrel.krt", "krt_yield", [])        # () -> void
    m.memory = (1, 16)
    m.table = (2, None)
    m.globals.append((I32, True, b"\x41" + sleb(0) + b"\x0b"))    # global 0: iterations done
    m.datas.append((0, b"hello from kestrel wasm\n\0"))

    # func 2: twice(x) = x + x  (called indirectly)
    m.func([I32], [], ["local.get 0", "local.get 0", "i32.add"], result=I32, export="twice")
    # func 3: log_line(level) -> logs the string at offset 0
    m.func([I32], [], ["local.get 0", "i32.const 0", f"call {log}"])
    # func 4: run(n) -> runs the loop n times, returns how many times it logged
    body = [
        "block",                    # label 1: done
        "loop",                     # label 0: next iteration
        "local.get 0", "i32.eqz", "br_if 1",
        "local.get 0", "i32.const 2", "i32.rem_u",
        "i32.const 0", "call_indirect 2",                      # twice(n) via table[0]
        "call 3",                                                # log_line(twice(n))
        f"call {yield_}",
        "i32.const 1", "global.get 0", "i32.add", "global.set 0",   # iterations++
        "local.get 0", "i32.const 1", "i32.sub", "local.set 0",
        "br 0",
        "end", "end",
        "global.get 0",
    ]
    m.func([I32], [], body, result=I32, export="main")
    m.elems.append((0, [2]))        # table[0] = twice
    return m.encode()


def empty_module():
    """Minimal valid module: one exported function returning 42."""
    m = Module()
    m.func([], [], ["i32.const 42"], result=I32, export="answer")
    return m.encode()


MODULES = {"loop": loop_module, "empty": empty_module, "ops": None}


def main(argv):
    if len(argv) == 3 and argv[1] == "--hex":
        print(MODULES[argv[2]]().hex())
        return 0
    os.makedirs(OUT_DIR, exist_ok=True)
    write_expected()
    for nm, fn in MODULES.items():
        data = fn()
        path = os.path.join(OUT_DIR, nm + ".wasm")
        with open(path, "wb") as f:
            f.write(data)
        print(f"tests/isolator/data/{nm}.wasm: {len(data)} bytes")
    return 0





# ---------------------------------------------------------------- ops module
# "ops.wasm": one exported function per operator check; every function has
# no parameters and returns i32 or i64 (float results are reinterpreted to
# their bits). The expected values are computed here with exact Wasm
# semantics and written to tests/isolator/ops_expected.inc.
import math
import struct


def i32(v): return ((v + 2**31) % 2**32) - 2**31
def i64(v): return ((v + 2**63) % 2**64) - 2**63
def u32(v): return v % 2**32
def u64(v): return v % 2**64
def f32(x): return struct.unpack('<f', struct.pack('<f', x))[0]
def b32(x): return i32(struct.unpack('<I', struct.pack('<f', f32(x)))[0])
def b64(x): return i64(struct.unpack('<Q', struct.pack('<d', x))[0])
def rotl32(x, n): n %= 32; x = u32(x); return i32((x << n | (x >> (32 - n) if n else 0)) % 2**32)
def rotr32(x, n): n %= 32; x = u32(x); return i32((x >> n | (x << (32 - n) if n else 0)) % 2**32)
def rotl64(x, n): n %= 64; x = u64(x); return i64((x << n | (x >> (64 - n) if n else 0)) % 2**64)
def clz(x, bits): x %= 2**bits; return bits if x == 0 else bits - x.bit_length()
def ctz(x, bits): x %= 2**bits; return bits if x == 0 else (x & -x).bit_length() - 1
def popcnt(x): return bin(x).count('1')
def wdiv_s(a, b): q = abs(a) // abs(b); return -q if (a < 0) != (b < 0) else q
def wrem_s(a, b): r = abs(a) % abs(b); return -r if a < 0 else r
NAN = float('nan')
INF = float('inf')


def fmin(a, b):  # Wasm min: NaN if either is NaN, else the smaller; -0 over +0
    if a != a or b != b: return NAN
    if a == b: return -0.0 if (a == 0 and (math.copysign(1, a) < 0 or math.copysign(1, b) < 0)) else a
    return a if a < b else b


def fmax(a, b):
    if a != a or b != b: return NAN
    if a == b: return 0.0 if (a == 0 and (math.copysign(1, a) > 0 or math.copysign(1, b) > 0)) else a
    return a if a > b else b


def isnan32(v): return (v & 0x7fffffff) == 0x7fc00000 or (v & 0x7fffffff) > 0x7f800000  # any NaN pattern


OPS = []
def op(name, body, expected):
    """A parameterless exported function returning i32 (floats as bits)."""
    if body[-1] == "i32.wrap_i64":
        expected = i32(expected)  # the function returns the low 32 bits
    OPS.append((name, body, expected))


# ---- i32 ----
op("add_wrap", ["i32.const 2147483647", "i32.const 1", "i32.add"], i32(2**31))
op("sub_wrap", ["i32.const -2147483648", "i32.const 1", "i32.sub"], i32(2**31 - 1))
op("mul_wrap", ["i32.const 65536", "i32.const 65536", "i32.mul"], 0)
op("div_s", ["i32.const -7", "i32.const 2", "i32.div_s"], wdiv_s(-7, 2))
op("div_u", ["i32.const -1", "i32.const 16", "i32.div_u"], 0xffffffff // 16)
op("rem_s", ["i32.const -7", "i32.const 2", "i32.rem_s"], wrem_s(-7, 2))
op("rem_u", ["i32.const -1", "i32.const 16", "i32.rem_u"], 15)
op("and", ["i32.const -38656", "i32.const 65535", "i32.and"], -38656 & 65535)
op("or", ["i32.const -252645136", "i32.const 252645135", "i32.or"], -1)
op("xor", ["i32.const -252645136", "i32.const 252645135", "i32.xor"], -1)
op("shl31", ["i32.const 1", "i32.const 31", "i32.shl"], i32(2**31))
op("shl33", ["i32.const 1", "i32.const 33", "i32.shl"], 2)  # count is mod 32
op("shr_s", ["i32.const -16", "i32.const 2", "i32.shr_s"], -4)
op("shr_u", ["i32.const -16", "i32.const 28", "i32.shr_u"], 15)
op("rotl", ["i32.const -2147483647", "i32.const 1", "i32.rotl"], rotl32(-2147483647, 1))
op("rotr", ["i32.const 1", "i32.const 1", "i32.rotr"], rotr32(1, 1))
op("clz1", ["i32.const 1", "i32.clz"], 31)
op("clz0", ["i32.const 0", "i32.clz"], 32)
op("ctz", ["i32.const -2147483648", "i32.ctz"], 31)
op("ctz0", ["i32.const 0", "i32.ctz"], 32)
op("popcnt", ["i32.const -1", "i32.popcnt"], 32)
op("eqz", ["i32.const 0", "i32.eqz"], 1)
op("lt_s", ["i32.const -1", "i32.const 1", "i32.lt_s"], 1)
op("lt_u", ["i32.const -1", "i32.const 1", "i32.lt_u"], 0)
op("gt_u", ["i32.const -1", "i32.const 1", "i32.gt_u"], 1)
op("ge_s", ["i32.const -5", "i32.const -5", "i32.ge_s"], 1)
op("le_u", ["i32.const 1", "i32.const 1", "i32.le_u"], 1)
op("ne", ["i32.const 1", "i32.const 2", "i32.ne"], 1)
# ---- i64 (wrapped to i32 for the return) ----
op("i64add", ["i64.const 9223372036854775807", "i64.const 1", "i64.add", "i32.wrap_i64"], i32(-2**63))
op("i64mul", ["i64.const 4294967296", "i64.const 4294967296", "i64.mul", "i32.wrap_i64"], 0)
op("i64div_s", ["i64.const -9223372036854775808", "i64.const 7", "i64.div_s", "i32.wrap_i64"], i32(wdiv_s(-2**63, 7)))
op("i64div_u", ["i64.const -1", "i64.const 3", "i64.div_u", "i32.wrap_i64"], i32(u64(-1) // 3))
op("i64rem_s", ["i64.const -9", "i64.const 4", "i64.rem_s", "i32.wrap_i64"], -1)
op("extend_s", ["i32.const -5", "i64.extend_i32_s", "i32.wrap_i64"], -5)
op("extend_u", ["i32.const -1", "i64.extend_i32_u", "i32.wrap_i64"], -1)
op("i64clz", ["i64.const 1", "i64.clz", "i32.wrap_i64"], 63)
op("i64ctz0", ["i64.const 0", "i64.ctz", "i32.wrap_i64"], 64)
op("i64rotl", ["i64.const 1", "i64.const 63", "i64.rotl", "i32.wrap_i64"], i32(2**63))
op("i64shl64", ["i64.const 1", "i64.const 64", "i64.shl", "i32.wrap_i64"], 1)
op("i64shr_s", ["i64.const -8", "i64.const 2", "i64.shr_s", "i32.wrap_i64"], -2)
op("i64popcnt", ["i64.const -1", "i64.popcnt", "i32.wrap_i64"], 64)
op("i64lt_s", ["i64.const -1", "i64.const 1", "i64.lt_s"], 1)
op("i64eqz", ["i64.const 0", "i64.eqz"], 1)
op("i64bits", ["i64.const -1", "i64.const 0", "i64.add", "i32.wrap_i64"], -1)
# ---- control flow ----
op("select_t", ["i32.const 10", "i32.const 20", "i32.const 1", "select"], 10)
op("select_f", ["i32.const 10", "i32.const 20", "i32.const 0", "select"], 20)
# br_table: index 0 leaves the innermost block (100), 1 the next (200), else 300
op("br_table_0", ["block", "block", "block", "i32.const 0", "br_table 0 1 2", "end", "i32.const 100", "return", "end", "i32.const 200", "return", "end", "i32.const 300"], 100)
op("br_table_1", ["block", "block", "block", "i32.const 1", "br_table 0 1 2", "end", "i32.const 100", "return", "end", "i32.const 200", "return", "end", "i32.const 300"], 200)
op("br_table_d", ["block", "block", "block", "i32.const 9", "br_table 0 1 2", "end", "i32.const 100", "return", "end", "i32.const 200", "return", "end", "i32.const 300"], 300)
op("if_else", ["i32.const 1", "if i32", "i32.const 7", "else", "i32.const 9", "end"], 7)
op("if_else0", ["i32.const 0", "if i32", "i32.const 7", "else", "i32.const 9", "end"], 9)
# a void if with an else branch: false must run the else branch (wcc emits these)
op("if_void_else0", ["i32.const 1", "local.set 0", "i32.const 0", "if", "i32.const 7", "local.set 0", "else",
                     "i32.const 9", "local.set 0", "end", "local.get 0"], 9)
op("if_void_else1", ["i32.const 1", "local.set 0", "i32.const 1", "if", "i32.const 7", "local.set 0", "else",
                     "i32.const 9", "local.set 0", "end", "local.get 0"], 7)
op("block_result", ["block i32", "i32.const 6", "br 0", "end"], 6)
op("nested_br", ["block i32", "block", "i32.const 77", "br 1", "end", "i32.const 2", "end"], 77)
op("dead_code", ["i32.const 4", "return", "i32.const 9", "drop", "i32.const 0"], 4)
op("unreachable_skip", ["block", "i32.const 1", "br_if 0", "unreachable", "end", "i32.const 8"], 8)
op("sum_to_10", ["i32.const 0", "local.set 0", "i32.const 10", "local.set 1",
                 "block", "loop", "local.get 1", "i32.eqz", "br_if 1",
                 "local.get 0", "local.get 1", "i32.add", "local.set 0",
                 "local.get 1", "i32.const 1", "i32.sub", "local.set 1", "br 0", "end", "end", "local.get 0"], 55)
op("tee_local", ["i32.const 3", "local.tee 0", "i32.const 4", "i32.add", "local.get 0", "i32.add"], 10)
op("fact10", ["i32.const 10", "call 0"], math.factorial(10))
# ---- globals (0: mutable i32 = 7, 1: immutable f64 = 2.5) ----
op("global_get", ["global.get 0"], 7)
op("global_set", ["i32.const 41", "global.set 0", "global.get 0", "global.get 0", "i32.add"], 82)
op("global_f64", ["global.get 1", "f64.const 0.5", "f64.mul", "i64.reinterpret_f64", "i32.wrap_i64"], b64(1.25))
op("global_after_set", ["global.get 0"], 41)  # must run after global_set
# ---- memory ----
op("mem_size", ["memory.size"], 1)
op("store_load32", ["i32.const 100", "i32.const -559038737", "i32.store", "i32.const 100", "i32.load"], -559038737)
op("load8_u", ["i32.const 100", "i32.load8_u 0"], 0xef)
op("load8_s", ["i32.const 100", "i32.load8_s 0"], -17)
op("load16_s", ["i32.const 100", "i32.load16_s 1"], -16657)
op("load_offset", ["i32.const 96", "i32.load 2 4"], -559038737)
op("store8", ["i32.const 200", "i32.const 0x1234", "i32.store8 0", "i32.const 200", "i32.load8_u 0"], 0x34)
op("store16", ["i32.const 202", "i32.const 0x12345", "i32.store16 1", "i32.const 202", "i32.load16_u 1"], 0x2345)
op("store64", ["i32.const 208", "i64.const -1", "i64.store", "i32.const 208", "i32.load"], -1)
op("store32_64", ["i32.const 216", "i64.const 0x1_0000_0002", "i64.store32 2", "i32.const 216", "i64.load32_u 2", "i32.wrap_i64"], 2)
op("store32_s", ["i32.const 224", "i64.const -2", "i64.store32 2", "i32.const 224", "i64.load32_s 2", "i32.wrap_i64"], -2)
op("f32_store", ["i32.const 300", "f32.const 2.5", "f32.store", "i32.const 300", "f32.load", "i32.reinterpret_f32"], b32(2.5))
op("f64_store", ["i32.const 304", "f64.const -0.125", "f64.store", "i32.const 304", "f64.load", "i64.reinterpret_f64", "i32.wrap_i64"], b64(-0.125))
op("f32_load_offset", ["i32.const 296", "f32.load 2 4", "i32.reinterpret_f32"], b32(2.5))
# ---- f32 ----
op("f32_add", ["f32.const 2.5", "f32.const 0.25", "f32.add", "i32.reinterpret_f32"], b32(2.75))
op("f32_div", ["f32.const 1", "f32.const 3", "f32.div", "i32.reinterpret_f32"], b32(1.0 / 3.0))
op("f32_mul", ["f32.const -1.5", "f32.const 4", "f32.mul", "i32.reinterpret_f32"], b32(-6.0))
op("f32_sub", ["f32.const 1", "f32.const 0.1", "f32.sub", "i32.reinterpret_f32"], b32(1 - f32(0.1)))
op("f32_sqrt", ["f32.const 16", "f32.sqrt", "i32.reinterpret_f32"], b32(4.0))
op("f32_floor", ["f32.const 2.7", "f32.floor", "i32.reinterpret_f32"], b32(2.0))
op("f32_floor_neg", ["f32.const -2.7", "f32.floor", "i32.reinterpret_f32"], b32(-3.0))
op("f32_ceil", ["f32.const -2.7", "f32.ceil", "i32.reinterpret_f32"], b32(-2.0))
op("f32_trunc", ["f32.const -2.7", "f32.trunc", "i32.reinterpret_f32"], b32(-2.0))
op("f32_nearest", ["f32.const 2.5", "f32.nearest", "i32.reinterpret_f32"], b32(2.0))
op("f32_nearest_h", ["f32.const 3.5", "f32.nearest", "i32.reinterpret_f32"], b32(4.0))
op("f32_abs", ["f32.const -3.5", "f32.abs", "i32.reinterpret_f32"], b32(3.5))
op("f32_neg", ["f32.const 2", "f32.neg", "i32.reinterpret_f32"], b32(-2.0))
op("f32_min", ["f32.const 1", "f32.const 2", "f32.min", "i32.reinterpret_f32"], b32(1.0))
op("f32_min_negzero", ["f32.const -0.0", "f32.const 0.0", "f32.min", "i32.reinterpret_f32"], b32(-0.0))
op("f32_max_poszero", ["f32.const -0.0", "f32.const 0.0", "f32.max", "i32.reinterpret_f32"], b32(0.0))
op("f32_max", ["f32.const -1", "f32.const -2", "f32.max", "i32.reinterpret_f32"], b32(-1.0))
op("f32_copysign", ["f32.const 3", "f32.const -1", "f32.copysign", "i32.reinterpret_f32"], b32(-3.0))
op("f32_eq", ["f32.const 1", "f32.const 1", "f32.eq"], 1)
op("f32_lt", ["f32.const 1", "f32.const 2", "f32.lt"], 1)
op("f32_le", ["f32.const 2", "f32.const 2", "f32.le"], 1)
op("f32_gt", ["f32.const 2", "f32.const 2", "f32.gt"], 0)
op("f32_ge", ["f32.const 3", "f32.const 2", "f32.ge"], 1)
op("f32_ne_nan", ["f32.const nan", "f32.const nan", "f32.ne"], 1)
op("f32_eq_nan", ["f32.const nan", "f32.const nan", "f32.eq"], 0)
op("f32_lt_nan", ["f32.const nan", "f32.const 1", "f32.lt"], 0)
op("f32_le_nan", ["f32.const nan", "f32.const 1", "f32.le"], 0)
# ---- f64 ----
op("f64_add", ["f64.const 1e300", "f64.const 1e300", "f64.mul", "i64.reinterpret_f64", "i32.wrap_i64"], b64(INF))
op("f64_sqrt2", ["f64.const 2", "f64.sqrt", "i64.reinterpret_f64", "i32.wrap_i64"], b64(math.sqrt(2)))
op("f64_trunc", ["f64.const 3.99", "f64.trunc", "i64.reinterpret_f64", "i32.wrap_i64"], b64(3.0))
op("f64_floor", ["f64.const -0.5", "f64.floor", "i64.reinterpret_f64", "i32.wrap_i64"], b64(-1.0))
op("f64_div", ["f64.const 1", "f64.const 7", "f64.div", "i64.reinterpret_f64", "i32.wrap_i64"], b64(1 / 7))
op("f64_min", ["f64.const -0.0", "f64.const 0.0", "f64.min", "i64.reinterpret_f64", "i32.wrap_i64"], b64(-0.0))
op("f64_max", ["f64.const 5", "f64.const 2.5", "f64.max", "i64.reinterpret_f64", "i32.wrap_i64"], b64(5.0))
op("f64_copysign", ["f64.const 3", "f64.const -1", "f64.copysign", "i64.reinterpret_f64", "i32.wrap_i64"], b64(-3.0))
op("f64_lt", ["f64.const -1", "f64.const 1", "f64.lt"], 1)
op("f64_ne", ["f64.const 1", "f64.const 2", "f64.ne"], 1)
# ---- conversions ----
op("trunc_f32_s", ["f32.const 2.9", "i32.trunc_f32_s"], 2)
op("trunc_f32_s_neg", ["f32.const -2.9", "i32.trunc_f32_s"], -2)
op("trunc_f32_u", ["f32.const 4294967040", "i32.trunc_f32_u"], -256)  # 4294967040 as i32 bits
op("trunc_f64_s", ["f64.const -1.5", "i32.trunc_f64_s"], -1)
op("trunc_f64_i64", ["f64.const 1e18", "i64.trunc_f64_s", "i32.wrap_i64"], i32(10**18))
op("trunc_f64_u64", ["f64.const 1e19", "i64.trunc_f64_u", "i32.wrap_i64"], i32(10**19))
op("trunc_f32_i64", ["f32.const -5", "i64.trunc_f32_s", "i32.wrap_i64"], -5)
op("conv_i32_s", ["i32.const -5", "f32.convert_i32_s", "i32.reinterpret_f32"], b32(-5.0))
op("conv_i32_u", ["i32.const -1", "f32.convert_i32_u", "i32.reinterpret_f32"], b32(4294967295.0))
op("conv_i64_s", ["i64.const -5", "f64.convert_i64_s", "i64.reinterpret_f64", "i32.wrap_i64"], b64(-5.0))
op("conv_i64_u", ["i64.const -1", "f64.convert_i64_u", "i64.reinterpret_f64", "i32.wrap_i64"], b64(18446744073709551615.0))
op("conv_i64_u_f32", ["i64.const -1", "f32.convert_i64_u", "i32.reinterpret_f32"], b32(18446744073709551615.0))
op("conv_u64_odd", ["i64.const 9007199254740993", "f64.convert_i64_u", "i64.reinterpret_f64", "i32.wrap_i64"], b64(9007199254740993.0))
op("promote", ["f32.const 0.1", "f64.promote_f32", "i64.reinterpret_f64", "i32.wrap_i64"], b64(f32(0.1)))
op("demote", ["f64.const 0.1", "f32.demote_f64", "i32.reinterpret_f32"], b32(f32(0.1)))
op("reinterpret_f32", ["f32.const -0.0", "i32.reinterpret_f32"], -2147483648)
op("reinterpret_i32", ["i32.const 0x3f800000", "f32.reinterpret_i32", "i32.reinterpret_f32"], b32(1.0))
op("reinterpret_f64", ["f64.const 1.5", "i64.reinterpret_f64", "i32.wrap_i64"], i32(b64(1.5)))
op("reinterpret_i64", ["i64.const 0x4000000000000000", "f64.reinterpret_i64", "i64.reinterpret_f64", "i32.wrap_i64"], i32(b64(2.0)))


# ---- rounding edge cases (SSE2 code: halves, -0.0, 2^23/2^52, infinities) ----
def _round_ref(kind, x, lim):
    if math.isinf(x) or abs(x) >= lim:
        return x
    r = {"floor": math.floor, "ceil": math.ceil, "trunc": math.trunc,
         "nearest": lambda v: round(v)}[kind](x)  # round(): ties to even
    return math.copysign(float(r), x) if r == 0 else float(r)


_RVALS = [0.0, -0.0, 0.3, -0.3, 0.5, -0.5, 1.5, -1.5, 2.5, -2.5, 2.7, -2.7, 1.0, -1.0,
          4503599627370495.5, -4503599627370495.5, 8388607.5, -8388607.5, 8388609.0,
          1e300, -1e300, float("inf"), float("-inf"), 123456789.75, -0.75]
for _k in ("floor", "ceil", "trunc", "nearest"):
    for _i, _v in enumerate(_RVALS):
        _x32 = None if (not math.isinf(_v) and abs(_v) > 3.4e38) else f32(_v)
        if _x32 is not None:
            op(f"r32_{_k}_{_i}", [f"f32.const {_x32!r}", f"f32.{_k}", "i32.reinterpret_f32"],
               b32(_round_ref(_k, _x32, 2.0**23)))
        _r = _round_ref(_k, _v, 2.0**52)
        op(f"r64_{_k}_{_i}_lo", [f"f64.const {_v!r}", f"f64.{_k}", "i64.reinterpret_f64", "i32.wrap_i64"], b64(_r))
        op(f"r64_{_k}_{_i}_hi", [f"f64.const {_v!r}", f"f64.{_k}", "i64.reinterpret_f64",
                                 "i64.const 32", "i64.shr_u", "i32.wrap_i64"], b64(_r) >> 32)
for _i, _v in enumerate([0, 1, 0x80000000, 0x5555, 0x7fffffff, 0xf0f0f0f0, -1]):
    op(f"pop32_{_i}", [f"i32.const {i32(_v)}", "i32.popcnt"], popcnt(_v % 2**32))
for _i, _v in enumerate([0, 1, 2**63, 2**62 + 1, 0x00ff00ff00ff00ff, 2**64 - 2, 0x123456789abcdef0]):
    op(f"pop64_{_i}", [f"i64.const {i64(_v)}", "i64.popcnt", "i32.wrap_i64"], popcnt(_v))


def ops_module():
    m = Module()
    m.memory = (1, 16)
    m.globals.append((I32, True, b"\x41" + sleb(7) + b"\x0b"))
    m.globals.append((F64, False, b"\x44" + struct.pack("<d", 2.5) + b"\x0b"))
    # func 0: fact(n) = n * fact(n - 1), recursive (direct calls)
    m.func([I32], [], ["local.get 0", "i32.const 2", "i32.lt_s", "if i32", "i32.const 1", "else",
                       "local.get 0", "local.get 0", "i32.const 1", "i32.sub", "call 0", "i32.mul", "end"], result=I32)
    for name, body, expected in OPS:
        m.func([], [I32, I32] if name == "sum_to_10" else [I32] if name in ("tee_local", "if_void_else0", "if_void_else1") else [], body, result=I32, export=name)
    return m.encode()


MODULES["ops"] = ops_module


def write_expected():
    """tests/isolator/ops_expected.inc: name -> expected result (i32 or i64 bits)."""
    path = os.path.join(OUT_DIR, "..", "ops_expected.inc")
    with open(path, "w") as f:
        f.write("/* Generated by tools/isolator/wasmgen.py: expected results of ops.wasm. Do not edit. */\n")
        f.write("struct ops_case { const char *name; long long expected; };\n")
        f.write("static const struct ops_case ops_cases[] = {\n")
        for name, body, expected in OPS:
            lit = "(-9223372036854775807ll - 1)" if expected == -2**63 else f"{expected}ll"
            f.write(f'    {{ "{name}", {lit} }},\n')
        f.write("};\n")


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
