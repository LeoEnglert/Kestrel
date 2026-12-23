/* k3d: Kestrel's 3D library for games (KST-233).
 *
 * Dead simple to use, and fast: every k3d_draw of a frame is collected,
 * sorted and drawn with as few GPU calls as possible (objects with the same
 * mesh and texture are drawn together in one instanced call, objects outside
 * the view are skipped, the GPU state is set once per group). Ten thousand
 * cubes cost about as much as a handful of calls.
 *
 *     #include <k3d.h>
 *     int main(void) {
 *         k3d_open("My game", 800, 600);
 *         k3d_mesh cube = k3d_cube();
 *         while (k3d_frame()) {                       // 0 when the window closes
 *             k3d_camera(k3d_v(0, 2, 5), k3d_v(0, 0, 0));
 *             k3d_draw(cube, k3d_rotate_y(k3d_time()), 0x3080FF);
 *             k3d_text(10, 10, 1, 0xFFFFFF, "%d fps", k3d_fps());
 *         }
 *         return 0;
 *     }
 *
 * Units: metres and radians; y is up. Colours are 0xRRGGBB, k3d_rgba() adds
 * transparency. 2D drawing (rect, sprite, text) is in pixels from the top
 * left, on top of the 3D picture. A program built with it needs the "ui"
 * permission (and fs:read for the files it loads). */
#ifndef K3D_H
#define K3D_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { float x, y, z; } k3d_vec3;
typedef struct { float m[16]; } k3d_mat4; /* column-major, as OpenGL */
typedef struct k3d_mesh_s *k3d_mesh;
typedef struct k3d_texture_s *k3d_texture;
typedef struct { float x, y, z, nx, ny, nz, u, v; } k3d_vertex;

/* ---- the window and the frame ---- */
/* Opens a window with a w x h picture drawn by the graphics card. 0 on success. */
int k3d_open(const char *title, int w, int h);
/* Shows the frame drawn since the last call, reads the keyboard and mouse,
 * and starts the next frame. Returns 0 when the user closed the window. */
int k3d_frame(void);
void k3d_close(void);
/* Frames per second at most (default 60; 0: as fast as possible). */
void k3d_fps_limit(int fps);
float k3d_time(void);   /* seconds since k3d_open */
float k3d_dt(void);     /* seconds since the last frame: move things by speed * k3d_dt() */
int k3d_fps(void);      /* frames in the last second */
int k3d_width(void);    /* the picture's size (it follows the window) */
int k3d_height(void);
const char *k3d_gpu(void); /* the graphics card's name */

/* ---- keyboard and mouse ---- */
enum {
    K3D_LEFT = 0xff51, K3D_UP = 0xff52, K3D_RIGHT = 0xff53, K3D_DOWN = 0xff54,
    K3D_SPACE = ' ', K3D_ENTER = 0xff0d, K3D_ESCAPE = 0xff1b, K3D_TAB = 0xff09, K3D_BACKSPACE = 0xff08,
    K3D_SHIFT = 0xffe1, K3D_CTRL = 0xffe3, K3D_ALT = 0xffe9,
    K3D_F1 = 0xffbe, /* F2 ... F12 follow */
};
/* Letters are 'a' ... 'z' (also with Shift), digits '0' ... '9'. */
int k3d_key(int key);       /* held down now */
int k3d_pressed(int key);   /* went down in this frame */
int k3d_mouse_x(void);
int k3d_mouse_y(void);
int k3d_mouse(int button);  /* held: 1 left, 2 middle, 3 right */
int k3d_clicked(int button); /* went down in this frame */
int k3d_wheel(void);        /* wheel steps in this frame (> 0: away from you) */

/* ---- vectors and transforms ---- */
static inline k3d_vec3 k3d_v(float x, float y, float z) { k3d_vec3 v = {x, y, z}; return v; }
k3d_vec3 k3d_add(k3d_vec3 a, k3d_vec3 b);
k3d_vec3 k3d_sub(k3d_vec3 a, k3d_vec3 b);
k3d_vec3 k3d_scale_v(k3d_vec3 a, float s);
float k3d_dot(k3d_vec3 a, k3d_vec3 b);
k3d_vec3 k3d_cross(k3d_vec3 a, k3d_vec3 b);
float k3d_length(k3d_vec3 a);
k3d_vec3 k3d_normalize(k3d_vec3 a);

k3d_mat4 k3d_identity(void);
k3d_mat4 k3d_translate(float x, float y, float z);
k3d_mat4 k3d_scale(float x, float y, float z);
k3d_mat4 k3d_rotate_x(float radians);
k3d_mat4 k3d_rotate_y(float radians);
k3d_mat4 k3d_rotate_z(float radians);
k3d_mat4 k3d_mul(k3d_mat4 a, k3d_mat4 b); /* a then... b first: k3d_mul(move, turn) turns, then moves */
/* The usual case in one call: at x, y, z, turned by yaw around y, size times as large. */
k3d_mat4 k3d_place(float x, float y, float z, float yaw, float size);

/* ---- meshes ---- */
k3d_mesh k3d_cube(void);    /* 1 x 1 x 1, centred */
k3d_mesh k3d_sphere(void);  /* diameter 1 */
k3d_mesh k3d_plane(void);   /* 1 x 1 on the ground (x, z), facing up */
/* Your own: vertices with position, normal and texture coordinates, and
 * triangles as three indices each. */
k3d_mesh k3d_mesh_make(const k3d_vertex *v, int nv, const unsigned *indices, int ni);
/* A Wavefront OBJ model (most 3D programs export it). NULL if it cannot be read. */
k3d_mesh k3d_load_obj(const char *path);

/* ---- textures ---- */
/* A PNG, JPG, BMP or TGA image. NULL if it cannot be read. */
k3d_texture k3d_texture_load(const char *path);
/* From pixels: w * h * 4 bytes, red, green, blue, alpha. */
k3d_texture k3d_texture_make(int w, int h, const unsigned char *rgba);
/* Two colours in squares (floors, tests). */
k3d_texture k3d_checker(unsigned color1, unsigned color2, int squares);
int k3d_texture_w(k3d_texture t);
int k3d_texture_h(k3d_texture t);

/* ---- the scene ---- */
void k3d_camera(k3d_vec3 eye, k3d_vec3 target); /* where you look from, and at */
void k3d_fov(float degrees);                    /* how wide (default 60) */
void k3d_sun(k3d_vec3 direction, unsigned color); /* sunlight shining in this direction */
void k3d_ambient(unsigned color);               /* light everywhere (shadows are not black) */
void k3d_sky(unsigned color);                   /* the background */
void k3d_fog(float start, float end);           /* far things fade into the sky colour; 0, 0: none */

/* Draws a mesh where transform puts it, in a colour (k3d_rgba: see-through). */
void k3d_draw(k3d_mesh m, k3d_mat4 transform, unsigned color);
/* The same with a texture (tint 0xFFFFFF: its own colours). */
void k3d_draw_tex(k3d_mesh m, k3d_mat4 transform, k3d_texture t, unsigned tint);

/* ---- 2D on top, in pixels from the top left ---- */
void k3d_rect(float x, float y, float w, float h, unsigned color);
void k3d_sprite(k3d_texture t, float x, float y, float w, float h, unsigned tint);
/* A part of a texture (sprite sheets, animation frames): sx, sy, sw, sh in its pixels. */
void k3d_sprite_part(k3d_texture t, int sx, int sy, int sw, int sh, float x, float y, float w, float h, unsigned tint);
/* Text like printf; size 1 is 8 x 15 pixels a character, 2 twice that. */
void k3d_text(float x, float y, float size, unsigned color, const char *fmt, ...) __attribute__((format(printf, 5, 6)));

/* A colour with transparency: alpha 255 solid, 0 invisible. */
static inline unsigned k3d_rgba(int r, int g, int b, int alpha) {
    return (unsigned)(255 - (alpha & 255)) << 24 | (unsigned)(r & 255) << 16 | (unsigned)(g & 255) << 8 | (unsigned)(b & 255);
}

#ifdef __cplusplus
}
#endif
#endif
