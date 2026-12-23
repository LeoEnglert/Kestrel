/* Touchpad (clickpad) behaviour: see touchpad.h. */
#include "platform/kms/touchpad.h"
#include "platform/platform.h"

#include <linux/input.h>
#include <stdlib.h>
#include <string.h>

#define TAP_MS 200          /* a touch shorter than this... */
#define TAP_DRAG_MS 300     /* ...and a new touch this soon after a tap drags */

void tp_init(touchpad *t, int x_min, int x_max, int y_min, int y_max, bool multitouch)
{
    memset(t, 0, sizeof *t);
    t->x_min = x_min, t->x_max = K_MAX(x_max, x_min + 1);
    t->y_min = y_min, t->y_max = K_MAX(y_max, y_min + 1);
    t->mt = multitouch;
}

static int range_x(const touchpad *t) { return t->x_max - t->x_min; }
static int range_y(const touchpad *t) { return t->y_max - t->y_min; }
/* the bottom eighth of the pad: where the buttons are */
static bool in_button_area(const touchpad *t, int y) { return y >= t->y_max - range_y(t) / 8; }
/* how far a finger must move before it moves the pointer: a little after it
 * lands, more after the pad was pressed or let go (it gives under the finger) */
static int land_hysteresis(const touchpad *t) { return range_x(t) / 150; }
static int press_hysteresis(const touchpad *t) { return range_x(t) / 40; }

static void send(tp_out *o, int button, bool down)
{
    if (o->n < 4) o->btn[o->n].button = button, o->btn[o->n].down = down, o->n++;
}

/* the fingers on the pad now (single-touch pads: one, at ABS_X/Y) */
static int fingers(touchpad *t, tp_finger **list)
{
    int n = 0;
    if (!t->mt) { /* one position only */
        if (!t->st_touch) return 0;
        t->f[0].active = true, t->f[0].x = t->st_x, t->f[0].y = t->st_y;
        list[0] = &t->f[0];
        return 1;
    }
    for (int i = 0; i < TP_SLOTS; i++)
        if (t->f[i].active) list[n++] = &t->f[i];
    return n;
}

void tp_event(touchpad *t, int type, int code, int value, u64 now, int screen_w, tp_out *out)
{
    memset(out, 0, sizeof *out);
    if (type == EV_ABS) {
        tp_finger *f = &t->f[K_CLAMP(t->slot, 0, TP_SLOTS - 1)];
        switch (code) {
        case ABS_MT_SLOT: t->slot = value; break;
        case ABS_MT_TRACKING_ID:
            if (value < 0) f->active = false;
            else memset(f, 0, sizeof *f), f->active = true, f->held = true, f->hyst = land_hysteresis(t);
            break;
        case ABS_MT_POSITION_X: f->x = value; break;
        case ABS_MT_POSITION_Y: f->y = value; break;
        case ABS_X: t->st_x = value; break;
        case ABS_Y: t->st_y = value; break;
        }
        return;
    }
    if (type == EV_KEY) {
        switch (code) {
        case BTN_LEFT: t->btn_raw = value != 0; break;
        case BTN_TOUCH:
            if (!t->mt) {
                t->st_touch = value != 0;
                if (value) memset(&t->f[0], 0, sizeof t->f[0]), t->f[0].held = true, t->f[0].hyst = land_hysteresis(t);
                else t->f[0].active = false;
            }
            break;
        case BTN_TOOL_FINGER: if (value) t->st_fingers = 1; break;
        case BTN_TOOL_DOUBLETAP: if (value) t->st_fingers = 2; break;
        case BTN_TOOL_TRIPLETAP: if (value) t->st_fingers = 3; break;
        }
        return;
    }
    if (type != EV_SYN || code != SYN_REPORT) return;

    /* ---- one frame ---- */
    tp_finger *list[TP_SLOTS];
    int n = fingers(t, list);
    int count = t->mt ? n : (t->st_touch ? K_MAX(1, t->st_fingers) : 0);

    /* a touch begins / ends */
    if (count && !t->touching) {
        t->touching = true, t->touch_ms = now, t->max_fingers = 0, t->travel = 0, t->pressed = false;
        t->scroll = 0;
        if (count == 1 && t->tap_up_ms && now - t->tap_up_ms < TAP_DRAG_MS && !t->btn_raw) {
            t->dragging = true; /* tap, then touch again: drag */
            send(out, PLAT_BTN_LEFT, true);
        }
    }
    t->max_fingers = K_MAX(t->max_fingers, count);

    /* fingers: new ones remember where they landed */
    for (int i = 0; i < n; i++) {
        tp_finger *f = list[i];
        if (!f->have_last) {
            f->lx = f->x, f->ly = f->y, f->sx = f->x, f->sy = f->y, f->have_last = true;
            f->in_area = in_button_area(t, f->y);
        }
        if (f->in_area && !in_button_area(t, f->y)) f->in_area = false; /* left the button area */
    }

    /* the pad's button: which button it is, decided when it goes down */
    if (t->btn_raw && !t->btn_was) {
        int b = PLAT_BTN_LEFT;
        tp_finger *area = NULL;
        for (int i = 0; i < n; i++)
            if (list[i]->in_area && (!area || list[i]->y > area->y)) area = list[i];
        if (area) b = area->x >= t->x_min + range_x(t) / 2 ? PLAT_BTN_RIGHT : PLAT_BTN_LEFT;
        else {
            int outside = 0;
            for (int i = 0; i < n; i++) outside += !list[i]->in_area;
            if (outside >= 2) b = PLAT_BTN_RIGHT; /* two fingers press: the right button */
        }
        if (t->dragging) { send(out, PLAT_BTN_LEFT, false); t->dragging = false; }
        t->btn_sent = b, t->pressed = true;
        send(out, b, true);
        for (int i = 0; i < n; i++)
            list[i]->held = true, list[i]->hyst = press_hysteresis(t), list[i]->sx = list[i]->x, list[i]->sy = list[i]->y;
    } else if (!t->btn_raw && t->btn_was) {
        if (t->btn_sent) send(out, t->btn_sent, false);
        t->btn_sent = 0;
        for (int i = 0; i < n; i++)
            list[i]->held = true, list[i]->hyst = press_hysteresis(t), list[i]->sx = list[i]->x, list[i]->sy = list[i]->y;
    }
    t->btn_was = t->btn_raw;

    /* the fingers that may move the pointer: not those resting in the button area
     * (unless one finger is all there is and the pad is not pressed) */
    tp_finger *mov[TP_SLOTS];
    int nm = 0;
    for (int i = 0; i < n; i++)
        if (!list[i]->in_area) mov[nm++] = list[i];
    if (!nm && n == 1 && !t->btn_raw) mov[nm++] = list[0];

    /* hysteresis: a finger moves the pointer only after it moved a little */
    for (int i = 0; i < nm; i++) {
        tp_finger *f = mov[i];
        if (f->held && abs(f->x - f->sx) + abs(f->y - f->sy) > f->hyst) {
            f->held = false;
            f->lx = f->sx, f->ly = f->sy; /* the motion so far is not lost */
        }
    }

    int dx = 0, dy = 0;
    if ((t->mt ? nm >= 2 : count >= 2) && !t->btn_raw && !t->dragging) { /* two fingers: scroll */
        int sum = 0, k = 0;
        for (int i = 0; i < nm; i++)
            if (!mov[i]->held) sum += mov[i]->y - mov[i]->ly, k++;
        if (k) {
            t->scroll += sum / k;
            int step = K_MAX(1, range_x(t) / 12);
            out->wheel = t->scroll / step; /* fingers up (dy < 0): the page goes down (wheel < 0) */
            t->scroll %= step;
        }
    } else if (nm) { /* the pointer follows the finger that moves most */
        int best = -1;
        for (int i = 0; i < nm; i++) {
            if (mov[i]->held) continue;
            int m = abs(mov[i]->x - mov[i]->lx) + abs(mov[i]->y - mov[i]->ly);
            if (best < 0 || m > best) best = m, dx = mov[i]->x - mov[i]->lx, dy = mov[i]->y - mov[i]->ly;
        }
    }
    t->travel += abs(dx) + abs(dy);
    if (dx || dy) { /* the pad spans the screen's width once and a half */
        int r = range_x(t);
        t->frac_x += dx * screen_w * 3 / 2, t->frac_y += dy * screen_w * 3 / 2;
        out->dx = t->frac_x / r, out->dy = t->frac_y / r;
        t->frac_x %= r, t->frac_y %= r;
    }
    for (int i = 0; i < n; i++) list[i]->lx = list[i]->x, list[i]->ly = list[i]->y;

    /* the touch ends: a short, still touch without a press is a tap */
    if (!count && t->touching) {
        t->touching = false;
        if (t->dragging) {
            send(out, PLAT_BTN_LEFT, false);
            t->dragging = false;
            t->tap_up_ms = 0;
        } else if (!t->pressed && now - t->touch_ms < TAP_MS && t->travel < range_x(t) / 25 && t->max_fingers <= 2) {
            int b = t->max_fingers == 2 ? PLAT_BTN_RIGHT : PLAT_BTN_LEFT;
            send(out, b, true);
            send(out, b, false);
            t->tap_up_ms = b == PLAT_BTN_LEFT ? now : 0;
        } else
            t->tap_up_ms = 0;
        t->frac_x = t->frac_y = 0;
    }
}
