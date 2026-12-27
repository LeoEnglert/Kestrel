# The graphics card (E24)

Kestrel programs draw with the graphics card through **OpenGL ES 3.0**, in a
canvas of one of their windows. The example is `programs/cube/cube.c`
(Start > Programs > 3D Cube (GPU)).

## Writing a program

```c
#include <GLES3/gl3.h>
#include <kestrel_gl.h>
#include "ui.h"

int win = ui_window("Game", 800, 600, UI_CLIENT_SIZE);
ui_control(win, UI_CANVAS, 0, 0, 800, 600, "", 1);
if (kgl_open(win, 1, 800, 600) < 0) { /* no GPU helper on this Kestrel */ }
for (;;) {
    /* events: ui_next(&ev, 0); on UI_EV_RESIZE: ui_place + kgl_resize */
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    /* ... draw ... */
    kgl_present();          /* the frame appears in the canvas */
}
```

A program with `programs/NAME/native` is built by kestrel-cc with libkgl
(`sdk/gl`); its permission is `ui`. 2D games draw textured quads (a sprite
is a rectangle with a texture), 3D games as in any OpenGL ES 3.0 program.

Differences from OpenGL ES elsewhere:

- vertex data lives in buffers: `glVertexAttribPointer` takes an offset into
  the bound `GL_ARRAY_BUFFER`. `glDrawElements` may take indices from the
  program's memory or from a bound element buffer.
- `glMapBufferRange` maps a copy; `glUnmapBuffer` writes it back.
- no shader or program binaries (`GL_NUM_PROGRAM_BINARY_FORMATS` is 0).
- calls that answer (`glGet*`, `glGetError`, `glReadPixels`, `glFinish`)
  wait for the GPU helper: ask rarely, as with any OpenGL.
- the default framebuffer (0) is the canvas' picture, w x h pixels.

## How it works

```
program (verified .kxe)          runtime                     kgpu (one per context)
libkgl: GL call -> record  --->  kestrel.gpu: framing   --->  checks, runs Mesa
         (1 MiB batches)         checked, waits only          (radeonsi, virgl,
kgl_present()              <---  this program; frame  <---    llvmpipe); frame
                                 into the canvas              into shared memory
```

- **libkgl** (`sdk/gl/kgl.c`, `kgl_gen.inc`) encodes every call. 209 of the
  246 functions are generated from the Khronos registry by
  `tools/gpu/glgen.py`; the rest are written by hand (pixel transfers, client
  index arrays, buffer mapping, string arrays, sync objects).
- **kestrel.gpu** (`runtime/gpu/kapi_gpu.c`) starts a kgpu for each context.
  It checks that a batch is whole records of known operations, and it waits
  on the socket through the scheduler, so a slow GPU stalls only its own
  program.
- **kgpu** (`ports/gpu/kgpu.c`) is a native Linux process, so a driver fault
  ends it and not the OS. Each program has its own, so programs do not
  share GPU state. It checks every record:
  - data lengths stay within the record;
  - outputs are sized by kgpu itself;
  - pixel data must be as large as GL reads it (`sdk/gl/kgl_count.h`).

  The context is robust: out-of-range drawing reads zeros, never memory.
  The default framebuffer is a pbuffer, read into shared memory at present.
- **Mesa 25** (`ports/gpu/build.sh`, Debian's sources) is built with libdrm
  and LLVM 19. Its drivers:
  - radeonsi: AMD Radeon;
  - virgl: QEMU's virtio-gpu, drawn by the host's GPU;
  - llvmpipe: any computer, drawn by the CPU, chosen by Mesa when there is
    no render node.

  The image carries kgpu with its whole library closure in
  `/system/lib/gpu`, glibc's loader included (107 MB).

## Building

```
sh ports/gpu/build.sh build/gpu     # once: libdrm, LLVM, Mesa (about an hour)
make vm                              # kgpu is rebuilt and put on the disk
KESTREL_GPU=off make vm              # the plain VGA card: llvmpipe
```

`make vm` starts QEMU with `virtio-vga-gl` and `gl=on`. Its screen shows
what the guest's GPU drew with the host's GPU. `tools/vm/smoke.py` uses
`KESTREL_GPU=1` for the same card without a window.

## The web version

The emulated PC of the web version (`tools/web/`) has no graphics card, but the
visitor's browser does. There kgpu is `tools/web/kgpu.c`: it speaks the same
protocol and puts the records into a 2 MiB page of memory, which the web page
(`tools/web/host.js`) finds, reads and runs with WebGL 2. The picture stays in
the page, over Kestrel's screen; the canvas holds a pattern (the window's mark
and each place in it), so the page sees where the picture shows and what covers
it. Programs built with `KGL_WEB` (`make web-cc`) have the pattern painted only
once per size; others work too, with a copy per frame. WebGL 2 has no mapped
reads and not every ES 3.0 call is carried over: `host.js` names what it does
not know in the browser's console.

## Not yet

- Intel GPUs (iris needs Mesa's OpenCL toolchain).
- Vulkan.
- The browser on the GPU (KST-232).
- libkgl for programs built inside Kestrel (`cc`).
- Sending frames to the screen without the copy.
- kgpu with fewer rights (seccomp, its own user).
