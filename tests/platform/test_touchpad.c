/* Touchpad behaviour (runtime/platform/kms/touchpad.c), fed the evdev
 * events a multitouch clickpad sends (an ELAN pad: 0..3200 x 0..2000). */
#include "ktest.h"
#include "platform/kms/touchpad.h"
#include "platform/platform.h"

#include <linux/input.h>

static touchpad g_t;
static u64 g_ms;
static int g_x, g_y, g_wheel;           /* where the pointer is, scrolled */
static int g_down[4], g_clicks[4];      /* buttons held now / clicks (down then up) */
static int g_ids = 100;

static void ev(int type, int code, int value)
{
    tp_out o;
    tp_event(&g_t, type, code, value, g_ms, 1280, &o);
    g_x += o.dx, g_y += o.dy, g_wheel += o.wheel;
    for (int i = 0; i < o.n; i++) {
        int b = o.btn[i].button;
        if (o.btn[i].down) g_down[b] = 1;
        else if (g_down[b]) g_down[b] = 0, g_clicks[b]++;
    }
}
static void syn(void) { ev(EV_SYN, SYN_REPORT, 0); g_ms += 10; }
/* finger `slot` lands at / moves to (x, y) */
static void put(int slot, int x, int y, bool land)
{
    ev(EV_ABS, ABS_MT_SLOT, slot);
    if (land) ev(EV_ABS, ABS_MT_TRACKING_ID, g_ids++);
    ev(EV_ABS, ABS_MT_POSITION_X, x);
    ev(EV_ABS, ABS_MT_POSITION_Y, y);
}
static void lift(int slot) { ev(EV_ABS, ABS_MT_SLOT, slot); ev(EV_ABS, ABS_MT_TRACKING_ID, -1); }
static void press(bool down) { ev(EV_KEY, BTN_LEFT, down); }

static void reset(void)
{
    tp_init(&g_t, 0, 3200, 0, 2000, true);
    g_ms = 1000, g_x = g_y = g_wheel = 0, g_ids = 100;
    for (int i = 0; i < 4; i++) g_down[i] = g_clicks[i] = 0;
}

KTEST(one_finger_moves_and_slow_moves_add_up)
{
    reset();
    put(0, 1000, 1000, true), syn();
    for (int i = 1; i <= 100; i++) put(0, 1000 + i * 2, 1000, false), syn(); /* 2 units at a time */
    lift(0), syn();
    KCHECK(g_x > 100 && g_x < 140); /* 200 units of 3200, the pad is 1.5 screens: 120 px */
    KCHECK_EQ(g_y, 0);
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 0);
}

KTEST(pressing_does_not_move_the_pointer)
{
    reset();
    put(0, 1600, 1000, true), syn();
    g_ms += 300;
    /* the pad gives under the finger: it slides a little while pressed and let go */
    press(true), put(0, 1600, 1030, false), syn();
    put(0, 1603, 1045, false), syn();
    press(false), put(0, 1601, 1020, false), syn();
    lift(0), syn();
    KCHECK_EQ(g_x, 0);
    KCHECK_EQ(g_y, 0);
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 1);
    KCHECK_EQ(g_clicks[PLAT_BTN_RIGHT], 0);
}

KTEST(press_with_one_finger_and_drag_with_another)
{
    reset();
    put(0, 800, 1500, true), syn();       /* finger 1 */
    g_ms += 200;
    press(true), syn();                    /* presses the pad down and keeps it there */
    KCHECK_EQ(g_down[PLAT_BTN_LEFT], 1);
    put(1, 2000, 800, true), syn();        /* finger 2 lands... */
    for (int i = 1; i <= 30; i++) put(1, 2000 + i * 20, 800, false), syn(); /* ...and drags */
    KCHECK_EQ(g_down[PLAT_BTN_LEFT], 1);   /* still the left button, held */
    KCHECK_EQ(g_down[PLAT_BTN_RIGHT], 0);
    KCHECK(g_x > 200);                     /* the pointer followed finger 2 */
    KCHECK_EQ(g_wheel, 0);                 /* no scrolling */
    lift(1), syn();
    press(false), syn();
    lift(0), syn();
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 1);
    KCHECK_EQ(g_clicks[PLAT_BTN_RIGHT], 0);
}

KTEST(one_finger_presses_and_moves)
{
    reset();
    put(0, 1000, 1000, true), syn();
    g_ms += 200;
    press(true), syn();
    for (int i = 1; i <= 30; i++) put(0, 1000 + i * 20, 1000, false), syn(); /* drags with the same finger */
    KCHECK_EQ(g_down[PLAT_BTN_LEFT], 1);
    KCHECK(g_x > 200);
    press(false), lift(0), syn();
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 1);
}

KTEST(the_button_area_right_half_is_the_right_button)
{
    reset();
    put(0, 2600, 1950, true), syn();      /* bottom right */
    g_ms += 200;
    press(true), syn(), press(false), syn();
    lift(0), syn();
    KCHECK_EQ(g_clicks[PLAT_BTN_RIGHT], 1);
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 0);
    put(0, 600, 1950, true), syn();       /* bottom left */
    g_ms += 200;
    press(true), syn(), press(false), syn();
    lift(0), syn();
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 1);
}

KTEST(a_thumb_resting_in_the_button_area_does_not_move_the_pointer)
{
    reset();
    put(0, 600, 1950, true), syn();       /* thumb rests at the bottom */
    put(1, 1500, 800, true), syn();       /* the index finger moves */
    for (int i = 1; i <= 20; i++) put(1, 1500 + i * 20, 800, false), put(0, 600 + (i % 2) * 15, 1950, false), syn();
    KCHECK(g_x > 150);
    KCHECK_EQ(g_wheel, 0);                /* one moving finger: no scrolling */
    g_ms += 100;
    press(true), syn(), press(false), syn(); /* the thumb clicks */
    lift(0), lift(1), syn();
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 1);
}

KTEST(two_fingers_pressing_is_the_right_button)
{
    reset();
    put(0, 1200, 900, true), put(1, 1600, 900, true), syn();
    g_ms += 200;
    press(true), syn(), press(false), syn();
    lift(0), lift(1), syn();
    KCHECK_EQ(g_clicks[PLAT_BTN_RIGHT], 1);
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 0);
}

KTEST(taps_click_and_two_fingers_tap_right)
{
    reset();
    put(0, 1000, 1000, true), syn(), lift(0), syn();
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 1);
    g_ms += 1000;
    put(0, 1000, 1000, true), put(1, 1400, 1000, true), syn(), lift(0), lift(1), syn();
    KCHECK_EQ(g_clicks[PLAT_BTN_RIGHT], 1);
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 1);
}

KTEST(tap_then_touch_again_drags)
{
    reset();
    put(0, 1000, 1000, true), syn(), lift(0), syn();          /* tap */
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 1);
    g_ms += 100;
    put(0, 1000, 1000, true), syn();                          /* touch again at once */
    KCHECK_EQ(g_down[PLAT_BTN_LEFT], 1);
    for (int i = 1; i <= 30; i++) put(0, 1000 + i * 20, 1000, false), syn();
    KCHECK_EQ(g_down[PLAT_BTN_LEFT], 1);                      /* dragging */
    KCHECK(g_x > 200);
    lift(0), syn();
    KCHECK_EQ(g_down[PLAT_BTN_LEFT], 0);                      /* let go */
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT], 2);
}

KTEST(two_fingers_scroll_without_moving_the_pointer)
{
    reset();
    put(0, 1300, 1500, true), put(1, 1700, 1500, true), syn();
    for (int i = 1; i <= 40; i++) put(0, 1300, 1500 - i * 20, false), put(1, 1700, 1500 - i * 20, false), syn();
    lift(0), lift(1), syn();
    KCHECK(g_wheel <= -2); /* fingers up: the page goes down */
    KCHECK_EQ(g_x, 0);
    KCHECK_EQ(g_y, 0);
    KCHECK_EQ(g_clicks[PLAT_BTN_LEFT] + g_clicks[PLAT_BTN_RIGHT], 0);
}

KTEST_MAIN()
