/* The native screen without a screen (KST-176 on the laptop): the touchpad
 * (taps, right button, two-finger scrolling), a touch screen, and the sharp
 * scaling of the picture. kms.c is compiled into this test, so its own
 * functions are fed with the events a real ELAN touchpad sends. */
#include "ktest.h"
#include "platform/kms/kms.c"

static void no_pump(plat_display *d) { (void)d; }
static const plat_backend_ops g_test_ops = {.name = "test", .pump = no_pump};

static plat_display *pad_display(kms_state **sp, kdev **kp, unsigned kind)
{
    plat_display *d = K_NEW(plat_display);
    d->ops = &g_test_ops;
    d->fb = gfx_fb_create(1280, 720);
    d->keymap = plat_keymap_create("de");
    d->pointer_x = 640, d->pointer_y = 360;
    kms_state *s = K_NEW(kms_state);
    s->ndev = 1;
    kdev *k = &s->dev[0];
    k->kind = kind;
    k->ax_min = 0, k->ax_max = 3200, k->ay_min = 0, k->ay_max = 2000;
    d->impl = s;
    *sp = s, *kp = k;
    return d;
}

static void ev(plat_display *d, kms_state *s, kdev *k, int type, int code, int value, u64 ms)
{
    struct input_event ie = {.type = (unsigned short)type, .code = (unsigned short)code, .value = value};
    handle(d, s, k, &ie, ms);
}
static void syn(plat_display *d, kms_state *s, kdev *k, u64 ms) { ev(d, s, k, EV_SYN, SYN_REPORT, 0, ms); }

/* fingers touch at (x, y) */

/* the queued events: counts by type, the last button pressed, the wheel */
typedef struct { int moves, downs, ups, wheel, button; } seen;
static seen drain(plat_display *d)
{
    seen r = {0};
    plat_event e;
    while (plat_next_event(d, &e)) {
        if (e.type == PLAT_EV_MOUSE_MOVE) r.moves++;
        if (e.type == PLAT_EV_MOUSE_DOWN) r.downs++, r.button = e.button;
        if (e.type == PLAT_EV_MOUSE_UP) r.ups++;
        if (e.type == PLAT_EV_WHEEL) r.wheel += e.wheel_dy;
    }
    return r;
}

KTEST(a_touchpad_moves_the_pointer_through_kms)
{
    kms_state *s;
    kdev *k;
    plat_display *d = pad_display(&s, &k, DEV_PAD);
    tp_init(&k->tp, 0, 3200, 0, 2000, true);
    ev(d, s, k, EV_ABS, ABS_MT_SLOT, 0, 0), ev(d, s, k, EV_ABS, ABS_MT_TRACKING_ID, 1, 0);
    ev(d, s, k, EV_ABS, ABS_MT_POSITION_X, 1000, 0), ev(d, s, k, EV_ABS, ABS_MT_POSITION_Y, 1000, 0), syn(d, s, k, 0);
    for (int i = 1; i <= 20; i++) ev(d, s, k, EV_ABS, ABS_MT_POSITION_X, 1000 + i * 20, 0), syn(d, s, k, (u64)i * 10);
    seen r = drain(d);
    KCHECK(r.moves > 10);
    KCHECK(d->pointer_x > 640 + 150);
}

KTEST(a_touch_screen_points_where_it_is_touched)
{
    kms_state *s;
    kdev *k;
    plat_display *d = pad_display(&s, &k, DEV_ABS);
    ev(d, s, k, EV_ABS, ABS_X, 1600, 0), ev(d, s, k, EV_ABS, ABS_Y, 1000, 0);
    ev(d, s, k, EV_KEY, BTN_TOUCH, 1, 0), syn(d, s, k, 0);
    seen r = drain(d);
    KCHECK_EQ(r.downs, 1);
    KCHECK(d->pointer_x > 630 && d->pointer_x < 650);
}

KTEST(at_200_every_pixel_is_an_even_2x2_square)
{
    kms_state s = {0};
    s.drm_fd = s.fb_fd = -1;
    s.pw = 1920, s.ph = 1080, s.scale = 200;
    s.w = 960, s.h = 540;
    s.xmap = k_xcalloc((usize)s.pw, sizeof(int));
    for (int x = 0; x < s.pw; x++) s.xmap[x] = K_MIN(x * 100 / s.scale, s.w - 1);
    s.shadow = k_xcalloc((usize)s.w * (usize)s.h, 4);
    for (int i = 0; i < s.w * s.h; i++) s.shadow[i] = (u32)(i * 2654435761u) & 0xFFFFFF; /* every pixel different */
    s.pitch = (u32)s.pw * 4;
    s.scan = k_xcalloc((usize)s.pitch * (usize)s.ph, 1);
    plat_display d = {0};
    d.impl = &s;
    kms_present(&d, (gfx_rect[]){{0, 0, 960, 540}}, 1);
    const u32 *out = (const u32 *)s.scan;
    int wrong = 0;
    for (int y = 0; y < s.ph; y++)
        for (int x = 0; x < s.pw; x++) wrong += out[y * s.pw + x] != s.shadow[(y / 2) * s.w + x / 2];
    KCHECK_EQ(wrong, 0); /* screen pixel (x, y) is Kestrel pixel (x/2, y/2): even squares, nothing mixed */
    /* a part of the picture changes only the squares it covers */
    memset(s.scan, 0x55, (usize)s.pitch * (usize)s.ph);
    kms_present(&d, (gfx_rect[]){{100, 100, 10, 10}}, 1);
    KCHECK_EQ(out[199 * 1920 + 200], 0x55555555u);
    KCHECK_EQ(out[200 * 1920 + 200], s.shadow[100 * 960 + 100]);
    KCHECK_EQ(out[219 * 1920 + 219], s.shadow[109 * 960 + 109]);
    KCHECK_EQ(out[220 * 1920 + 220], 0x55555555u);
}

KTEST(ui_scaling_shows_the_screen_pixels_of_what_changed)
{
    kms_state s = {0};
    s.drm_fd = s.fb_fd = -1;
    s.pw = 1920, s.ph = 1080, s.scale = 150, s.native = true;
    s.w = s.pw, s.h = s.ph;
    s.shadow = k_xcalloc((usize)s.pw * (usize)s.ph, 4);
    s.pitch = (u32)s.pw * 4;
    s.scan = k_xcalloc((usize)s.pitch * (usize)s.ph, 1);
    plat_display d = {0};
    d.impl = &s;
    d.fb = gfx_fb_wrap_scaled(s.shadow, s.pw, s.ph, s.pw, s.scale);
    KCHECK_EQ(d.fb->width, 1280); /* as big as a 1280x720 screen */
    gfx_fill_rect(d.fb, (gfx_rect){100, 100, 10, 10}, GFX_HEX(0xFF0000));
    kms_present(&d, (gfx_rect[]){{100, 100, 10, 10}}, 1);
    const u32 *out = (const u32 *)s.scan;
    int red = 0;
    for (int i = 0; i < s.pw * s.ph; i++) red += (out[i] & 0xFFFFFF) == 0xFF0000;
    KCHECK_EQ(red, 15 * 15); /* 10 pixels at 150%: 15 real screen pixels */
}

KTEST_MAIN()
