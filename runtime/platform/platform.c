/* Backend-independent display/input plumbing and the headless backend. */
#include "platform/platform_impl.h"

#include <poll.h>
#include <stdlib.h>
#include <string.h>

static const plat_backend_ops *const BACKENDS[] = {&plat_x11_ops, &plat_kms_ops, &plat_headless_ops};

plat_display *plat_open(const char *backend, const plat_config *cfg_in) {
    plat_config cfg = {1024, 768, false, "Kestrel", "de", false, 0};
    if (cfg_in) {
        cfg.exact_size = cfg_in->exact_size;
        cfg.fullscreen = cfg_in->fullscreen;
        if (cfg_in->width > 0) cfg.width = cfg_in->width;
        if (cfg_in->height > 0) cfg.height = cfg_in->height;
        if (cfg_in->title) cfg.title = cfg_in->title;
        if (cfg_in->kbd_layout) cfg.kbd_layout = cfg_in->kbd_layout;
        cfg.scale = cfg_in->scale;
    }
    if (cfg.width > 16384 || cfg.height > 16384) {
        K_ERROR("platform", "framebuffer size %dx%d too large", cfg.width, cfg.height);
        return NULL;
    }
    const plat_backend_ops *ops = NULL;
    for (usize i = 0; i < K_ARRAY_LEN(BACKENDS); i++)
        if (!strcmp(BACKENDS[i]->name, backend)) ops = BACKENDS[i];
    if (!ops) {
        K_ERROR("platform", "unknown backend '%s'", backend);
        return NULL;
    }
    plat_keymap *km = plat_keymap_create(cfg.kbd_layout);
    if (!km) {
        K_ERROR("platform", "unknown keyboard layout '%s'", cfg.kbd_layout);
        return NULL;
    }
    plat_display *d = K_NEW(plat_display);
    d->ops = ops;
    d->keymap = km;
    d->pointer_x = cfg.width / 2;
    d->pointer_y = cfg.height / 2;
    if (!ops->open(d, &cfg)) {
        plat_keymap_destroy(km);
        free(d);
        return NULL;
    }
    K_ASSERT(d->fb && d->fb->width == cfg.width && d->fb->height == cfg.height);
    return d;
}

void plat_close(plat_display *d) {
    if (!d) return;
    d->ops->close(d);
    plat_keymap_destroy(d->keymap);
    free(d);
}

const char *plat_backend_name(const plat_display *d) { return d->ops->name; }
gfx_fb *plat_framebuffer(plat_display *d) { return d->fb; }
u64 plat_present_count(const plat_display *d) { return d->presents; }

void plat_present(plat_display *d, const gfx_rect *rects, int n) {
    gfx_rect full = gfx_fb_bounds(d->fb);
    if (n <= 0) {
        rects = &full;
        n = 1;
    }
    d->presents++;
    d->ops->present(d, rects, n);
}

plat_input_settings plat_input = { .dblclick_ms = 500, .pointer_speed = 10, .repeat_delay_ms = 500, .repeat_rate = 30 };

void plat_queue_push(plat_display *d, const plat_event *ev) {
    plat_event e = *ev;
    if (plat_input.swap_buttons && (e.type == PLAT_EV_MOUSE_DOWN || e.type == PLAT_EV_MOUSE_UP)) {
        if (e.button == PLAT_BTN_LEFT) e.button = PLAT_BTN_RIGHT;
        else if (e.button == PLAT_BTN_RIGHT) e.button = PLAT_BTN_LEFT;
    }
    if (e.type >= PLAT_EV_MOUSE_MOVE && e.type <= PLAT_EV_WHEEL && d->keymap && !e.mods)
        e.mods = plat_keymap_mods(d->keymap); /* Ctrl+click, Shift+click */
    ev = &e;
    if (d->q_len == PLAT_QUEUE_CAP) {
        /* Full: drop the oldest event (normally a stale mouse move). */
        d->q_head = (d->q_head + 1) % PLAT_QUEUE_CAP;
        d->q_len--;
    }
    d->queue[(d->q_head + d->q_len) % PLAT_QUEUE_CAP] = *ev;
    d->q_len++;
}

void plat_queue_key(plat_display *d, u32 scancode, bool pressed, bool repeat, u64 time_ms) {
    plat_event out[PLAT_KEYMAP_MAX_OUT];
    int n = plat_keymap_process(d->keymap, scancode, pressed, repeat, time_ms, out);
    for (int i = 0; i < n; i++) {
        out[i].x = d->pointer_x;
        out[i].y = d->pointer_y;
        plat_queue_push(d, &out[i]);
    }
}

bool plat_next_event(plat_display *d, plat_event *ev) {
    if (d->q_len == 0) d->ops->pump(d);
    if (d->q_len == 0) return false;
    *ev = d->queue[d->q_head];
    d->q_head = (d->q_head + 1) % PLAT_QUEUE_CAP;
    d->q_len--;
    return true;
}

int plat_fd(plat_display *d) { return d->ops->fd(d); }

bool plat_wait(plat_display *d, int timeout_ms) {
    if (d->q_len == 0) d->ops->pump(d);
    if (d->q_len > 0) return true;
    d->ops->wait(d, timeout_ms);
    d->ops->pump(d);
    return d->q_len > 0;
}

void plat_inject(plat_display *d, const plat_event *ev) {
    plat_event e = *ev;
    if (!e.time_ms) e.time_ms = k_now_ms();
    if (e.type >= PLAT_EV_MOUSE_MOVE && e.type <= PLAT_EV_WHEEL) {
        d->pointer_x = e.x;
        d->pointer_y = e.y;
    }
    plat_queue_push(d, &e);
}

int kms_scale(const plat_display *d);
void kms_physical_size(const plat_display *d, int *w, int *h);

int plat_scale(const plat_display *d) { return d->ops == &plat_kms_ops ? kms_scale(d) : 100; }

void plat_physical_size(const plat_display *d, int *w, int *h) {
    if (d->ops == &plat_kms_ops) kms_physical_size(d, w, h);
    else *w = d->fb->width, *h = d->fb->height;
}

bool plat_set_keyboard(plat_display *d, const char *layout) {
    plat_keymap *km = plat_keymap_create(layout);
    if (!km) return false;
    if (d->keymap) plat_keymap_destroy(d->keymap);
    d->keymap = km;
    return true;
}

const char *plat_keyboard(const plat_display *d) { return d->keymap ? plat_keymap_layout(d->keymap) : "de"; }

void plat_inject_key(plat_display *d, u32 scancode, bool pressed) {
    plat_queue_key(d, scancode, pressed, false, k_now_ms());
}

/* ---- headless backend ---------------------------------------------------- */
static bool headless_open(plat_display *d, plat_config *cfg) {
    d->fb = gfx_fb_create(cfg->width, cfg->height);
    return true;
}
static void headless_close(plat_display *d) { gfx_fb_destroy(d->fb); }
static void headless_present(plat_display *d, const gfx_rect *r, int n) { (void)d; (void)r; (void)n; }
static void headless_pump(plat_display *d) { (void)d; }
static int headless_fd(plat_display *d) { (void)d; return -1; }
static void headless_wait(plat_display *d, int timeout_ms) {
    (void)d;
    if (timeout_ms != 0) poll(NULL, 0, timeout_ms < 0 ? 1000 : timeout_ms);
}

const plat_backend_ops plat_headless_ops = {
    .name = "headless",
    .open = headless_open,
    .close = headless_close,
    .present = headless_present,
    .pump = headless_pump,
    .fd = headless_fd,
    .wait = headless_wait,
};
