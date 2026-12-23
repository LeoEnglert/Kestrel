/* cube: Kestrel's GPU demo (KST-231). A lit, turning cube drawn with OpenGL
 * ES 3 by the graphics card (or by the CPU when the computer has none):
 * vertex buffer, index array, shaders, depth test. The title shows the
 * frames per second and the GPU. */
#include <GLES3/gl3.h>
#include <kestrel_gl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "kestrel.h"

enum { CANVAS = 1 };

static const char *VS =
    "#version 300 es\n"
    "layout(location = 0) in vec3 pos;\n"
    "layout(location = 1) in vec3 normal;\n"
    "uniform mat4 mvp;\n"
    "uniform mat4 model;\n"
    "out vec3 n;\n"
    "out vec3 col;\n"
    "void main() {\n"
    "    gl_Position = mvp * vec4(pos, 1.0);\n"
    "    n = mat3(model) * normal;\n"
    "    col = abs(normal) * 0.6 + 0.3;\n"
    "}\n";
static const char *FS =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec3 n;\n"
    "in vec3 col;\n"
    "out vec4 frag;\n"
    "void main() {\n"
    "    float l = max(dot(normalize(n), normalize(vec3(0.4, 0.7, 0.6))), 0.0);\n"
    "    frag = vec4(col * (0.25 + 0.75 * l), 1.0);\n"
    "}\n";

/* 6 faces x 4 corners: position, normal */
static const float VERTS[] = {
    -1,-1, 1, 0,0,1,   1,-1, 1, 0,0,1,   1, 1, 1, 0,0,1,  -1, 1, 1, 0,0,1,
     1,-1,-1, 0,0,-1, -1,-1,-1, 0,0,-1, -1, 1,-1, 0,0,-1,  1, 1,-1, 0,0,-1,
    -1,-1,-1, -1,0,0, -1,-1, 1, -1,0,0, -1, 1, 1, -1,0,0, -1, 1,-1, -1,0,0,
     1,-1, 1, 1,0,0,   1,-1,-1, 1,0,0,   1, 1,-1, 1,0,0,   1, 1, 1, 1,0,0,
    -1, 1, 1, 0,1,0,   1, 1, 1, 0,1,0,   1, 1,-1, 0,1,0,  -1, 1,-1, 0,1,0,
    -1,-1,-1, 0,-1,0,  1,-1,-1, 0,-1,0,  1,-1, 1, 0,-1,0, -1,-1, 1, 0,-1,0,
};
static unsigned short INDICES[36];

static void mat_mul(float *r, const float *a, const float *b) /* column-major */
{
    float t[16];
    for (int c = 0; c < 4; c++)
        for (int i = 0; i < 4; i++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[k * 4 + i] * b[c * 4 + k];
            t[c * 4 + i] = s;
        }
    memcpy(r, t, sizeof t);
}

static void perspective(float *m, float fovy, float aspect, float zn, float zf)
{
    float f = 1.0f / tanf(fovy / 2);
    memset(m, 0, 16 * sizeof *m);
    m[0] = f / aspect;
    m[5] = f;
    m[10] = (zf + zn) / (zn - zf);
    m[11] = -1;
    m[14] = 2 * zf * zn / (zn - zf);
}

static void rotation(float *m, float ax, float ay)
{
    float cx = cosf(ax), sx = sinf(ax), cy = cosf(ay), sy = sinf(ay);
    float rx[16] = {1, 0, 0, 0, 0, cx, sx, 0, 0, -sx, cx, 0, 0, 0, 0, 1};
    float ry[16] = {cy, 0, -sy, 0, 0, 1, 0, 0, sy, 0, cy, 0, 0, 0, 0, 1};
    mat_mul(m, ry, rx);
}

static GLuint shader(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        printf("cube: shader: %s\n", log);
    }
    return s;
}

int main(void)
{
    int w = 640, h = 480;
    int win = ui_window("Cube", w, h, UI_CLIENT_SIZE);
    ui_control(win, UI_CANVAS, 0, 0, w, h, "", CANVAS);
    int r = kgl_open(win, CANVAS, w, h);
    if (r < 0) {
        printf("cube: no GPU (%d)\n", r);
        return 1;
    }
    char title[160];
    const char *gpu = kgl_renderer();
    printf("cube: %s\n", gpu ? gpu : "?");

    GLuint prog = glCreateProgram();
    glAttachShader(prog, shader(GL_VERTEX_SHADER, VS));
    glAttachShader(prog, shader(GL_FRAGMENT_SHADER, FS));
    glLinkProgram(prog);
    glUseProgram(prog);
    GLint u_mvp = glGetUniformLocation(prog, "mvp"), u_model = glGetUniformLocation(prog, "model");

    for (int f = 0; f < 6; f++) {
        static const unsigned short q[6] = {0, 1, 2, 0, 2, 3};
        for (int i = 0; i < 6; i++) INDICES[f * 6 + i] = (unsigned short)(f * 4 + q[i]);
    }
    GLuint vao, vbo;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof VERTS, VERTS, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (const void *)0);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (const void *)12);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnable(GL_DEPTH_TEST);
    glClearColor(0.10f, 0.14f, 0.24f, 1);

    int64_t start = k_now_ms(), last = start;
    int frames = 0;
    for (;;) {
        ui_event2 ev;
        int quit = 0;
        while (ui_next(&ev, 0) > 0) {
            if (ev.type == UI_EV_CLOSE) quit = 1;
            if (ev.type == UI_EV_RESIZE && ev.x > 0 && ev.y > 0 && (ev.x != w || ev.y != h)) {
                w = ev.x, h = ev.y;
                ui_place(win, CANVAS, 0, 0, w, h);
                kgl_resize(w, h);
            }
        }
        if (quit) break;
        int64_t now = k_now_ms();
        float t = (float)(now - start) / 1000.0f;
        float model[16], proj[16], view[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, -5, 1}, mvp[16];
        rotation(model, t * 0.7f, t);
        perspective(proj, 0.9f, (float)w / (float)h, 0.1f, 50);
        mat_mul(mvp, view, model);
        mat_mul(mvp, proj, mvp);
        glViewport(0, 0, w, h);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glUniformMatrix4fv(u_mvp, 1, GL_FALSE, mvp);
        glUniformMatrix4fv(u_model, 1, GL_FALSE, model);
        glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, INDICES);
        kgl_present();
        frames++;
        if (now - last >= 1000) {
            snprintf(title, sizeof title, "Cube - %d fps - %s", (int)(frames * 1000 / (now - last)), gpu ? gpu : "");
            ui_set_title(win, title);
            static int told;
            if (++told == 3) printf("cube: %d fps\n", (int)(frames * 1000 / (now - last))); /* once, settled */
            frames = 0;
            last = now;
        }
    }
    kgl_close();
    return 0;
}
