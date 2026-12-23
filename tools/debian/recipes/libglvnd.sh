# libglvnd: only the Khronos headers (EGL, KHR, GLES), which libepoxy and
# WebKit include; Kestrel has no GL library
mkdir -p "$SYSROOT/usr/include"
cp -r include/EGL include/KHR include/GLES2 include/GLES3 "$SYSROOT/usr/include/"
# Kestrel (__wasi__) as an EGL platform with opaque native types
sed -i 's|^#elif defined(__Fuchsia__)$|#elif defined(__wasi__)\n\ntypedef void              *EGLNativeDisplayType;\ntypedef khronos_uintptr_t  EGLNativePixmapType;\ntypedef khronos_uintptr_t  EGLNativeWindowType;\n\n#elif defined(__Fuchsia__)|' "$SYSROOT/usr/include/EGL/eglplatform.h"
grep -q "__wasi__" "$SYSROOT/usr/include/EGL/eglplatform.h"
