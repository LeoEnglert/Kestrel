/* Key identifiers used by platform events.
 *
 * - Scancodes are Linux evdev codes (linux/input-event-codes.h). They name a
 *   *physical* key and are layout independent. X11 keycodes are evdev + 8.
 * - Keysyms use the X11/xkbcommon keysym numbering, so a future backend built
 *   on libxkbcommon can pass xkb_keysym_t values through unchanged. Printable
 *   Latin-1 keysyms equal their code point; other Unicode characters are
 *   0x01000000 + code point (except the legacy EuroSign 0x20AC). */
#ifndef KESTREL_PLATFORM_KEYS_H
#define KESTREL_PLATFORM_KEYS_H

/* ---- scancodes (evdev) ------------------------------------------------- */
enum {
    KEY_RESERVED = 0, KEY_ESC = 1,
    KEY_1 = 2, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0,
    KEY_MINUS = 12, KEY_EQUAL = 13, KEY_BACKSPACE = 14, KEY_TAB = 15,
    KEY_Q = 16, KEY_W, KEY_E, KEY_R, KEY_T, KEY_Y, KEY_U, KEY_I, KEY_O, KEY_P,
    KEY_LEFTBRACE = 26, KEY_RIGHTBRACE = 27, KEY_ENTER = 28, KEY_LEFTCTRL = 29,
    KEY_A = 30, KEY_S, KEY_D, KEY_F, KEY_G, KEY_H, KEY_J, KEY_K, KEY_L,
    KEY_SEMICOLON = 39, KEY_APOSTROPHE = 40, KEY_GRAVE = 41, KEY_LEFTSHIFT = 42,
    KEY_BACKSLASH = 43,
    KEY_Z = 44, KEY_X, KEY_C, KEY_V, KEY_B, KEY_N, KEY_M,
    KEY_COMMA = 51, KEY_DOT = 52, KEY_SLASH = 53, KEY_RIGHTSHIFT = 54, KEY_KPASTERISK = 55,
    KEY_LEFTALT = 56, KEY_SPACE = 57, KEY_CAPSLOCK = 58,
    KEY_F1 = 59, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10,
    KEY_NUMLOCK = 69, KEY_SCROLLLOCK = 70,
    KEY_KP7 = 71, KEY_KP8 = 72, KEY_KP9 = 73, KEY_KPMINUS = 74, KEY_KP4 = 75, KEY_KP5 = 76,
    KEY_KP6 = 77, KEY_KPPLUS = 78, KEY_KP1 = 79, KEY_KP2 = 80, KEY_KP3 = 81, KEY_KP0 = 82,
    KEY_KPDOT = 83, KEY_102ND = 86, /* ISO key left of Z: <>| on German keyboards */
    KEY_F11 = 87, KEY_F12 = 88, KEY_KPENTER = 96, KEY_RIGHTCTRL = 97, KEY_KPSLASH = 98,
    KEY_SYSRQ = 99, KEY_RIGHTALT = 100, KEY_HOME = 102, KEY_UP = 103, KEY_PAGEUP = 104,
    KEY_LEFT = 105, KEY_RIGHT = 106, KEY_END = 107, KEY_DOWN = 108, KEY_PAGEDOWN = 109,
    KEY_INSERT = 110, KEY_DELETE = 111, KEY_PAUSE = 119, KEY_LEFTMETA = 125,
    KEY_RIGHTMETA = 126, KEY_COMPOSE = 127,
    KEY_MAX_SCANCODE = 255,
};

/* ---- keysyms (X11 / xkbcommon numbering) ------------------------------- */
enum {
    KSYM_NONE = 0,
    KSYM_BACKSPACE = 0xff08, KSYM_TAB = 0xff09, KSYM_RETURN = 0xff0d, KSYM_PAUSE = 0xff13,
    KSYM_SCROLL_LOCK = 0xff14, KSYM_SYS_REQ = 0xff15, KSYM_ESCAPE = 0xff1b,
    KSYM_HOME = 0xff50, KSYM_LEFT = 0xff51, KSYM_UP = 0xff52, KSYM_RIGHT = 0xff53,
    KSYM_DOWN = 0xff54, KSYM_PAGE_UP = 0xff55, KSYM_PAGE_DOWN = 0xff56, KSYM_END = 0xff57,
    KSYM_PRINT = 0xff61, KSYM_INSERT = 0xff63, KSYM_MENU = 0xff67, KSYM_NUM_LOCK = 0xff7f,
    KSYM_KP_ENTER = 0xff8d, KSYM_KP_HOME = 0xff95, KSYM_KP_LEFT = 0xff96, KSYM_KP_UP = 0xff97,
    KSYM_KP_RIGHT = 0xff98, KSYM_KP_DOWN = 0xff99, KSYM_KP_PAGE_UP = 0xff9a,
    KSYM_KP_PAGE_DOWN = 0xff9b, KSYM_KP_END = 0xff9c, KSYM_KP_BEGIN = 0xff9d,
    KSYM_KP_INSERT = 0xff9e, KSYM_KP_DELETE = 0xff9f, KSYM_KP_MULTIPLY = 0xffaa,
    KSYM_KP_ADD = 0xffab, KSYM_KP_SEPARATOR = 0xffac, KSYM_KP_SUBTRACT = 0xffad,
    KSYM_KP_DECIMAL = 0xffae, KSYM_KP_DIVIDE = 0xffaf, KSYM_KP_0 = 0xffb0, /* .. KP_9 = 0xffb9 */
    KSYM_F1 = 0xffbe, /* .. F12 = 0xffc9 */
    KSYM_SHIFT_L = 0xffe1, KSYM_SHIFT_R = 0xffe2, KSYM_CONTROL_L = 0xffe3,
    KSYM_CONTROL_R = 0xffe4, KSYM_CAPS_LOCK = 0xffe5, KSYM_ALT_L = 0xffe9, KSYM_ALT_R = 0xffea,
    KSYM_SUPER_L = 0xffeb, KSYM_SUPER_R = 0xffec, KSYM_DELETE = 0xffff,
    KSYM_ISO_LEVEL3_SHIFT = 0xfe03, /* AltGr */
    KSYM_ISO_LEFT_TAB = 0xfe20,     /* Shift+Tab */
    KSYM_DEAD_GRAVE = 0xfe50, KSYM_DEAD_ACUTE = 0xfe51, KSYM_DEAD_CIRCUMFLEX = 0xfe52,
    KSYM_DEAD_TILDE = 0xfe53, KSYM_DEAD_DIAERESIS = 0xfe57,
    KSYM_EURO = 0x20ac,
};

/* Unicode character for a keysym (0 if it does not denote a character). */
unsigned plat_keysym_to_unicode(unsigned keysym);
/* Human-readable name ("a", "Return", "dead_acute", "F4", ...); returns a
 * static string or NULL. */
const char *plat_keysym_name(unsigned keysym);

#endif
