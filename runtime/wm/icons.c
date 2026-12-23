/* Built-in pixel art: mouse cursor, Kestrel logo and shell icons. All drawn
 * for Kestrel (original work). Built once on first use, immutable after. */
#include "wm/wm_impl.h"

#include <pthread.h>
#include <string.h>

#define ART(rows) (rows), (int)K_ARRAY_LEN(rows)

/* Arrow cursor, hotspot (0,0). */
static const char *const CURSOR_ARROW[] = {
    "K...........",
    "KK..........",
    "KWK.........",
    "KWWK........",
    "KWWWK.......",
    "KWWWWK......",
    "KWWWWWK.....",
    "KWWWWWWK....",
    "KWWWWWWWK...",
    "KWWWWWWWWK..",
    "KWWWWWWWWWK.",
    "KWWWWWWKKKKK",
    "KWWWKWWK....",
    "KWWKKWWK....",
    "KWK..KWWK...",
    "KK...KWWK...",
    "K.....KWWK..",
    "......KWWK..",
    ".......KK...",
};

/* The Kestrel mark: head of a kestrel in profile (slate-blue crown, rust
 * nape, cream cheek with the dark "moustache" stripe, yellow cere). */
static const char *const LOGO16[] = {
    "................",
    "......eeeee.....",
    "....eessssseee..",
    "...esssssssssse.",
    "..esssssssssswse",
    "..essssssswKKwse",
    ".eossssssswKKyKK",
    ".eoosssssswwwyyK",
    ".eooosssswKwweeK",
    ".eooooowwKwwwe.e",
    ".eoooooowKwwe...",
    "..eooooowKwe....",
    "...eoooowwe.....",
    "....eoooee......",
    ".....eee........",
    "................",
};

static const char *const NOTES16[] = {
    "..KKKKKKKKK.....",
    "..KWWWWWWWKK....",
    "..KWWWWWWWKWK...",
    "..KWggggWWKKKK..",
    "..KWWWWWWWWWWK..",
    "..KWgggggggWWK..",
    "..KWWWWWWWWWWK..",
    "..KWggggggggWK..",
    "..KWWWWWWWWWWK..",
    "..KWgggggggWWK..",
    "..KWWWWWWWWWWK..",
    "..KWggggggggWK..",
    "..KWWWWWWWWWWK..",
    "..KWgggggWWWWK..",
    "..KWWWWWWWWWWK..",
    "..KKKKKKKKKKKK..",
};

static const char *const FOLDER16[] = {
    "................",
    "................",
    ".dddd...........",
    "dYYYYd..........",
    "dYyyyYddddddd...",
    "dYyyyyyyyyyyyd..",
    "dYyyyyyyyyyyyd..",
    "dYyyyyyyyyyyyd..",
    "dYyyyyyyyyyyyd..",
    "dYyyyyyyyyyyyd..",
    "dYyyyyyyyyyyyd..",
    "dYyyyyyyyyyyyd..",
    "dYyyyyyyyyyyyd..",
    "ddddddddddddddK.",
    ".KKKKKKKKKKKKKK.",
    "................",
};

static const char *const COMPUTER16[] = {
    "..KKKKKKKKKKK...",
    "..KWWWWWWWWWgK..",
    "..KWKKKKKKKWgK..",
    "..KWKbbbbbKWgK..",
    "..KWKbbbbbKWgK..",
    "..KWKbbbbbKWgK..",
    "..KWKbbbbbKWgK..",
    "..KWWWWWWWWWgK..",
    "..KggggggggggK..",
    "...KKKKKKKKKK...",
    ".....KWWWgK.....",
    "..KKKKKKKKKKK...",
    ".KWWWWWWWWWWgK..",
    ".KWggggggggWgK..",
    ".KggggggggggggK.",
    "..KKKKKKKKKKKK..",
};

static const char *const SEARCH16[] = {
    "................",
    "....KKKK........",
    "...KWWWWK.......",
    "..KWccWWWK......",
    "..KWcWWWWK......",
    "..KWWWWWWK......",
    "..KWWWWWWK......",
    "...KWWWWK.......",
    "....KKKKdd......",
    ".........dd.....",
    "..........dd....",
    "...........dd...",
    "............dd..",
    "................",
    "................",
    "................",
};

static const char *const HELP16[] = {
    ".....KKKKKK.....",
    "...KKbbbbbbKK...",
    "..KbbbbbbbbbbK..",
    ".KbbbbWWWWbbbbK.",
    ".KbbbWWbbWWbbbK.",
    "KbbbbbbbbWWbbbbK",
    "KbbbbbbbWWbbbbbK",
    "KbbbbbbWWbbbbbbK",
    "KbbbbbbWWbbbbbbK",
    "KbbbbbbbbbbbbbbK",
    ".KbbbbbWWbbbbbK.",
    ".KbbbbbWWbbbbbK.",
    "..KbbbbbbbbbbK..",
    "...KKbbbbbbKK...",
    ".....KKKKKK.....",
    "................",
};

static const char *const RUN16[] = {
    "................",
    ".KKKKKKKKKKKKKK.",
    ".KbbbbbbbbbbbbK.",
    ".KKKKKKKKKKKKKK.",
    ".KWWWWWWWWWWWWK.",
    ".KWWWWWWWWWWWWK.",
    ".KWWKWWWWWWWWWK.",
    ".KWWKKWWWWWWWWK.",
    ".KWWKKKWWWWWWWK.",
    ".KWWKKKKWWWWWWK.",
    ".KWWKKKWWWWWWWK.",
    ".KWWKKWWWWWWWWK.",
    ".KWWKWWWWWWWWWK.",
    ".KWWWWWWWWWWWWK.",
    ".KKKKKKKKKKKKKK.",
    "................",
};

static const char *const PAL =
    "K000000 WFFFFFF g808080 oC8642A d6B2E0E lE8A060 YFFF4B0 yF0CC58 b3A6EA5 cA6CAF0 "
    "e402818 s5A7FA8 wF4E8D0";

static struct {
    gfx_fb *cursor, *logo16, *logo32, *notes16, *folder16, *computer16, *search16, *help16,
        *run16;
} g_art; /* built once (pthread_once), read-only afterwards */
static pthread_once_t g_art_once = PTHREAD_ONCE_INIT;

static gfx_fb *scale2(const gfx_fb *src) {
    gfx_fb *d = gfx_fb_create(src->width * 2, src->height * 2);
    for (int y = 0; y < d->height; y++)
        for (int x = 0; x < d->width; x++)
            d->pixels[y * d->width + x] = src->pixels[(y / 2) * src->stride + x / 2];
    return d;
}

static void build_art(void) {
    g_art.cursor = gfx_image_from_art(ART(CURSOR_ARROW), PAL);
    g_art.logo16 = gfx_image_from_art(ART(LOGO16), PAL);
    g_art.logo32 = scale2(g_art.logo16);
    g_art.notes16 = gfx_image_from_art(ART(NOTES16), PAL);
    g_art.folder16 = gfx_image_from_art(ART(FOLDER16), PAL);
    g_art.computer16 = gfx_image_from_art(ART(COMPUTER16), PAL);
    g_art.search16 = gfx_image_from_art(ART(SEARCH16), PAL);
    g_art.help16 = gfx_image_from_art(ART(HELP16), PAL);
    g_art.run16 = gfx_image_from_art(ART(RUN16), PAL);
}

const gfx_fb *wm_art(wm_art_id id) {
    pthread_once(&g_art_once, build_art);
    switch (id) {
    case WM_ART_CURSOR: return g_art.cursor;
    case WM_ART_LOGO16: return g_art.logo16;
    case WM_ART_LOGO32: return g_art.logo32;
    case WM_ART_NOTES16: return g_art.notes16;
    case WM_ART_FOLDER16: return g_art.folder16;
    case WM_ART_COMPUTER16: return g_art.computer16;
    case WM_ART_SEARCH16: return g_art.search16;
    case WM_ART_HELP16: return g_art.help16;
    case WM_ART_RUN16: return g_art.run16;
    }
    return g_art.logo16;
}

const gfx_fb *wm_icon_logo16(void) { return wm_art(WM_ART_LOGO16); }
const gfx_fb *wm_icon_notes16(void) { return wm_art(WM_ART_NOTES16); }

/* ---- Kestrel's icon set for the window manager (KST-182) ------------------
 * The same pictures programs use (sdk/include/kestrel_iconart.h), made once
 * at 32 and 16 pixels. */
#include "sdk/include/kestrel_iconart.h"

static const char *const ICON_NAMES[KI_COUNT] = {
    [KI_COMPUTER] = "computer", [KI_FOLDER] = "folder", [KI_FOLDER_OPEN] = "folderopen", [KI_FILE] = "file",
    [KI_TEXT] = "text", [KI_SOURCE] = "source", [KI_PROGRAM] = "program", [KI_SHELL] = "shell", [KI_HOME] = "home",
    [KI_CONTROL_PANEL] = "controlpanel", [KI_DRIVE] = "drive", [KI_DISPLAY] = "display", [KI_MOUSE] = "mouse",
    [KI_KEYBOARD] = "keyboard", [KI_DATETIME] = "datetime", [KI_REGIONAL] = "regional", [KI_USERS] = "users",
    [KI_ADDREMOVE] = "addremove", [KI_SYSTEM] = "system", [KI_NETWORK] = "network",
    [KI_FOLDER_OPTIONS] = "folderoptions", [KI_FONTS] = "fonts", [KI_ADMIN_TOOLS] = "admintools",
    [KI_SECURITY] = "security", [KI_POWER] = "power", [KI_USER] = "user", [KI_INFO] = "info",
    [KI_WARNING] = "warning", [KI_ERROR] = "error", [KI_PICTURE] = "picture", [KI_RECYCLE] = "recycle",
    [KI_TERMINAL_SETTINGS] = "terminal", [KI_NOTES] = "notes", [KI_IDE] = "ide", [KI_CALC] = "calc",
    [KI_PAINT] = "paint", [KI_BROWSER] = "browser", [KI_HELP] = "help", [KI_SEARCH] = "search", [KI_RUN] = "run",
    [KI_TASKMGR] = "taskmgr", [KI_DOCUMENTS] = "documents", [KI_LOGOFF] = "logoff", [KI_SHUTDOWN] = "shutdown",
    [KI_WELCOME] = "welcome",
};

static gfx_fb *g_icons[KI_COUNT][2];
static pthread_once_t g_icons_once = PTHREAD_ONCE_INIT;

static gfx_fb *icon_image(const unsigned *px, int n) {
    gfx_fb *f = gfx_fb_create(n, n);
    for (int i = 0; i < n * n; i++) f->pixels[i] = px[i] == UI_PX_CLEAR ? 0 : 0xFF000000u | (px[i] & 0xFFFFFFu);
    return f;
}

static void build_icons(void) {
    for (int id = 0; id < KI_COUNT; id++) {
        unsigned big[KI_N * KI_N], small[16 * 16];
        ki_icon(id, big);
        ki_small(big, small);
        g_icons[id][0] = icon_image(small, 16);
        g_icons[id][1] = icon_image(big, 32);
    }
}

int wm_icon_named(const char *name) {
    for (int i = 0; name && i < KI_COUNT; i++)
        if (ICON_NAMES[i] && !strcmp(ICON_NAMES[i], name)) return i;
    return -1;
}

const gfx_fb *wm_icon(int id, int size) {
    pthread_once(&g_icons_once, build_icons);
    if (id < 0 || id >= KI_COUNT) id = KI_PROGRAM;
    return g_icons[id][size >= 32 ? 1 : 0];
}
