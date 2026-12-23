/* Keyboard translation: German (de) and US layouts, AltGr, Caps Lock, dead
 * keys, and the full path through a headless display (plat_inject_key ->
 * plat_next_event). */
#include "ktest.h"
#include "platform/keymap.h"
#include "wm/wm.h"

/* Press (and release) a chord of scancodes on km; returns the text produced
 * by the last key's press ("" if none) and its keysym via *ks. */
static const char *chord(plat_keymap *km, const u32 *keys, int n, u32 *ks) {
    static char text[PLAT_TEXT_MAX];
    text[0] = 0;
    plat_event out[PLAT_KEYMAP_MAX_OUT];
    for (int i = 0; i < n; i++) {
        int c = plat_keymap_process(km, keys[i], true, false, 0, out);
        if (i == n - 1) {
            if (ks) *ks = out[0].keysym;
            for (int j = 0; j < c; j++)
                if (out[j].type == PLAT_EV_TEXT) memcpy(text, out[j].text, sizeof text);
        }
    }
    for (int i = n - 1; i >= 0; i--) plat_keymap_process(km, keys[i], false, false, 0, out);
    return text;
}

#define TYPE(km, ...) chord((km), (const u32[]){__VA_ARGS__}, \
                            (int)(sizeof((const u32[]){__VA_ARGS__}) / sizeof(u32)), NULL)

KTEST(de_letters_and_umlauts) {
    plat_keymap *km = plat_keymap_create("de");
    KCHECK_STR(plat_keymap_layout(km), "de");
    KCHECK_STR(TYPE(km, KEY_Y), "z"); /* QWERTZ */
    KCHECK_STR(TYPE(km, KEY_Z), "y");
    KCHECK_STR(TYPE(km, KEY_LEFTBRACE), "ü");
    KCHECK_STR(TYPE(km, KEY_SEMICOLON), "ö");
    KCHECK_STR(TYPE(km, KEY_APOSTROPHE), "ä");
    KCHECK_STR(TYPE(km, KEY_MINUS), "ß");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_LEFTBRACE), "Ü");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_SEMICOLON), "Ö");
    KCHECK_STR(TYPE(km, KEY_RIGHTSHIFT, KEY_APOSTROPHE), "Ä");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_A), "A");
    plat_keymap_destroy(km);
}

KTEST(de_shift_number_row) {
    plat_keymap *km = plat_keymap_create("de");
    static const char *const expect[] = {"!", "\"", "§", "$", "%", "&", "/", "(", ")", "="};
    for (int i = 0; i < 10; i++) KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_1 + (u32)i), expect[i]);
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_MINUS), "?");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_GRAVE), "°");
    KCHECK_STR(TYPE(km, KEY_RIGHTBRACE), "+");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_RIGHTBRACE), "*");
    KCHECK_STR(TYPE(km, KEY_BACKSLASH), "#");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_BACKSLASH), "'");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_COMMA), ";");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_DOT), ":");
    KCHECK_STR(TYPE(km, KEY_SLASH), "-");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_SLASH), "_");
    plat_keymap_destroy(km);
}

KTEST(de_altgr) {
    plat_keymap *km = plat_keymap_create("de");
    u32 ks = 0;
    KCHECK_STR(chord(km, (const u32[]){KEY_RIGHTALT, KEY_Q}, 2, &ks), "@");
    KCHECK_EQ(ks, '@');
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_E), "€");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_7), "{");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_8), "[");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_9), "]");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_0), "}");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_MINUS), "\\");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_RIGHTBRACE), "~");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_102ND), "|");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_M), "µ");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_2), "²");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_3), "³");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_W), ""); /* nothing on AltGr+W */
    /* Windows convention: Ctrl+Alt acts as AltGr. */
    KCHECK_STR(TYPE(km, KEY_LEFTCTRL, KEY_LEFTALT, KEY_Q), "@");
    /* Modifier state reported on the event. */
    plat_event out[2];
    plat_keymap_process(km, KEY_RIGHTALT, true, false, 0, out);
    KCHECK_EQ(out[0].keysym, KSYM_ISO_LEVEL3_SHIFT);
    KCHECK(plat_keymap_mods(km) & PLAT_MOD_ALTGR);
    KCHECK(!(plat_keymap_mods(km) & PLAT_MOD_ALT));
    plat_keymap_process(km, KEY_RIGHTALT, false, false, 0, out);
    KCHECK(!(plat_keymap_mods(km) & PLAT_MOD_ALTGR));
    plat_keymap_destroy(km);
}

KTEST(de_102nd_key) {
    plat_keymap *km = plat_keymap_create("de");
    KCHECK_STR(TYPE(km, KEY_102ND), "<");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_102ND), ">");
    KCHECK_EQ(KEY_102ND + 8, 94); /* X11 keycode 94 */
    plat_keymap_destroy(km);
}

KTEST(de_dead_keys) {
    plat_keymap *km = plat_keymap_create("de");
    u32 ks = 0;
    KCHECK_STR(chord(km, (const u32[]){KEY_EQUAL}, 1, &ks), ""); /* ´ is dead */
    KCHECK_EQ(ks, KSYM_DEAD_ACUTE);
    KCHECK_STR(TYPE(km, KEY_E), "é");
    KCHECK_STR(TYPE(km, KEY_EQUAL), "");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_E), "É");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_EQUAL), ""); /* ` */
    KCHECK_STR(TYPE(km, KEY_A), "à");
    KCHECK_STR(TYPE(km, KEY_GRAVE), "");                /* ^ */
    KCHECK_STR(TYPE(km, KEY_O), "ô");
    KCHECK_STR(TYPE(km, KEY_GRAVE), "");
    KCHECK_STR(TYPE(km, KEY_SPACE), "^");               /* ^ + space = ^ */
    KCHECK_STR(TYPE(km, KEY_EQUAL), "");
    KCHECK_STR(TYPE(km, KEY_SPACE), "´");
    KCHECK_STR(TYPE(km, KEY_GRAVE), "");
    KCHECK_STR(TYPE(km, KEY_X), "^x");                  /* no composition: both */
    KCHECK_STR(TYPE(km, KEY_GRAVE), "");
    KCHECK_STR(TYPE(km, KEY_GRAVE), "^");               /* ^ ^ = ^ */
    KCHECK_STR(TYPE(km, KEY_GRAVE), "");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_U), "Û");    /* Shift does not cancel */
    KCHECK_STR(TYPE(km, KEY_EQUAL), "");
    KCHECK_STR(TYPE(km, KEY_ESC), "");                  /* Esc cancels */
    KCHECK_STR(TYPE(km, KEY_E), "e");
    plat_keymap_destroy(km);
}

KTEST(caps_lock_and_shortcuts) {
    plat_keymap *km = plat_keymap_create("de");
    TYPE(km, KEY_CAPSLOCK);
    KCHECK(plat_keymap_mods(km) & PLAT_MOD_CAPS_LOCK);
    KCHECK_STR(TYPE(km, KEY_A), "A");
    KCHECK_STR(TYPE(km, KEY_LEFTBRACE), "Ü");
    KCHECK_STR(TYPE(km, KEY_1), "1"); /* caps lock leaves digits alone */
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_A), "a");
    TYPE(km, KEY_CAPSLOCK);
    KCHECK(!(plat_keymap_mods(km) & PLAT_MOD_CAPS_LOCK));
    u32 ks = 0;
    KCHECK_STR(chord(km, (const u32[]){KEY_LEFTCTRL, KEY_C}, 2, &ks), ""); /* Ctrl+C: no text */
    KCHECK_EQ(ks, 'c');
    KCHECK_STR(chord(km, (const u32[]){KEY_LEFTALT, KEY_F4}, 2, &ks), "");
    KCHECK_EQ(ks, KSYM_F1 + 3);
    KCHECK_STR(chord(km, (const u32[]){KEY_LEFTSHIFT, KEY_TAB}, 2, &ks), "");
    KCHECK_EQ(ks, KSYM_ISO_LEFT_TAB);
    KCHECK_STR(chord(km, (const u32[]){KEY_ENTER}, 1, &ks), "");
    KCHECK_EQ(ks, KSYM_RETURN);
    plat_keymap_destroy(km);
}

KTEST(keypad_and_repeat) {
    plat_keymap *km = plat_keymap_create("de");
    KCHECK_STR(TYPE(km, KEY_KP7), "7"); /* Num Lock defaults to on */
    KCHECK_STR(TYPE(km, KEY_KPDOT), ",");
    plat_keymap_set_locks(km, false, false);
    u32 ks = 0;
    KCHECK_STR(chord(km, (const u32[]){KEY_KP7}, 1, &ks), "");
    KCHECK_EQ(ks, KSYM_KP_HOME);
    plat_event out[2];
    plat_keymap_process(km, KEY_A, true, false, 0, out);
    int n = plat_keymap_process(km, KEY_A, true, true, 0, out);
    KCHECK_EQ(n, 2);
    KCHECK(out[0].repeat);
    KCHECK_STR(out[1].text, "a");
    plat_keymap_process(km, KEY_A, false, false, 0, out);
    /* Repeated Caps Lock presses do not toggle. */
    plat_keymap_process(km, KEY_CAPSLOCK, true, false, 0, out);
    plat_keymap_process(km, KEY_CAPSLOCK, true, true, 0, out);
    KCHECK(plat_keymap_mods(km) & PLAT_MOD_CAPS_LOCK);
    plat_keymap_reset(km);
    KCHECK(!(plat_keymap_mods(km) & PLAT_MOD_SHIFT));
    plat_keymap_destroy(km);
}

KTEST(us_layout) {
    plat_keymap *km = plat_keymap_create("us");
    KCHECK_STR(TYPE(km, KEY_Y), "y");
    KCHECK_STR(TYPE(km, KEY_LEFTSHIFT, KEY_2), "@");
    KCHECK_STR(TYPE(km, KEY_RIGHTALT, KEY_Q), ""); /* right Alt is plain Alt */
    KCHECK(!plat_keymap_create("xx"));
    plat_keymap_destroy(km);
}

KTEST(utf8_and_names) {
    char b[5];
    KCHECK_EQ(plat_utf8_encode('A', b), 1);
    KCHECK_EQ(plat_utf8_encode(0xE4, b), 2);
    KCHECK_EQ(plat_utf8_encode(0x20AC, b), 3);
    KCHECK_EQ(plat_utf8_encode(0x1F600, b), 4);
    KCHECK_STR(plat_keysym_name('0'), "0");
    KCHECK_STR(plat_keysym_name('z'), "z");
    KCHECK_STR(plat_keysym_name('~'), "~");
    KCHECK_STR(plat_keysym_name(KSYM_DEAD_ACUTE), "dead_acute");
    KCHECK(plat_keysym_name(0x12345) == NULL);
    KCHECK_EQ(plat_keysym_to_unicode(KSYM_EURO), 0x20AC);
    KCHECK_EQ(plat_keysym_to_unicode(0x10020AC), 0x20AC);
    KCHECK_EQ(plat_keysym_to_unicode(KSYM_RETURN), 0);
    KCHECK_EQ(wm_script_scancode("altgr"), KEY_RIGHTALT);
    KCHECK_EQ(wm_script_scancode("q"), KEY_Q);
    KCHECK_EQ(wm_script_scancode("f12"), KEY_F12);
    KCHECK_EQ(wm_script_scancode("nope"), 0);
}

KTEST(through_headless_display) {
    plat_config cfg = {320, 240, false, "t", "de", false, 0};
    plat_display *d = plat_open("headless", &cfg);
    KCHECK(d != NULL);
    if (!d) return;
    plat_inject_key(d, KEY_RIGHTALT, true);
    plat_inject_key(d, KEY_Q, true);
    plat_inject_key(d, KEY_Q, false);
    plat_inject_key(d, KEY_RIGHTALT, false);
    plat_event ev;
    int n = 0;
    bool saw_text = false;
    while (plat_next_event(d, &ev)) {
        n++;
        if (ev.type == PLAT_EV_KEY_DOWN && ev.scancode == KEY_Q) {
            KCHECK_EQ(ev.keysym, '@');
            KCHECK(ev.mods & PLAT_MOD_ALTGR);
        }
        if (ev.type == PLAT_EV_TEXT) {
            KCHECK_STR(ev.text, "@");
            saw_text = true;
        }
    }
    KCHECK_EQ(n, 5); /* AltGr down, Q down, TEXT, Q up, AltGr up */
    KCHECK(saw_text);
    KCHECK_EQ(plat_fd(d), -1);
    KCHECK(!plat_wait(d, 0));
    plat_close(d);
    KCHECK(plat_open("nonexistent", &cfg) == NULL);
}

KTEST_MAIN()
