/* Display Properties (KST-166): Background, Screen Saver, Appearance,
 * Settings (the size of everything), as in Windows 2000. */
#include "cpl.h"

enum {
    B_LIST = 1, B_PREVIEW, B_L1,
    S_LIST = 20, S_WAIT, S_WAIT_L, S_PREVIEW_BTN, S_L1, S_SHOT,
    A_LIST = 40, A_PREVIEW, A_L1,
    Z_INFO = 60, Z_GROUP, Z_AUTO, Z_100, Z_125, Z_150, Z_175, Z_200, Z_300, Z_NOTE,
};
#define SW 420
#define SH 440
#define PW (SW - 34)

/* ---- Background: the desktop's colour (~/.settings desktop_color) ---- */
static const struct { const char *name; int rgb; } COLOURS[] = {
    {"(Kestrel blue)", 0x3A6EA5}, {"Teal", 0x008080}, {"Dark blue", 0x000080}, {"Forest", 0x2F5F3F},
    {"Plum", 0x5A3A6E}, {"Slate", 0x4A5560}, {"Black", 0x000000}, {"Sand", 0xA08C64}, {"Rose", 0x8C4A5A},
    {"Storm", 0x3C4650}, {"Moss", 0x556B2F}, {"Ocean", 0x1E5A82},
};
#define NCOLOURS (int)(sizeof COLOURS / sizeof COLOURS[0])

/* ---- Appearance: colour schemes (kestrel.sys "scheme") ---- */
static const struct { const char *name, *spec; } SCHEMES[] = {
    {"Kestrel Standard", ""},
    {"Desert", "face=D5CCBB light=D5CCBB active_caption_1=A28D68 active_caption_2=E2D5BC selection=A28D68 desktop=A28D68"},
    {"Eggplant", "face=90B0A8 light=90B0A8 active_caption_1=5A4E80 active_caption_2=A699C8 selection=5A4E80 desktop=5A4E80"},
    {"High Contrast Black", "face=000000 light=000000 highlight=FFFFFF shadow=808080 dark_shadow=FFFFFF window=000000 "
                            "text=FFFFFF gray_text=00FF00 active_caption_1=800080 active_caption_2=800080 "
                            "selection=800080 selection_text=FFFFFF desktop=000000 frame=FFFFFF info_bk=000000"},
    {"Lilac", "face=AEA8D9 light=AEA8D9 active_caption_1=5A4E9C active_caption_2=B0A8E0 selection=5A4E9C desktop=5A4E9C"},
    {"Rainy Day", "face=8399B1 light=8399B1 active_caption_1=4F657D active_caption_2=A3B6CB selection=4F657D desktop=4F657D"},
    {"Slate", "face=A7B4BF light=A7B4BF active_caption_1=4F6070 active_caption_2=8FA0B0 selection=4F6070 desktop=4F6070"},
    {"Spruce", "face=A2C8A9 light=A2C8A9 active_caption_1=3D6B4A active_caption_2=7FAF8A selection=3D6B4A desktop=3D6B4A"},
    {"Wheat", "face=D7D0AD light=D7D0AD active_caption_1=807800 active_caption_2=C8C080 selection=807800 desktop=807800"},
};
#define NSCHEMES (int)(sizeof SCHEMES / sizeof SCHEMES[0])

/* ---- Screen Saver ---- */
static const struct { const char *name, *key; } SAVERS[] = {
    {"(None)", ""}, {"Blank", "blank"}, {"Starfield", "stars"}, {"Kestrel", "kestrel"},
};
#define NSAVERS 4

static int scheme_colour(const char *spec, const char *key, int def) {
    size_t n = strlen(key);
    for (const char *p = spec; (p = strstr(p, key)); p += n)
        if ((p == spec || p[-1] == ' ') && p[n] == '=') return (int)strtol(p + n + 1, NULL, 16);
    return def;
}

/* a small monitor with the desktop (Background, Screen Saver) */
static void monitor(int win, int id, int desk) {
    ui_fill(win, id, 0, 0, 180, 140, ks_face());
    ui_fill(win, id, 20, 4, 140, 108, 0x404040);
    ui_fill(win, id, 22, 6, 136, 104, 0xD4D0C8);
    ui_fill(win, id, 28, 12, 124, 92, desk);
    ui_fill(win, id, 70, 112, 40, 8, 0x808080);
    ui_fill(win, id, 50, 120, 80, 6, 0xD4D0C8);
    ui_fill(win, id, 50, 126, 80, 1, 0x404040);
    ui_fill(win, id, 146, 100, 3, 2, 0x00C000);
}

/* a window drawn in a scheme's colours (Appearance) */
static void scheme_preview(int win, int id, const char *spec) {
    int face = scheme_colour(spec, "face", 0xD4D0C8), c1 = scheme_colour(spec, "active_caption_1", 0x0A246A);
    int c2 = scheme_colour(spec, "active_caption_2", 0xA6CAF0), window = scheme_colour(spec, "window", 0xFFFFFF);
    int text = scheme_colour(spec, "text", 0x000000), sel = scheme_colour(spec, "selection", 0x0A246A);
    int desk = scheme_colour(spec, "desktop", 0x3A6EA5), hi = scheme_colour(spec, "highlight", 0xFFFFFF);
    int sh = scheme_colour(spec, "shadow", 0x808080), dk = scheme_colour(spec, "dark_shadow", 0x404040);
    ui_fill(win, id, 0, 0, PW, 150, desk);
    ui_fill(win, id, 20, 14, PW - 40, 122, face);
    ui_fill(win, id, 20, 14, PW - 40, 1, hi), ui_fill(win, id, 20, 14, 1, 122, hi);
    ui_fill(win, id, 20, 135, PW - 40, 1, dk), ui_fill(win, id, PW - 21, 14, 1, 122, dk);
    for (int i = 0; i < PW - 46; i++) { /* the caption's gradient */
        int r = ((c1 >> 16) * (PW - 46 - i) + (c2 >> 16) * i) / (PW - 46);
        int g = (((c1 >> 8) & 255) * (PW - 46 - i) + ((c2 >> 8) & 255) * i) / (PW - 46);
        int b = ((c1 & 255) * (PW - 46 - i) + (c2 & 255) * i) / (PW - 46);
        ui_fill(win, id, 23 + i, 17, 1, 18, r << 16 | g << 8 | b);
    }
    ui_text_font(win, id, 28, 20, "Active Window", 0xFFFFFF, UI_FONT_BOLD);
    ui_fill(win, id, 26, 42, PW - 52, 86, sh);
    ui_fill(win, id, 27, 43, PW - 54, 84, window);
    ui_text_at(win, id, 32, 48, "Window Text", text);
    ui_fill(win, id, 30, 64, 120, 15, sel);
    ui_text_at(win, id, 32, 65, "Selected", 0xFFFFFF);
    ui_fill(win, id, PW - 120, 100, 80, 22, face);
    ui_fill(win, id, PW - 120, 100, 80, 1, hi), ui_fill(win, id, PW - 120, 100, 1, 22, hi);
    ui_fill(win, id, PW - 120, 121, 80, 1, dk), ui_fill(win, id, PW - 41, 100, 1, 22, dk);
    ui_text_at(win, id, PW - 96, 104, "OK", text);
}

static int g_scale_pick;

int cpl_display(void) {
    ks_sheet s;
    if (ks_open(&s, "Display Properties", SW, SH, "Background\nScreen Saver\nAppearance\nSettings") < 0) return 1;
    char list[1024] = "";
    /* Background */
    ks_on(&s, 0);
    ks_add(&s, UI_CANVAS, (PW - 180) / 2, 0, 180, 140, "", B_PREVIEW);
    ks_add(&s, UI_LABEL, 0, 150, PW, 18, "Select a background colour:", B_L1);
    for (int i = 0; i < NCOLOURS; i++) strcat(list, COLOURS[i].name), strcat(list, "\n");
    ks_add(&s, UI_LIST, 0, 170, PW, 160, list, B_LIST);
    char v[64];
    int desk = ks_get("desktop_color", v, sizeof v, "3A6EA5") ? (int)strtol(v, NULL, 16) : 0x3A6EA5, csel = 0;
    for (int i = 0; i < NCOLOURS; i++) if (COLOURS[i].rgb == desk) csel = i;
    ui_set_value(s.win, B_LIST, csel);
    monitor(s.win, B_PREVIEW, COLOURS[csel].rgb);
    /* Screen Saver */
    ks_on(&s, 1);
    ks_add(&s, UI_CANVAS, (PW - 180) / 2, 0, 180, 140, "", S_SHOT);
    ks_add(&s, UI_GROUP, 0, 150, PW, 90, "Screen Saver", S_L1);
    list[0] = 0;
    for (int i = 0; i < NSAVERS; i++) strcat(list, SAVERS[i].name), strcat(list, "\n");
    ks_add(&s, UI_COMBO, 12, 174, 200, 21, list, S_LIST);
    ks_add(&s, UI_BUTTON, 224, 173, 90, 23, "Pre&view", S_PREVIEW_BTN);
    ks_add(&s, UI_LABEL, 12, 210, 70, 18, "&Wait:", S_WAIT_L);
    ks_add(&s, UI_COMBO, 60, 207, 120, 21, "1 minute\n5 minutes\n10 minutes\n15 minutes\n30 minutes\n60 minutes", S_WAIT);
    ks_get("screensaver", v, sizeof v, "");
    int ssel = 0;
    for (int i = 0; i < NSAVERS; i++) if (!strcmp(v, SAVERS[i].key)) ssel = i;
    ui_set_value(s.win, S_LIST, ssel);
    static const int WAITS[] = {1, 5, 10, 15, 30, 60};
    int wait = cpl_get_int("screensaver_wait", 15), wsel = 3;
    for (int i = 0; i < 6; i++) if (WAITS[i] == wait) wsel = i;
    ui_set_value(s.win, S_WAIT, wsel);
    monitor(s.win, S_SHOT, ssel ? 0x000000 : COLOURS[csel].rgb);
    /* Appearance */
    ks_on(&s, 2);
    ks_add(&s, UI_CANVAS, 0, 0, PW, 150, "", A_PREVIEW);
    ks_add(&s, UI_LABEL, 0, 162, PW, 18, "&Scheme:", A_L1);
    list[0] = 0;
    for (int i = 0; i < NSCHEMES; i++) strcat(list, SCHEMES[i].name), strcat(list, "\n");
    ks_add(&s, UI_COMBO, 0, 182, 220, 21, list, A_LIST);
    char cur[600];
    if (k_setting_get("scheme", cur, sizeof cur) < 0) cur[0] = 0;
    int asel = 0;
    for (int i = 0; i < NSCHEMES; i++) if (!strcmp(cur, SCHEMES[i].spec)) asel = i;
    ui_set_value(s.win, A_LIST, asel);
    scheme_preview(s.win, A_PREVIEW, SCHEMES[asel].spec);
    /* Settings: the size of everything */
    ks_on(&s, 3);
    char scr[32], phys[32], sc[16], info[200];
    cpl_info("screen", scr, sizeof scr), cpl_info("physical", phys, sizeof phys), cpl_info("scale", sc, sizeof sc);
    snprintf(info, sizeof info, "Screen: %s pixels, shown at %s%%: the desktop is %s.", *phys ? phys : scr, sc, scr);
    ks_add(&s, UI_LABEL, 0, 0, PW, 18, info, Z_INFO);
    ks_add(&s, UI_GROUP, 0, 26, PW, 200, "Font size: text, windows and icons", Z_GROUP);
    /* the font size (KST-180) is the size of everything: dialogs follow the
     * letters, as Windows 2000's Large Fonts (120 dpi) did */
    static const char *const SIZES[] = {"A&utomatic (as big as a 1280 x 720 screen)", "&100%  Small Fonts",
                                        "12&5%  Large Fonts", "15&0%  Extra Large Fonts", "17&5%  Huge Fonts",
                                        "&200%  (every pixel 2 x 2)", "&300%  (every pixel 3 x 3)"};
    static const int SCALES[] = {0, 100, 125, 150, 175, 200, 300};
    for (int i = 0; i < 7; i++) ks_add(&s, UI_RADIO, 14, 46 + i * 24, PW - 28, 20, SIZES[i], Z_AUTO + i);
    char want[16];
    if (k_setting_get("scale", want, sizeof want) < 0) snprintf(want, sizeof want, "auto");
    g_scale_pick = strcmp(want, "auto") ? atoi(want) : 0;
    for (int i = 0; i < 7; i++) ui_set_value(s.win, Z_AUTO + i, SCALES[i] == g_scale_pick);
    ks_add(&s, UI_LABEL, 0, 236, PW, 60,
           "UI scaling: every screen pixel stays a real 1 x 1 pixel; windows,\n"
           "lines and letters are drawn bigger, lines stay one pixel thin.\n"
           "200% and 300% make every pixel an even square.", Z_NOTE);
    if (!ks_admin()) for (int i = 0; i < 7; i++) ui_enable(s.win, Z_AUTO + i, 0);
    ks_show(&s, 0);

    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, -1);
        if (r < 0) continue;
        if (r == KS_CANCEL) break;
        if (r == KS_OK || r == KS_APPLY) {
            int c = ui_get_value(s.win, B_LIST), sv = ui_get_value(s.win, S_LIST), sch = ui_get_value(s.win, A_LIST);
            char hex[16];
            snprintf(hex, sizeof hex, "%06X", COLOURS[c < 0 ? 0 : c].rgb);
            ks_set("desktop_color", hex);
            k_setting_set("screensaver", SAVERS[sv < 0 ? 0 : sv].key);
            cpl_set_int("screensaver_wait", WAITS[K_CLAMP(ui_get_value(s.win, S_WAIT), 0, 5)]);
            k_setting_set("scheme", SCHEMES[sch < 0 ? 0 : sch].spec);
            int pick = 0;
            for (int i = 0; i < 7; i++) if (ui_get_value(s.win, Z_AUTO + i) == 1) pick = SCALES[i];
            ks_applied(&s);
            if (pick != g_scale_pick && ks_admin()) {
                char val[16];
                if (pick) snprintf(val, sizeof val, "%d", pick); else snprintf(val, sizeof val, "auto");
                int rc = k_setting_set("scale", val);
                if (rc < 0) cpl_fail(s.win, "Display Properties", "The size cannot be changed.", rc);
                else {
                    g_scale_pick = pick;
                    if (ui_msgbox(s.win, "Display Properties",
                                  "Kestrel must start again to use the new size.\n"
                                  "Every program closes (save your work first); the computer keeps running.\n\n"
                                  "Start Kestrel again now?", UI_MB_YES_NO_CANCEL) == UI_YES)
                        k_setting_set("restart", "1");
                }
            }
            if (r == KS_OK) break;
            continue;
        }
        if (r != KS_NONE || ev.type != UI_EV_COMMAND) continue;
        if (ev.id == B_LIST && ev.x >= 0) monitor(s.win, B_PREVIEW, COLOURS[ev.x].rgb), ks_changed(&s);
        else if (ev.id == A_LIST && ev.x >= 0) scheme_preview(s.win, A_PREVIEW, SCHEMES[ev.x].spec), ks_changed(&s);
        else if (ev.id == S_LIST || ev.id == S_WAIT) ks_changed(&s);
        else if (ev.id >= Z_AUTO && ev.id <= Z_300) ks_changed(&s);
        else if (ev.id == S_PREVIEW_BTN) {
            int sv = ui_get_value(s.win, S_LIST);
            if (sv > 0) {
                const char *argv[] = { "scrnsave", SAVERS[sv].key };
                int p = k_spawn(argv, 2, NULL);
                if (p >= 0) k_wait(p);
            }
        }
    }
    ui_close(s.win);
    return 0;
}
