/* Keyboard Properties and Mouse Properties (KST-166). */
#include "cpl.h"

#define SW 400
#define SH 400
#define PW (SW - 34)

/* ---- Keyboard: Speed (repeat), Input Locales (layout) ---- */
enum { K_G1 = 1, K_DELAY_L, K_DELAY, K_D1, K_D2, K_RATE_L, K_RATE, K_R1, K_R2, K_TRY_L, K_TRY,
       K_G2, K_DE, K_US, K_NOTE };

static const int DELAYS[4] = {1000, 750, 500, 250}; /* slider 0..3: long .. short */

int cpl_keyboard(void) {
    ks_sheet s;
    if (ks_open(&s, "Keyboard Properties", SW, SH, "Speed\nInput Locales") < 0) return 1;
    ks_on(&s, 0);
    ks_add(&s, UI_GROUP, 0, 0, PW, 150, "Character repeat", K_G1);
    ks_add(&s, UI_LABEL, 12, 22, 200, 18, "Repeat &delay:", K_DELAY_L);
    ks_add(&s, UI_LABEL, 12, 50, 40, 18, "Long", K_D1);
    ks_add(&s, UI_SLIDER, 56, 44, PW - 120, 30, "0 3 3", K_DELAY);
    ks_add(&s, UI_LABEL, PW - 56, 50, 44, 18, "Short", K_D2);
    ks_add(&s, UI_LABEL, 12, 82, 200, 18, "Repeat &rate:", K_RATE_L);
    ks_add(&s, UI_LABEL, 12, 110, 40, 18, "Slow", K_R1);
    ks_add(&s, UI_SLIDER, 56, 104, PW - 120, 30, "2 30 7", K_RATE);
    ks_add(&s, UI_LABEL, PW - 56, 110, 44, 18, "Fast", K_R2);
    ks_add(&s, UI_LABEL, 0, 166, PW, 18, "Click here and hold down a key to &test the repeat rate:", K_TRY_L);
    ks_add(&s, UI_FIELD, 0, 186, PW, 22, "", K_TRY);
    int delay = cpl_get_int("repeat_delay", 500), dsel = 2;
    for (int i = 0; i < 4; i++) if (DELAYS[i] == delay) dsel = i;
    ui_set_value(s.win, K_DELAY, dsel);
    ui_set_value(s.win, K_RATE, cpl_get_int("repeat_rate", 30));
    ks_on(&s, 1);
    ks_add(&s, UI_GROUP, 0, 0, PW, 90, "Keyboard layout (for every user)", K_G2);
    ks_add(&s, UI_RADIO, 14, 24, PW - 28, 20, "&German (Germany) - QWERTZ", K_DE);
    ks_add(&s, UI_RADIO, 14, 52, PW - 28, 20, "&English (United States) - QWERTY", K_US);
    ks_add(&s, UI_LABEL, 0, 104, PW, 60,
           "German: AltGr+Q = @, AltGr+E = euro sign, AltGr+7 8 9 0 = { [ ] },\n"
           "AltGr+ss = backslash, AltGr++ = ~, AltGr+< = |, dead keys for accents.", K_NOTE);
    char kb[16];
    cpl_info("keyboard", kb, sizeof kb);
    ui_set_value(s.win, !strcmp(kb, "us") ? K_US : K_DE, 1);
    if (!ks_admin()) ui_enable(s.win, K_DE, 0), ui_enable(s.win, K_US, 0);
    ks_show(&s, 0);
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, -1);
        if (r < 0) continue;
        if (r == KS_CANCEL) break;
        if (r == KS_OK || r == KS_APPLY) {
            cpl_set_int("repeat_delay", DELAYS[K_CLAMP(ui_get_value(s.win, K_DELAY), 0, 3)]);
            cpl_set_int("repeat_rate", ui_get_value(s.win, K_RATE));
            const char *want = ui_get_value(s.win, K_US) == 1 ? "us" : "de";
            if (strcmp(want, kb) && ks_admin()) {
                int rc = k_set_keyboard(want);
                if (rc < 0) cpl_fail(s.win, "Keyboard Properties", "The keyboard layout cannot be changed.", rc);
                else snprintf(kb, sizeof kb, "%s", want);
            }
            ks_applied(&s);
            if (r == KS_OK) break;
            continue;
        }
        if (r == KS_NONE && ev.type == UI_EV_COMMAND && ev.id != K_TRY) ks_changed(&s);
    }
    ui_close(s.win);
    return 0;
}

/* ---- Mouse: Buttons, Motion ---- */
enum { M_G1 = 1, M_SWAP, M_G2, M_DBL_L, M_DBL, M_S1, M_S2, M_TEST_L, M_TEST, M_G3, M_SPEED_L, M_SPEED, M_P1, M_P2,
       M_ACCEL, M_TOUCH };

static void test_area(int win, int open) {
    ui_fill(win, M_TEST, 0, 0, 48, 48, ks_face());
    ki_put(win, M_TEST, open ? KI_FOLDER_OPEN : KI_FOLDER, 8, 8, 32);
}

int cpl_mouse(void) {
    ks_sheet s;
    if (ks_open(&s, "Mouse Properties", SW, SH, "Buttons\nMotion") < 0) return 1;
    ks_on(&s, 0);
    ks_add(&s, UI_GROUP, 0, 0, PW, 60, "Button configuration", M_G1);
    ks_add(&s, UI_CHECK, 14, 26, PW - 28, 20, "&Switch primary and secondary buttons (left-handed)", M_SWAP);
    ks_add(&s, UI_GROUP, 0, 76, PW, 130, "Double-click speed", M_G2);
    ks_add(&s, UI_LABEL, 12, 98, PW - 80, 36, "Double-click the folder to test your setting.\nIf it does not open, use a slower setting.", M_DBL_L);
    ks_add(&s, UI_CANVAS, PW - 60, 92, 48, 48, "", M_TEST);
    ks_add(&s, UI_LABEL, 12, 156, 40, 18, "Slow", M_S1);
    ks_add(&s, UI_SLIDER, 56, 150, PW - 130, 30, "200 900 7", M_DBL);
    ks_add(&s, UI_LABEL, PW - 66, 156, 40, 18, "Fast", M_S2);
    ui_set_value(s.win, M_SWAP, cpl_get_int("swap_buttons", 0));
    ui_set_value(s.win, M_DBL, 1100 - cpl_get_int("dblclick_ms", 500)); /* right = fast = short */
    test_area(s.win, 0);
    ks_on(&s, 1);
    ks_add(&s, UI_GROUP, 0, 0, PW, 120, "Speed", M_G3);
    ks_add(&s, UI_LABEL, 12, 22, PW - 24, 18, "Adjust how fast your &pointer moves:", M_SPEED_L);
    ks_add(&s, UI_LABEL, 12, 50, 40, 18, "Slow", M_P1);
    ks_add(&s, UI_SLIDER, 56, 44, PW - 130, 30, "1 20 10", M_SPEED);
    ks_add(&s, UI_LABEL, PW - 66, 50, 40, 18, "Fast", M_P2);
    ks_add(&s, UI_CHECK, 14, 86, PW - 28, 20, "&Accelerate: fast movements go further", M_ACCEL);
    ks_add(&s, UI_LABEL, 0, 134, PW, 76,
           "Touchpad: one finger moves the pointer, a tap clicks, a tap with two\n"
           "fingers or a press with two fingers is the right button, the bottom\n"
           "right corner of the pad is the right button, two fingers moved up or\n"
           "down scroll; tap, then touch again and move to drag.", M_TOUCH);
    ui_set_value(s.win, M_SPEED, cpl_get_int("pointer_speed", 10));
    ui_set_value(s.win, M_ACCEL, cpl_get_int("pointer_accel", 0));
    ks_show(&s, 0);
    int open = 0;
    unsigned long long last = 0;
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, -1);
        if (r < 0) continue;
        if (r == KS_CANCEL) break;
        if (r == KS_OK || r == KS_APPLY) {
            cpl_set_int("swap_buttons", ui_get_value(s.win, M_SWAP));
            cpl_set_int("dblclick_ms", 1100 - ui_get_value(s.win, M_DBL));
            cpl_set_int("pointer_speed", ui_get_value(s.win, M_SPEED));
            cpl_set_int("pointer_accel", ui_get_value(s.win, M_ACCEL));
            ks_applied(&s);
            if (r == KS_OK) break;
            continue;
        }
        if (r != KS_NONE) continue;
        if (ev.id == M_TEST && ev.type == UI_EV_MOUSE_DOWN) { /* the test uses the slider's speed */
            unsigned long long now = (unsigned long long)k_now_ms();
            if (now - last < (unsigned long long)(1100 - ui_get_value(s.win, M_DBL))) test_area(s.win, open = !open), last = 0;
            else last = now;
        } else if (ev.type == UI_EV_COMMAND) ks_changed(&s);
    }
    ui_close(s.win);
    return 0;
}
