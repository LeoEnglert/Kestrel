/* Sizes both sides of Kestrel's GPU API agree on (KST-230): the program's
 * libkgl encodes with them, kgpu checks with them. Plain functions of GL
 * enums; include after <GLES3/gl3.h>. */
#ifndef KGL_COUNT_H
#define KGL_COUNT_H

#include <stddef.h>

/* values glGet*v, glTexParameter*v, glGet*Parameter*v write for pname */
static inline size_t kgl_pname_count(GLenum pname)
{
    switch (pname) {
    case GL_VIEWPORT: case GL_SCISSOR_BOX: case GL_COLOR_CLEAR_VALUE: case GL_COLOR_WRITEMASK:
    case GL_BLEND_COLOR:
        return 4;
    case GL_DEPTH_RANGE: case GL_ALIASED_LINE_WIDTH_RANGE: case GL_ALIASED_POINT_SIZE_RANGE:
    case GL_MAX_VIEWPORT_DIMS:
        return 2;
    case GL_COMPRESSED_TEXTURE_FORMATS: case GL_PROGRAM_BINARY_FORMATS: case GL_SHADER_BINARY_FORMATS:
        return 256; /* a list: kgpu answers at most this many */
    default:
        return 1;
    }
}

/* glClearBuffer*v: values for the buffer cleared */
static inline size_t kgl_clearbuffer_count(GLenum buffer)
{
    return buffer == GL_COLOR ? 4 : 1;
}

/* bytes per pixel of format and type (0: not a valid pair) */
static inline size_t kgl_pixel_bytes(GLenum format, GLenum type)
{
    size_t comps;
    switch (format) {
    case GL_RED: case GL_RED_INTEGER: case GL_ALPHA: case GL_LUMINANCE: case GL_DEPTH_COMPONENT: comps = 1; break;
    case GL_RG: case GL_RG_INTEGER: case GL_LUMINANCE_ALPHA: case GL_DEPTH_STENCIL: comps = 2; break;
    case GL_RGB: case GL_RGB_INTEGER: comps = 3; break;
    case GL_RGBA: case GL_RGBA_INTEGER: comps = 4; break;
    default: return 0;
    }
    switch (type) {
    case GL_UNSIGNED_BYTE: case GL_BYTE: return comps;
    case GL_UNSIGNED_SHORT: case GL_SHORT: case GL_HALF_FLOAT: return 2 * comps;
    case GL_UNSIGNED_INT: case GL_INT: case GL_FLOAT: return 4 * comps;
    case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_5_5_5_1: return 2;
    case GL_UNSIGNED_INT_2_10_10_10_REV: case GL_UNSIGNED_INT_10F_11F_11F_REV: case GL_UNSIGNED_INT_5_9_9_9_REV:
    case GL_UNSIGNED_INT_24_8: return 4;
    case GL_FLOAT_32_UNSIGNED_INT_24_8_REV: return 8;
    default: return 0;
    }
}

/* pixel storage of one direction (GL_UNPACK_* or GL_PACK_*) */
typedef struct kgl_pixel_store { int align, row_length, image_height, skip_pixels, skip_rows, skip_images; } kgl_pixel_store;

/* bytes of a w x h x d image as GL reads (unpack) or writes (pack) it,
 * storage included; 0 for an empty or invalid image, (size_t)-1 when huge */
static inline size_t kgl_image_bytes(GLenum format, GLenum type, long w, long h, long d, const kgl_pixel_store *s)
{
    size_t px = kgl_pixel_bytes(format, type);
    if (!px || w <= 0 || h <= 0 || d <= 0) return 0;
    if (w > 65536 || h > 65536 || d > 65536) return (size_t)-1;
    size_t rowpx = (size_t)(s->row_length > 0 ? s->row_length : w);
    size_t align = (size_t)(s->align == 1 || s->align == 2 || s->align == 4 || s->align == 8 ? s->align : 4);
    size_t row = (rowpx * px + align - 1) / align * align;
    size_t rows = (size_t)(s->image_height > 0 ? s->image_height : h);
    size_t image = row * rows;
    /* the last row needs only its own pixels, not the padding */
    size_t last = (size_t)(s->skip_pixels + w) * px;
    size_t total = image * (size_t)(s->skip_images + d - 1) + row * (size_t)(s->skip_rows + h - 1) + last;
    return total > ((size_t)1 << 31) ? (size_t)-1 : total;
}

/* bytes per index of a glDrawElements type (0: invalid) */
static inline size_t kgl_index_bytes(GLenum type)
{
    return type == GL_UNSIGNED_BYTE ? 1 : type == GL_UNSIGNED_SHORT ? 2 : type == GL_UNSIGNED_INT ? 4 : 0;
}

#endif
