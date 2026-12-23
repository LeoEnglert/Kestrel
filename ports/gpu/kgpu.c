/* kgpu: one program's GPU (KST-230, E24). A native Linux helper the runtime
 * starts for each program that opens a GL context; it alone runs Mesa, so a
 * driver fault ends this helper, not the OS, and one program's GPU state is
 * apart from every other program's.
 *
 *   kgpu W H      fd 3: the command stream (a socket to the runtime)
 *                 fd 4: the frame (memfd, W*H*4 bytes, RGBA, bottom row first)
 *
 * The stream carries the records of tools/gpu/glgen.py, checked here before
 * Mesa sees them: every length within its record, outputs sized by kgpu,
 * pixel data as large as GL reads it. A malformed record ends the helper.
 * Answers: u64 payload bytes, then the payload (result, outputs).
 * The context is robust (out-of-range drawing reads zeros, never memory),
 * the default framebuffer a pbuffer of the canvas' size.
 */
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../../sdk/gl/kgl_ops.h"
#include "../../sdk/gl/kgl_count.h"

#define CMD_FD 3
#define FRAME_FD 4
#define MAX_RECORD ((size_t)512 << 20) /* bytes in one record */
#define MAX_OUT ((size_t)256 << 20)

struct conn {
    const uint64_t *p, *end;
    int bad, sync, sent;
    uint64_t *reply;
    size_t rn, rcap;   /* words */
    void *outs[16];
    int nouts;
};

static EGLDisplay dpy;
static EGLContext egl_ctx;
static EGLSurface surf = EGL_NO_SURFACE;
static EGLConfig cfg;
static int fw, fh;
static unsigned char *frame;
static GLenum pending_error;
static GLuint scratch_ebo;
static GLsync *syncs;
static size_t nsyncs;

static void die(const char *why)
{
    fprintf(stderr, "kgpu: %s\n", why);
    exit(1);
}

/* ---- reading a record */
static uint64_t rd(struct conn *c)
{
    if (c->p >= c->end) {
        c->bad = 1;
        return 0;
    }
    return *c->p++;
}

static float rd_f(struct conn *c)
{
    uint32_t u = (uint32_t)rd(c);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

/* kind 0 (NULL), 1 (data) or 2 (offset: *off) */
static const void *rd_any(struct conn *c, size_t *n, int *kind, uint64_t *off)
{
    uint64_t h = rd(c);
    *kind = (int)(h >> 32);
    *n = 0;
    if (*kind == 0) return NULL;
    if (*kind == 2) {
        *off = rd(c);
        return NULL;
    }
    if (*kind != 1) {
        c->bad = 1;
        return NULL;
    }
    size_t bytes = (size_t)(uint32_t)h, words = (bytes + 7) / 8;
    if ((size_t)(c->end - c->p) < words) {
        c->bad = 1;
        return NULL;
    }
    const void *d = c->p;
    c->p += words;
    *n = bytes;
    return bytes ? d : (const void *)"";
}

static const void *rd_data(struct conn *c, size_t *n)
{
    int kind;
    uint64_t off;
    const void *d = rd_any(c, n, &kind, &off);
    if (kind == 2) c->bad = 1;
    return d;
}

static void kgpu_error(GLenum e)
{
    if (!pending_error) pending_error = e;
}

static GLenum kgpu_get_error(void)
{
    GLenum e = pending_error;
    pending_error = 0;
    return e ? e : glGetError();
}

static void kgpu_get_integerv(GLenum pname, GLint *v)
{
    if (pname == GL_NUM_PROGRAM_BINARY_FORMATS || pname == GL_NUM_SHADER_BINARY_FORMATS) {
        if (v) *v = 0;
        return;
    }
    glGetIntegerv(pname, v);
}

/* ---- answers */
static void *out_buf(struct conn *c, size_t n)
{
    if (n > MAX_OUT || c->nouts == 16) return NULL;
    void *p = calloc(1, n ? n : 1);
    if (p) c->outs[c->nouts++] = p;
    return p;
}

static void reply_words(struct conn *c, size_t words)
{
    if (c->rn + words <= c->rcap) return;
    size_t cap = c->rcap ? c->rcap : 64;
    while (cap < c->rn + words) cap *= 2;
    uint64_t *r = realloc(c->reply, cap * 8);
    if (!r) die("out of memory");
    c->reply = r;
    c->rcap = cap;
}

static void reply_result(struct conn *c, uint64_t v)
{
    c->rn = 0;
    reply_words(c, 1);
    c->reply[c->rn++] = v;
}

static void reply_out(struct conn *c, const void *p, size_t n)
{
    reply_words(c, 1 + (n + 7) / 8);
    c->reply[c->rn++] = n;
    if (n) {
        c->reply[c->rn + (n - 1) / 8] = 0;
        memcpy(c->reply + c->rn, p, n);
    }
    c->rn += (n + 7) / 8;
}

static void write_all(const void *p, size_t n)
{
    const char *s = p;
    while (n) {
        ssize_t w = write(CMD_FD, s, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) exit(0); /* the runtime is gone */
        s += w;
        n -= (size_t)w;
    }
}

static void reply_send(struct conn *c)
{
    if (!c->rn) reply_result(c, 0);
    uint64_t bytes = c->rn * 8;
    write_all(&bytes, 8);
    write_all(c->reply, c->rn * 8);
    c->sent = 1;
}

/* ---- sync objects by handle (1-based) */
static uint64_t sync_put(GLsync s)
{
    if (!s) return 0;
    for (size_t i = 0; i < nsyncs; i++)
        if (!syncs[i]) {
            syncs[i] = s;
            return i + 1;
        }
    GLsync *v = realloc(syncs, (nsyncs + 1) * sizeof *v);
    if (!v) {
        glDeleteSync(s);
        return 0;
    }
    syncs = v;
    syncs[nsyncs++] = s;
    return nsyncs;
}
static GLsync sync_get(uint64_t h) { return h && h <= nsyncs ? syncs[h - 1] : NULL; }

/* ---- the default framebuffer: a pbuffer of the canvas' size */
static void make_surface(int w, int h)
{
    EGLint attr[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE};
    EGLSurface s = eglCreatePbufferSurface(dpy, cfg, attr);
    if (s == EGL_NO_SURFACE) die("no pbuffer");
    if (!eglMakeCurrent(dpy, s, s, egl_ctx)) die("eglMakeCurrent");
    if (surf != EGL_NO_SURFACE) eglDestroySurface(dpy, surf);
    surf = s;
    fw = w;
    fh = h;
}

static void map_frame(void)
{
    if (frame) munmap(frame, 0); /* the old size is gone with the old mapping below */
    frame = mmap(NULL, (size_t)fw * (size_t)fh * 4, PROT_READ | PROT_WRITE, MAP_SHARED, FRAME_FD, 0);
    if (frame == MAP_FAILED) die("frame");
}

static void init_egl(int w, int h)
{
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
    EGLint major, minor;
    if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &major, &minor)) die("no EGL display");
    if (!eglBindAPI(EGL_OPENGL_ES_API)) die("no OpenGL ES");
    EGLint ca[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                   EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                   EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_NONE};
    EGLint n = 0;
    if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) die("no RGBA8 config");
    const char *ext = eglQueryString(dpy, EGL_EXTENSIONS);
    int robust = ext && strstr(ext, "EGL_EXT_create_context_robustness");
    EGLint xa[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0,
                   robust ? EGL_CONTEXT_OPENGL_ROBUST_ACCESS_EXT : EGL_NONE, EGL_TRUE, EGL_NONE};
    egl_ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
    if (egl_ctx == EGL_NO_CONTEXT) die("no OpenGL ES 3.0 context");
    make_surface(w, h);
    map_frame();
    fprintf(stderr, "kgpu: %s, OpenGL ES %s%s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION),
            robust ? ", robust" : "");
}

/* the frame: the default framebuffer read into the shared memory */
static void present(void)
{
    GLint rfb, pbo, align, row, sp, sr;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pbo);
    glGetIntegerv(GL_PACK_ALIGNMENT, &align);
    glGetIntegerv(GL_PACK_ROW_LENGTH, &row);
    glGetIntegerv(GL_PACK_SKIP_PIXELS, &sp);
    glGetIntegerv(GL_PACK_SKIP_ROWS, &sr);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glReadPixels(0, 0, fw, fh, GL_RGBA, GL_UNSIGNED_BYTE, frame);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pbo);
    glPixelStorei(GL_PACK_ALIGNMENT, align);
    glPixelStorei(GL_PACK_ROW_LENGTH, row);
    glPixelStorei(GL_PACK_SKIP_PIXELS, sp);
    glPixelStorei(GL_PACK_SKIP_ROWS, sr);
}

/* ---- checks for the hand-written records */
static void unpack_store(kgl_pixel_store *s)
{
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &s->align);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &s->row_length);
    glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT, &s->image_height);
    glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &s->skip_pixels);
    glGetIntegerv(GL_UNPACK_SKIP_ROWS, &s->skip_rows);
    glGetIntegerv(GL_UNPACK_SKIP_IMAGES, &s->skip_images);
}

/* pixels for a texture call: data at least as large as GL reads, or an
 * offset into the bound unpack buffer (GL checks that range itself) */
static int pixels_arg(struct conn *c, GLenum format, GLenum type, GLsizei w, GLsizei h, GLsizei d, const void **px)
{
    size_t n;
    int kind;
    uint64_t off = 0;
    const void *data = rd_any(c, &n, &kind, &off);
    if (c->bad) return -1;
    if (kind == 2) {
        *px = (const void *)(uintptr_t)off;
        return 0;
    }
    if (kind == 0) {
        *px = NULL;
        return 0;
    }
    kgl_pixel_store s;
    unpack_store(&s);
    size_t need = kgl_image_bytes(format, type, w, h, d, &s);
    if (need == (size_t)-1 || n < need) {
        kgpu_error(GL_INVALID_VALUE);
        return 1;
    }
    *px = data;
    return 0;
}

static int compressed_arg(struct conn *c, GLsizei size, const void **px)
{
    size_t n;
    int kind;
    uint64_t off = 0;
    const void *data = rd_any(c, &n, &kind, &off);
    if (c->bad) return -1;
    if (kind == 2) {
        *px = (const void *)(uintptr_t)off;
        return 0;
    }
    if (size < 0 || n < (size_t)size) {
        kgpu_error(GL_INVALID_VALUE);
        return 1;
    }
    *px = data;
    return 0;
}

/* indices: an offset into the element buffer, or data drawn from kgpu's own
 * buffer bound for this one call */
static int draw_indices(struct conn *c, GLsizei count, GLenum type, const void **idx, int *own)
{
    size_t n;
    int kind;
    uint64_t off = 0;
    const void *data = rd_any(c, &n, &kind, &off);
    *own = 0;
    if (c->bad) return -1;
    if (kind == 2) {
        *idx = (const void *)(uintptr_t)off;
        return 0;
    }
    size_t need = count > 0 ? (size_t)count * kgl_index_bytes(type) : 0;
    if (!kgl_index_bytes(type) || n < need) {
        kgpu_error(GL_INVALID_VALUE);
        return 1;
    }
    if (!scratch_ebo) glGenBuffers(1, &scratch_ebo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, scratch_ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)need, data, GL_STREAM_DRAW);
    *idx = NULL;
    *own = 1;
    return 0;
}

static void draw_done(int own)
{
    if (own) glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0); /* the vertex array had none */
}

/* the values of the uniform at location */
static size_t uniform_bytes(GLuint program, GLint location)
{
    GLint n = 0, maxlen = 0;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &n);
    glGetProgramiv(program, GL_ACTIVE_UNIFORM_MAX_LENGTH, &maxlen);
    if (n <= 0 || maxlen <= 0) return 0;
    char *name = malloc((size_t)maxlen + 16);
    size_t bytes = 0;
    for (GLint i = 0; name && i < n && !bytes; i++) {
        GLint size;
        GLenum type;
        glGetActiveUniform(program, (GLuint)i, maxlen, NULL, &size, &type, name);
        char *br = strchr(name, '[');
        if (br) *br = 0;
        GLint base = glGetUniformLocation(program, name);
        if (base < 0 || location < base || location >= base + size) continue;
        switch (type) {
        case GL_FLOAT_VEC2: case GL_INT_VEC2: case GL_UNSIGNED_INT_VEC2: case GL_BOOL_VEC2: bytes = 8; break;
        case GL_FLOAT_VEC3: case GL_INT_VEC3: case GL_UNSIGNED_INT_VEC3: case GL_BOOL_VEC3: bytes = 12; break;
        case GL_FLOAT_VEC4: case GL_INT_VEC4: case GL_UNSIGNED_INT_VEC4: case GL_BOOL_VEC4: case GL_FLOAT_MAT2: bytes = 16; break;
        case GL_FLOAT_MAT2x3: case GL_FLOAT_MAT3x2: bytes = 24; break;
        case GL_FLOAT_MAT2x4: case GL_FLOAT_MAT4x2: bytes = 32; break;
        case GL_FLOAT_MAT3: bytes = 36; break;
        case GL_FLOAT_MAT3x4: case GL_FLOAT_MAT4x3: bytes = 48; break;
        case GL_FLOAT_MAT4: bytes = 64; break;
        default: bytes = 4; break;
        }
    }
    free(name);
    return bytes;
}

/* count strings of a record */
static const GLchar **rd_names(struct conn *c, GLsizei *count)
{
    uint64_t n = rd(c);
    if (c->bad || n > 4096) {
        c->bad = 1;
        return NULL;
    }
    const GLchar **v = calloc(n ? n : 1, sizeof *v);
    if (!v) die("out of memory");
    for (uint64_t i = 0; i < n; i++) {
        size_t len;
        const char *s = rd_data(c, &len);
        if (c->bad || !s || !len || s[len - 1]) {
            c->bad = 1;
            free(v);
            return NULL;
        }
        v[i] = s;
    }
    *count = (GLsizei)n;
    return v;
}

#define glGetError kgpu_get_error
#define glGetIntegerv kgpu_get_integerv

static int special(struct conn *c, int op)
{
    switch (op) {
    case KGL_OP_GetString: case KGL_OP_GetStringi: {
        c->sync = 1;
        GLenum name = (GLenum)rd(c);
        GLuint index = op == KGL_OP_GetStringi ? (GLuint)rd(c) : 0;
        if (c->bad) return -1;
        const GLubyte *s = op == KGL_OP_GetStringi ? (index ? glGetStringi(name, index - 1) : NULL) : glGetString(name);
        reply_result(c, s != NULL);
        reply_out(c, s, s ? strlen((const char *)s) : 0);
        reply_send(c);
        return 0;
    }
    case KGL_OP_MapBufferRange: { /* a read of the range (the program keeps its own copy) */
        c->sync = 1;
        GLenum target = (GLenum)rd(c);
        GLintptr offset = (GLintptr)rd(c);
        GLsizeiptr length = (GLsizeiptr)rd(c);
        if (c->bad) return -1;
        void *m = length > 0 && (size_t)length <= MAX_OUT ? glMapBufferRange(target, offset, length, GL_MAP_READ_BIT) : NULL;
        reply_result(c, m != NULL);
        reply_out(c, m, m ? (size_t)length : 0);
        if (m) glUnmapBuffer(target);
        reply_send(c);
        return 0;
    }
    case KGL_OP_GetVertexAttribPointerv: {
        c->sync = 1;
        GLuint index = (GLuint)rd(c);
        GLenum pname = (GLenum)rd(c);
        if (c->bad) return -1;
        void *p = NULL;
        glGetVertexAttribPointerv(index, pname, &p);
        reply_result(c, (uint64_t)(uintptr_t)p);
        reply_send(c);
        return 0;
    }
    case KGL_OP_ShaderSource: {
        GLuint shader = (GLuint)rd(c);
        size_t n;
        const GLchar *src = rd_data(c, &n);
        if (c->bad) return -1;
        if (!src || !n || src[n - 1]) {
            kgpu_error(GL_INVALID_VALUE);
            return 0;
        }
        glShaderSource(shader, 1, &src, NULL);
        return 0;
    }
    case KGL_OP_TransformFeedbackVaryings: {
        GLuint program = (GLuint)rd(c);
        GLenum mode = (GLenum)rd(c);
        GLsizei count = 0;
        const GLchar **v = rd_names(c, &count);
        if (!v) return -1;
        glTransformFeedbackVaryings(program, count, v, mode);
        free(v);
        return 0;
    }
    case KGL_OP_GetUniformIndices: {
        c->sync = 1;
        GLuint program = (GLuint)rd(c);
        GLsizei count = 0;
        const GLchar **v = rd_names(c, &count);
        if (!v) return -1;
        GLuint *idx = out_buf(c, (size_t)count * 4);
        if (!idx) return -1;
        glGetUniformIndices(program, count, v, idx);
        free(v);
        reply_result(c, 0);
        reply_out(c, idx, (size_t)count * 4);
        reply_send(c);
        return 0;
    }
    case KGL_OP_VertexAttribPointer: {
        GLuint index = (GLuint)rd(c);
        GLint size = (GLint)rd(c);
        GLenum type = (GLenum)rd(c);
        GLboolean norm = (GLboolean)rd(c);
        GLsizei stride = (GLsizei)rd(c);
        uint64_t off = rd(c);
        if (c->bad) return -1;
        glVertexAttribPointer(index, size, type, norm, stride, (const void *)(uintptr_t)off);
        return 0;
    }
    case KGL_OP_VertexAttribIPointer: {
        GLuint index = (GLuint)rd(c);
        GLint size = (GLint)rd(c);
        GLenum type = (GLenum)rd(c);
        GLsizei stride = (GLsizei)rd(c);
        uint64_t off = rd(c);
        if (c->bad) return -1;
        glVertexAttribIPointer(index, size, type, stride, (const void *)(uintptr_t)off);
        return 0;
    }
    case KGL_OP_DrawElements: case KGL_OP_DrawRangeElements: case KGL_OP_DrawElementsInstanced: {
        GLenum mode = (GLenum)rd(c);
        GLuint start = 0, end = 0;
        if (op == KGL_OP_DrawRangeElements) {
            start = (GLuint)rd(c);
            end = (GLuint)rd(c);
        }
        GLsizei count = (GLsizei)rd(c);
        GLenum type = (GLenum)rd(c);
        const void *idx;
        int own, r = draw_indices(c, count, type, &idx, &own);
        GLsizei inst = op == KGL_OP_DrawElementsInstanced ? (GLsizei)rd(c) : 0;
        if (r < 0 || c->bad) return -1;
        if (r) return 0;
        if (op == KGL_OP_DrawElements) glDrawElements(mode, count, type, idx);
        else if (op == KGL_OP_DrawRangeElements) glDrawRangeElements(mode, start, end, count, type, idx);
        else glDrawElementsInstanced(mode, count, type, idx, inst);
        draw_done(own);
        return 0;
    }
    case KGL_OP_TexImage2D: case KGL_OP_TexSubImage2D: {
        GLenum target = (GLenum)rd(c);
        GLint level = (GLint)rd(c);
        GLint a = (GLint)rd(c), b = (GLint)rd(c); /* internalformat, width / xoffset, yoffset */
        GLint e = (GLint)rd(c), f = (GLint)rd(c); /* height, border / width, height */
        GLint g = op == KGL_OP_TexImage2D ? 0 : 0;
        GLenum format = (GLenum)rd(c), type = (GLenum)rd(c);
        (void)g;
        GLsizei w = op == KGL_OP_TexImage2D ? b : e, h = op == KGL_OP_TexImage2D ? e : f;
        const void *px;
        int r = pixels_arg(c, format, type, w, h, 1, &px);
        if (r < 0) return -1;
        if (r) return 0;
        if (op == KGL_OP_TexImage2D) glTexImage2D(target, level, a, b, e, f, format, type, px);
        else glTexSubImage2D(target, level, a, b, e, f, format, type, px);
        return 0;
    }
    case KGL_OP_TexImage3D: {
        GLenum target = (GLenum)rd(c);
        GLint level = (GLint)rd(c), ifmt = (GLint)rd(c);
        GLsizei w = (GLsizei)rd(c), h = (GLsizei)rd(c), d = (GLsizei)rd(c);
        GLint border = (GLint)rd(c);
        GLenum format = (GLenum)rd(c), type = (GLenum)rd(c);
        const void *px;
        int r = pixels_arg(c, format, type, w, h, d, &px);
        if (r < 0) return -1;
        if (!r) glTexImage3D(target, level, ifmt, w, h, d, border, format, type, px);
        return 0;
    }
    case KGL_OP_TexSubImage3D: {
        GLenum target = (GLenum)rd(c);
        GLint level = (GLint)rd(c), x = (GLint)rd(c), y = (GLint)rd(c), z = (GLint)rd(c);
        GLsizei w = (GLsizei)rd(c), h = (GLsizei)rd(c), d = (GLsizei)rd(c);
        GLenum format = (GLenum)rd(c), type = (GLenum)rd(c);
        const void *px;
        int r = pixels_arg(c, format, type, w, h, d, &px);
        if (r < 0) return -1;
        if (!r) glTexSubImage3D(target, level, x, y, z, w, h, d, format, type, px);
        return 0;
    }
    case KGL_OP_CompressedTexImage2D: {
        GLenum target = (GLenum)rd(c);
        GLint level = (GLint)rd(c);
        GLenum ifmt = (GLenum)rd(c);
        GLsizei w = (GLsizei)rd(c), h = (GLsizei)rd(c);
        GLint border = (GLint)rd(c);
        GLsizei size = (GLsizei)rd(c);
        const void *px;
        int r = compressed_arg(c, size, &px);
        if (r < 0) return -1;
        if (!r) glCompressedTexImage2D(target, level, ifmt, w, h, border, size, px);
        return 0;
    }
    case KGL_OP_CompressedTexSubImage2D: {
        GLenum target = (GLenum)rd(c);
        GLint level = (GLint)rd(c), x = (GLint)rd(c), y = (GLint)rd(c);
        GLsizei w = (GLsizei)rd(c), h = (GLsizei)rd(c);
        GLenum format = (GLenum)rd(c);
        GLsizei size = (GLsizei)rd(c);
        const void *px;
        int r = compressed_arg(c, size, &px);
        if (r < 0) return -1;
        if (!r) glCompressedTexSubImage2D(target, level, x, y, w, h, format, size, px);
        return 0;
    }
    case KGL_OP_CompressedTexImage3D: {
        GLenum target = (GLenum)rd(c);
        GLint level = (GLint)rd(c);
        GLenum ifmt = (GLenum)rd(c);
        GLsizei w = (GLsizei)rd(c), h = (GLsizei)rd(c), d = (GLsizei)rd(c);
        GLint border = (GLint)rd(c);
        GLsizei size = (GLsizei)rd(c);
        const void *px;
        int r = compressed_arg(c, size, &px);
        if (r < 0) return -1;
        if (!r) glCompressedTexImage3D(target, level, ifmt, w, h, d, border, size, px);
        return 0;
    }
    case KGL_OP_CompressedTexSubImage3D: {
        GLenum target = (GLenum)rd(c);
        GLint level = (GLint)rd(c), x = (GLint)rd(c), y = (GLint)rd(c), z = (GLint)rd(c);
        GLsizei w = (GLsizei)rd(c), h = (GLsizei)rd(c), d = (GLsizei)rd(c);
        GLenum format = (GLenum)rd(c);
        GLsizei size = (GLsizei)rd(c);
        const void *px;
        int r = compressed_arg(c, size, &px);
        if (r < 0) return -1;
        if (!r) glCompressedTexSubImage3D(target, level, x, y, z, w, h, d, format, size, px);
        return 0;
    }
    case KGL_OP_ReadPixels: {
        GLint x = (GLint)rd(c), y = (GLint)rd(c);
        GLsizei w = (GLsizei)rd(c), h = (GLsizei)rd(c);
        GLenum format = (GLenum)rd(c), type = (GLenum)rd(c);
        uint64_t hd = rd(c);
        if (c->bad) return -1;
        if (hd >> 32 == 2) { /* into the pack buffer */
            uint64_t off = rd(c);
            if (c->bad) return -1;
            glReadPixels(x, y, w, h, format, type, (void *)(uintptr_t)off);
            return 0;
        }
        if (hd >> 32 != 3) return -1;
        c->sync = 1;
        kgl_pixel_store s = {0};
        glGetIntegerv(GL_PACK_ALIGNMENT, &s.align);
        glGetIntegerv(GL_PACK_ROW_LENGTH, &s.row_length);
        glGetIntegerv(GL_PACK_SKIP_PIXELS, &s.skip_pixels);
        glGetIntegerv(GL_PACK_SKIP_ROWS, &s.skip_rows);
        size_t n = kgl_image_bytes(format, type, w, h, 1, &s);
        if (n == (size_t)-1) {
            kgpu_error(GL_INVALID_VALUE);
            return 0;
        }
        void *o = n ? out_buf(c, n) : NULL;
        if (n && !o) return -1;
        if (o) glReadPixels(x, y, w, h, format, type, o);
        reply_result(c, 0);
        reply_out(c, o, n);
        reply_send(c);
        return 0;
    }
    case KGL_OP_GetUniformfv: case KGL_OP_GetUniformiv: case KGL_OP_GetUniformuiv: {
        c->sync = 1;
        GLuint program = (GLuint)rd(c);
        GLint location = (GLint)rd(c);
        if (c->bad) return -1;
        size_t n = uniform_bytes(program, location);
        void *o = out_buf(c, 64);
        if (!o) return -1;
        if (n) {
            if (op == KGL_OP_GetUniformfv) glGetUniformfv(program, location, o);
            else if (op == KGL_OP_GetUniformiv) glGetUniformiv(program, location, o);
            else glGetUniformuiv(program, location, o);
        } else {
            kgpu_error(GL_INVALID_OPERATION);
        }
        reply_result(c, 0);
        reply_out(c, o, n);
        reply_send(c);
        return 0;
    }
    case KGL_OP_GetActiveUniformBlockiv: {
        c->sync = 1;
        GLuint program = (GLuint)rd(c), index = (GLuint)rd(c);
        GLenum pname = (GLenum)rd(c);
        if (c->bad) return -1;
        GLint count = 1;
        if (pname == GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES) {
            count = 0;
            glGetActiveUniformBlockiv(program, index, GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS, &count);
            if (count < 0 || count > 65536) count = 0;
        }
        void *o = out_buf(c, (size_t)(count ? count : 1) * 4);
        if (!o) return -1;
        if (count) glGetActiveUniformBlockiv(program, index, pname, o);
        reply_result(c, 0);
        reply_out(c, o, (size_t)count * 4);
        reply_send(c);
        return 0;
    }
    case KGL_OP_FenceSync: {
        c->sync = 1;
        GLenum cond = (GLenum)rd(c);
        GLbitfield flags = (GLbitfield)rd(c);
        if (c->bad) return -1;
        reply_result(c, sync_put(glFenceSync(cond, flags)));
        reply_send(c);
        return 0;
    }
    case KGL_OP_DeleteSync: {
        uint64_t h = rd(c);
        if (c->bad) return -1;
        GLsync s = sync_get(h);
        if (s) {
            glDeleteSync(s);
            syncs[h - 1] = NULL;
        }
        return 0;
    }
    case KGL_OP_IsSync: {
        c->sync = 1;
        uint64_t h = rd(c);
        if (c->bad) return -1;
        reply_result(c, sync_get(h) ? glIsSync(sync_get(h)) : GL_FALSE);
        reply_send(c);
        return 0;
    }
    case KGL_OP_ClientWaitSync: case KGL_OP_WaitSync: {
        uint64_t h = rd(c);
        GLbitfield flags = (GLbitfield)rd(c);
        GLuint64 timeout = rd(c);
        if (c->bad) return -1;
        GLsync s = sync_get(h);
        if (op == KGL_OP_WaitSync) {
            if (s) glWaitSync(s, flags, timeout);
            else kgpu_error(GL_INVALID_VALUE);
            return 0;
        }
        c->sync = 1;
        reply_result(c, s ? glClientWaitSync(s, flags, timeout) : GL_WAIT_FAILED);
        reply_send(c);
        return 0;
    }
    case KGL_OP_GetSynciv: {
        c->sync = 1;
        uint64_t h = rd(c);
        GLenum pname = (GLenum)rd(c);
        GLsizei count = (GLsizei)rd(c);
        if (c->bad) return -1;
        if (count < 0 || count > 64) count = 64;
        GLint v[64] = {0};
        GLsizei len = 0;
        GLsync s = sync_get(h);
        if (s) glGetSynciv(s, pname, count, &len, v);
        else kgpu_error(GL_INVALID_VALUE);
        reply_result(c, (uint64_t)len);
        reply_out(c, v, (size_t)count * 4);
        reply_send(c);
        return 0;
    }
    case KGL_OP_PRESENT:
        c->sync = 1;
        present();
        reply_result(c, 0);
        reply_send(c);
        return 0;
    case KGL_OP_RESIZE: {
        c->sync = 1;
        int w = (int)rd(c), h = (int)rd(c);
        if (c->bad || w <= 0 || h <= 0 || w > 16384 || h > 16384) return -1;
        munmap(frame, (size_t)fw * (size_t)fh * 4);
        frame = NULL;
        make_surface(w, h);
        map_frame();
        reply_result(c, 0);
        reply_send(c);
        return 0;
    }
    default:
        return 1; /* not one of these */
    }
}

static int dispatch(struct conn *c, int op)
{
    int r = special(c, op);
    if (r <= 0) return r;
    switch (op) {
#include "kgpu_gen.inc"
    default:
        return -1; /* no such operation */
    }
    return 0;
}

#undef glGetError
#undef glGetIntegerv

static void read_all(void *p, size_t n)
{
    char *s = p;
    while (n) {
        ssize_t r = read(CMD_FD, s, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) exit(0); /* the runtime closed the context */
        s += r;
        n -= (size_t)r;
    }
}

int main(int argc, char **argv)
{
    if (argc < 3) die("usage: kgpu W H (fd 3 commands, fd 4 frame)");
    int w = atoi(argv[1]), h = atoi(argv[2]);
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) die("bad size");
    init_egl(w, h);
    uint64_t *rec = NULL;
    size_t rec_cap = 0;
    struct conn c = {0};
    for (;;) {
        uint64_t hd;
        read_all(&hd, 8);
        size_t words = (size_t)(hd >> 32);
        int op = (int)(uint32_t)hd;
        if (words < 1 || words * 8 > MAX_RECORD) die("malformed record");
        if (words - 1 > rec_cap) {
            free(rec);
            rec_cap = words - 1;
            rec = malloc(rec_cap * 8 + 8);
            if (!rec) die("out of memory");
        }
        read_all(rec, (words - 1) * 8);
        c.p = rec;
        c.end = rec + (words - 1);
        c.bad = c.sync = c.sent = 0;
        c.rn = 0;
        int r = dispatch(&c, op);
        for (int i = 0; i < c.nouts; i++) free(c.outs[i]);
        c.nouts = 0;
        if (r < 0 || c.bad) die("malformed record");
        if (c.sync && !c.sent) reply_send(&c); /* refused: still an answer */
    }
}
