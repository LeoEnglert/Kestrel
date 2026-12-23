#!/usr/bin/env python3
"""glgen.py GL_XML: Kestrel's GPU API from the Khronos registry (KST-230).

Programs never reach the GPU: the SDK's libkgl encodes every OpenGL ES 3.0
call into a command record, the runtime hands the records to the program's
own GPU helper (kgpu, ports/gpu), which checks them and calls Mesa.

Writes
  sdk/gl/kgl_ops.h      operation numbers (both sides)
  sdk/gl/kgl_gen.inc    the encoder: one GL function each (libkgl)
  ports/gpu/kgpu_gen.inc the decoder: one switch case each (kgpu)

Record: u64 header (op | words << 32, words counting the header), then one
u64 slot per parameter:
  scalar            the value (float: its bits in the low half; GLsync: a
                    handle kgpu hands out)
  input pointer     kind << 32 | bytes; kind 0 NULL, 1 data (the bytes follow,
                    padded to 8), 2 offset (into a bound buffer: next slot)
  output pointer    capacity in bytes; kgpu answers with the data
A call with a result or output pointers is synchronous: kgpu answers with
the return value (u64), then for each output: u64 bytes, data padded to 8.
Functions in SPECIAL are written by hand on both sides (sdk/gl/kgl.c,
ports/gpu/kgpu.c): pixel transfers, client-side index arrays, buffer
mapping, string arrays, strings returned.
"""
import os
import re
import sys
import xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SPECIAL = {
    'glGetString', 'glGetStringi', 'glMapBufferRange', 'glUnmapBuffer', 'glFlushMappedBufferRange',
    'glGetBufferPointerv', 'glGetVertexAttribPointerv', 'glShaderSource', 'glTransformFeedbackVaryings',
    'glGetUniformIndices', 'glVertexAttribPointer', 'glVertexAttribIPointer', 'glDrawElements',
    'glDrawRangeElements', 'glDrawElementsInstanced', 'glTexImage2D', 'glTexSubImage2D', 'glTexImage3D',
    'glTexSubImage3D', 'glCompressedTexImage2D', 'glCompressedTexSubImage2D', 'glCompressedTexImage3D',
    'glCompressedTexSubImage3D', 'glReadPixels', 'glGetUniformfv', 'glGetUniformiv', 'glGetUniformuiv',
    'glGetActiveUniformBlockiv', 'glFenceSync', 'glDeleteSync', 'glIsSync', 'glClientWaitSync', 'glWaitSync',
    'glGetSynciv', 'glShaderBinary', 'glGetProgramBinary', 'glProgramBinary',
}
# the encoder keeps some state (bound buffers, pixel storage): it sees these first
HOOKS = {'glBindBuffer', 'glBindVertexArray', 'glPixelStorei', 'glDeleteBuffers', 'glDeleteVertexArrays',
         'glBindBufferBase', 'glBindBufferRange'}
# element counts named by another parameter
COUNT_PARAMS = {'count', 'n', 'bufSize', 'maxCount', 'numAttachments', 'size', 'imageSize', 'length',
                'uniformCount'}
SIZEOF = {'GLvoid': 1, 'void': 1, 'GLchar': 1, 'GLubyte': 1, 'GLboolean': 1, 'GLbyte': 1, 'GLshort': 2,
          'GLushort': 2, 'GLint': 4, 'GLuint': 4, 'GLenum': 4, 'GLfloat': 4, 'GLsizei': 4, 'GLbitfield': 4,
          'GLint64': 8, 'GLuint64': 8, 'GLfixed': 4, 'GLintptr': 4, 'GLsizeiptr': 4}


def text(e):
    return ''.join(e.itertext()).strip()


class Param:
    def __init__(self, p):
        self.name = p.find('name').text
        self.decl = text(p)
        self.ctype = self.decl[:len(self.decl) - len(self.name)].strip()
        pt = p.find('ptype')
        self.base = pt.text if pt is not None else 'void'
        self.ptr = self.ctype.count('*')
        self.const = 'const' in self.ctype
        self.len = p.get('len')

    def elsize(self):
        return SIZEOF.get(self.base, 1)


def length_expr(p, params):
    """C expression: the bytes behind pointer p (encoder and decoder alike)."""
    ln = p.len
    names = {q.name for q in params}
    if ln is None:  # a string: its length is known from the data
        return None
    if re.fullmatch(r'\d+', ln):
        return f'{int(ln) * p.elsize()}'
    if ln in COUNT_PARAMS and ln in names:
        return f'(size_t)(unsigned)({ln}) * {p.elsize()}'
    m = re.fullmatch(r'(\w+)\*(\d+)', ln)
    if m and m.group(1) in names:
        return f'(size_t)(unsigned)({m.group(1)}) * {int(m.group(2)) * p.elsize()}'
    m = re.fullmatch(r'COMPSIZE\((\w+)\)', ln)
    if m and m.group(1) == 'pname':
        return f'kgl_pname_count(pname) * {p.elsize()}'
    if m and m.group(1) == 'buffer':
        return f'kgl_clearbuffer_count(buffer) * {p.elsize()}'
    if m and m.group(1) == 'target':
        return f'{p.elsize()}'
    if m and m.group(1) == 'uniformCount':
        return f'(size_t)(unsigned)(uniformCount) * {p.elsize()}'
    if ln == 'COMPSIZE(uniformCount,pname)':
        return f'(size_t)(unsigned)(uniformCount) * {p.elsize()}'
    if ln in ('COMPSIZE(name)', 'COMPSIZE()'):
        return None
    raise SystemExit(f'glgen: no rule for len="{ln}" of {p.name}')


def is_float(p):
    return p.ptr == 0 and p.base in ('GLfloat', 'GLclampf')


def main():
    xml = sys.argv[1]
    r = ET.parse(xml).getroot()
    cmds = {c.find('proto/name').text: c for c in r.find('commands')}
    names = []
    for f in r.findall('feature'):
        if f.get('api') == 'gles2' and f.get('name') in ('GL_ES_VERSION_2_0', 'GL_ES_VERSION_3_0'):
            for req in f.findall('require'):
                for c in req.findall('command'):
                    if c.get('name') not in names:
                        names.append(c.get('name'))
    ops = ['/* generated by tools/gpu/glgen.py from the Khronos registry: do not edit */',
           '#ifndef KGL_OPS_H', '#define KGL_OPS_H', 'enum kgl_op {', '    KGL_OP_NONE = 0,']
    for n in names:
        ops.append(f'    KGL_OP_{n[2:]},')
    ops += ['    KGL_OP_COUNT,',
            '    /* Kestrel\'s own: */',
            '    KGL_OP_PRESENT = 1000, /* the frame to the window: answers when it is copied */',
            '    KGL_OP_RESIZE,         /* w, h: the default framebuffer\'s new size */',
            '};', '#endif', '']
    enc = ['/* generated by tools/gpu/glgen.py from the Khronos registry: do not edit */']
    dec = ['/* generated by tools/gpu/glgen.py from the Khronos registry: do not edit */']
    for n in names:
        c = cmds[n]
        proto = c.find('proto')
        rtype = text(proto)[:-len(n)].strip()
        params = [Param(p) for p in c.findall('param')]
        if n in SPECIAL:
            continue
        outs = [p for p in params if p.ptr and not p.const]
        sync = rtype != 'void' or bool(outs)
        sig = ', '.join(p.decl for p in params) or 'void'
        op = f'KGL_OP_{n[2:]}'
        # ---- encoder
        e = [f'GL_APICALL {rtype} GL_APIENTRY {n}({sig})', '{']
        if n in HOOKS:
            e.append(f'    kgl_hook_{n[2:]}({", ".join(p.name for p in params)});')
        words = [str(len(params))]
        for i, p in enumerate(params):
            if p.ptr and p.const:
                le = length_expr(p, params)
                if le is None:
                    e.append(f'    size_t n{i} = {p.name} ? strlen((const char *){p.name}) + 1 : 0;')
                else:
                    e.append(f'    size_t n{i} = {p.name} ? {le} : 0;')
                words.append(f'kgl_words(n{i})')
        e.append(f'    uint64_t *kw_ = kgl_begin({op}, {" + ".join(words)});')
        for i, p in enumerate(params):
            if p.ptr and p.const:
                e.append(f'    kw_ = kgl_put_data(kw_, {p.name}, n{i});')
            elif p.ptr:
                le = length_expr(p, params)
                e.append(f'    *kw_++ = {p.name} ? (uint64_t)({le}) : 0;')
            elif is_float(p):
                e.append(f'    *kw_++ = kgl_f({p.name});')
            else:
                e.append(f'    *kw_++ = (uint64_t)(int64_t)({p.name});')
        e.append('    kgl_end(kw_);')
        if sync:
            e.append('    const uint64_t *r = kgl_call();')
            for p in outs:
                e.append(f'    r = kgl_take(r, {p.name}, {length_expr(p, params)});')
            if rtype != 'void':
                e.append(f'    return ({rtype})kgl_result();')
        e += ['}', '']
        enc += e
        # ---- decoder
        d = [f'case {op}: {{'] + (['    c->sync = 1;'] if sync else [])
        for i, p in enumerate(params):
            if p.ptr and p.const:
                d.append(f'    size_t n{i}; const void *d{i} = rd_data(c, &n{i});')
            elif p.ptr:
                d.append(f'    size_t cap{i} = (size_t)rd(c); /* 0: NULL; the size is kgpu\'s own */')
            elif is_float(p):
                d.append(f'    {p.ctype} {p.name} = rd_f(c);')
            else:
                d.append(f'    {p.ctype} {p.name} = ({p.ctype})rd(c);')
        d.append('    if (c->bad) return -1;')
        args = []
        for i, p in enumerate(params):
            if p.ptr and p.const:
                le = length_expr(p, params)
                if le is None:
                    d.append(f'    if (d{i} && (!n{i} || ((const char *)d{i})[n{i} - 1])) {{ kgpu_error(GL_INVALID_VALUE); break; }}')
                else:
                    d.append(f'    if (d{i} && n{i} < {le}) {{ kgpu_error(GL_INVALID_VALUE); break; }}')
                args.append(f'({p.ctype})d{i}')
            elif p.ptr:
                d.append(f'    if (cap{i}) cap{i} = {length_expr(p, params)};')
                d.append(f'    void *o{i} = cap{i} ? out_buf(c, cap{i}) : NULL;')
                d.append(f'    if (cap{i} && !o{i}) return -1;')
                args.append(f'({p.ctype})o{i}')
            else:
                args.append(p.name)
        call = f'{n}({", ".join(args)})'
        if rtype != 'void':
            d.append(f'    reply_result(c, (uint64_t)(int64_t){call});')
        else:
            d.append(f'    {call};')
            if sync:
                d.append('    reply_result(c, 0);')
        for i, p in enumerate(params):
            if p.ptr and not p.const:
                d.append(f'    if (o{i}) reply_out(c, o{i}, cap{i}); else reply_out(c, NULL, 0);')
        if sync:
            d.append('    reply_send(c);')
        d += ['    break;', '}']
        dec += d
    w = lambda path, lines: open(os.path.join(ROOT, path), 'w').write('\n'.join(lines) + '\n')
    w('sdk/gl/kgl_ops.h', ops)
    w('sdk/gl/kgl_gen.inc', enc)
    w('ports/gpu/kgpu_gen.inc', dec)
    print(f'glgen: {len(names)} functions, {len([n for n in names if n not in SPECIAL])} generated')


if __name__ == '__main__':
    main()
