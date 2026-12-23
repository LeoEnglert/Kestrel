#!/usr/bin/env python3
"""kestrel-cc rewriter, proof of concept (KST-88, ADR-0009 decision 2).

Rewrites the AT&T assembly that gcc emits for x86-64 with
  -fPIE -mno-red-zone -ffixed-r11 -ffixed-r14 -ffixed-r15 -fcf-protection=none
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-jump-tables
  -mstringop-strategy=libcall
into code the Kestrel verifier accepts (docs/spec/isolation-abi.md):
  * memory operands other than [rsp+d] and [rip+d] become M2:
      lea d(base,index,s), %r11d ; op ..., (%r15,%r11)     (one bundle)
    (windows are 4 GiB aligned: the low 32 bits of an address are its window
    offset, so 64-bit pointers and 32-bit offsets both work);
  * writes of rsp become P-SP (32-bit op on esp, then add %r15, %rsp);
  * ret becomes pop %r11 + P-IB jmp; indirect calls/jumps go through r11 + P-IB;
  * direct calls end at a bundle boundary (returns are masked to bundles);
  * a fuel check at every function entry and at every backward branch target,
    each with an out-of-line yield stub after the function;
  * calls of __kimp_NAME become runtime calls through the slot table.
The output is assembled by clang's integrated assembler (.bundle_lock align_to_end).
Usage: krewrite.py IN.s OUT.s
"""
import base64
import re
import sys
import os

# kcc with KCC_GNU: GNU as assembles the output (labels inside the groups they name)
GNU_AS = bool(os.environ.get("KCC_GNU"))

R64 = {'rax': 'eax', 'rbx': 'ebx', 'rcx': 'ecx', 'rdx': 'edx', 'rsi': 'esi', 'rdi': 'edi', 'rbp': 'ebp',
       'rsp': 'esp', **{f'r{i}': f'r{i}d' for i in range(8, 16)}}
R32TO64 = {v: k for k, v in R64.items()}
MEM = re.compile(r'(?:(%\w+):)?([^,()\s]*)\((%\w+)?(?:,(%\w+)(?:,(\d))?)?\)')


# ---- labels where the flags are live
# A backward branch target gets a fuel check (sub qword [r14] ; js), which
# changes the flags. gcc sometimes branches to a label whose code still reads
# the flags of the compare before the branch (jne .L5 ... .L5: ja .L9). Such a
# label gets a stub at the end of its function: the flag-reading instructions
# after the label, copied, then a jump to where the flags are dead (a fuel
# check is harmless there). Backward branches to the label go to the stub
# (a forward branch: no fuel check), so the label itself needs none.
FLAG_READ = re.compile(r'^(j(?!mp)[a-z]+|set[a-z]+|cmov[a-z]+|adc[bwlq]?|sbb[bwlq]?|rc[lr][bwlq]?|pushf[qw]?|lahf|cmc|salc)$')
FLAG_WRITE = re.compile(r'^(add|sub|cmp|test|and|or|xor|neg|imul|mul|div|idiv|bsf|bsr|popcnt|lzcnt|tzcnt|bt|bts|btr|btc'
                        r'|xadd|cmpxchg|sahf|popf)[bwlq]?$|^(u?comis[sd]|ptest|call[q]?)$')
INSN_LABEL = re.compile(r'^([\w.$]+):$')
BRANCH = re.compile(r'^(j[a-z]+)\s+([\w.$]+)$')


def _mnemonic(s):
    parts = s.split()
    if parts and parts[0] in ('lock', 'rep', 'repz', 'repe', 'repnz', 'repne', 'notrack') and len(parts) > 1:
        return parts[1]
    return parts[0] if parts else ''


def _flags_of(s):
    """'r' reads the flags first, 'w' writes all of them, '' neither (moves, lea, SSE, ...)."""
    mn = _mnemonic(s)
    if FLAG_READ.match(mn):
        return 'r'
    m = re.match(r'^(sal|shl|sar|shr|rol|ror)[bwlq]?$', mn)
    if m:  # a shift by an immediate count != 0 writes them; by %cl maybe not
        imm = re.match(r'^\S+\s+\$(\d+)', s)
        return 'w' if imm and int(imm.group(1)) & 63 else ''
    if FLAG_WRITE.match(mn):
        return 'w'
    return ''


def _prefix(lines, pos, lab):
    """The instructions after lab up to the first one that writes the flags,
    and that one's index (None when the copy ends with a jmp/ret), or None
    when nothing there reads the flags (the label needs no stub)."""
    prefix, reader, i = [], False, pos[lab] + 1
    end = None
    while i < len(lines):
        s = lines[i].strip()
        if not s or s.startswith('#') or s.startswith('.'):
            if s.startswith('.size'):
                break
            i += 1
            continue
        if INSN_LABEL.match(s):
            i += 1
            continue
        f = _flags_of(s)
        if f == 'w':
            end = i
            break
        prefix.append(s)
        reader |= f == 'r'
        if _mnemonic(s) in ('jmp', 'jmpq', 'ret', 'retq', 'ud2'):
            break  # the copy ends with the same unconditional transfer
        i += 1
    if not reader:
        return None
    if _mnemonic(prefix[-1]) not in ('jmp', 'jmpq', 'ret', 'retq', 'ud2') and end is None:
        raise SystemExit(f'krewrite: flags live at {lab} up to the end of the function')
    return prefix, end


def fix_flag_labels(lines):
    """Stubs at the end of each function for the labels whose flags are live
    (see above). A stub is a copy, so its own branches go backward: one to a
    label whose flags are dead keeps its target (a fuel check there is
    harmless); one to a label whose flags are live goes to a new stub of that
    label placed after it (forward), so stubs never branch backward to each
    other. A label already on the chain of stubs that led here can only be
    reached again with the same flags (stubs write none), so that path never
    ends: it goes to an endless loop with a fuel check instead."""
    lines = list(lines)
    pos = {}
    for i, l in enumerate(lines):
        m = INSN_LABEL.match(l.strip())
        if m:
            pos[m.group(1)] = i
    live = {}  # label -> (prefix, end) or None

    def live_at(lab):
        if lab not in live:
            live[lab] = _prefix(lines, pos, lab) if lab in pos else None
        return live[lab]

    def fn_end(i):
        while i < len(lines) and not lines[i].strip().startswith('.size'):
            i += 1
        return i

    inserts = {}  # index -> lines inserted before it
    after = {}    # label -> the label where its flags are dead
    n = [0]
    total = [0]
    roots = {}    # label -> its stub for the function's own backward branches

    def new_label(kind):
        n[0] += 1
        return f'.Lk{kind}{n[0]}'

    def build(lab, chain, name, out, hang):
        """out: the stub of lab (named name) and the stubs it needs, in order."""
        todo = [(lab, chain, name)]
        while todo:
            lab, chain, name = todo.pop(0)
            total[0] += 1
            if total[0] > 20000:
                raise SystemExit('krewrite: too many flag stubs')
            prefix, end = live_at(lab)
            body = [f'{name}:']
            for p in prefix:
                m = BRANCH.match(p)
                if m and m.group(2) in pos and live_at(m.group(2)):
                    t = m.group(2)
                    if t in chain:
                        if not hang:
                            hang.append(new_label('l'))
                        target = hang[0]
                    else:
                        target = new_label('f')
                        todo.append((t, chain + (t,), target))
                    p = f'{m.group(1)} {target}'
                body.append('\t' + p)
            if end is not None:
                if lab not in after:
                    after[lab] = new_label('g')
                    inserts.setdefault(end, []).append(f'{after[lab]}:')
                body.append(f'\tjmp {after[lab]}')
            out += body

    stubs_at = {}  # function end index -> stub lines
    hangs = {}     # function end index -> [hang label]
    for i, l in enumerate(lines):
        m = BRANCH.match(l.strip())
        if not m or m.group(2) not in pos or pos[m.group(2)] > i:
            continue
        lab = m.group(2)
        if not live_at(lab):
            continue
        e = fn_end(pos[lab])
        if lab not in roots:
            roots[lab] = new_label('f')
            build(lab, (lab,), roots[lab], stubs_at.setdefault(e, []), hangs.setdefault(e, []))
        lines[i] = l.replace(m.group(0), f'{m.group(1)} {roots[lab]}')
    for e, h in hangs.items():
        if h:
            stubs_at.setdefault(e, []).extend([f'{h[0]}:', f'\tjmp {h[0]}'])
    for e, add in stubs_at.items():
        inserts.setdefault(e, []).extend(add)
    for idx in sorted(inserts, reverse=True):
        lines[idx:idx] = inserts[idx]
    return lines


def import_slot(sym):
    """__kimp_MODULE__NAME (the SDK's K_IMPORT) or wasi-libc's
    __imported_wasi_snapshot_preview1_NAME -> the slot symbol __kslot_MODULE__NAME."""
    if sym.startswith('__kimp_'):
        return '__kslot_' + sym[len('__kimp_'):]
    p = '__imported_wasi_snapshot_preview1_'
    if sym.startswith(p):
        return '__kslot_wasi_snapshot_preview1__' + sym[len(p):]
    if sym == '__imported_wasi_thread_spawn':  # wasi.thread-spawn ('-' is matched as '_')
        return '__kslot_wasi__thread_spawn'
    return None


def split_ops(s):
    ops, depth, cur = [], 0, ''
    for ch in s:
        if ch == ',' and depth == 0:
            ops.append(cur.strip()); cur = ''
            continue
        depth += ch == '('
        depth -= ch == ')'
        cur += ch
    if cur.strip():
        ops.append(cur.strip())
    return ops


class Rewriter:
    def __init__(self):
        self.weak = set()
        self.out = []
        self.stubs = []      # yield stubs of the current function
        self.n = 0
        self.labels_seen = set()
        self.backward = set()

    def label(self):
        self.n += 1
        return self.n

    def emit(self, *lines):
        self.out.extend('\t' + l if not l.endswith(':') else l for l in lines)

    def locked(self, lines, end=False):
        self.out.append('\t.bundle_lock align_to_end' if end else '\t.bundle_lock')
        self.emit(*lines)
        self.out.append('\t.bundle_unlock')

    def fuel(self, prefix_lines=(), body=(), end=False, head_label=None):
        """A fuel check (with optional pattern body in the same bundle) and its stub."""
        n = self.label()
        lines = list(prefix_lines)
        lines += [f'.Lkh{n}:', 'subq $1, (%r14)', f'js .Lky{n}']
        lines += list(body)
        self.locked(lines, end)
        self.stubs.append(n)
        return n

    def flush_stubs(self):
        for n in self.stubs:
            if GNU_AS:  # gas pads after a label that comes before .bundle_lock: the js must reach the call
                self.locked([f'.Lky{n}:', 'call *8(%r14)'], end=True)
            else:
                self.out.append(f'.Lky{n}:')
                self.locked(['call *8(%r14)'], end=True)
            self.emit(f'jmp .Lkh{n}')
        self.stubs = []

    def pib(self, reg, kind):
        self.fuel(body=[f'andl $-32, %{R64[reg]}', f'addq %r15, %{reg}', f'{kind} *%{reg}'], end=(kind == 'call'))

    # ---- memory operands
    def mem_rewrite(self, ops):
        """Returns (pre_lines, ops) with a non-stack, non-rip memory operand as M2."""
        for i, op in enumerate(ops):
            fs = re.fullmatch(r'(\*?)%fs:([^()]+)', op)
            if fs:
                op = f'{fs.group(1)}%fs:{fs.group(2)}()'
            elif re.fullmatch(r'\*?-?[\w.]+(?:[+-][\w.]+)*', op) and not op.lstrip('*').startswith('%'):
                op = op + '()'  # an absolute address (no base register)
            m = MEM.fullmatch(op.lstrip('*'))
            if not m:
                continue
            seg, disp, base, index, scale = m.groups()
            if seg and seg != '%fs':
                raise SystemExit(f'krewrite: segment override not supported: {op}')
            # x32 addresses with 32-bit registers: the 64-bit names give the
            # same low 32 bits, and the lea below truncates to them
            base = '%' + R32TO64.get(base[1:], base[1:]) if base else base
            index = '%' + R32TO64.get(index[1:], index[1:]) if index else index
            if seg:  # TLS: the thread pointer (a window offset) is at [r14+32] (spec §6)
                star = '*' if op.startswith('*') else ''
                ops = list(ops)
                ops[i] = star + '(%r15,%r11)'
                pre = ['movq 32(%r14), %r11']
                if base:
                    pre.append(f'addq {base}, %r11')
                pre.append(f"leal {disp or 0}(%r11{',' + index if index else ''}{',' + scale if scale else ''}), %r11d")
                return pre, ops
            if base == '%r14' and not index and disp == '32':  # the thread pointer (spec §6, form T)
                return [], ops
            if base == '%rip' or (base == '%rsp' and not index):
                ops = list(ops)
                ops[i] = op.replace('%esp', '%rsp')
                return [], ops
            addr = f"{disp}({base or ''}{',' + index if index else ''}{',' + scale if scale else ''})"
            if not base and not index:
                addr = disp
            star = '*' if op.startswith('*') else ''
            ops = list(ops)
            ops[i] = star + '(%r15,%r11)'
            return [f'leal {addr}, %r11d'], ops
        return [], ops

    def bit_mem(self, lock, mn, ops):
        """bt/bts/btr/btc REG, MEM: a register bit offset reaches +-256 MB past
        the operand (the verifier allows these only on registers). The offset
        is split: its dword/qword part moves the address, its low bits stay
        the bit number, then the plain access is checked like any other."""
        reg = ops[0][1:]
        r64 = R32TO64.get(reg) or (reg if reg in R64 else None)
        w16 = {'ax': 'rax', 'bx': 'rbx', 'cx': 'rcx', 'dx': 'rdx', 'si': 'rsi', 'di': 'rdi', 'bp': 'rbp'}
        if not r64:
            r64 = w16.get(reg) or (reg[:-1] if re.fullmatch(r'r\d+w', reg) else None)
        if not r64 or r64 in ('rsp', 'r11', 'r14', 'r15'):
            raise SystemExit(f'krewrite: cannot rewrite {mn} {", ".join(ops)}')
        if reg == r64:
            sz, shift, scale, mask, ext = 'q', 6, 8, 63, None
        elif reg == R64.get(r64):
            sz, shift, scale, mask, ext = 'l', 5, 4, 31, f'movslq %{reg}, %{r64}'
        else:
            sz, shift, scale, mask, ext = 'w', 4, 2, 15, f'movswq %{reg}, %{r64}'
        pre, nops = self.mem_rewrite([ops[1]])
        if pre:  # the operand's address (before the register changes)
            self.locked(pre)
        else:  # a stack operand: its window offset
            self.emit(f'leal {ops[1].replace("%esp", "%rsp")}, %r11d')
        self.emit(f'pushq %{r64}')
        if ext:
            self.emit(ext)
        self.emit(f'sarq ${shift}, %{r64}', f'leal (%r11,%{r64},{scale}), %r11d', f'movq (%rsp), %{r64}')
        base = mn if mn[-1] in 'wlq' else mn + sz
        # pattern BT (spec §4.2): mask, ZEXT32 of the index, access in one bundle
        self.locked([f'and{sz} ${mask}, %{reg}', 'movl %r11d, %r11d', f'{lock}{base} %{reg}, (%r15,%r11)'])
        self.emit(f'popq %{r64}')

    def insn(self, line):
        s = line.strip()
        parts = s.split(None, 1)
        mn = parts[0]
        rest = parts[1] if len(parts) > 1 else ''
        if mn in ('rep', 'repz') and rest.strip() == 'ret':
            mn, rest = 'ret', ''
        if mn in ('rep', 'repz') and rest.split()[0].startswith(('bsf', 'bsr')):
            s = rest.strip()
            mn, rest = (rest.split(None, 1) + [''])[:2]
        if mn in ('rep', 'repz', 'repnz', 'repe', 'repne') or mn.startswith(('movs', 'stos', 'cmps', 'scas', 'lods')) and not rest:
            raise SystemExit(f'krewrite: string instruction not supported: {s}')
        ops = split_ops(rest)

        if mn in ('ret', 'retq'):
            self.emit('popq %r11')
            self.pib('r11', 'jmp')
            return
        if mn == 'leave' or mn == 'leaveq':
            self.locked(['movl %ebp, %esp', 'addq %r15, %rsp'])
            self.emit('popq %rbp')
            return
        if mn in ('call', 'callq', 'jmp', 'jmpq'):
            kind = 'call' if mn.startswith('call') else 'jmp'
            tgt = ops[0]
            m = re.fullmatch(r'\*([\w.$]+)@GOTPCREL\(%rip\)', tgt)
            if m:  # -fno-plt: a direct call through the GOT
                tgt = m.group(1)
            if tgt.startswith('*'):
                if tgt[1:].startswith('%'):
                    self.emit(f'movq {tgt[1:]}, %r11')
                else:
                    pre, nops = self.mem_rewrite(['*' + tgt[1:]])
                    src = nops[0][1:]
                    if pre:
                        self.locked(pre + [f'movq {src}, %r11'])
                    else:
                        self.emit(f'movq {src}, %r11')
                self.pib('r11', kind)
                return
            tgt = tgt.replace('@PLT', '')
            slot = import_slot(tgt)
            if slot:  # a runtime import: through the slot table (the linker step numbers them)
                self.locked([f'call *{slot}(%r15)'], end=True)
                if kind == 'jmp':  # tail call of an import: return to our caller afterwards
                    self.emit('popq %r11')
                    self.pib('r11', 'jmp')
                return
            if tgt in self.weak:  # `if (f) f()`: f may be 0, so not a direct branch
                self.emit(f'movl ${tgt}, %r11d')
                self.pib('r11', kind)
                return
            if kind == 'call':
                self.locked([f'call {tgt}'], end=True)
            else:
                self.emit(f'jmp {tgt}')
            return
        if mn.startswith('j'):
            self.emit(s)
            return
        # writes of rsp: P-SP
        if ops and ops[-1] in ('%rsp', '%esp') and mn not in ('push', 'pushq', 'pop', 'popq', 'cmpq', 'cmp', 'testq'):
            base = mn[:-1] if mn.endswith('q') else mn
            if base not in ('sub', 'add', 'and', 'mov', 'lea', 'or'):
                raise SystemExit(f'krewrite: unsupported write of rsp: {s}')
            src = ops[0]
            if src.startswith('%'):
                src = '%' + R64.get(src[1:], src[1:])
                if src == '%rsp':
                    raise SystemExit(f'krewrite: {s}')
            pre, sops = self.mem_rewrite([src]) if base != 'lea' else ([], [src])
            self.locked(pre + [f'{base}l {sops[0]}, %esp', 'addq %r15, %rsp'])
            return
        # the stack pointer holds a whole address (window base + offset), but gcc
        # takes x32 pointers as zero-extended 32-bit values (it packs a pointer
        # and a length into one register: std::span by value). A stack address
        # taken into a register is therefore its 32-bit window offset.
        # (not into r11: gcc's stack probes compare it with the whole rsp)
        if len(ops) == 2 and ops[1].startswith('%') and ops[1][1:] in R64 and ops[1] not in ('%rsp', '%r11'):
            m = MEM.fullmatch(ops[0]) if mn == 'leaq' else None
            # same for code and data: rip holds window base + offset
            if m and (m.group(3) in ('%rsp', '%esp') and not m.group(1) or m.group(3) == '%rip'):
                self.emit(f'leal {ops[0].replace("%esp", "%rsp")}, %{R64[ops[1][1:]]}')
                return
            if mn == 'movq' and ops[0] == '%rsp':
                self.emit(f'movl %esp, %{R64[ops[1][1:]]}')
                return
        if mn.startswith('lea') or mn.startswith('nop'):
            self.emit(s)
            return
        lock = ''
        if mn == 'lock' and ops:
            lock = 'lock '
            mn2, rest2 = (rest.split(None, 1) + [''])[:2]
            m = re.fullmatch(r'bt[src]?[wlq]?', mn2)
            if m:
                mn, ops = mn2, split_ops(rest2)
        if re.fullmatch(r'bt[src]?[wlq]?', mn) and len(ops) == 2 and ops[0].startswith('%') and not ops[1].startswith('%'):
            self.bit_mem(lock, mn, ops)
            return
        pre, nops = self.mem_rewrite(ops)
        if pre:
            # %ah..%dh cannot be encoded together with r15 (REX): swap with the low byte
            high = [h for h in ('%ah', '%bh', '%ch', '%dh') if any(h in o for o in nops)]
            if high:
                h = high[0]
                lo = '%' + h[1] + 'l'
                if len(high) > 1 or any(lo in o for o in nops):
                    raise SystemExit(f'krewrite: cannot rewrite {s}')
                nops = [o.replace(h, lo) for o in nops]
                self.emit(f'xchgb {h}, {lo}')
                self.locked(pre + [f'{mn} {", ".join(nops)}'])
                self.emit(f'xchgb {h}, {lo}')
                return
            self.locked(pre + [f'{mn} {", ".join(nops)}'])
        elif nops != ops:  # e.g. (%esp) -> (%rsp): no address-size prefix
            self.emit(f'{mn} {", ".join(nops)}')
        else:
            self.emit(s)

    def run(self, lines):
        lines = fix_flag_labels(lines)
        # pass 1: backward branch targets (label defined before the branch, or
        # in another section: gcc writes a function's cold part, .text.unlikely,
        # between pieces of the hot one, and it is placed after all of them)
        label_section, section = {}, '.text'
        for l in lines:
            s = l.strip()
            m = re.match(r'^\.(text|data|bss|section\s+([\w.]+))', s)
            if m:
                section = '.text' if m.group(1) == 'text' else (m.group(2) or '.' + m.group(1))
                continue
            m = re.match(r'^([\w.$]+):', s)
            if m:
                label_section[m.group(1)] = section
        seen, section = set(), '.text'
        for l in lines:
            s = l.strip()
            m = re.match(r'^\.(text|data|bss|section\s+([\w.]+))', s)
            if m:
                section = '.text' if m.group(1) == 'text' else (m.group(2) or '.' + m.group(1))
                continue
            m = re.match(r'^([\w.$]+):', s)
            if m:
                seen.add(m.group(1))
                continue
            m = re.match(r'^j\w*\s+([\w.$]+)$', s)
            if m and (m.group(1) in seen or label_section.get(m.group(1), section) != section):
                self.backward.add(m.group(1))
        self.weak = set()
        defined = set()
        for l in lines:
            m = re.match(r'^\s*\.weak\s+([\w.$]+)', l)
            if m:
                self.weak.add(m.group(1))
            m = re.match(r'^([\w.$]+):', l.strip())
            if m:
                defined.add(m.group(1))
        self.weak -= defined  # weak references: may be undefined (address 0)
        functions = set()
        for l in lines:
            m = re.match(r'^\s*\.type\s+([\w.$]+),\s*@function', l)
            if m:
                functions.add(m.group(1))
        # labels in code whose address is taken (computed goto: &&label in a
        # table, goto *p): an indirect jump is masked to its 32-byte bundle,
        # so such a label must start one, or the jump lands before it
        text_labels, section = set(), '.text'
        for l in lines:
            s = l.strip()
            m = re.match(r'^\.(text|data|bss|section\s+([\w.]+))', s)
            if m:
                section = '.text' if m.group(1) == 'text' else (m.group(2) or '.' + m.group(1))
                continue
            m = re.match(r'^([\w.$]+):$', s)
            if m and section.startswith('.text'):
                text_labels.add(m.group(1))
        taken = set()
        for l in lines:
            s = l.strip()
            if not s or s.startswith('#') or re.match(r'^[\w.$]+:$', s) or BRANCH.match(s):
                continue
            for ref in re.findall(r'(?<![\w.$])(\.L\w+)', s):
                if ref in text_labels:
                    taken.add(ref)
        self.out.append('\t.bundle_align_mode 5')
        for l in lines:
            s = l.strip()
            if not s or s.startswith('#'):
                continue
            m = re.match(r'^([\w.$]+):$', s)
            if m:
                name = m.group(1)
                if name in taken and name not in functions:
                    self.out.append('\t.p2align 5')
                if name in functions:
                    self.out.append('\t.p2align 5')
                    self.fuel(prefix_lines=[f'{name}:'])
                elif name in self.backward:
                    n = self.label()
                    self.locked([f'{name}:', 'subq $1, (%r14)', f'js .Lky{n}'])
                    self.out.append(f'.Lkh{n} = {name}')
                    self.stubs.append(n)
                else:
                    self.out.append(l)
                continue
            if s.startswith('.'):
                if s.startswith(('.cfi', '.ident')):
                    continue
                if s.startswith('.base64'):  # gcc 15; clang's assembler wants bytes
                    data = base64.b64decode(s.split('"')[1])
                    for i in range(0, len(data), 32):
                        self.out.append('\t.byte ' + ','.join(str(x) for x in data[i:i + 32]))
                    continue
                if s.startswith('.size') and self.stubs:
                    self.flush_stubs()
                if re.match(r'^\.p2align\s+[0-9]', s) and int(s.split()[1].split(',')[0]) > 5:
                    continue
                self.out.append(l)
                continue
            self.insn(s)
        self.flush_stubs()
        return '\n'.join(self.out) + '\n'


def main():
    src, dst = sys.argv[1], sys.argv[2]
    with open(src) as f:
        lines = f.read().split('\n')
    text = Rewriter().run(lines)
    with open(dst, 'w') as f:
        f.write(text)


if __name__ == '__main__':
    main()
