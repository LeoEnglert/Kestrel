/* Built-in keyboard layouts ("de", "us") with dead-key composition. */
#include "core/gaps.h"
#include "platform/keymap.h"

#include <stdlib.h>
#include <string.h>

/* Four shift levels per key: plain, Shift, AltGr, Shift+AltGr. */
typedef struct {
    u32 sym[4];
    bool alpha; /* Caps Lock acts like Shift */
} key_entry;

typedef struct {
    const char *name;
    bool has_altgr;   /* right Alt is AltGr (and Ctrl+Alt acts as AltGr) */
    u32 kp_decimal;   /* keysym of the keypad decimal key with Num Lock */
    u32 kp_dec_char;
    key_entry keys[KEY_MAX_SCANCODE + 1];
} layout;

#define K1(a) {{(a), (a), 0, 0}, false}
#define K2(a, b) {{(a), (b), 0, 0}, false}
#define K3(a, b, c) {{(a), (b), (c), 0}, false}
#define L(a, b) {{(a), (b), 0, 0}, true}
#define L3(a, b, c) {{(a), (b), (c), 0}, true}

static const layout LAYOUT_DE = {
    .name = "de", .has_altgr = true, .kp_decimal = KSYM_KP_SEPARATOR, .kp_dec_char = ',',
    .keys = {
        [KEY_GRAVE] = K2(KSYM_DEAD_CIRCUMFLEX, 0xb0),
        [KEY_1] = K3('1', '!', 0xb9), [KEY_2] = K3('2', '"', 0xb2), [KEY_3] = K3('3', 0xa7, 0xb3),
        [KEY_4] = K3('4', '$', 0xbc), [KEY_5] = K3('5', '%', 0xbd), [KEY_6] = K3('6', '&', 0xac),
        [KEY_7] = K3('7', '/', '{'), [KEY_8] = K3('8', '(', '['), [KEY_9] = K3('9', ')', ']'),
        [KEY_0] = K3('0', '=', '}'), [KEY_MINUS] = K3(0xdf, '?', '\\'),
        [KEY_EQUAL] = K2(KSYM_DEAD_ACUTE, KSYM_DEAD_GRAVE),
        [KEY_Q] = L3('q', 'Q', '@'), [KEY_W] = L('w', 'W'), [KEY_E] = L3('e', 'E', KSYM_EURO),
        [KEY_R] = L3('r', 'R', 0xb6), [KEY_T] = L('t', 'T'), [KEY_Y] = L('z', 'Z'),
        [KEY_U] = L('u', 'U'), [KEY_I] = L('i', 'I'), [KEY_O] = L('o', 'O'), [KEY_P] = L('p', 'P'),
        [KEY_LEFTBRACE] = L(0xfc, 0xdc), [KEY_RIGHTBRACE] = K3('+', '*', '~'),
        [KEY_A] = L('a', 'A'), [KEY_S] = L('s', 'S'), [KEY_D] = L('d', 'D'), [KEY_F] = L('f', 'F'),
        [KEY_G] = L('g', 'G'), [KEY_H] = L('h', 'H'), [KEY_J] = L('j', 'J'), [KEY_K] = L('k', 'K'),
        [KEY_L] = L('l', 'L'), [KEY_SEMICOLON] = L(0xf6, 0xd6), [KEY_APOSTROPHE] = L(0xe4, 0xc4),
        [KEY_BACKSLASH] = K2('#', '\''),
        [KEY_102ND] = K3('<', '>', '|'),
        [KEY_Z] = L3('y', 'Y', 0xbb), [KEY_X] = L3('x', 'X', 0xab), [KEY_C] = L3('c', 'C', 0xa2),
        [KEY_V] = L('v', 'V'), [KEY_B] = L('b', 'B'), [KEY_N] = L('n', 'N'),
        [KEY_M] = L3('m', 'M', 0xb5),
        [KEY_COMMA] = K2(',', ';'), [KEY_DOT] = K2('.', ':'), [KEY_SLASH] = K2('-', '_'),
        [KEY_SPACE] = K1(' '),
    },
};

static const layout LAYOUT_US = {
    .name = "us", .has_altgr = false, .kp_decimal = KSYM_KP_DECIMAL, .kp_dec_char = '.',
    .keys = {
        [KEY_GRAVE] = K2('`', '~'),
        [KEY_1] = K2('1', '!'), [KEY_2] = K2('2', '@'), [KEY_3] = K2('3', '#'),
        [KEY_4] = K2('4', '$'), [KEY_5] = K2('5', '%'), [KEY_6] = K2('6', '^'),
        [KEY_7] = K2('7', '&'), [KEY_8] = K2('8', '*'), [KEY_9] = K2('9', '('),
        [KEY_0] = K2('0', ')'), [KEY_MINUS] = K2('-', '_'), [KEY_EQUAL] = K2('=', '+'),
        [KEY_Q] = L('q', 'Q'), [KEY_W] = L('w', 'W'), [KEY_E] = L('e', 'E'), [KEY_R] = L('r', 'R'),
        [KEY_T] = L('t', 'T'), [KEY_Y] = L('y', 'Y'), [KEY_U] = L('u', 'U'), [KEY_I] = L('i', 'I'),
        [KEY_O] = L('o', 'O'), [KEY_P] = L('p', 'P'),
        [KEY_LEFTBRACE] = K2('[', '{'), [KEY_RIGHTBRACE] = K2(']', '}'),
        [KEY_A] = L('a', 'A'), [KEY_S] = L('s', 'S'), [KEY_D] = L('d', 'D'), [KEY_F] = L('f', 'F'),
        [KEY_G] = L('g', 'G'), [KEY_H] = L('h', 'H'), [KEY_J] = L('j', 'J'), [KEY_K] = L('k', 'K'),
        [KEY_L] = L('l', 'L'), [KEY_SEMICOLON] = K2(';', ':'), [KEY_APOSTROPHE] = K2('\'', '"'),
        [KEY_BACKSLASH] = K2('\\', '|'), [KEY_102ND] = K2('\\', '|'),
        [KEY_Z] = L('z', 'Z'), [KEY_X] = L('x', 'X'), [KEY_C] = L('c', 'C'), [KEY_V] = L('v', 'V'),
        [KEY_B] = L('b', 'B'), [KEY_N] = L('n', 'N'), [KEY_M] = L('m', 'M'),
        [KEY_COMMA] = K2(',', '<'), [KEY_DOT] = K2('.', '>'), [KEY_SLASH] = K2('/', '?'),
        [KEY_SPACE] = K1(' '),
    },
};

static const layout *const LAYOUTS[] = {&LAYOUT_DE, &LAYOUT_US};

/* Layout-independent keys. */
static u32 fixed_keysym(u32 sc) {
    switch (sc) {
    case KEY_ESC: return KSYM_ESCAPE;
    case KEY_BACKSPACE: return KSYM_BACKSPACE;
    case KEY_TAB: return KSYM_TAB;
    case KEY_ENTER: return KSYM_RETURN;
    case KEY_LEFTCTRL: return KSYM_CONTROL_L;
    case KEY_RIGHTCTRL: return KSYM_CONTROL_R;
    case KEY_LEFTSHIFT: return KSYM_SHIFT_L;
    case KEY_RIGHTSHIFT: return KSYM_SHIFT_R;
    case KEY_LEFTALT: return KSYM_ALT_L;
    case KEY_LEFTMETA: return KSYM_SUPER_L;
    case KEY_RIGHTMETA: return KSYM_SUPER_R;
    case KEY_CAPSLOCK: return KSYM_CAPS_LOCK;
    case KEY_NUMLOCK: return KSYM_NUM_LOCK;
    case KEY_SCROLLLOCK: return KSYM_SCROLL_LOCK;
    case KEY_HOME: return KSYM_HOME;
    case KEY_END: return KSYM_END;
    case KEY_UP: return KSYM_UP;
    case KEY_DOWN: return KSYM_DOWN;
    case KEY_LEFT: return KSYM_LEFT;
    case KEY_RIGHT: return KSYM_RIGHT;
    case KEY_PAGEUP: return KSYM_PAGE_UP;
    case KEY_PAGEDOWN: return KSYM_PAGE_DOWN;
    case KEY_INSERT: return KSYM_INSERT;
    case KEY_DELETE: return KSYM_DELETE;
    case KEY_PAUSE: return KSYM_PAUSE;
    case KEY_SYSRQ: return KSYM_PRINT;
    case KEY_COMPOSE: return KSYM_MENU;
    case KEY_KPENTER: return KSYM_KP_ENTER;
    case KEY_KPASTERISK: return KSYM_KP_MULTIPLY;
    case KEY_KPPLUS: return KSYM_KP_ADD;
    case KEY_KPMINUS: return KSYM_KP_SUBTRACT;
    case KEY_KPSLASH: return KSYM_KP_DIVIDE;
    case KEY_F11: return KSYM_F1 + 10;
    case KEY_F12: return KSYM_F1 + 11;
    default: break;
    }
    if (sc >= KEY_F1 && sc <= KEY_F10) return KSYM_F1 + (sc - KEY_F1);
    return KSYM_NONE;
}

/* Keypad digit keys: {scancode, digit, navigation keysym}. */
static const struct { u8 sc; u8 digit; u32 nav; } KEYPAD[] = {
    {KEY_KP0, 0, KSYM_KP_INSERT}, {KEY_KP1, 1, KSYM_KP_END}, {KEY_KP2, 2, KSYM_KP_DOWN},
    {KEY_KP3, 3, KSYM_KP_PAGE_DOWN}, {KEY_KP4, 4, KSYM_KP_LEFT}, {KEY_KP5, 5, KSYM_KP_BEGIN},
    {KEY_KP6, 6, KSYM_KP_RIGHT}, {KEY_KP7, 7, KSYM_KP_HOME}, {KEY_KP8, 8, KSYM_KP_UP},
    {KEY_KP9, 9, KSYM_KP_PAGE_UP},
};

struct plat_keymap {
    const layout *lay;
    u8 down[(KEY_MAX_SCANCODE + 1) / 8]; /* held keys */
    bool caps, num;
    u32 dead; /* pending dead keysym, 0 if none */
};

plat_keymap *plat_keymap_create(const char *name) {
    for (usize i = 0; i < K_ARRAY_LEN(LAYOUTS); i++) {
        if (!strcmp(LAYOUTS[i]->name, name)) {
            plat_keymap *km = K_NEW(plat_keymap);
            km->lay = LAYOUTS[i];
            km->num = true; /* PC default: Num Lock on */
            return km;
        }
    }
    return NULL;
}

void plat_keymap_destroy(plat_keymap *km) { free(km); }
const char *plat_keymap_layout(const plat_keymap *km) { return km->lay->name; }

static bool is_down(const plat_keymap *km, u32 sc) { return km->down[sc / 8] >> (sc % 8) & 1; }
static void set_down(plat_keymap *km, u32 sc, bool d) {
    if (d) km->down[sc / 8] |= (u8)(1u << (sc % 8));
    else km->down[sc / 8] &= (u8)~(1u << (sc % 8));
}

u32 plat_keymap_mods(const plat_keymap *km) {
    u32 m = 0;
    if (is_down(km, KEY_LEFTSHIFT) || is_down(km, KEY_RIGHTSHIFT)) m |= PLAT_MOD_SHIFT;
    if (is_down(km, KEY_LEFTCTRL) || is_down(km, KEY_RIGHTCTRL)) m |= PLAT_MOD_CTRL;
    if (is_down(km, KEY_LEFTALT)) m |= PLAT_MOD_ALT;
    if (is_down(km, KEY_RIGHTALT)) m |= km->lay->has_altgr ? PLAT_MOD_ALTGR : PLAT_MOD_ALT;
    /* Windows convention on AltGr layouts: Ctrl+Alt acts as AltGr. */
    if (km->lay->has_altgr && (m & PLAT_MOD_CTRL) && (m & PLAT_MOD_ALT)) m |= PLAT_MOD_ALTGR;
    if (is_down(km, KEY_LEFTMETA) || is_down(km, KEY_RIGHTMETA)) m |= PLAT_MOD_SUPER;
    if (km->caps) m |= PLAT_MOD_CAPS_LOCK;
    if (km->num) m |= PLAT_MOD_NUM_LOCK;
    return m;
}

void plat_keymap_set_locks(plat_keymap *km, bool caps, bool num) {
    km->caps = caps;
    km->num = num;
}

void plat_keymap_reset(plat_keymap *km) {
    memset(km->down, 0, sizeof km->down);
    km->dead = 0;
}

u32 plat_keymap_keysym(const plat_keymap *km, u32 sc, u32 mods) {
    if (sc > KEY_MAX_SCANCODE) return KSYM_NONE;
    if (sc == KEY_RIGHTALT) return km->lay->has_altgr ? KSYM_ISO_LEVEL3_SHIFT : KSYM_ALT_R;
    if (sc == KEY_TAB && (mods & PLAT_MOD_SHIFT)) return KSYM_ISO_LEFT_TAB;
    for (usize i = 0; i < K_ARRAY_LEN(KEYPAD); i++) {
        if (KEYPAD[i].sc != sc) continue;
        bool digits = (mods & PLAT_MOD_NUM_LOCK) && !(mods & PLAT_MOD_SHIFT);
        return digits ? (u32)KSYM_KP_0 + KEYPAD[i].digit : KEYPAD[i].nav;
    }
    if (sc == KEY_KPDOT) {
        bool digits = (mods & PLAT_MOD_NUM_LOCK) && !(mods & PLAT_MOD_SHIFT);
        return digits ? km->lay->kp_decimal : KSYM_KP_DELETE;
    }
    u32 f = fixed_keysym(sc);
    if (f) return f;
    const key_entry *e = &km->lay->keys[sc];
    bool shift = (mods & PLAT_MOD_SHIFT) != 0;
    if (e->alpha && (mods & PLAT_MOD_CAPS_LOCK)) shift = !shift;
    int level = (mods & PLAT_MOD_ALTGR) ? 2 : 0;
    u32 s = e->sym[level + shift];
    if (!s && level == 2) s = e->sym[2]; /* Shift+AltGr falls back to AltGr */
    if (!s && level == 2) return KSYM_NONE; /* no AltGr symbol: nothing */
    return s;
}

unsigned plat_keysym_to_unicode(unsigned ks) {
    if ((ks >= 0x20 && ks <= 0x7e) || (ks >= 0xa0 && ks <= 0xff)) return ks;
    if (ks == KSYM_EURO) return 0x20ac;
    if (ks >= 0x01000100 && ks <= 0x0110ffff) return ks - 0x01000000;
    if (ks >= KSYM_KP_0 && ks <= KSYM_KP_0 + 9) return '0' + (ks - KSYM_KP_0);
    switch (ks) {
    case KSYM_KP_MULTIPLY: return '*';
    case KSYM_KP_ADD: return '+';
    case KSYM_KP_SUBTRACT: return '-';
    case KSYM_KP_DIVIDE: return '/';
    case KSYM_KP_DECIMAL: return '.';
    case KSYM_KP_SEPARATOR: return ',';
    default: return 0;
    }
}

int plat_utf8_encode(u32 cp, char *b) {
    if (cp < 0x80) { b[0] = (char)cp; return 1; }
    if (cp < 0x800) { b[0] = (char)(0xC0 | cp >> 6); b[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        b[0] = (char)(0xE0 | cp >> 12);
        b[1] = (char)(0x80 | (cp >> 6 & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    b[0] = (char)(0xF0 | cp >> 18);
    b[1] = (char)(0x80 | (cp >> 12 & 0x3F));
    b[2] = (char)(0x80 | (cp >> 6 & 0x3F));
    b[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* ---- dead keys --------------------------------------------------------- */
static u32 dead_spacing(u32 dead) {
    switch (dead) {
    case KSYM_DEAD_CIRCUMFLEX: return '^';
    case KSYM_DEAD_ACUTE: return 0xb4;
    case KSYM_DEAD_GRAVE: return '`';
    case KSYM_DEAD_TILDE: return '~';
    case KSYM_DEAD_DIAERESIS: return 0xa8;
    default: return 0;
    }
}

static bool is_dead(u32 ks) { return ks >= KSYM_DEAD_GRAVE && ks <= KSYM_DEAD_DIAERESIS && dead_spacing(ks); }

static u32 dead_compose(u32 dead, u32 cp) {
    static const struct { u32 dead; const char *base; u16 out[12]; } T[] = {
        {KSYM_DEAD_CIRCUMFLEX, "aeiouAEIOU",
         {0xe2, 0xea, 0xee, 0xf4, 0xfb, 0xc2, 0xca, 0xce, 0xd4, 0xdb}},
        {KSYM_DEAD_ACUTE, "aeiouyAEIOUY",
         {0xe1, 0xe9, 0xed, 0xf3, 0xfa, 0xfd, 0xc1, 0xc9, 0xcd, 0xd3, 0xda, 0xdd}},
        {KSYM_DEAD_GRAVE, "aeiouAEIOU",
         {0xe0, 0xe8, 0xec, 0xf2, 0xf9, 0xc0, 0xc8, 0xcc, 0xd2, 0xd9}},
        {KSYM_DEAD_TILDE, "anoANO", {0xe3, 0xf1, 0xf5, 0xc3, 0xd1, 0xd5}},
        {KSYM_DEAD_DIAERESIS, "aeiouyAEIOU",
         {0xe4, 0xeb, 0xef, 0xf6, 0xfc, 0xff, 0xc4, 0xcb, 0xcf, 0xd6, 0xdc}},
    };
    if (cp >= 0x80) return 0;
    for (usize i = 0; i < K_ARRAY_LEN(T); i++) {
        if (T[i].dead != dead) continue;
        const char *p = strchr(T[i].base, (int)cp);
        if (p && cp) return T[i].out[p - T[i].base];
    }
    return 0;
}

static bool is_modifier_key(u32 sc) {
    switch (sc) {
    case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: case KEY_LEFTCTRL: case KEY_RIGHTCTRL:
    case KEY_LEFTALT: case KEY_RIGHTALT: case KEY_LEFTMETA: case KEY_RIGHTMETA:
    case KEY_CAPSLOCK: case KEY_NUMLOCK:
        return true;
    default:
        return false;
    }
}

static void put_text(plat_event *ev, u32 a, u32 b) {
    int n = 0;
    if (a) n += plat_utf8_encode(a, ev->text + n);
    if (b) n += plat_utf8_encode(b, ev->text + n);
    ev->text[n] = 0;
}

int plat_keymap_process(plat_keymap *km, u32 sc, bool pressed, bool repeat, u64 time_ms,
                        plat_event out[PLAT_KEYMAP_MAX_OUT]) {
    if (sc > KEY_MAX_SCANCODE) return 0;
    if (pressed && !repeat) {
        if (sc == KEY_CAPSLOCK) km->caps = !km->caps;
        if (sc == KEY_NUMLOCK) km->num = !km->num;
    }
    /* Resolve the keysym with the modifier state *before* this key changes it
     * (pressing Shift itself reports Shift_L without the Shift bit). */
    u32 mods_before = plat_keymap_mods(km);
    u32 ks = plat_keymap_keysym(km, sc, mods_before);
    set_down(km, sc, pressed);

    int n = 0;
    plat_event *ev = &out[n++];
    memset(ev, 0, sizeof *ev);
    ev->type = pressed ? PLAT_EV_KEY_DOWN : PLAT_EV_KEY_UP;
    ev->time_ms = time_ms;
    ev->scancode = sc;
    ev->keysym = ks;
    ev->mods = mods_before;
    ev->repeat = repeat;
    if (!pressed || is_modifier_key(sc)) return n;
    if (!ks && !(mods_before & PLAT_MOD_ALTGR)) /* a key Kestrel does not know yet (KST-51) */
        k_gap("key", NULL, "scancode %u (%s layout) means nothing", sc, km->lay->name);

    u32 cp = plat_keysym_to_unicode(ks);
    bool shortcut = (mods_before & (PLAT_MOD_CTRL | PLAT_MOD_ALT)) && !(mods_before & PLAT_MOD_ALTGR);
    u32 a = 0, b = 0;
    if (is_dead(ks) && !shortcut) {
        if (km->dead == ks) { a = dead_spacing(ks); km->dead = 0; } /* ^ ^ -> ^ */
        else if (km->dead) { a = dead_spacing(km->dead); km->dead = ks; }
        else km->dead = ks;
    } else if (cp && !shortcut) {
        if (km->dead) {
            u32 c = dead_compose(km->dead, cp);
            if (c) a = c;
            else if (cp == ' ') a = dead_spacing(km->dead);
            else { a = dead_spacing(km->dead); b = cp; }
            km->dead = 0;
        } else {
            a = cp;
        }
    } else {
        km->dead = 0; /* Escape, Backspace, shortcuts, ... cancel a dead key */
    }
    if (a) {
        plat_event *t = &out[n++];
        *t = *ev;
        t->type = PLAT_EV_TEXT;
        put_text(t, a, b);
        /* The KEY_DOWN also carries the text for information. */
        memcpy(ev->text, t->text, sizeof ev->text);
    }
    return n;
}

/* ---- names --------------------------------------------------------------- */
const char *plat_keysym_name(unsigned ks) {
    static const struct { unsigned ks; const char *name; } N[] = {
        {KSYM_BACKSPACE, "BackSpace"}, {KSYM_TAB, "Tab"}, {KSYM_RETURN, "Return"},
        {KSYM_ESCAPE, "Escape"}, {KSYM_DELETE, "Delete"}, {KSYM_HOME, "Home"}, {KSYM_END, "End"},
        {KSYM_LEFT, "Left"}, {KSYM_RIGHT, "Right"}, {KSYM_UP, "Up"}, {KSYM_DOWN, "Down"},
        {KSYM_PAGE_UP, "Prior"}, {KSYM_PAGE_DOWN, "Next"}, {KSYM_INSERT, "Insert"},
        {KSYM_SHIFT_L, "Shift_L"}, {KSYM_SHIFT_R, "Shift_R"}, {KSYM_CONTROL_L, "Control_L"},
        {KSYM_CONTROL_R, "Control_R"}, {KSYM_ALT_L, "Alt_L"}, {KSYM_ALT_R, "Alt_R"},
        {KSYM_ISO_LEVEL3_SHIFT, "ISO_Level3_Shift"}, {KSYM_SUPER_L, "Super_L"},
        {KSYM_SUPER_R, "Super_R"}, {KSYM_CAPS_LOCK, "Caps_Lock"}, {KSYM_NUM_LOCK, "Num_Lock"},
        {KSYM_DEAD_GRAVE, "dead_grave"}, {KSYM_DEAD_ACUTE, "dead_acute"},
        {KSYM_DEAD_CIRCUMFLEX, "dead_circumflex"}, {KSYM_DEAD_TILDE, "dead_tilde"},
        {KSYM_DEAD_DIAERESIS, "dead_diaeresis"}, {KSYM_KP_ENTER, "KP_Enter"},
        {KSYM_ISO_LEFT_TAB, "ISO_Left_Tab"}, {KSYM_MENU, "Menu"}, {KSYM_EURO, "EuroSign"},
        {KSYM_F1, "F1"}, {KSYM_F1 + 1, "F2"}, {KSYM_F1 + 2, "F3"}, {KSYM_F1 + 3, "F4"},
        {KSYM_F1 + 4, "F5"}, {KSYM_F1 + 5, "F6"}, {KSYM_F1 + 6, "F7"}, {KSYM_F1 + 7, "F8"},
        {KSYM_F1 + 8, "F9"}, {KSYM_F1 + 9, "F10"}, {KSYM_F1 + 10, "F11"}, {KSYM_F1 + 11, "F12"},
    };
    for (usize i = 0; i < K_ARRAY_LEN(N); i++)
        if (N[i].ks == ks) return N[i].name;
    /* Printable ASCII: a static one-character string. */
    static const char ascii[] =
        " \0!\0\"\0#\0$\0%\0&\0'\0(\0)\0*\0+\0,\0-\0.\0/\0000\0001\0002\0003\0004\0005\0006\0007\0"
        "8\0009\0:\0;\0<\0=\0>\0?\0@\0A\0B\0C\0D\0E\0F\0G\0H\0I\0J\0K\0L\0M\0N\0O\0P\0Q\0R\0S\0"
        "T\0U\0V\0W\0X\0Y\0Z\0[\0\\\0]\0^\0_\0`\0a\0b\0c\0d\0e\0f\0g\0h\0i\0j\0k\0l\0m\0n\0o\0"
        "p\0q\0r\0s\0t\0u\0v\0w\0x\0y\0z\0{\0|\0}\0~";
    if (ks >= 0x20 && ks <= 0x7e) return ascii + 2 * (ks - 0x20);
    return NULL;
}
