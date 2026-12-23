/* Kestrel's GPU for programs (KST-230): OpenGL ES 3.0 drawing into a canvas
 * of one of the program's windows. Link with -lkgl, include <GLES3/gl3.h>.
 *
 *   int win = ui_window("Cube", 640, 480, 0);
 *   ui_add(win, 1, UI_CANVAS, 0, 0, 640, 480, "");
 *   if (kgl_open(win, 1, 640, 480) < 0) ... no GPU (the computer has none,
 *                                            or the program may not use it)
 *   for (;;) { glClear(...); glDrawArrays(...); kgl_present(); ... }
 *
 * The program never touches the GPU: every GL call becomes a command that
 * Kestrel's GPU helper for this program checks and runs. Differences from
 * a desktop OpenGL ES:
 *   - vertex data lives in buffers (glVertexAttribPointer takes an offset);
 *     glDrawElements also takes indices from the program's memory
 *   - glMapBufferRange maps a copy: written back on glUnmapBuffer
 *   - no shader or program binaries
 *   - calls that answer (glGet*, glGetError, glReadPixels) wait for the GPU:
 *     ask rarely, as with any OpenGL
 * The image appears in the canvas at kgl_present(); the default framebuffer
 * (0) is the canvas' picture, w x h pixels.
 */
#ifndef KESTREL_GL_H
#define KESTREL_GL_H

#include <GLES3/gl3.h>

#ifdef __cplusplus
extern "C" {
#endif

/* a GL context drawing into canvas `id` of window `win`, w x h pixels; it is
 * the program's current context. 0, or < 0: -errno (-ENODEV: no GPU) */
int kgl_open(int win, int id, int w, int h);
/* the frame drawn so far into the canvas; waits until it is there */
int kgl_present(void);
/* the default framebuffer's new size (after the window was resized) */
int kgl_resize(int w, int h);
void kgl_close(void);
/* the GPU's name ("AMD Radeon Vega", "llvmpipe", "virgl") */
const char *kgl_renderer(void);

#ifdef __cplusplus
}
#endif
#endif
