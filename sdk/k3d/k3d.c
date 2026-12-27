/* k3d: Kestrel's 3D library (see k3d.h, KST-233), on OpenGL ES 3 (libkgl).
 *
 * How it stays fast: k3d_draw only records (mesh, texture, matrix, colour).
 * At the end of the frame the records are culled against the view, sorted by
 * texture and mesh, their matrices and colours written into one instance
 * buffer (one upload), and each run of equal mesh and texture is one
 * glDrawElementsInstanced. See-through objects follow, sorted far to near.
 * 2D (rects, sprites, text) is one more buffer and one instanced call per
 * texture change. The GPU helper gets a handful of commands per frame. */
#include "k3d.h"

#include <GLES3/gl3.h>
#include <kestrel_gl.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kestrel.h"
#include "ui.h"
#include "k3d_font.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_SIMD           /* x86 intrinsics: not in verified code */
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_NO_FAILURE_STRINGS
#include "../../ports/stb/stb_image.h"

enum { CANVAS = 1 };

struct k3d_mesh_s { GLuint vao, vbo, ebo; int count; float radius; };
struct k3d_texture_s { GLuint id; int w, h; };

typedef struct { float r0[4], r1[4], r2[4]; uint8_t col[4]; } inst3;     /* 52 bytes: a 3x4 matrix and a colour */
typedef struct { k3d_mesh mesh; k3d_texture tex; inst3 in; float depth; } draw3;
typedef struct { float rect[4], uv[4]; uint8_t col[4]; } inst2;          /* 36 bytes */
typedef struct { k3d_texture tex; inst2 in; } draw2;

static struct {
    int win, w, h, open;
    const char *gpu;
    int64_t start, last_frame, fps_since;
    float dt;
    int fps, frames, limit;
    /* input */
    uint8_t down[512], hit[512];
    int mx, my, buttons, clicks, wheel;
    /* scene */
    k3d_vec3 eye, target;
    float fov;
    float sun[3], sun_col[3], amb[3], sky[3], fog[2];
    /* GPU objects */
    GLuint p3, p2, inst_buf, inst2_buf, quad_vao, quad_vbo;
    GLint u_vp, u_eye, u_sun, u_suncol, u_amb, u_fogcol, u_fog, u_screen;
    k3d_texture white, font;
    /* this frame's records */
    draw3 *d3; int n3, c3;
    draw2 *d2; int n2, c2;
    int *order; int corder;
    inst3 *ibuf; int cibuf;
    inst2 *ibuf2; int cibuf2;
} K = { .fov = 60, .limit = 60 };

/* ---- shaders ---- */
static const char *VS3 =
    "#version 300 es\n"
    "layout(location = 0) in vec3 pos;\n"
    "layout(location = 1) in vec3 nrm;\n"
    "layout(location = 2) in vec2 uv;\n"
    "layout(location = 3) in vec4 r0;\n"
    "layout(location = 4) in vec4 r1;\n"
    "layout(location = 5) in vec4 r2;\n"
    "layout(location = 6) in vec4 col;\n"
    "uniform mat4 vp;\n"
    "out vec3 vn; out vec2 vuv; out vec4 vcol; out vec3 vw;\n"
    "void main() {\n"
    "    vec4 p = vec4(pos, 1.0);\n"
    "    vec3 w = vec3(dot(r0, p), dot(r1, p), dot(r2, p));\n"
    "    vn = vec3(dot(r0.xyz, nrm), dot(r1.xyz, nrm), dot(r2.xyz, nrm));\n"
    "    vuv = uv; vcol = col; vw = w;\n"
    "    gl_Position = vp * vec4(w, 1.0);\n"
    "}\n";
static const char *FS3 =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform sampler2D tex;\n"
    "uniform highp vec3 eye;\nuniform vec3 sun, suncol, amb, fogcol;\n"
    "uniform vec2 fog;\n"
    "in vec3 vn; in vec2 vuv; in vec4 vcol; in highp vec3 vw;\n"
    "out vec4 frag;\n"
    "void main() {\n"
    "    vec4 t = texture(tex, vuv) * vcol;\n"
    "    float l = max(dot(normalize(vn), -sun), 0.0);\n"
    "    vec3 c = t.rgb * (amb + suncol * l);\n"
    "    if (fog.y > fog.x) c = mix(c, fogcol, clamp((distance(vw, eye) - fog.x) / (fog.y - fog.x), 0.0, 1.0));\n"
    "    frag = vec4(c, t.a);\n"
    "}\n";
static const char *VS2 =
    "#version 300 es\n"
    "layout(location = 0) in vec2 corner;\n"
    "layout(location = 1) in vec4 rect;\n"
    "layout(location = 2) in vec4 uvr;\n"
    "layout(location = 3) in vec4 col;\n"
    "uniform vec2 screen;\n"
    "out vec2 vuv; out vec4 vcol;\n"
    "void main() {\n"
    "    vec2 p = rect.xy + corner * rect.zw;\n"
    "    gl_Position = vec4(p.x / screen.x * 2.0 - 1.0, 1.0 - p.y / screen.y * 2.0, 0.0, 1.0);\n"
    "    vuv = mix(uvr.xy, uvr.zw, corner); vcol = col;\n"
    "}\n";
static const char *FS2 =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform sampler2D tex;\n"
    "in vec2 vuv; in vec4 vcol;\n"
    "out vec4 frag;\n"
    "void main() { frag = texture(tex, vuv) * vcol; }\n";

static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        printf("k3d: shader: %s\n", log);
    }
    return s;
}

static GLuint program(const char *vs, const char *fs) {
    GLuint p = glCreateProgram();
    glAttachShader(p, compile(GL_VERTEX_SHADER, vs));
    glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(p);
    return p;
}

static void rgb(unsigned c, float *o) {
    o[0] = (float)((c >> 16) & 255) / 255.0f, o[1] = (float)((c >> 8) & 255) / 255.0f, o[2] = (float)(c & 255) / 255.0f;
}
static void col4(unsigned c, uint8_t *o) {
    o[0] = (uint8_t)(c >> 16), o[1] = (uint8_t)(c >> 8), o[2] = (uint8_t)c, o[3] = (uint8_t)(255 - (c >> 24));
}

static void *grow(void *p, int *cap, int need, size_t size) {
    if (need <= *cap) return p;
    int c = *cap ? *cap : 256;
    while (c < need) c *= 2;
    *cap = c;
    return realloc(p, (size_t)c * size);
}

/* ---- vectors and matrices ---- */
k3d_vec3 k3d_add(k3d_vec3 a, k3d_vec3 b) { return k3d_v(a.x + b.x, a.y + b.y, a.z + b.z); }
k3d_vec3 k3d_sub(k3d_vec3 a, k3d_vec3 b) { return k3d_v(a.x - b.x, a.y - b.y, a.z - b.z); }
k3d_vec3 k3d_scale_v(k3d_vec3 a, float s) { return k3d_v(a.x * s, a.y * s, a.z * s); }
float k3d_dot(k3d_vec3 a, k3d_vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
k3d_vec3 k3d_cross(k3d_vec3 a, k3d_vec3 b) { return k3d_v(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
float k3d_length(k3d_vec3 a) { return sqrtf(k3d_dot(a, a)); }
k3d_vec3 k3d_normalize(k3d_vec3 a) { float l = k3d_length(a); return l > 0 ? k3d_scale_v(a, 1 / l) : a; }

k3d_mat4 k3d_identity(void) { k3d_mat4 r = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}; return r; }
k3d_mat4 k3d_translate(float x, float y, float z) { k3d_mat4 r = k3d_identity(); r.m[12] = x, r.m[13] = y, r.m[14] = z; return r; }
k3d_mat4 k3d_scale(float x, float y, float z) { k3d_mat4 r = k3d_identity(); r.m[0] = x, r.m[5] = y, r.m[10] = z; return r; }
k3d_mat4 k3d_rotate_x(float a) { k3d_mat4 r = k3d_identity(); float c = cosf(a), s = sinf(a); r.m[5] = c, r.m[6] = s, r.m[9] = -s, r.m[10] = c; return r; }
k3d_mat4 k3d_rotate_y(float a) { k3d_mat4 r = k3d_identity(); float c = cosf(a), s = sinf(a); r.m[0] = c, r.m[2] = -s, r.m[8] = s, r.m[10] = c; return r; }
k3d_mat4 k3d_rotate_z(float a) { k3d_mat4 r = k3d_identity(); float c = cosf(a), s = sinf(a); r.m[0] = c, r.m[1] = s, r.m[4] = -s, r.m[5] = c; return r; }
k3d_mat4 k3d_mul(k3d_mat4 a, k3d_mat4 b) {
    k3d_mat4 r;
    for (int c = 0; c < 4; c++)
        for (int i = 0; i < 4; i++)
            r.m[c * 4 + i] = a.m[i] * b.m[c * 4] + a.m[4 + i] * b.m[c * 4 + 1] + a.m[8 + i] * b.m[c * 4 + 2] + a.m[12 + i] * b.m[c * 4 + 3];
    return r;
}
k3d_mat4 k3d_place(float x, float y, float z, float yaw, float size) {
    float c = cosf(yaw) * size, s = sinf(yaw) * size;
    k3d_mat4 r = {{c, 0, -s, 0, 0, size, 0, 0, s, 0, c, 0, x, y, z, 1}};
    return r;
}

static k3d_mat4 perspective(float fovy, float aspect, float zn, float zf) {
    k3d_mat4 m = {{0}};
    float f = 1.0f / tanf(fovy / 2);
    m.m[0] = f / aspect, m.m[5] = f, m.m[10] = (zf + zn) / (zn - zf), m.m[11] = -1, m.m[14] = 2 * zf * zn / (zn - zf);
    return m;
}

static k3d_mat4 look_at(k3d_vec3 eye, k3d_vec3 at) {
    k3d_vec3 f = k3d_normalize(k3d_sub(at, eye)), up = k3d_v(0, 1, 0);
    if (fabsf(f.y) > 0.999f) up = k3d_v(0, 0, -1); /* looking straight down or up */
    k3d_vec3 s = k3d_normalize(k3d_cross(f, up)), u = k3d_cross(s, f);
    k3d_mat4 m = {{s.x, u.x, -f.x, 0, s.y, u.y, -f.y, 0, s.z, u.z, -f.z, 0, -k3d_dot(s, eye), -k3d_dot(u, eye), k3d_dot(f, eye), 1}};
    return m;
}

/* ---- meshes ---- */
k3d_mesh k3d_mesh_make(const k3d_vertex *v, int nv, const unsigned *idx, int ni) {
    if (!K.open || nv <= 0 || ni <= 0) return NULL;
    k3d_mesh m = calloc(1, sizeof *m);
    for (int i = 0; i < nv; i++) {
        float r = sqrtf(v[i].x * v[i].x + v[i].y * v[i].y + v[i].z * v[i].z);
        if (r > m->radius) m->radius = r;
    }
    m->count = ni;
    glGenVertexArrays(1, &m->vao);
    glBindVertexArray(m->vao);
    glGenBuffers(1, &m->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, m->vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)nv * sizeof *v), v, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof *v, (const void *)0);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof *v, (const void *)12);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof *v, (const void *)24);
    for (int a = 0; a < 3; a++) glEnableVertexAttribArray((GLuint)a);
    for (int a = 3; a < 7; a++) { glEnableVertexAttribArray((GLuint)a); glVertexAttribDivisor((GLuint)a, 1); }
    glGenBuffers(1, &m->ebo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m->ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((size_t)ni * sizeof *idx), idx, GL_STATIC_DRAW);
    glBindVertexArray(0);
    return m;
}

k3d_mesh k3d_cube(void) {
    static k3d_mesh m;
    if (m) return m;
    k3d_vertex v[24];
    unsigned idx[36];
    static const float n[6][3] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
    for (int f = 0; f < 6; f++) {
        float nx = n[f][0], ny = n[f][1], nz = n[f][2];
        /* two axes along the face */
        float ux = ny != 0 ? 1 : -nz, uy = 0, uz = ny != 0 ? 0 : nx;
        float vx = ny * 0, vy = ny != 0 ? 0 : 1, vz = ny != 0 ? -ny : 0;
        for (int k = 0; k < 4; k++) {
            float a = (k == 1 || k == 2) ? 0.5f : -0.5f, b = k >= 2 ? 0.5f : -0.5f;
            k3d_vertex *p = &v[f * 4 + k];
            p->x = nx * 0.5f + ux * a + vx * b, p->y = ny * 0.5f + uy * a + vy * b, p->z = nz * 0.5f + uz * a + vz * b;
            p->nx = nx, p->ny = ny, p->nz = nz, p->u = a + 0.5f, p->v = 0.5f - b;
        }
        static const unsigned q[6] = {0, 1, 2, 0, 2, 3}, qr[6] = {0, 2, 1, 0, 3, 2};
        k3d_vertex *a = &v[f * 4], *b = a + 1, *c = a + 2; /* counter-clockwise seen from outside */
        k3d_vec3 n2 = k3d_cross(k3d_v(b->x - a->x, b->y - a->y, b->z - a->z), k3d_v(c->x - a->x, c->y - a->y, c->z - a->z));
        const unsigned *o = n2.x * nx + n2.y * ny + n2.z * nz > 0 ? q : qr;
        for (int i = 0; i < 6; i++) idx[f * 6 + i] = (unsigned)(f * 4) + o[i];
    }
    return m = k3d_mesh_make(v, 24, idx, 36);
}

k3d_mesh k3d_sphere(void) {
    static k3d_mesh m;
    if (m) return m;
    enum { SEG = 32, RING = 16 };
    static k3d_vertex v[(SEG + 1) * (RING + 1)];
    static unsigned idx[SEG * RING * 6];
    int nv = 0, ni = 0;
    for (int r = 0; r <= RING; r++)
        for (int s = 0; s <= SEG; s++) {
            float th = (float)r / RING * 3.14159265f, ph = (float)s / SEG * 6.2831853f;
            float x = sinf(th) * cosf(ph), y = cosf(th), z = sinf(th) * sinf(ph);
            v[nv++] = (k3d_vertex){x * 0.5f, y * 0.5f, z * 0.5f, x, y, z, (float)s / SEG, (float)r / RING};
        }
    for (int r = 0; r < RING; r++)
        for (int s = 0; s < SEG; s++) {
            unsigned a = (unsigned)(r * (SEG + 1) + s), b = a + SEG + 1;
            idx[ni++] = a, idx[ni++] = a + 1, idx[ni++] = b;
            idx[ni++] = a + 1, idx[ni++] = b + 1, idx[ni++] = b;
        }
    return m = k3d_mesh_make(v, nv, idx, ni);
}

k3d_mesh k3d_plane(void) {
    static k3d_mesh m;
    if (m) return m;
    k3d_vertex v[4] = {{-0.5f, 0, 0.5f, 0, 1, 0, 0, 1}, {0.5f, 0, 0.5f, 0, 1, 0, 1, 1},
                       {0.5f, 0, -0.5f, 0, 1, 0, 1, 0}, {-0.5f, 0, -0.5f, 0, 1, 0, 0, 0}};
    unsigned idx[6] = {0, 1, 2, 0, 2, 3};
    return m = k3d_mesh_make(v, 4, idx, 6);
}

/* Wavefront OBJ: v, vt, vn and f (polygons as fans; v, v/t, v//n, v/t/n; negative indices) */
k3d_mesh k3d_load_obj(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    float *P = NULL, *T = NULL, *N = NULL;
    int np = 0, nt = 0, nn = 0, cp = 0, ct = 0, cn = 0;
    k3d_vertex *V = NULL;
    unsigned *I = NULL;
    int nv = 0, ni = 0, cv = 0, ci = 0;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        float a, b, c;
        if (line[0] == 'v' && line[1] == ' ' && sscanf(line + 2, "%f %f %f", &a, &b, &c) == 3) {
            P = grow(P, &cp, (np + 1) * 3, sizeof *P), P[np * 3] = a, P[np * 3 + 1] = b, P[np * 3 + 2] = c, np++;
        } else if (line[0] == 'v' && line[1] == 't' && sscanf(line + 3, "%f %f", &a, &b) == 2) {
            T = grow(T, &ct, (nt + 1) * 2, sizeof *T), T[nt * 2] = a, T[nt * 2 + 1] = 1 - b, nt++;
        } else if (line[0] == 'v' && line[1] == 'n' && sscanf(line + 3, "%f %f %f", &a, &b, &c) == 3) {
            N = grow(N, &cn, (nn + 1) * 3, sizeof *N), N[nn * 3] = a, N[nn * 3 + 1] = b, N[nn * 3 + 2] = c, nn++;
        } else if (line[0] == 'f' && line[1] == ' ') {
            int first = -1, prev = -1;
            for (char *p = line + 2; *p;) {
                while (*p == ' ' || *p == '\t') p++;
                if (!*p || *p == '\n' || *p == '\r') break;
                int vi = (int)strtol(p, &p, 10), ti = 0, ni2 = 0;
                if (*p == '/') { p++; if (*p != '/') ti = (int)strtol(p, &p, 10); if (*p == '/') { p++; ni2 = (int)strtol(p, &p, 10); } }
                while (*p && *p != ' ' && *p != '\t') p++;
                vi = vi < 0 ? np + vi : vi - 1, ti = ti < 0 ? nt + ti : ti - 1, ni2 = ni2 < 0 ? nn + ni2 : ni2 - 1;
                if (vi < 0 || vi >= np) continue;
                V = grow(V, &cv, nv + 1, sizeof *V);
                k3d_vertex *q = &V[nv];
                memset(q, 0, sizeof *q);
                q->x = P[vi * 3], q->y = P[vi * 3 + 1], q->z = P[vi * 3 + 2];
                if (ti >= 0 && ti < nt) q->u = T[ti * 2], q->v = T[ti * 2 + 1];
                if (ni2 >= 0 && ni2 < nn) q->nx = N[ni2 * 3], q->ny = N[ni2 * 3 + 1], q->nz = N[ni2 * 3 + 2];
                int cur = nv++;
                if (first < 0) first = cur;
                else if (prev >= 0 && prev != first) {
                    I = grow(I, &ci, ni + 3, sizeof *I);
                    I[ni++] = (unsigned)first, I[ni++] = (unsigned)prev, I[ni++] = (unsigned)cur;
                } else if (prev == first) {
                    /* second vertex: wait for the third */
                }
                prev = cur;
            }
        }
    }
    fclose(f);
    if (!nn) /* no normals in the file: each triangle's own */
        for (int i = 0; i + 2 < ni; i += 3) {
            k3d_vertex *a = &V[I[i]], *b = &V[I[i + 1]], *c = &V[I[i + 2]];
            k3d_vec3 n = k3d_normalize(k3d_cross(k3d_v(b->x - a->x, b->y - a->y, b->z - a->z), k3d_v(c->x - a->x, c->y - a->y, c->z - a->z)));
            a->nx = b->nx = c->nx = n.x, a->ny = b->ny = c->ny = n.y, a->nz = b->nz = c->nz = n.z;
        }
    k3d_mesh m = ni ? k3d_mesh_make(V, nv, I, ni) : NULL;
    free(P), free(T), free(N), free(V), free(I);
    return m;
}

/* ---- textures ---- */
k3d_texture k3d_texture_make(int w, int h, const unsigned char *rgba) {
    if (!K.open || w <= 0 || h <= 0) return NULL;
    k3d_texture t = calloc(1, sizeof *t);
    t->w = w, t->h = h;
    glGenTextures(1, &t->id);
    glBindTexture(GL_TEXTURE_2D, t->id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    int pow2 = !(w & (w - 1)) && !(h & (h - 1));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, pow2 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    if (pow2) glGenerateMipmap(GL_TEXTURE_2D);
    return t;
}

k3d_texture k3d_texture_load(const char *path) {
    int w, h, n;
    unsigned char *px = stbi_load(path, &w, &h, &n, 4);
    if (!px) return NULL;
    k3d_texture t = k3d_texture_make(w, h, px);
    stbi_image_free(px);
    return t;
}

k3d_texture k3d_checker(unsigned c1, unsigned c2, int squares) {
    enum { S = 256 };
    static unsigned char px[S * S * 4];
    if (squares < 1) squares = 8;
    uint8_t a[4], b[4];
    col4(c1, a), col4(c2, b);
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) memcpy(px + (y * S + x) * 4, ((x * squares / S) + (y * squares / S)) & 1 ? b : a, 4);
    return k3d_texture_make(S, S, px);
}

int k3d_texture_w(k3d_texture t) { return t ? t->w : 0; }
int k3d_texture_h(k3d_texture t) { return t ? t->h : 0; }

/* ---- the scene ---- */
void k3d_camera(k3d_vec3 eye, k3d_vec3 target) { K.eye = eye, K.target = target; }
void k3d_fov(float degrees) { K.fov = degrees > 1 && degrees < 179 ? degrees : 60; }
void k3d_sun(k3d_vec3 d, unsigned c) { d = k3d_normalize(d); K.sun[0] = d.x, K.sun[1] = d.y, K.sun[2] = d.z; rgb(c, K.sun_col); }
void k3d_ambient(unsigned c) { rgb(c, K.amb); }
void k3d_sky(unsigned c) { rgb(c, K.sky); }
void k3d_fog(float start, float end) { K.fog[0] = start, K.fog[1] = end; }

void k3d_draw_tex(k3d_mesh m, k3d_mat4 t, k3d_texture tex, unsigned color) {
    if (!m) return;
    K.d3 = grow(K.d3, &K.c3, K.n3 + 1, sizeof *K.d3);
    draw3 *d = &K.d3[K.n3++];
    d->mesh = m, d->tex = tex ? tex : K.white;
    for (int i = 0; i < 4; i++) d->in.r0[i] = t.m[i * 4], d->in.r1[i] = t.m[i * 4 + 1], d->in.r2[i] = t.m[i * 4 + 2];
    col4(color, d->in.col);
}

void k3d_draw(k3d_mesh m, k3d_mat4 t, unsigned color) { k3d_draw_tex(m, t, NULL, color); }

/* ---- 2D ---- */
static void add2(k3d_texture t, float x, float y, float w, float h, float u0, float v0, float u1, float v1, unsigned c) {
    K.d2 = grow(K.d2, &K.c2, K.n2 + 1, sizeof *K.d2);
    draw2 *d = &K.d2[K.n2++];
    d->tex = t ? t : K.white;
    d->in.rect[0] = x, d->in.rect[1] = y, d->in.rect[2] = w, d->in.rect[3] = h;
    d->in.uv[0] = u0, d->in.uv[1] = v0, d->in.uv[2] = u1, d->in.uv[3] = v1;
    col4(c, d->in.col);
}
void k3d_rect(float x, float y, float w, float h, unsigned c) { add2(NULL, x, y, w, h, 0, 0, 1, 1, c); }
void k3d_sprite(k3d_texture t, float x, float y, float w, float h, unsigned c) { add2(t, x, y, w, h, 0, 0, 1, 1, c); }
void k3d_sprite_part(k3d_texture t, int sx, int sy, int sw, int sh, float x, float y, float w, float h, unsigned c) {
    if (!t) return;
    add2(t, x, y, w, h, (float)sx / t->w, (float)sy / t->h, (float)(sx + sw) / t->w, (float)(sy + sh) / t->h, c);
}

void k3d_text(float x, float y, float size, unsigned color, const char *fmt, ...) {
    char s[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    if (size <= 0) size = 1;
    float cx = x;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '\n') { cx = x, y += K3D_FONT_H * size; continue; }
        int g = *p >= 32 && *p < 127 ? *p - 32 : '?' - 32;
        if (g) k3d_sprite_part(K.font, (g % 16) * K3D_FONT_W, (g / 16) * K3D_FONT_H, K3D_FONT_W, K3D_FONT_H,
                               cx, y, K3D_FONT_W * size, K3D_FONT_H * size, color);
        cx += K3D_FONT_W * size;
    }
}

/* ---- input ---- */
static int key_slot(int k) {
    if (k >= 'A' && k <= 'Z') k += 32;
    if (k >= 0 && k < 256) return k;
    if (k >= 0xff00 && k <= 0xffff) return 256 + (k & 0xff);
    return -1;
}
int k3d_key(int k) { int s = key_slot(k); return s >= 0 && K.down[s]; }
int k3d_pressed(int k) { int s = key_slot(k); return s >= 0 && K.hit[s]; }
int k3d_mouse_x(void) { return K.mx; }
int k3d_mouse_y(void) { return K.my; }
int k3d_mouse(int b) { return b >= 1 && b <= 3 && (K.buttons >> b & 1); }
int k3d_clicked(int b) { return b >= 1 && b <= 3 && (K.clicks >> b & 1); }
int k3d_wheel(void) { return K.wheel; }

static int events(int timeout_ms) {
    ui_event2 ev;
    int r;
    while ((r = ui_next(&ev, timeout_ms)) > 0) {
        timeout_ms = 0;
        int s;
        switch (ev.type) {
        case UI_EV_CLOSE: return 0;
        case UI_EV_KEY:
            if ((s = key_slot(ev.x)) >= 0) { if (!K.down[s] || !ev.extra) K.hit[s] = 1; K.down[s] = 1; }
            break;
        case UI_EV_KEY_UP:
            if ((s = key_slot(ev.x)) >= 0) K.down[s] = 0;
            break;
        case UI_EV_MOUSE_MOVE: K.mx = ev.x, K.my = ev.y; break;
        case UI_EV_MOUSE_DOWN: K.mx = ev.x, K.my = ev.y, K.buttons |= 1 << (ev.extra & 3), K.clicks |= 1 << (ev.extra & 3); break;
        case UI_EV_MOUSE_UP: K.buttons &= ~(1 << (ev.extra & 3)); break;
        case UI_EV_WHEEL: K.wheel += ev.extra; break;
        case UI_EV_RESIZE:
            if (ev.x > 0 && ev.y > 0 && (ev.x != K.w || ev.y != K.h)) {
                K.w = ev.x, K.h = ev.y;
                ui_place(K.win, CANVAS, 0, 0, K.w, K.h);
                kgl_resize(K.w, K.h);
            }
            break;
        }
    }
    return r >= 0;
}

/* ---- the frame ---- */
static int by_state(const void *a, const void *b) {
    const draw3 *x = &K.d3[*(const int *)a], *y = &K.d3[*(const int *)b];
    if (x->tex != y->tex) return x->tex < y->tex ? -1 : 1;
    if (x->mesh != y->mesh) return x->mesh < y->mesh ? -1 : 1;
    return 0;
}
static int far_first(const void *a, const void *b) {
    float x = K.d3[*(const int *)a].depth, y = K.d3[*(const int *)b].depth;
    return x < y ? 1 : x > y ? -1 : 0;
}

/* draws K.order[0, n) (already sorted): one instanced call per run of equal mesh and texture */
static void draw_runs(int n, int base) {
    GLuint bound_tex = 0;
    for (int i = 0; i < n;) {
        const draw3 *d = &K.d3[K.order[i]];
        int j = i + 1;
        while (j < n && K.d3[K.order[j]].mesh == d->mesh && K.d3[K.order[j]].tex == d->tex) j++;
        glBindVertexArray(d->mesh->vao);
        size_t off = (size_t)(base + i) * sizeof(inst3);
        glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(inst3), (const void *)off);
        glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(inst3), (const void *)(off + 16));
        glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, sizeof(inst3), (const void *)(off + 32));
        glVertexAttribPointer(6, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(inst3), (const void *)(off + 48));
        if (d->tex->id != bound_tex) glBindTexture(GL_TEXTURE_2D, bound_tex = d->tex->id);
        glDrawElementsInstanced(GL_TRIANGLES, d->mesh->count, GL_UNSIGNED_INT, (const void *)0, j - i);
        i = j;
    }
}

static void render(void) {
    glViewport(0, 0, K.w, K.h);
    glClearColor(K.sky[0], K.sky[1], K.sky[2], 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (K.n3) {
        float aspect = (float)K.w / (float)(K.h ? K.h : 1);
        k3d_mat4 vp = k3d_mul(perspective(K.fov * 3.14159265f / 180, aspect, 0.1f, 1000), look_at(K.eye, K.target));
        /* the view's six planes (Gribb/Hartmann): rows of vp added and subtracted */
        float pl[6][4];
        for (int k = 0; k < 3; k++)
            for (int s = 0; s < 2; s++)
                for (int c = 0; c < 4; c++) pl[k * 2 + s][c] = vp.m[c * 4 + 3] + (s ? -1.0f : 1.0f) * vp.m[c * 4 + k];
        K.order = grow(K.order, &K.corder, K.n3, sizeof *K.order);
        int nsolid = 0, nclear = 0;
        k3d_vec3 fwd = k3d_normalize(k3d_sub(K.target, K.eye));
        for (int i = 0; i < K.n3; i++) { /* cull, and split solid from see-through */
            draw3 *d = &K.d3[i];
            float cx = d->in.r0[3], cy = d->in.r1[3], cz = d->in.r2[3];
            float sx = d->in.r0[0] * d->in.r0[0] + d->in.r1[0] * d->in.r1[0] + d->in.r2[0] * d->in.r2[0];
            float sy = d->in.r0[1] * d->in.r0[1] + d->in.r1[1] * d->in.r1[1] + d->in.r2[1] * d->in.r2[1];
            float sz = d->in.r0[2] * d->in.r0[2] + d->in.r1[2] * d->in.r1[2] + d->in.r2[2] * d->in.r2[2];
            float m2 = sx > sy ? sx : sy; if (sz > m2) m2 = sz;
            float r = d->mesh->radius * sqrtf(m2);
            int out = 0;
            for (int p = 0; p < 6 && !out; p++) {
                float dist = pl[p][0] * cx + pl[p][1] * cy + pl[p][2] * cz + pl[p][3];
                float len = sqrtf(pl[p][0] * pl[p][0] + pl[p][1] * pl[p][1] + pl[p][2] * pl[p][2]);
                out = dist < -r * len;
            }
            if (out) continue;
            if (d->in.col[3] == 255) K.order[nsolid++] = i;
            else {
                d->depth = k3d_dot(k3d_sub(k3d_v(cx, cy, cz), K.eye), fwd);
                K.order[K.n3 - 1 - nclear++] = i;
            }
        }
        qsort(K.order, (size_t)nsolid, sizeof *K.order, by_state);
        int *clear = K.order + K.n3 - nclear;
        qsort(clear, (size_t)nclear, sizeof *K.order, far_first);
        memmove(K.order + nsolid, clear, (size_t)nclear * sizeof *K.order);
        int n = nsolid + nclear;
        K.ibuf = grow(K.ibuf, &K.cibuf, n ? n : 1, sizeof *K.ibuf);
        for (int i = 0; i < n; i++) K.ibuf[i] = K.d3[K.order[i]].in;
        glUseProgram(K.p3);
        glUniformMatrix4fv(K.u_vp, 1, GL_FALSE, vp.m);
        glUniform3f(K.u_eye, K.eye.x, K.eye.y, K.eye.z);
        glUniform3fv(K.u_sun, 1, K.sun);
        glUniform3fv(K.u_suncol, 1, K.sun_col);
        glUniform3fv(K.u_amb, 1, K.amb);
        glUniform3fv(K.u_fogcol, 1, K.sky);
        glUniform2fv(K.u_fog, 1, K.fog);
        glBindBuffer(GL_ARRAY_BUFFER, K.inst_buf);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)(n ? n : 1) * sizeof(inst3)), K.ibuf, GL_STREAM_DRAW);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_CULL_FACE);
        draw_runs(nsolid, 0);
        if (nclear) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            int *o = K.order;
            K.order += nsolid;
            draw_runs(nclear, nsolid);
            K.order = o;
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
        }
        glDisable(GL_CULL_FACE);
    }
    if (K.n2) { /* 2D on top, in the order drawn: one call per change of texture */
        K.ibuf2 = grow(K.ibuf2, &K.cibuf2, K.n2, sizeof *K.ibuf2);
        for (int i = 0; i < K.n2; i++) K.ibuf2[i] = K.d2[i].in;
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(K.p2);
        glUniform2f(K.u_screen, (float)K.w, (float)K.h);
        glBindVertexArray(K.quad_vao);
        glBindBuffer(GL_ARRAY_BUFFER, K.inst2_buf);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)K.n2 * sizeof(inst2)), K.ibuf2, GL_STREAM_DRAW);
        for (int i = 0; i < K.n2;) {
            int j = i + 1;
            while (j < K.n2 && K.d2[j].tex == K.d2[i].tex) j++;
            size_t off = (size_t)i * sizeof(inst2);
            glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(inst2), (const void *)off);
            glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(inst2), (const void *)(off + 16));
            glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(inst2), (const void *)(off + 32));
            glBindTexture(GL_TEXTURE_2D, K.d2[i].tex->id);
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, j - i);
            i = j;
        }
        glDisable(GL_BLEND);
    }
    K.n3 = K.n2 = 0;
}

int k3d_frame(void) {
    if (!K.open) return 0;
    int64_t now = k_now_ms();
    if (K.last_frame) {
        render();
        kgl_present();
        K.frames++;
        /* cleared before the wait: what is pressed during it counts for the next frame */
        memset(K.hit, 0, sizeof K.hit);
        K.clicks = 0, K.wheel = 0;
        if (K.limit > 0) { /* wait for the next frame's time, taking events meanwhile */
            int64_t due = K.last_frame + 1000 / K.limit;
            while ((now = k_now_ms()) < due)
                if (!events((int)(due - now))) { k3d_close(); return 0; }
        }
        now = k_now_ms();
    }
    if (!events(0)) { k3d_close(); return 0; }
    K.dt = K.last_frame ? (float)(now - K.last_frame) / 1000.0f : 0;
    if (K.dt > 0.25f) K.dt = 0.25f; /* after a pause: no huge jumps */
    K.last_frame = now;
    if (now - K.fps_since >= 1000) { K.fps = K.frames * 1000 / (int)(now - K.fps_since), K.frames = 0, K.fps_since = now; }
    return 1;
}

void k3d_fps_limit(int fps) { K.limit = fps > 0 ? fps : 0; }
float k3d_time(void) { return (float)(k_now_ms() - K.start) / 1000.0f; }
float k3d_dt(void) { return K.dt; }
int k3d_fps(void) { return K.fps; }
int k3d_width(void) { return K.w; }
int k3d_height(void) { return K.h; }
const char *k3d_gpu(void) { return K.gpu ? K.gpu : ""; }

int k3d_open(const char *title, int w, int h) {
    if (K.open) return 0;
    K.win = ui_window(title, w, h, UI_CLIENT_SIZE);
    if (K.win < 0) return K.win;
    ui_control(K.win, UI_CANVAS, 0, 0, w, h, "", CANVAS);
    ui_set_value(K.win, CANVAS, UI_CANVAS_KEYS); /* every key, and the keyboard */
    int r = kgl_open(K.win, CANVAS, w, h);
    if (r < 0) { ui_close(K.win); return r; }
    K.open = 1, K.w = w, K.h = h;
    K.gpu = kgl_renderer();
    K.start = K.fps_since = k_now_ms();
    k3d_sun(k3d_v(-0.4f, -1, -0.3f), 0xFFFFFF);
    k3d_ambient(0x404850);
    k3d_sky(0x8CB4E0);
    K.eye = k3d_v(0, 2, 6);
    K.p3 = program(VS3, FS3);
    K.u_vp = glGetUniformLocation(K.p3, "vp"), K.u_eye = glGetUniformLocation(K.p3, "eye");
    K.u_sun = glGetUniformLocation(K.p3, "sun"), K.u_suncol = glGetUniformLocation(K.p3, "suncol");
    K.u_amb = glGetUniformLocation(K.p3, "amb"), K.u_fogcol = glGetUniformLocation(K.p3, "fogcol");
    K.u_fog = glGetUniformLocation(K.p3, "fog");
    K.p2 = program(VS2, FS2);
    K.u_screen = glGetUniformLocation(K.p2, "screen");
    glGenBuffers(1, &K.inst_buf);
    glGenBuffers(1, &K.inst2_buf);
    static const float quad[8] = {0, 0, 1, 0, 0, 1, 1, 1};
    glGenVertexArrays(1, &K.quad_vao);
    glBindVertexArray(K.quad_vao);
    glGenBuffers(1, &K.quad_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, K.quad_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (const void *)0);
    glEnableVertexAttribArray(0);
    for (int a = 1; a < 4; a++) { glEnableVertexAttribArray((GLuint)a); glVertexAttribDivisor((GLuint)a, 1); }
    glBindVertexArray(0);
    static const unsigned char white[4] = {255, 255, 255, 255};
    K.white = k3d_texture_make(1, 1, white);
    /* the font: 16 x 6 glyphs of 8 x 15, white with alpha */
    enum { FW = 16 * K3D_FONT_W, FH = 6 * K3D_FONT_H };
    static unsigned char atlas[FW * FH * 4];
    for (int g = 0; g < 95; g++)
        for (int y = 0; y < K3D_FONT_H; y++)
            for (int x = 0; x < K3D_FONT_W; x++) {
                unsigned char *p = atlas + (((g / 16) * K3D_FONT_H + y) * FW + (g % 16) * K3D_FONT_W + x) * 4;
                p[0] = p[1] = p[2] = 255, p[3] = k3d_font[g][y] & (0x80 >> x) ? 255 : 0;
            }
    K.font = k3d_texture_make(FW, FH, atlas);
    glBindTexture(GL_TEXTURE_2D, K.font->id); /* sharp pixels */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return 0;
}

void k3d_close(void) {
    if (!K.open) return;
    kgl_close();
    ui_close(K.win);
    K.open = 0;
}
