/* libkgl: OpenGL ES 3.0 for Kestrel programs (KST-230).
 * Every GL call is encoded into a command record (format: tools/gpu/glgen.py)
 * and handed to the runtime, which passes it to the program's own GPU helper
 * (kgpu). Calls without an answer collect in a buffer; a call with one sends
 * the buffer and waits. Most functions are generated (kgl_gen.inc); the ones
 * here need more than the registry says: pixel transfers, index arrays from
 * the program's memory, buffer mapping, string arrays, returned strings,
 * sync objects. */
#include <GLES3/gl3.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "kestrel.h"
#include "kestrel_gl.h"
#include "kgl_ops.h"
#include "kgl_count.h"

int k_gpu_open(int win, int id, int w, int h) K_IMPORT("kestrel.gpu", "open");
int k_gpu_submit(int h, const void *buf, int len) K_IMPORT("kestrel.gpu", "submit");
int k_gpu_call(int h, const void *buf, int len, void *reply, int cap) K_IMPORT("kestrel.gpu", "call");
int k_gpu_reply(int h, void *dst, int len) K_IMPORT("kestrel.gpu", "reply");
int k_gpu_present(int h) K_IMPORT("kestrel.gpu", "present");
int k_gpu_resize(int h, int w, int hh) K_IMPORT("kestrel.gpu", "resize");
int k_gpu_close(int h) K_IMPORT("kestrel.gpu", "close");

#define BUF_WORDS (128 * 1024) /* 1 MiB of commands before they are sent */
static uint64_t buf[BUF_WORDS];
static size_t used;             /* words in buf */
static uint64_t *big;           /* a record larger than buf: its own block */
static uint64_t *rec;           /* the record being written */
static int ctx = -1;            /* the runtime's handle */
static uint64_t small_reply[512];
static uint64_t *reply = small_reply;
static size_t reply_cap = sizeof small_reply;
static uint64_t result;

/* ---- state the encoder needs (where data comes from) */
static kgl_pixel_store unpack = {4, 0, 0, 0, 0, 0}, pack = {4, 0, 0, 0, 0, 0};
static GLuint unpack_pbo, pack_pbo, cur_vao;
static GLuint *vao_ebo;         /* element buffer of each vertex array (by name) */
static size_t vao_n;
struct mapping { GLenum target; GLintptr offset; GLsizeiptr length; GLbitfield access; void *ptr; };
static struct mapping maps[8];

static size_t kgl_words(size_t bytes) { return 1 + (bytes + 7) / 8; }

static uint64_t kgl_f(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

static void flush(void)
{
    if (used && ctx >= 0) k_gpu_submit(ctx, buf, (int)(used * 8));
    used = 0;
}

static uint64_t *kgl_begin(int op, size_t words)
{
    words += 1;
    if (words > BUF_WORDS) {
        flush();
        big = malloc(words * 8);
        rec = big;
    } else {
        if (used + words > BUF_WORDS) flush();
        rec = buf + used;
    }
    if (!rec) return NULL;
    rec[0] = (uint64_t)(unsigned)op;
    return rec + 1;
}

static void kgl_end(uint64_t *w)
{
    size_t words = (size_t)(w - rec);
    rec[0] |= (uint64_t)words << 32;
    if (rec == big) {
        if (ctx >= 0) k_gpu_submit(ctx, big, (int)(words * 8));
        free(big);
        big = NULL;
    } else {
        used += words;
    }
}

static uint64_t *kgl_put_data(uint64_t *w, const void *p, size_t n)
{
    if (!p) {
        *w++ = 0;
        return w;
    }
    *w++ = (uint64_t)1 << 32 | (uint64_t)n;
    if (n) {
        w[(n - 1) / 8] = 0;
        memcpy(w, p, n);
    }
    return w + (n + 7) / 8;
}

static uint64_t *kgl_put_offset(uint64_t *w, const void *off)
{
    *w++ = (uint64_t)2 << 32;
    *w++ = (uint64_t)(uintptr_t)off;
    return w;
}

/* sends what is collected, the last record answering: the answer's words
 * after the result */
static const uint64_t *kgl_call(void)
{
    const uint64_t *last = rec;
    int len;
    if (rec == big) { /* a large record that answers: sent alone */
        size_t words = (size_t)(rec[0] >> 32);
        flush();
        len = ctx >= 0 ? k_gpu_call(ctx, big, (int)(words * 8), reply, (int)reply_cap) : -1;
        free(big);
        big = NULL;
    } else {
        len = ctx >= 0 ? k_gpu_call(ctx, buf, (int)(used * 8), reply, (int)reply_cap) : -1;
        used = 0;
    }
    (void)last;
    if (len > (int)reply_cap) {
        uint64_t *r = malloc((size_t)len + 8);
        if (r) {
            if (reply != small_reply) free(reply);
            reply = r;
            reply_cap = (size_t)len;
            k_gpu_reply(ctx, reply, len);
        } else {
            len = 0;
        }
    }
    if (len < 8) {
        memset(reply, 0, 16);
        len = 8;
    }
    result = reply[0];
    reply[len / 8] = 0; /* a missing output reads as empty */
    return reply + 1;
}

static uint64_t kgl_result(void) { return result; }

/* an output: copies at most n bytes of it to dst */
static const uint64_t *kgl_take(const uint64_t *r, void *dst, size_t n)
{
    size_t have = (size_t)r[0];
    size_t left = (size_t)((reply + reply_cap / 8) - (r + 1)) * 8;
    if (have > left) have = left;
    if (dst && n) memcpy(dst, r + 1, have < n ? have : n);
    return r + 1 + (have + 7) / 8;
}

/* ---- hooks: state the encoder keeps */
static void set_ebo(GLuint vao, GLuint b)
{
    if (vao >= vao_n) {
        if (vao > 1u << 20) return;
        size_t n = vao + 64;
        GLuint *v = realloc(vao_ebo, n * sizeof *v);
        if (!v) return;
        memset(v + vao_n, 0, (n - vao_n) * sizeof *v);
        vao_ebo = v;
        vao_n = n;
    }
    vao_ebo[vao] = b;
}
static GLuint ebo(void) { return cur_vao < vao_n ? vao_ebo[cur_vao] : 0; }

static void kgl_hook_BindBuffer(GLenum target, GLuint b)
{
    if (target == GL_PIXEL_UNPACK_BUFFER) unpack_pbo = b;
    else if (target == GL_PIXEL_PACK_BUFFER) pack_pbo = b;
    else if (target == GL_ELEMENT_ARRAY_BUFFER) set_ebo(cur_vao, b);
}
static void kgl_hook_BindBufferBase(GLenum target, GLuint index, GLuint b)
{
    (void)target; (void)index; (void)b;
}
static void kgl_hook_BindBufferRange(GLenum target, GLuint index, GLuint b, GLintptr o, GLsizeiptr s)
{
    (void)target; (void)index; (void)b; (void)o; (void)s;
}
static void kgl_hook_BindVertexArray(GLuint vao) { cur_vao = vao; }
static void kgl_hook_DeleteBuffers(GLsizei n, const GLuint *b)
{
    for (GLsizei i = 0; b && i < n; i++) {
        if (b[i] == unpack_pbo) unpack_pbo = 0;
        if (b[i] == pack_pbo) pack_pbo = 0;
        if (b[i] && b[i] == ebo()) set_ebo(cur_vao, 0);
    }
}
static void kgl_hook_DeleteVertexArrays(GLsizei n, const GLuint *v)
{
    for (GLsizei i = 0; v && i < n; i++) {
        if (v[i] < vao_n) vao_ebo[v[i]] = 0;
        if (v[i] == cur_vao) cur_vao = 0;
    }
}
static void kgl_hook_PixelStorei(GLenum pname, GLint v)
{
    switch (pname) {
    case GL_UNPACK_ALIGNMENT: unpack.align = v; break;
    case GL_UNPACK_ROW_LENGTH: unpack.row_length = v; break;
    case GL_UNPACK_IMAGE_HEIGHT: unpack.image_height = v; break;
    case GL_UNPACK_SKIP_PIXELS: unpack.skip_pixels = v; break;
    case GL_UNPACK_SKIP_ROWS: unpack.skip_rows = v; break;
    case GL_UNPACK_SKIP_IMAGES: unpack.skip_images = v; break;
    case GL_PACK_ALIGNMENT: pack.align = v; break;
    case GL_PACK_ROW_LENGTH: pack.row_length = v; break;
    case GL_PACK_SKIP_PIXELS: pack.skip_pixels = v; break;
    case GL_PACK_SKIP_ROWS: pack.skip_rows = v; break;
    }
}

#include "kgl_gen.inc"

/* ---- the context */
#ifdef KGL_WEB
static int painted; /* the canvas has the pattern (kgl_present) */
#endif
int kgl_open(int win, int id, int w, int h)
{
    if (ctx >= 0) kgl_close();
    int r = k_gpu_open(win, id, w, h);
    if (r < 0) return r;
    ctx = r;
#ifdef KGL_WEB
    painted = 0;
#endif
    return 0;
}

#ifdef KGL_WEB
/* The web version (tools/web/kgpu.c): the picture is never in this computer,
 * the canvas holds a pattern that marks its place. Only a new size needs it
 * painted again; else a frame is just a word to kgpu. */
int kgl_present(void)
{
    if (ctx < 0) return -1;
    if (!painted) {
        flush();
        painted = 1;
        return k_gpu_present(ctx);
    }
    uint64_t *w = kgl_begin(KGL_OP_GetString, 1);
    *w++ = 0xFFFFFFFFu; /* KGL_WEB_PRESENT */
    kgl_end(w);
    int n = k_gpu_call(ctx, buf, (int)(used * 8), small_reply, sizeof small_reply);
    used = 0;
    return n < 0 ? n : 0;
}
#else
int kgl_present(void)
{
    if (ctx < 0) return -1;
    flush();
    return k_gpu_present(ctx);
}
#endif

int kgl_resize(int w, int h)
{
    if (ctx < 0) return -1;
    flush();
#ifdef KGL_WEB
    painted = 0;
#endif
    return k_gpu_resize(ctx, w, h);
}

void kgl_close(void)
{
    if (ctx < 0) return;
    flush();
    k_gpu_close(ctx);
    ctx = -1;
}

const char *kgl_renderer(void) { return (const char *)glGetString(GL_RENDERER); }

/* ---- strings: kept, as GL keeps its own */
struct str { GLenum name; GLuint index; char *s; };
static struct str *strs;
static size_t nstrs;

static const GLubyte *get_string(int op, GLenum name, GLuint index, int indexed)
{
    for (size_t i = 0; i < nstrs; i++)
        if (strs[i].name == name && strs[i].index == index) return (const GLubyte *)strs[i].s;
    uint64_t *w = kgl_begin(op, indexed ? 2 : 1);
    *w++ = name;
    if (indexed) *w++ = index;
    kgl_end(w);
    const uint64_t *r = kgl_call();
    size_t n = (size_t)r[0];
    if (!result || n > reply_cap) return NULL; /* result: 0 when GL had none */
    char *s = malloc(n + 1);
    struct str *v = realloc(strs, (nstrs + 1) * sizeof *v);
    if (!s || !v) { free(s); if (v) strs = v; return NULL; }
    memcpy(s, r + 1, n);
    s[n] = 0;
    strs = v;
    strs[nstrs++] = (struct str){name, index, s};
    return (const GLubyte *)s;
}

GL_APICALL const GLubyte *GL_APIENTRY glGetString(GLenum name) { return get_string(KGL_OP_GetString, name, 0, 0); }
GL_APICALL const GLubyte *GL_APIENTRY glGetStringi(GLenum name, GLuint index)
{
    return get_string(KGL_OP_GetStringi, name, index + 1, 1); /* index + 1: apart from glGetString */
}

/* ---- buffer mapping: a copy in the program's memory */
static struct mapping *mapping(GLenum target)
{
    for (int i = 0; i < 8; i++)
        if (maps[i].ptr && maps[i].target == target) return &maps[i];
    return NULL;
}

GL_APICALL void *GL_APIENTRY glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access)
{
    if (mapping(target) || length <= 0) return NULL;
    struct mapping *m = NULL;
    for (int i = 0; i < 8 && !m; i++)
        if (!maps[i].ptr) m = &maps[i];
    if (!m) return NULL;
    void *p = calloc(1, (size_t)length);
    if (!p) return NULL;
    if (access & GL_MAP_READ_BIT) {
        uint64_t *w = kgl_begin(KGL_OP_MapBufferRange, 3);
        *w++ = target;
        *w++ = (uint64_t)offset;
        *w++ = (uint64_t)length;
        kgl_end(w);
        const uint64_t *r = kgl_call();
        if (!result) { free(p); return NULL; }
        kgl_take(r, p, (size_t)length);
    }
    *m = (struct mapping){target, offset, length, access, p};
    return p;
}

GL_APICALL void GL_APIENTRY glFlushMappedBufferRange(GLenum target, GLintptr offset, GLsizeiptr length)
{
    struct mapping *m = mapping(target);
    if (!m || offset < 0 || length < 0 || offset + length > m->length) return;
    glBufferSubData(target, m->offset + offset, length, (char *)m->ptr + offset);
}

GL_APICALL GLboolean GL_APIENTRY glUnmapBuffer(GLenum target)
{
    struct mapping *m = mapping(target);
    if (!m) return GL_FALSE;
    if ((m->access & GL_MAP_WRITE_BIT) && !(m->access & GL_MAP_FLUSH_EXPLICIT_BIT))
        glBufferSubData(target, m->offset, m->length, m->ptr);
    free(m->ptr);
    m->ptr = NULL;
    return GL_TRUE;
}

GL_APICALL void GL_APIENTRY glGetBufferPointerv(GLenum target, GLenum pname, void **params)
{
    struct mapping *m = mapping(target);
    if (params && pname == GL_BUFFER_MAP_POINTER) *params = m ? m->ptr : NULL;
}

GL_APICALL void GL_APIENTRY glGetVertexAttribPointerv(GLuint index, GLenum pname, void **pointer)
{
    uint64_t *w = kgl_begin(KGL_OP_GetVertexAttribPointerv, 2);
    *w++ = index;
    *w++ = pname;
    kgl_end(w);
    kgl_call();
    if (pointer) *pointer = (void *)(uintptr_t)result;
}

/* ---- strings in, as arrays */
static size_t str_len(const GLchar *const *s, const GLint *len, GLsizei i)
{
    return len && len[i] >= 0 ? (size_t)len[i] : s[i] ? strlen(s[i]) : 0;
}

GL_APICALL void GL_APIENTRY glShaderSource(GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length)
{
    size_t n = 0;
    for (GLsizei i = 0; string && i < count; i++) n += str_len(string, length, i);
    char *src = malloc(n + 1);
    if (!src) return;
    size_t at = 0;
    for (GLsizei i = 0; string && i < count; i++) {
        size_t l = str_len(string, length, i);
        if (string[i]) memcpy(src + at, string[i], l);
        at += l;
    }
    src[at] = 0;
    uint64_t *w = kgl_begin(KGL_OP_ShaderSource, 1 + kgl_words(n + 1));
    *w++ = shader;
    w = kgl_put_data(w, src, n + 1);
    kgl_end(w);
    free(src);
}

static uint64_t *begin_names(int op, size_t lead, GLsizei count, const GLchar *const *names)
{
    size_t words = lead + 1;
    for (GLsizei i = 0; names && i < count; i++) words += kgl_words(names[i] ? strlen(names[i]) + 1 : 0);
    return kgl_begin(op, words);
}

static uint64_t *put_names(uint64_t *w, GLsizei count, const GLchar *const *names)
{
    *w++ = (uint64_t)(count > 0 && names ? count : 0);
    for (GLsizei i = 0; names && i < count; i++) w = kgl_put_data(w, names[i], names[i] ? strlen(names[i]) + 1 : 0);
    return w;
}

GL_APICALL void GL_APIENTRY glTransformFeedbackVaryings(GLuint program, GLsizei count, const GLchar *const *varyings, GLenum bufferMode)
{
    uint64_t *w = begin_names(KGL_OP_TransformFeedbackVaryings, 2, count, varyings);
    *w++ = program;
    *w++ = bufferMode;
    w = put_names(w, count, varyings);
    kgl_end(w);
}

GL_APICALL void GL_APIENTRY glGetUniformIndices(GLuint program, GLsizei count, const GLchar *const *names, GLuint *indices)
{
    uint64_t *w = begin_names(KGL_OP_GetUniformIndices, 1, count, names);
    *w++ = program;
    w = put_names(w, count, names);
    kgl_end(w);
    const uint64_t *r = kgl_call();
    if (indices && count > 0) kgl_take(r, indices, (size_t)count * 4);
}

/* ---- vertex data: offsets into buffers */
GL_APICALL void GL_APIENTRY glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer)
{
    uint64_t *w = kgl_begin(KGL_OP_VertexAttribPointer, 6);
    *w++ = index; *w++ = (uint64_t)(int64_t)size; *w++ = type; *w++ = normalized;
    *w++ = (uint64_t)(int64_t)stride; *w++ = (uint64_t)(uintptr_t)pointer;
    kgl_end(w);
}

GL_APICALL void GL_APIENTRY glVertexAttribIPointer(GLuint index, GLint size, GLenum type, GLsizei stride, const void *pointer)
{
    uint64_t *w = kgl_begin(KGL_OP_VertexAttribIPointer, 5);
    *w++ = index; *w++ = (uint64_t)(int64_t)size; *w++ = type;
    *w++ = (uint64_t)(int64_t)stride; *w++ = (uint64_t)(uintptr_t)pointer;
    kgl_end(w);
}

/* indices: from the bound element buffer (an offset) or the program's memory */
static size_t index_words(GLsizei count, GLenum type)
{
    return ebo() ? 2 : kgl_words(count > 0 ? (size_t)count * kgl_index_bytes(type) : 0);
}
static uint64_t *put_indices(uint64_t *w, GLsizei count, GLenum type, const void *indices)
{
    if (ebo()) return kgl_put_offset(w, indices);
    size_t n = count > 0 ? (size_t)count * kgl_index_bytes(type) : 0;
    return kgl_put_data(w, indices ? indices : (const void *)"", n);
}

GL_APICALL void GL_APIENTRY glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices)
{
    uint64_t *w = kgl_begin(KGL_OP_DrawElements, 3 + index_words(count, type));
    *w++ = mode; *w++ = (uint64_t)(int64_t)count; *w++ = type;
    w = put_indices(w, count, type, indices);
    kgl_end(w);
}

GL_APICALL void GL_APIENTRY glDrawRangeElements(GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const void *indices)
{
    uint64_t *w = kgl_begin(KGL_OP_DrawRangeElements, 5 + index_words(count, type));
    *w++ = mode; *w++ = start; *w++ = end; *w++ = (uint64_t)(int64_t)count; *w++ = type;
    w = put_indices(w, count, type, indices);
    kgl_end(w);
}

GL_APICALL void GL_APIENTRY glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instancecount)
{
    uint64_t *w = kgl_begin(KGL_OP_DrawElementsInstanced, 4 + index_words(count, type));
    *w++ = mode; *w++ = (uint64_t)(int64_t)count; *w++ = type;
    w = put_indices(w, count, type, indices);
    *w++ = (uint64_t)(int64_t)instancecount;
    kgl_end(w);
}

/* ---- pixels in: from the bound unpack buffer (an offset) or the program's memory */
static size_t pixel_words(GLenum format, GLenum type, GLsizei w, GLsizei h, GLsizei d, const void *pixels)
{
    if (unpack_pbo) return 2;
    if (!pixels) return 1;
    size_t n = kgl_image_bytes(format, type, w, h, d, &unpack);
    return kgl_words(n == (size_t)-1 ? 0 : n);
}
static uint64_t *put_pixels(uint64_t *w, GLenum format, GLenum type, GLsizei wd, GLsizei h, GLsizei d, const void *pixels)
{
    if (unpack_pbo) return kgl_put_offset(w, pixels);
    size_t n = pixels ? kgl_image_bytes(format, type, wd, h, d, &unpack) : 0;
    return kgl_put_data(w, pixels, n == (size_t)-1 ? 0 : n);
}

GL_APICALL void GL_APIENTRY glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const void *pixels)
{
    uint64_t *w = kgl_begin(KGL_OP_TexImage2D, 8 + pixel_words(format, type, width, height, 1, pixels));
    *w++ = target; *w++ = (uint64_t)(int64_t)level; *w++ = (uint64_t)(int64_t)internalformat;
    *w++ = (uint64_t)(int64_t)width; *w++ = (uint64_t)(int64_t)height; *w++ = (uint64_t)(int64_t)border;
    *w++ = format; *w++ = type;
    w = put_pixels(w, format, type, width, height, 1, pixels);
    kgl_end(w);
}

GL_APICALL void GL_APIENTRY glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels)
{
    uint64_t *w = kgl_begin(KGL_OP_TexSubImage2D, 8 + pixel_words(format, type, width, height, 1, pixels));
    *w++ = target; *w++ = (uint64_t)(int64_t)level; *w++ = (uint64_t)(int64_t)xoffset; *w++ = (uint64_t)(int64_t)yoffset;
    *w++ = (uint64_t)(int64_t)width; *w++ = (uint64_t)(int64_t)height; *w++ = format; *w++ = type;
    w = put_pixels(w, format, type, width, height, 1, pixels);
    kgl_end(w);
}

GL_APICALL void GL_APIENTRY glTexImage3D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLsizei depth, GLint border, GLenum format, GLenum type, const void *pixels)
{
    uint64_t *w = kgl_begin(KGL_OP_TexImage3D, 9 + pixel_words(format, type, width, height, depth, pixels));
    *w++ = target; *w++ = (uint64_t)(int64_t)level; *w++ = (uint64_t)(int64_t)internalformat;
    *w++ = (uint64_t)(int64_t)width; *w++ = (uint64_t)(int64_t)height; *w++ = (uint64_t)(int64_t)depth;
    *w++ = (uint64_t)(int64_t)border; *w++ = format; *w++ = type;
    w = put_pixels(w, format, type, width, height, depth, pixels);
    kgl_end(w);
}

GL_APICALL void GL_APIENTRY glTexSubImage3D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, const void *pixels)
{
    uint64_t *w = kgl_begin(KGL_OP_TexSubImage3D, 10 + pixel_words(format, type, width, height, depth, pixels));
    *w++ = target; *w++ = (uint64_t)(int64_t)level; *w++ = (uint64_t)(int64_t)xoffset; *w++ = (uint64_t)(int64_t)yoffset;
    *w++ = (uint64_t)(int64_t)zoffset; *w++ = (uint64_t)(int64_t)width; *w++ = (uint64_t)(int64_t)height;
    *w++ = (uint64_t)(int64_t)depth; *w++ = format; *w++ = type;
    w = put_pixels(w, format, type, width, height, depth, pixels);
    kgl_end(w);
}

/* compressed: imageSize bytes, or an offset into the unpack buffer */
static uint64_t *put_compressed(uint64_t *w, GLsizei size, const void *data)
{
    if (unpack_pbo) return kgl_put_offset(w, data);
    return kgl_put_data(w, data, size > 0 ? (size_t)size : 0);
}
static size_t compressed_words(GLsizei size) { return unpack_pbo ? 2 : kgl_words(size > 0 ? (size_t)size : 0); }

GL_APICALL void GL_APIENTRY glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const void *data)
{
    uint64_t *w = kgl_begin(KGL_OP_CompressedTexImage2D, 7 + compressed_words(imageSize));
    *w++ = target; *w++ = (uint64_t)(int64_t)level; *w++ = internalformat; *w++ = (uint64_t)(int64_t)width;
    *w++ = (uint64_t)(int64_t)height; *w++ = (uint64_t)(int64_t)border; *w++ = (uint64_t)(int64_t)imageSize;
    w = put_compressed(w, imageSize, data);
    kgl_end(w);
}

GL_APICALL void GL_APIENTRY glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const void *data)
{
    uint64_t *w = kgl_begin(KGL_OP_CompressedTexSubImage2D, 8 + compressed_words(imageSize));
    *w++ = target; *w++ = (uint64_t)(int64_t)level; *w++ = (uint64_t)(int64_t)xoffset; *w++ = (uint64_t)(int64_t)yoffset;
    *w++ = (uint64_t)(int64_t)width; *w++ = (uint64_t)(int64_t)height; *w++ = format; *w++ = (uint64_t)(int64_t)imageSize;
    w = put_compressed(w, imageSize, data);
    kgl_end(w);
}

GL_APICALL void GL_APIENTRY glCompressedTexImage3D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth, GLint border, GLsizei imageSize, const void *data)
{
    uint64_t *w = kgl_begin(KGL_OP_CompressedTexImage3D, 8 + compressed_words(imageSize));
    *w++ = target; *w++ = (uint64_t)(int64_t)level; *w++ = internalformat; *w++ = (uint64_t)(int64_t)width;
    *w++ = (uint64_t)(int64_t)height; *w++ = (uint64_t)(int64_t)depth; *w++ = (uint64_t)(int64_t)border;
    *w++ = (uint64_t)(int64_t)imageSize;
    w = put_compressed(w, imageSize, data);
    kgl_end(w);
}

GL_APICALL void GL_APIENTRY glCompressedTexSubImage3D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLsizei imageSize, const void *data)
{
    uint64_t *w = kgl_begin(KGL_OP_CompressedTexSubImage3D, 10 + compressed_words(imageSize));
    *w++ = target; *w++ = (uint64_t)(int64_t)level; *w++ = (uint64_t)(int64_t)xoffset; *w++ = (uint64_t)(int64_t)yoffset;
    *w++ = (uint64_t)(int64_t)zoffset; *w++ = (uint64_t)(int64_t)width; *w++ = (uint64_t)(int64_t)height;
    *w++ = (uint64_t)(int64_t)depth; *w++ = format; *w++ = (uint64_t)(int64_t)imageSize;
    w = put_compressed(w, imageSize, data);
    kgl_end(w);
}

/* ---- pixels out: into the bound pack buffer (an offset), or answered */
GL_APICALL void GL_APIENTRY glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels)
{
    uint64_t *w = kgl_begin(KGL_OP_ReadPixels, pack_pbo ? 8 : 7);
    *w++ = (uint64_t)(int64_t)x; *w++ = (uint64_t)(int64_t)y; *w++ = (uint64_t)(int64_t)width;
    *w++ = (uint64_t)(int64_t)height; *w++ = format; *w++ = type;
    if (pack_pbo) {
        w = kgl_put_offset(w, pixels);
        kgl_end(w);
        return;
    }
    size_t n = kgl_image_bytes(format, type, width, height, 1, &pack);
    if (n == (size_t)-1) n = 0;
    *w++ = (uint64_t)3 << 32 | n; /* 3: answer the pixels */
    kgl_end(w);
    const uint64_t *r = kgl_call();
    if (pixels) kgl_take(r, pixels, n);
}

/* ---- answers whose size kgpu knows (the uniform's type, the block's uniforms) */
static void get_sized(int op, GLuint a, GLuint b, GLenum c3, int three, void *params, size_t max)
{
    uint64_t *w = kgl_begin(op, three ? 3 : 2);
    *w++ = a; *w++ = b;
    if (three) *w++ = c3;
    kgl_end(w);
    const uint64_t *r = kgl_call();
    if (params) kgl_take(r, params, max);
}

GL_APICALL void GL_APIENTRY glGetUniformfv(GLuint program, GLint location, GLfloat *params)
{
    get_sized(KGL_OP_GetUniformfv, program, (GLuint)location, 0, 0, params, 16 * 4);
}
GL_APICALL void GL_APIENTRY glGetUniformiv(GLuint program, GLint location, GLint *params)
{
    get_sized(KGL_OP_GetUniformiv, program, (GLuint)location, 0, 0, params, 16 * 4);
}
GL_APICALL void GL_APIENTRY glGetUniformuiv(GLuint program, GLint location, GLuint *params)
{
    get_sized(KGL_OP_GetUniformuiv, program, (GLuint)location, 0, 0, params, 16 * 4);
}
GL_APICALL void GL_APIENTRY glGetActiveUniformBlockiv(GLuint program, GLuint index, GLenum pname, GLint *params)
{
    get_sized(KGL_OP_GetActiveUniformBlockiv, program, index, pname, 1, params, (size_t)1 << 20);
}

/* ---- sync objects: handles kgpu hands out */
GL_APICALL GLsync GL_APIENTRY glFenceSync(GLenum condition, GLbitfield flags)
{
    uint64_t *w = kgl_begin(KGL_OP_FenceSync, 2);
    *w++ = condition; *w++ = flags;
    kgl_end(w);
    kgl_call();
    return (GLsync)(uintptr_t)result;
}
static void sync_op(int op, GLsync s, int extra, GLbitfield flags, GLuint64 timeout)
{
    uint64_t *w = kgl_begin(op, extra ? 3 : 1);
    *w++ = (uint64_t)(uintptr_t)s;
    if (extra) { *w++ = flags; *w++ = timeout; }
    kgl_end(w);
}
GL_APICALL void GL_APIENTRY glDeleteSync(GLsync s) { sync_op(KGL_OP_DeleteSync, s, 0, 0, 0); }
GL_APICALL GLboolean GL_APIENTRY glIsSync(GLsync s)
{
    sync_op(KGL_OP_IsSync, s, 0, 0, 0);
    kgl_call();
    return (GLboolean)result;
}
GL_APICALL GLenum GL_APIENTRY glClientWaitSync(GLsync s, GLbitfield flags, GLuint64 timeout)
{
    sync_op(KGL_OP_ClientWaitSync, s, 1, flags, timeout);
    kgl_call();
    return (GLenum)result;
}
GL_APICALL void GL_APIENTRY glWaitSync(GLsync s, GLbitfield flags, GLuint64 timeout) { sync_op(KGL_OP_WaitSync, s, 1, flags, timeout); }
GL_APICALL void GL_APIENTRY glGetSynciv(GLsync s, GLenum pname, GLsizei count, GLsizei *length, GLint *values)
{
    uint64_t *w = kgl_begin(KGL_OP_GetSynciv, 3);
    *w++ = (uint64_t)(uintptr_t)s; *w++ = pname; *w++ = (uint64_t)(int64_t)count;
    kgl_end(w);
    const uint64_t *r = kgl_call();
    GLsizei n = (GLsizei)result;
    if (length) *length = n;
    if (values && count > 0) kgl_take(r, values, (size_t)count * 4);
}

/* ---- binaries: none (GL_NUM_PROGRAM_BINARY_FORMATS is 0) */
GL_APICALL void GL_APIENTRY glShaderBinary(GLsizei count, const GLuint *shaders, GLenum binaryFormat, const void *binary, GLsizei length)
{
    (void)count; (void)shaders; (void)binaryFormat; (void)binary; (void)length;
}
GL_APICALL void GL_APIENTRY glGetProgramBinary(GLuint program, GLsizei bufSize, GLsizei *length, GLenum *binaryFormat, void *binary)
{
    (void)program; (void)bufSize; (void)binaryFormat; (void)binary;
    if (length) *length = 0;
}
GL_APICALL void GL_APIENTRY glProgramBinary(GLuint program, GLenum binaryFormat, const void *binary, GLsizei length)
{
    (void)program; (void)binaryFormat; (void)binary; (void)length;
}
