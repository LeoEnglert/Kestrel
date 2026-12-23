/* Internal: backend interface shared by platform.c and the backends. */
#ifndef KESTREL_PLATFORM_IMPL_H
#define KESTREL_PLATFORM_IMPL_H

#include "platform/keymap.h"
#include "platform/platform.h"

typedef struct plat_backend_ops {
    const char *name;
    /* Create the backend state; must set d->fb. May reduce cfg->width/height
     * to what the host can show. Returns false on failure. */
    bool (*open)(plat_display *d, plat_config *cfg);
    void (*close)(plat_display *d);
    void (*present)(plat_display *d, const gfx_rect *rects, int n);
    /* Move pending host events into the queue without blocking. */
    void (*pump)(plat_display *d);
    int (*fd)(plat_display *d);
    /* Block up to timeout_ms for host input (queue is known to be empty). */
    void (*wait)(plat_display *d, int timeout_ms);
} plat_backend_ops;

#define PLAT_QUEUE_CAP 512

struct plat_display {
    const plat_backend_ops *ops;
    gfx_fb *fb;
    plat_keymap *keymap;
    void *impl;                 /* backend private state */
    int pointer_x, pointer_y;   /* last known pointer position */
    u64 presents;
    int q_head, q_len;
    plat_event queue[PLAT_QUEUE_CAP];
};

/* Append to the event queue (drops the oldest motion event when full). */
void plat_queue_push(plat_display *d, const plat_event *ev);
/* Run a key transition through the keymap and queue the results. */
void plat_queue_key(plat_display *d, u32 scancode, bool pressed, bool repeat, u64 time_ms);

extern const plat_backend_ops plat_headless_ops;
extern const plat_backend_ops plat_x11_ops;
extern const plat_backend_ops plat_kms_ops;

#endif
