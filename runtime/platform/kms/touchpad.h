/* Touchpad (clickpad) behaviour for the native screen (KST-179).
 *
 * Fed the raw evdev events of one touchpad; on each SYN_REPORT it says how
 * far the pointer moves, how far to scroll and which buttons go down or up.
 * It follows every finger by itself (multitouch slots), as a laptop's
 * clickpad needs:
 *   - one finger moves the pointer
 *   - pressing the pad clicks; another finger can then drag (the pointer
 *     follows the finger that moves, not the one that presses)
 *   - the bottom strip of the pad is the button area: pressing its right
 *     half is the right button; a finger resting there does not move
 *     the pointer
 *   - pressing with two fingers (outside the button area) is the right button
 *   - pressing and releasing do not move the pointer: a finger must move a
 *     little first (the pad gives under the finger when pressed)
 *   - a short tap clicks; a tap with two fingers is the right button
 *   - tap, then touch again at once and move: drag (the button stays down
 *     until the finger lifts)
 *   - two fingers moved up or down scroll
 */
#ifndef KESTREL_PLATFORM_TOUCHPAD_H
#define KESTREL_PLATFORM_TOUCHPAD_H

#include "core/core.h"

#define TP_SLOTS 5

typedef struct {
    bool active;
    int x, y;            /* now */
    int lx, ly;          /* at the last frame */
    int sx, sy;          /* where it landed / where the hysteresis started */
    bool have_last;
    bool in_area;        /* landed in the button area and stayed there */
    bool held;           /* must move past the hysteresis before it moves the pointer */
    int hyst;            /* how far that is (pad units) */
} tp_finger;

typedef struct {
    int x_min, x_max, y_min, y_max;
    bool mt;                     /* reports every finger (ABS_MT_*) */
    tp_finger f[TP_SLOTS];
    int slot;
    int st_x, st_y, st_fingers;  /* single-touch pads: ABS_X/Y and the BTN_TOOL_* count */
    bool st_touch;
    /* the pad's button */
    bool btn_raw, btn_was;       /* BTN_LEFT now / at the last frame */
    int btn_sent;                /* the button sent for the press: PLAT_BTN_* or 0 */
    /* a touch: from the first finger landing to the last one lifting */
    bool touching;
    u64 touch_ms;
    int max_fingers, travel;
    bool pressed;                /* the pad was pressed during the touch */
    u64 tap_up_ms;               /* when the last tap was sent (tap-and-drag) */
    bool dragging;               /* a tap-and-drag holds the left button */
    /* the rests of a pixel / a wheel step */
    int frac_x, frac_y, scroll;
} touchpad;

typedef struct {
    int dx, dy;                  /* pointer motion in screen pixels */
    int wheel;                   /* > 0: up (away from you) */
    int n;                       /* button changes, in order */
    struct { int button; bool down; } btn[4];
} tp_out;

void tp_init(touchpad *t, int x_min, int x_max, int y_min, int y_max, bool multitouch);
/* One evdev event (struct input_event's type, code, value). On SYN_REPORT
 * out is filled (else left zeroed); screen_w scales the motion. */
void tp_event(touchpad *t, int type, int code, int value, u64 now_ms, int screen_w, tp_out *out);

#endif
