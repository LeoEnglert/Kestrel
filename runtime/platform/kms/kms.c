/* Native backend: Kestrel owns the machine (PID 1 in a VM or on the laptop).
 *
 * Display: DRM/KMS with one dumb buffer scanned out on the first connected
 * connector at its preferred mode; Linux fbdev (/dev/fb0) as fallback. The
 * desktop renders into a shadow buffer in RAM and present() copies the
 * damaged rectangles into the scanout buffer (reading video memory is slow).
 *
 * Input: every /dev/input/event* device is classified as keyboard, relative
 * pointer (mouse), absolute pointer (QEMU tablet, touch screen) or touchpad
 * (absolute device with BTN_TOOL_FINGER that is not a screen, used like a
 * mouse: one finger moves, a short tap clicks, a tap with two fingers or a
 * press with two fingers is the right button, two fingers up or down scroll). All device fds
 * and an inotify watch on /dev/input (hotplug) live in one epoll fd, which is
 * the descriptor the scheduler waits on.
 */
#include "platform/platform_impl.h"
#include "platform/kms/touchpad.h"

#include <dirent.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define MAX_DEV 32
#define BITS_LONG (8 * sizeof(long))
#define NLONGS(n) (((n) + BITS_LONG - 1) / BITS_LONG)
#define TEST_BIT(arr, b) (((arr)[(b) / BITS_LONG] >> ((b) % BITS_LONG)) & 1)

enum { DEV_KBD = 1, DEV_REL = 2, DEV_ABS = 4, DEV_PAD = 8 };

typedef struct {
    int fd;
    unsigned kind;
    char node[32];
    int ax_min, ax_max, ay_min, ay_max; /* ABS_X / ABS_Y ranges */
    int ax, ay;                         /* last absolute position (raw) */
    touchpad tp;                        /* DEV_PAD: fingers, taps, buttons (touchpad.c) */
} kdev;

typedef struct {
    /* display */
    int drm_fd, fb_fd;      /* exactly one of them is >= 0 */
    u32 fb_id, handle, crtc_id;
    u8 *scan;               /* mapped scanout memory */
    usize scan_size;
    u32 pitch;
    u32 *shadow;
    int w, h;               /* the picture Kestrel draws (the screen / scale) */
    int pw, ph;             /* the screen */
    int scale;              /* percent */
    bool native;            /* UI scaling (125..175%): the shadow has the screen's own pixels */
    int *xmap;              /* screen column -> picture column */
    int tty_fd;
    /* input */
    int ep, ino;
    unsigned input_gen;          /* plat_input applied */
    int frac_x, frac_y;          /* pointer speed: the rest */
    kdev dev[MAX_DEV];
    int ndev;
    int rel_dx, rel_dy, wheel; /* pending relative motion until SYN_REPORT */
    bool moved;
} kms_state;

static int xioctl(int fd, unsigned long req, void *arg) {
    int rc;
    do rc = ioctl(fd, req, arg);
    while (rc < 0 && (errno == EINTR || errno == EAGAIN));
    return rc;
}

/* ---- display: DRM/KMS ------------------------------------------------------ */
static bool drm_open(kms_state *s, plat_config *cfg) {
    char path[32];
    for (int card = 0; card < 4; card++) {
        snprintf(path, sizeof path, "/dev/dri/card%d", card);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        u64 dumb = 0;
        struct drm_get_cap cap = {.capability = DRM_CAP_DUMB_BUFFER};
        if (xioctl(fd, DRM_IOCTL_GET_CAP, &cap) == 0) dumb = cap.value;
        struct drm_mode_card_res res = {0};
        if (!dumb || xioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_connectors ||
            !res.count_crtcs) {
            close(fd);
            continue;
        }
        u32 conns[64], crtcs[64], encs[64], fbs[64];
        res.count_connectors = K_MIN(res.count_connectors, 64u);
        res.count_crtcs = K_MIN(res.count_crtcs, 64u);
        res.count_encoders = K_MIN(res.count_encoders, 64u);
        res.count_fbs = K_MIN(res.count_fbs, 64u);
        res.connector_id_ptr = (u64)(uintptr_t)conns;
        res.crtc_id_ptr = (u64)(uintptr_t)crtcs;
        res.encoder_id_ptr = (u64)(uintptr_t)encs;
        res.fb_id_ptr = (u64)(uintptr_t)fbs;
        if (xioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) {
            close(fd);
            continue;
        }
        for (u32 i = 0; i < res.count_connectors; i++) {
            struct drm_mode_modeinfo modes[64];
            u32 cencs[16];
            struct drm_mode_get_connector c = {.connector_id = conns[i]};
            if (xioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) continue;
            if (c.connection != 1 /* connected */ || !c.count_modes) continue;
            c.count_modes = K_MIN(c.count_modes, 64u);
            c.count_encoders = K_MIN(c.count_encoders, 16u);
            c.count_props = 0;
            c.modes_ptr = (u64)(uintptr_t)modes;
            c.encoders_ptr = (u64)(uintptr_t)cencs;
            if (xioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes) continue;
            struct drm_mode_modeinfo *m = &modes[0];
            for (u32 k = 0; k < c.count_modes; k++)
                if (modes[k].type & DRM_MODE_TYPE_PREFERRED) { m = &modes[k]; break; }
            /* a CRTC the connector's encoder can drive */
            u32 crtc = 0;
            for (u32 e = 0; e < c.count_encoders && !crtc; e++) {
                struct drm_mode_get_encoder enc = {.encoder_id = cencs[e]};
                if (xioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc)) continue;
                if (enc.crtc_id) { crtc = enc.crtc_id; break; }
                for (u32 k = 0; k < res.count_crtcs; k++)
                    if (enc.possible_crtcs & (1u << k)) { crtc = crtcs[k]; break; }
            }
            if (!crtc) continue;
            struct drm_mode_create_dumb cd = {.width = m->hdisplay, .height = m->vdisplay, .bpp = 32};
            if (xioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) continue;
            struct drm_mode_fb_cmd fbc = {.width = cd.width, .height = cd.height, .pitch = cd.pitch,
                                          .bpp = 32, .depth = 24, .handle = cd.handle};
            struct drm_mode_map_dumb md = {.handle = cd.handle};
            if (xioctl(fd, DRM_IOCTL_MODE_ADDFB, &fbc) || xioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) {
                K_ERROR("kms", "cannot create scanout buffer: %s", strerror(errno));
                close(fd);
                return false;
            }
            void *p = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)md.offset);
            if (p == MAP_FAILED) {
                close(fd);
                return false;
            }
            memset(p, 0, cd.size);
            struct drm_mode_crtc sc = {.crtc_id = crtc, .fb_id = fbc.fb_id,
                                       .set_connectors_ptr = (u64)(uintptr_t)&conns[i],
                                       .count_connectors = 1, .mode = *m, .mode_valid = 1};
            if (xioctl(fd, DRM_IOCTL_MODE_SETCRTC, &sc)) {
                K_ERROR("kms", "mode set failed: %s", strerror(errno));
                munmap(p, cd.size);
                close(fd);
                return false;
            }
            s->drm_fd = fd;
            s->fb_id = fbc.fb_id;
            s->handle = cd.handle;
            s->crtc_id = crtc;
            s->scan = p;
            s->scan_size = cd.size;
            s->pitch = cd.pitch;
            cfg->width = m->hdisplay;
            cfg->height = m->vdisplay;
            K_INFO("kms", "%s: %dx%d@%u '%s'", path, cfg->width, cfg->height, m->vrefresh, m->name);
            return true;
        }
        close(fd);
    }
    return false;
}

/* ---- display: fbdev fallback ----------------------------------------------- */
static bool fbdev_open(kms_state *s, plat_config *cfg) {
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    if (xioctl(fd, FBIOGET_VSCREENINFO, &v) || xioctl(fd, FBIOGET_FSCREENINFO, &f) ||
        v.bits_per_pixel != 32) {
        K_ERROR("kms", "/dev/fb0 is not a 32 bpp framebuffer");
        close(fd);
        return false;
    }
    void *p = mmap(NULL, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        close(fd);
        return false;
    }
    s->fb_fd = fd;
    s->scan = p;
    s->scan_size = f.smem_len;
    s->pitch = f.line_length;
    cfg->width = (int)v.xres;
    cfg->height = (int)v.yres;
    K_INFO("kms", "/dev/fb0: %dx%d (fbdev fallback)", cfg->width, cfg->height);
    return true;
}

/* ---- input ----------------------------------------------------------------- */
static void dev_add(plat_display *d, kms_state *s, const char *name) {
    if (s->ndev >= MAX_DEV) return;
    char node[32];
    snprintf(node, sizeof node, "/dev/input/%s", name);
    for (int i = 0; i < s->ndev; i++)
        if (!strcmp(s->dev[i].node, node)) return;
    int fd = open(node, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return;
    unsigned long ev[NLONGS(EV_CNT)] = {0}, key[NLONGS(KEY_CNT)] = {0}, rel[NLONGS(REL_CNT)] = {0},
                  abs[NLONGS(ABS_CNT)] = {0};
    ioctl(fd, EVIOCGBIT(0, sizeof ev), ev);
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof key), key);
    ioctl(fd, EVIOCGBIT(EV_REL, sizeof rel), rel);
    ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
    kdev k = {.fd = fd};
    snprintf(k.node, sizeof k.node, "%s", node);
    if (TEST_BIT(ev, EV_KEY) && TEST_BIT(key, KEY_A) && TEST_BIT(key, KEY_Z)) k.kind |= DEV_KBD;
    if (TEST_BIT(ev, EV_REL) && TEST_BIT(rel, REL_X) && TEST_BIT(rel, REL_Y)) k.kind |= DEV_REL;
    if (TEST_BIT(ev, EV_ABS) && TEST_BIT(abs, ABS_X) && TEST_BIT(abs, ABS_Y)) {
        struct input_absinfo ax, ay;
        if (!ioctl(fd, EVIOCGABS(ABS_X), &ax) && !ioctl(fd, EVIOCGABS(ABS_Y), &ay) &&
            ax.maximum > ax.minimum && ay.maximum > ay.minimum) {
            k.ax_min = ax.minimum, k.ax_max = ax.maximum;
            k.ay_min = ay.minimum, k.ay_max = ay.maximum;
            unsigned long prop[NLONGS(INPUT_PROP_CNT)] = {0};
            ioctl(fd, EVIOCGPROP(sizeof prop), prop);
            bool screen = TEST_BIT(prop, INPUT_PROP_DIRECT); /* a touch screen or pen: points where it touches */
            k.kind |= !screen && TEST_BIT(key, BTN_TOOL_FINGER) ? DEV_PAD : DEV_ABS;
            if (k.kind & DEV_PAD) { /* a multitouch pad: every finger's own position */
                struct input_absinfo mx, my;
                bool mt = TEST_BIT(abs, ABS_MT_POSITION_X) && TEST_BIT(abs, ABS_MT_SLOT) &&
                          !ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &mx) && !ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &my) &&
                          mx.maximum > mx.minimum && my.maximum > my.minimum;
                if (mt) tp_init(&k.tp, mx.minimum, mx.maximum, my.minimum, my.maximum, true);
                else tp_init(&k.tp, ax.minimum, ax.maximum, ay.minimum, ay.maximum, false);
            }
        }
    }
    if (!k.kind) {
        close(fd);
        return;
    }
    ioctl(fd, EVIOCGRAB, 1); /* nobody else (e.g. a VT) sees our input */
    if (k.kind & DEV_KBD) { /* the repeat of Control Panel > Keyboard */
        unsigned rep[2] = { (unsigned)plat_input.repeat_delay_ms, 1000u / (unsigned)K_MAX(1, plat_input.repeat_rate) };
        ioctl(fd, EVIOCSREP, rep);
    }
    struct epoll_event ee = {.events = EPOLLIN, .data.fd = fd};
    epoll_ctl(s->ep, EPOLL_CTL_ADD, fd, &ee);
    s->dev[s->ndev++] = k;
    (void)d;
    char devname[64] = "?";
    ioctl(fd, EVIOCGNAME(sizeof devname), devname);
    K_INFO("kms", "input %s '%s':%s%s%s%s", node, devname, k.kind & DEV_KBD ? " keyboard" : "",
           k.kind & DEV_REL ? " mouse" : "", k.kind & DEV_ABS ? " tablet" : "",
           k.kind & DEV_PAD ? " touchpad" : "");
}

static void dev_scan(plat_display *d, kms_state *s) {
    DIR *dir = opendir("/dev/input");
    if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir)))
        if (!strncmp(e->d_name, "event", 5)) dev_add(d, s, e->d_name);
    closedir(dir);
}

static void dev_remove(kms_state *s, int i) {
    epoll_ctl(s->ep, EPOLL_CTL_DEL, s->dev[i].fd, NULL);
    close(s->dev[i].fd);
    K_INFO("kms", "input %s removed", s->dev[i].node);
    s->dev[i] = s->dev[--s->ndev];
}

static void push_pointer(plat_display *d, plat_event_type t, int button, u64 now) {
    plat_event ev = {.type = t, .time_ms = now, .x = d->pointer_x, .y = d->pointer_y,
                     .button = button, .mods = plat_keymap_mods(d->keymap)};
    plat_queue_push(d, &ev);
}

static void flush_motion(plat_display *d, kms_state *s, u64 now);

static void handle(plat_display *d, kms_state *s, kdev *k, const struct input_event *ie, u64 now) {
    int W = d->fb->width, H = d->fb->height;
    if (k->kind & DEV_PAD) { /* touchpads: touchpad.c decides */
        tp_out o;
        tp_event(&k->tp, ie->type, ie->code, ie->value, now, W, &o);
        if (ie->type != EV_SYN) return;
        s->rel_dx += o.dx, s->rel_dy += o.dy, s->wheel += o.wheel;
        flush_motion(d, s, now); /* where the pointer is, then the buttons */
        for (int i = 0; i < o.n; i++)
            push_pointer(d, o.btn[i].down ? PLAT_EV_MOUSE_DOWN : PLAT_EV_MOUSE_UP, o.btn[i].button, now);
        return;
    }
    switch (ie->type) {
    case EV_KEY:
        if (ie->code == BTN_LEFT || ie->code == BTN_RIGHT || ie->code == BTN_MIDDLE ||
            (ie->code == BTN_TOUCH && (k->kind & DEV_ABS))) {
            if (ie->value == 2) return;
            int b = ie->code == BTN_RIGHT ? PLAT_BTN_RIGHT
                  : ie->code == BTN_MIDDLE ? PLAT_BTN_MIDDLE : PLAT_BTN_LEFT;
            if (s->moved) { /* position first, then the click */
                push_pointer(d, PLAT_EV_MOUSE_MOVE, 0, now);
                s->moved = false;
            }
            push_pointer(d, ie->value ? PLAT_EV_MOUSE_DOWN : PLAT_EV_MOUSE_UP, b, now);
        } else if (ie->code < 256 && (k->kind & DEV_KBD)) {
            plat_queue_key(d, ie->code, ie->value != 0, ie->value == 2, now);
        }
        return;
    case EV_REL:
        if (ie->code == REL_X) s->rel_dx += ie->value;
        else if (ie->code == REL_Y) s->rel_dy += ie->value;
        else if (ie->code == REL_WHEEL) s->wheel += ie->value;
        return;
    case EV_ABS:
        if (ie->code == ABS_X) k->ax = ie->value;
        else if (ie->code == ABS_Y) k->ay = ie->value;
        else return;
        if (k->kind & DEV_ABS) {
            d->pointer_x = (int)((i64)(k->ax - k->ax_min) * (W - 1) / (k->ax_max - k->ax_min));
            d->pointer_y = (int)((i64)(k->ay - k->ay_min) * (H - 1) / (k->ay_max - k->ay_min));
            s->moved = true;
        }
        return;
    case EV_SYN:
        if (ie->code == SYN_REPORT) flush_motion(d, s, now);
        return;
    default:
        return;
    }
}

/* the motion and scrolling gathered until a SYN_REPORT: the pointer moves
 * (Control Panel > Mouse > Motion: speed, acceleration) */
static void flush_motion(plat_display *d, kms_state *s, u64 now) {
    int W = d->fb->width, H = d->fb->height;
    if (s->rel_dx || s->rel_dy) {
        int dx = s->rel_dx, dy = s->rel_dy;
        if (plat_input.pointer_accel && abs(dx) + abs(dy) > 6) dx *= 2, dy *= 2;
        s->frac_x += dx * plat_input.pointer_speed, s->frac_y += dy * plat_input.pointer_speed;
        s->rel_dx = s->frac_x / 10, s->rel_dy = s->frac_y / 10;
        s->frac_x %= 10, s->frac_y %= 10;
    }
    if (s->rel_dx || s->rel_dy) {
        d->pointer_x = K_MAX(0, K_MIN(W - 1, d->pointer_x + s->rel_dx));
        d->pointer_y = K_MAX(0, K_MIN(H - 1, d->pointer_y + s->rel_dy));
        s->rel_dx = s->rel_dy = 0;
        s->moved = true;
    }
    if (s->moved) {
        push_pointer(d, PLAT_EV_MOUSE_MOVE, 0, now);
        s->moved = false;
    }
    if (s->wheel) {
        plat_event ev = {.type = PLAT_EV_WHEEL, .time_ms = now, .x = d->pointer_x,
                         .y = d->pointer_y, .wheel_dy = s->wheel,
                         .mods = plat_keymap_mods(d->keymap)};
        plat_queue_push(d, &ev);
        s->wheel = 0;
    }
}

/* ---- backend ops ----------------------------------------------------------- */
static bool kms_open(plat_display *d, plat_config *cfg) {
    kms_state *s = K_NEW(kms_state);
    s->drm_fd = s->fb_fd = s->tty_fd = s->ino = -1;
    if (!drm_open(s, cfg) && !fbdev_open(s, cfg)) {
        K_ERROR("kms", "no usable display (/dev/dri/card* or /dev/fb0)");
        free(s);
        return false;
    }
    /* keep the kernel text console from drawing over the desktop */
    s->tty_fd = open("/dev/tty0", O_RDWR | O_CLOEXEC);
    if (s->tty_fd >= 0) ioctl(s->tty_fd, KDSETMODE, KD_GRAPHICS);
    s->pw = cfg->width, s->ph = cfg->height;
    s->scale = cfg->scale;
    /* The sizes (Settings > Display):
     *   200, 300: every Kestrel pixel an even 2x2 / 3x3 square (made at present)
     *   125, 150, 175: UI scaling: drawn at the screen's own pixels, every
     *                  screen pixel a real 1x1 pixel (gfx.h); never 1x2
     * Automatic: the biggest that still leaves a desktop of at least 1200x675
     * (150% on a 1920x1080 screen: as big as a 1280x720 one). */
    static const int SIZES[] = {100, 125, 150, 175, 200, 300};
    if (s->scale <= 0) {
        s->scale = 100;
        for (usize i = 0; i < K_ARRAY_LEN(SIZES); i++)
            if (s->pw * 100 / SIZES[i] >= 1200 && s->ph * 100 / SIZES[i] >= 675) s->scale = SIZES[i];
    }
    int pick = 100;
    for (usize i = 0; i < K_ARRAY_LEN(SIZES); i++) if (SIZES[i] <= s->scale) pick = SIZES[i];
    s->scale = pick;
    s->native = s->scale % 100 != 0;
    if (s->native) { /* UI scaling: Kestrel draws into the screen's own pixels */
        s->w = s->pw, s->h = s->ph;
    } else {
        s->w = s->pw * 100 / s->scale, s->h = s->ph * 100 / s->scale;
        s->xmap = k_xcalloc((usize)s->pw, sizeof(int));
        for (int x = 0; x < s->pw; x++) s->xmap[x] = K_MIN(x * 100 / s->scale, s->w - 1);
    }
    s->shadow = k_xcalloc((usize)s->w * (usize)s->h, sizeof(u32));
    s->ep = epoll_create1(EPOLL_CLOEXEC);
    s->ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (s->ino >= 0 && inotify_add_watch(s->ino, "/dev/input", IN_CREATE | IN_ATTRIB) >= 0) {
        struct epoll_event ee = {.events = EPOLLIN, .data.fd = s->ino};
        epoll_ctl(s->ep, EPOLL_CTL_ADD, s->ino, &ee);
    }
    d->impl = s;
    d->fb = s->native ? gfx_fb_wrap_scaled(s->shadow, s->pw, s->ph, s->pw, s->scale)
                      : gfx_fb_wrap(s->shadow, s->w, s->h, s->w);
    cfg->width = d->fb->width, cfg->height = d->fb->height;
    K_INFO("kms", "screen %dx%d at %d%% (%s): the desktop is %dx%d", s->pw, s->ph, s->scale,
           s->native ? "UI scaling" : "even squares", d->fb->width, d->fb->height);
    dev_scan(d, s);
    if (!s->ndev) K_WARN("kms", "no keyboard or mouse found yet (waiting for hotplug)");
    return true;
}

static void kms_close(plat_display *d) {
    kms_state *s = d->impl;
    while (s->ndev) dev_remove(s, s->ndev - 1);
    if (s->ino >= 0) close(s->ino);
    close(s->ep);
    if (s->tty_fd >= 0) {
        ioctl(s->tty_fd, KDSETMODE, KD_TEXT);
        close(s->tty_fd);
    }
    munmap(s->scan, s->scan_size);
    if (s->drm_fd >= 0) {
        xioctl(s->drm_fd, DRM_IOCTL_MODE_RMFB, &s->fb_id);
        struct drm_mode_destroy_dumb dd = {.handle = s->handle};
        xioctl(s->drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
        close(s->drm_fd);
    }
    if (s->fb_fd >= 0) close(s->fb_fd);
    gfx_fb_destroy(d->fb);
    free(s->shadow);
    free(s->xmap);
    free(s);
}

static void kms_present(plat_display *d, const gfx_rect *rects, int n) {
    kms_state *s = d->impl;
    struct drm_clip_rect clips[32];
    int nc = 0;
    for (int i = 0; i < n; i++) {
        gfx_rect lr = s->native ? gfx_dev_rect(d->fb, rects[i]) : rects[i]; /* UI scaling: in screen pixels */
        lr = gfx_rect_intersect(lr, (gfx_rect){0, 0, s->w, s->h});
        if (gfx_rect_empty(lr)) continue;
        if (!s->native && s->scale != 100) { /* even squares: every screen pixel takes the Kestrel pixel it lies in */
            int x0 = (lr.x * s->scale + 99) / 100, x1 = K_MIN(((lr.x + lr.w) * s->scale + 99) / 100, s->pw);
            int y0 = (lr.y * s->scale + 99) / 100, y1 = K_MIN(((lr.y + lr.h) * s->scale + 99) / 100, s->ph);
            for (int y = y0; y < y1; y++) {
                const u32 *src = s->shadow + (usize)K_MIN(y * 100 / s->scale, s->h - 1) * (usize)s->w;
                u32 *dst = (u32 *)(s->scan + (usize)y * s->pitch);
                for (int x = x0; x < x1; x++) dst[x] = src[s->xmap[x]];
            }
            if (nc < 32 && x1 > x0 && y1 > y0)
                clips[nc++] = (struct drm_clip_rect){(unsigned short)x0, (unsigned short)y0, (unsigned short)x1, (unsigned short)y1};
            continue;
        }
        gfx_rect r = lr;
        for (int y = r.y; y < r.y + r.h; y++)
            memcpy(s->scan + (usize)y * s->pitch + (usize)r.x * 4,
                   s->shadow + (usize)y * (usize)s->w + (usize)r.x, (usize)r.w * 4);
        if (nc < 32)
            clips[nc++] = (struct drm_clip_rect){(unsigned short)r.x, (unsigned short)r.y,
                                                 (unsigned short)(r.x + r.w),
                                                 (unsigned short)(r.y + r.h)};
    }
    /* virtio-gpu and other shadowed devices only update on DIRTYFB */
    if (s->drm_fd >= 0 && nc) {
        struct drm_mode_fb_dirty_cmd dc = {.fb_id = s->fb_id, .num_clips = (u32)nc,
                                           .clips_ptr = (u64)(uintptr_t)clips};
        ioctl(s->drm_fd, DRM_IOCTL_MODE_DIRTYFB, &dc);
    }
}

int kms_scale(const plat_display *d) { return ((const kms_state *)d->impl)->scale; }
void kms_physical_size(const plat_display *d, int *w, int *h) {
    const kms_state *s = d->impl;
    *w = s->pw, *h = s->ph;
}

static void kms_pump(plat_display *d) {
    kms_state *s = d->impl;
    if (s->input_gen != plat_input.gen) { /* new repeat settings */
        s->input_gen = plat_input.gen;
        unsigned rep[2] = { (unsigned)plat_input.repeat_delay_ms, 1000u / (unsigned)K_MAX(1, plat_input.repeat_rate) };
        for (int i = 0; i < s->ndev; i++)
            if (s->dev[i].kind & DEV_KBD) ioctl(s->dev[i].fd, EVIOCSREP, rep);
    }
    if (s->ino >= 0) {
        char buf[4096];
        bool changed = false;
        while (read(s->ino, buf, sizeof buf) > 0) changed = true;
        if (changed) dev_scan(d, s);
    }
    u64 now = k_now_ms();
    for (int i = 0; i < s->ndev; i++) {
        struct input_event ie[64];
        for (;;) {
            ssize_t r = read(s->dev[i].fd, ie, sizeof ie);
            if (r <= 0) {
                if (r < 0 && errno == ENODEV) {
                    dev_remove(s, i--);
                }
                break;
            }
            for (usize k = 0; k < (usize)r / sizeof ie[0]; k++) handle(d, s, &s->dev[i], &ie[k], now);
        }
    }
}

static int kms_fd(plat_display *d) { return ((kms_state *)d->impl)->ep; }

static void kms_wait(plat_display *d, int timeout_ms) {
    struct epoll_event ee;
    epoll_wait(((kms_state *)d->impl)->ep, &ee, 1, timeout_ms);
}

const plat_backend_ops plat_kms_ops = {
    .name = "kms",
    .open = kms_open,
    .close = kms_close,
    .present = kms_present,
    .pump = kms_pump,
    .fd = kms_fd,
    .wait = kms_wait,
};
