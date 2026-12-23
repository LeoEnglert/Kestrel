/* Feedback (KST-49): tell the developers what is wrong, missing or could be
 * better, from anywhere: Ctrl+Alt+F (or Start > Programs > Send Feedback).
 *
 *   feedback [SCREENSHOT.png|-] [WINDOW TITLE|-]
 *
 * Ctrl+Alt+F takes the screen as it was the moment the keys were pressed
 * (~/appdata/feedback/screen.png) and passes the window that was active. The
 * report has a category (Bug, Missing, Idea), how much it bothers, the text,
 * and -- when the boxes are ticked -- the screenshot, cut to the part that
 * matters (Crop) with private things made unreadable (Blur), the last
 * lines of the system log, the gaps Kestrel met (/system/logs/gaps.log) and
 * the computer's facts. Nothing leaves the computer: Save Report writes the
 * bundle to ~/appdata/feedback/outbox/KR-YYYYMMDD-HHMMSS-XXXX/
 * (report.json, screenshot.png, logs.txt, gaps.txt, system.json;
 * docs/feedback.md). File > My Reports shows them and what became of them:
 * the developers collect the outbox with tools/feedback/triage.py, which
 * writes the board item back into each report (KST-52). */
#include <kestrel.h>
#include <ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_SIMD
#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 8192
#include "../../ports/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_ASSERT(x) ((void)0)
#include "../../ports/stb/stb_image_write.h"

enum {
    ID_L_CAT = 1, ID_BUG, ID_MISSING, ID_IDEA, ID_L_SEV, ID_SEV, ID_L_TEXT, ID_TEXT,
    ID_L_SHOT, ID_SHOT, ID_CROP, ID_BLUR, ID_RESET, ID_HINT, ID_USE_SHOT, ID_USE_LOGS,
    ID_APP, ID_SAVE, ID_CANCEL,
};

/* the client area; the picture's preview box */
enum { W = 700, H = 470, PX = 300, PY = 30, PW = 384, PH = 288 };

static int g_win;
static unsigned char *g_orig, *g_img; /* RGB; g_img is what is sent */
static int g_ow, g_oh, g_w, g_h;
static int g_mode = ID_CROP;          /* what dragging on the picture does */
static int g_dragging, g_ax, g_ay, g_bx, g_by;
static char g_app[256] = "";
static char g_shot_path[1024] = "";

/* ---- the preview: the picture made to fit the box, keeping its shape ---- */
static int g_vx, g_vy, g_vw, g_vh; /* where the picture is drawn in the canvas */

static void layout_preview(void) {
    if (!g_img) { g_vx = g_vy = g_vw = g_vh = 0; return; }
    if ((long)g_w * PH > (long)g_h * PW) g_vw = PW, g_vh = (int)((long)g_h * PW / g_w);
    else g_vh = PH, g_vw = (int)((long)g_w * PH / g_h);
    if (g_vw < 1) g_vw = 1;
    if (g_vh < 1) g_vh = 1;
    g_vx = (PW - g_vw) / 2, g_vy = (PH - g_vh) / 2;
}

/* canvas point -> picture point */
static void to_img(int cx, int cy, int *ix, int *iy) {
    int x = cx - g_vx, y = cy - g_vy;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > g_vw) x = g_vw;
    if (y > g_vh) y = g_vh;
    *ix = (int)((long)x * g_w / g_vw), *iy = (int)((long)y * g_h / g_vh);
}

static void draw(void) {
    static unsigned px[PW * PH];
    for (int i = 0; i < PW * PH; i++) px[i] = 0x808080;
    if (g_img) {
        /* each preview pixel: the average of the picture pixels it covers */
        for (int y = 0; y < g_vh; y++) {
            int y0 = (int)((long)y * g_h / g_vh), y1 = (int)((long)(y + 1) * g_h / g_vh);
            if (y1 <= y0) y1 = y0 + 1;
            for (int x = 0; x < g_vw; x++) {
                int x0 = (int)((long)x * g_w / g_vw), x1 = (int)((long)(x + 1) * g_w / g_vw);
                if (x1 <= x0) x1 = x0 + 1;
                unsigned r = 0, g = 0, b = 0, n = 0;
                for (int yy = y0; yy < y1 && yy < g_h; yy++)
                    for (int xx = x0; xx < x1 && xx < g_w; xx++) {
                        const unsigned char *p = g_img + ((size_t)yy * g_w + xx) * 3;
                        r += p[0], g += p[1], b += p[2], n++;
                    }
                if (n) px[(g_vy + y) * PW + g_vx + x] = (r / n) << 16 | (g / n) << 8 | (b / n);
            }
        }
    }
    ui_pixels(g_win, ID_SHOT, 0, 0, PW, PH, px);
    if (!g_img) ui_text_at(g_win, ID_SHOT, 12, PH / 2 - 8, ui_t("No screenshot"), 0xFFFFFF);
    if (g_dragging) { /* the rectangle being drawn, in red */
        int x0 = g_ax < g_bx ? g_ax : g_bx, x1 = g_ax < g_bx ? g_bx : g_ax;
        int y0 = g_ay < g_by ? g_ay : g_by, y1 = g_ay < g_by ? g_by : g_ay;
        unsigned c = g_mode == ID_CROP ? 0xFF0000 : 0x0000FF;
        ui_line(g_win, ID_SHOT, x0, y0, x1, y0, c), ui_line(g_win, ID_SHOT, x0, y1, x1, y1, c);
        ui_line(g_win, ID_SHOT, x0, y0, x0, y1, c), ui_line(g_win, ID_SHOT, x1, y0, x1, y1, c);
    }
}

/* ---- the tools ---- */
static void crop(int x0, int y0, int x1, int y1) {
    int w = x1 - x0, h = y1 - y0;
    if (w < 4 || h < 4) return; /* a click, not a rectangle */
    unsigned char *n = malloc((size_t)w * h * 3);
    if (!n) return;
    for (int y = 0; y < h; y++) memcpy(n + (size_t)y * w * 3, g_img + ((size_t)(y0 + y) * g_w + x0) * 3, (size_t)w * 3);
    if (g_img != g_orig) free(g_img);
    g_img = n, g_w = w, g_h = h;
    layout_preview();
}

/* Blur: squares of 12 picture pixels become their average, so text and faces
 * cannot be read back (a soft blur can be undone; this cannot). */
static void blur(int x0, int y0, int x1, int y1) {
    if (x1 - x0 < 2 || y1 - y0 < 2) return;
    if (g_img == g_orig) { /* the original stays for Reset */
        unsigned char *n = malloc((size_t)g_w * g_h * 3);
        if (!n) return;
        memcpy(n, g_orig, (size_t)g_w * g_h * 3);
        g_img = n;
    }
    enum { B = 12 };
    for (int by = y0; by < y1; by += B)
        for (int bx = x0; bx < x1; bx += B) {
            int ex = bx + B < x1 ? bx + B : x1, ey = by + B < y1 ? by + B : y1;
            unsigned s[3] = { 0, 0, 0 }, n = 0;
            for (int y = by; y < ey; y++)
                for (int x = bx; x < ex; x++)
                    for (int c = 0; c < 3; c++) s[c] += g_img[((size_t)y * g_w + x) * 3 + c], n += c == 0;
            for (int y = by; y < ey; y++)
                for (int x = bx; x < ex; x++)
                    for (int c = 0; c < 3; c++) g_img[((size_t)y * g_w + x) * 3 + c] = (unsigned char)(s[c] / n);
        }
}

static void reset_picture(void) {
    if (g_img && g_img != g_orig) free(g_img);
    g_img = g_orig, g_w = g_ow, g_h = g_oh;
    layout_preview();
}

static void load_shot(const char *path) {
    /* Ctrl+Alt+F writes it on a helper thread: it may still be coming */
    for (int i = 0; i < 40 && !g_orig; i++) {
        int n;
        g_orig = stbi_load(path, &g_ow, &g_oh, &n, 3);
        if (!g_orig) k_sleep_ms(50);
    }
    if (g_orig) snprintf(g_shot_path, sizeof g_shot_path, "%s", path);
    reset_picture();
}

/* ---- saving the report ---- */
static void json_str(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}

/* the local date and time: "YYYYMMDD-HHMMSS" and "YYYY-MM-DDTHH:MM:SS" */
static void now_text(char *stamp, int scap, char *iso, int icap) {
    int64_t ms = k_now_ms();
    int64_t t = ms / 1000 + (int64_t)k_utc_offset(ms) * 60;
    int64_t days = t / 86400, sec = t % 86400;
    /* civil date from days since 1970 (Howard Hinnant's algorithm) */
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    int hh = (int)(sec / 3600), mm = (int)(sec / 60 % 60), ss = (int)(sec % 60);
    snprintf(stamp, (size_t)scap, "%04d%02u%02u-%02d%02d%02d", (int)y, m, d, hh, mm, ss);
    snprintf(iso, (size_t)icap, "%04d-%02u-%02uT%02d:%02d:%02d", (int)y, m, d, hh, mm, ss);
}

static int write_text(const char *dir, const char *name, const char *text) {
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "w");
    if (!f) return -1;
    fputs(text, f);
    return fclose(f);
}

/* the last `max` bytes of what a reader gives, from a whole line on */
static char *tail_of(int (*read)(char *, int), int max) {
    int need = read(NULL, 0);
    if (need <= 0) return NULL;
    char *b = malloc((size_t)need + 1);
    if (!b) return NULL;
    int n = read(b, need + 1);
    if (n > need) n = need;
    b[n < 0 ? 0 : n] = 0;
    if (n > max) {
        char *s = b + n - max, *nl = strchr(s, '\n');
        memmove(b, nl ? nl + 1 : s, strlen(nl ? nl + 1 : s) + 1);
    }
    return b;
}

static int save_report(char *where, int wcap) {
    static const char *CATS[] = { "bug", "missing", "idea" };
    static const char *SEVS[] = { "a-little", "in-the-way", "cannot-work" };
    int cat = ui_get_value(g_win, ID_MISSING) ? 1 : ui_get_value(g_win, ID_IDEA) ? 2 : 0;
    int sev = ui_get_value(g_win, ID_SEV);
    if (sev < 0 || sev > 2) sev = 0;
    int tlen = ui_get_text(g_win, ID_TEXT, NULL, 0);
    char *text = malloc((size_t)(tlen > 0 ? tlen : 0) + 1);
    if (!text) return -1;
    ui_get_text(g_win, ID_TEXT, text, tlen + 1);

    char home[1024], dir[1100], stamp[32], iso[32];
    k_getcwd(home, sizeof home); /* programs start in the user's folder */
    now_text(stamp, sizeof stamp, iso, sizeof iso);
    snprintf(dir, sizeof dir, "%s/appdata", home), k_mkdir(dir);
    snprintf(dir, sizeof dir, "%s/appdata/feedback", home), k_mkdir(dir);
    snprintf(dir, sizeof dir, "%s/appdata/feedback/outbox", home), k_mkdir(dir);
    snprintf(dir, sizeof dir, "%s/appdata/feedback/outbox/KR-%s-%04x", home, stamp, (unsigned)(k_now_ms() & 0xffff));
    if (k_mkdir(dir) < 0) { free(text); return -1; }

    int with_shot = g_img && ui_get_value(g_win, ID_USE_SHOT);
    int with_logs = ui_get_value(g_win, ID_USE_LOGS);
    if (with_shot) {
        char p[1200];
        snprintf(p, sizeof p, "%s/screenshot.png", dir);
        if (!stbi_write_png(p, g_w, g_h, 3, g_img, g_w * 3)) with_shot = 0;
    }
    if (with_logs) {
        char *log = tail_of(k_syslog_read, 64 * 1024);
        if (log) write_text(dir, "logs.txt", log), free(log);
        FILE *g = fopen("/system/logs/gaps.log", "r");
        if (g) {
            static char gaps[32 * 1024];
            size_t n = fread(gaps, 1, sizeof gaps - 1, g);
            gaps[n] = 0;
            fclose(g);
            write_text(dir, "gaps.txt", gaps);
        }
    }
    /* the computer's facts: key=value lines -> JSON */
    char info[2048], p[1200];
    int n = k_sysinfo(info, sizeof info);
    snprintf(p, sizeof p, "%s/system.json", dir);
    FILE *f = fopen(p, "w");
    if (f) {
        fputs("{\n", f);
        int first = 1;
        for (char *l = n > 0 ? info : NULL, *e; l && *l; l = e ? e + 1 : NULL) {
            e = strchr(l, '\n');
            if (e) *e = 0;
            char *eq = strchr(l, '=');
            if (!eq) continue;
            *eq = 0;
            fputs(first ? "  " : ",\n  ", f), first = 0;
            json_str(f, l), fputs(": ", f), json_str(f, eq + 1);
            if (!e) break;
        }
        fputs("\n}\n", f);
        fclose(f);
    }
    snprintf(p, sizeof p, "%s/report.json", dir);
    f = fopen(p, "w");
    if (!f) { free(text); return -1; }
    char lang[16] = "";
    k_setting_get("language", lang, sizeof lang);
    fprintf(f, "{\n  \"category\": \"%s\",\n  \"severity\": \"%s\",\n  \"text\": ", CATS[cat], SEVS[sev]);
    json_str(f, text);
    fputs(",\n  \"app\": ", f), json_str(f, g_app);
    fprintf(f, ",\n  \"created\": \"%s\",\n  \"language\": ", iso), json_str(f, lang);
    fprintf(f, ",\n  \"screenshot\": %s,\n  \"logs\": %s,\n  \"status\": \"new\"\n}\n",
            with_shot ? "true" : "false", with_logs ? "true" : "false");
    int rc = fclose(f);
    free(text);
    snprintf(where, (size_t)wcap, "%s", dir);
    return rc;
}

/* ---- My Reports: what was saved, and what became of it (KST-52) ---- */
/* the string value of "key" in a report.json (no nesting there), unescaped */
static void json_get(const char *js, const char *key, char *out, int cap) {
    char pat[40];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(js, pat);
    int o = 0;
    if (p && (p = strchr(p + strlen(pat), '"'))) {
        for (p++; *p && *p != '"' && o < cap - 1; p++) {
            if (*p == '\\' && p[1]) {
                p++;
                out[o++] = *p == 'n' || *p == 't' ? ' ' : *p;
            } else out[o++] = *p;
        }
    }
    out[o] = 0;
}

static void my_reports(void) {
    char home[1024], box[1100], list[16384];
    k_getcwd(home, sizeof home);
    snprintf(box, sizeof box, "%s/appdata/feedback/outbox", home);
    int n = k_list(box, list, sizeof list - 1);
    if (n < 0) n = 0;
    if (n > (int)sizeof list - 1) n = (int)sizeof list - 1;
    list[n] = 0;
    static char rows[32768];
    int o = snprintf(rows, sizeof rows, "%s:160\t%s:56\t%s:150\t%s\n", ui_t("Report"), ui_t("What"), ui_t("Status"), ui_t("Description"));
    int count = 0;
    /* newest first: the listing is sorted by name, which starts with the time */
    char *names[512];
    for (char *l = list, *e; *l && count < 512; l = e + 1) {
        e = strchr(l, '\n');
        if (!e) break;
        *e = 0;
        if (l[0] == 'd' && !strncmp(l + 2, "KR-", 3)) names[count++] = l + 2;
    }
    for (int i = count - 1; i >= 0 && o < (int)sizeof rows - 600; i--) {
        char p[1300], js[8192] = "", cat[32], st[32], item[32], text[200];
        snprintf(p, sizeof p, "%s/%s/report.json", box, names[i]);
        FILE *f = fopen(p, "r");
        if (f) { size_t r = fread(js, 1, sizeof js - 1, f); js[r] = 0; fclose(f); }
        json_get(js, "category", cat, sizeof cat), json_get(js, "status", st, sizeof st);
        json_get(js, "item", item, sizeof item), json_get(js, "text", text, sizeof text);
        const char *what = !strcmp(cat, "missing") ? "Missing" : !strcmp(cat, "idea") ? "Idea" : "Bug";
        char status[80];
        if (!strcmp(st, "fixed")) snprintf(status, sizeof status, "%s %s", ui_t("fixed:"), item);
        else if (item[0]) snprintf(status, sizeof status, "%s %s", ui_t("on the board:"), item);
        else snprintf(status, sizeof status, "%s", ui_t("not read yet"));
        for (char *c = text; *c; c++) if (*c == '\t') *c = ' ';
        o += snprintf(rows + o, sizeof rows - (size_t)o, "%s\t%s\t%s\t%s\n", names[i], ui_t(what), status, text);
    }
    int w = ui_window("My Reports", 620, 300, UI_CLIENT_SIZE);
    if (w < 0) return;
    ui_control(w, UI_TABLE, 8, 8, 604, 248, rows, 1);
    ui_label(w, 2, 8, 266, 480, 30, count ? "Reports are read when the developers collect them (tools/feedback/triage.py)." : "You have not saved a report yet.");
    ui_button(w, 3, 530, 268, 82, 25, "Close");
    ui_event2 ev;
    while (ui_next(&ev, -1) > 0) {
        if (ev.win != w) continue;
        if (ev.type == UI_EV_CLOSE || (ev.type == UI_EV_COMMAND && ev.id == 3)) break;
    }
    ui_close(w);
}

static const char MENU[] =
    "&File\n"
    "  &Save Report\tCtrl+S\t101\n"
    "  &My Reports...\t\t104\n"
    "  -\n"
    "  E&xit\t\t102\n"
    "&Help\n"
    "  &About Feedback\t\t103\n";

int main(int argc, char **argv) {
    if (argc > 2 && strcmp(argv[2], "-")) snprintf(g_app, sizeof g_app, "%s", argv[2]);
    g_win = ui_window("Send Feedback", W, H, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    ui_menu(g_win, MENU);
    ui_label(g_win, ID_L_CAT, 10, 10, 280, 18, "What is it?");
    ui_radio(g_win, ID_BUG, 20, 30, 270, 20, "&Bug: something does not work right");
    ui_radio(g_win, ID_MISSING, 20, 52, 270, 20, "&Missing: I need something Kestrel lacks");
    ui_radio(g_win, ID_IDEA, 20, 74, 270, 20, "&Idea: it could be better");
    ui_set_value(g_win, ID_BUG, 1);
    ui_label(g_win, ID_L_SEV, 10, 104, 280, 18, "How much does it &bother you?");
    ui_combo(g_win, ID_SEV, 20, 124, 270, "A little\nIt gets in the way\nI cannot work");
    ui_set_value(g_win, ID_SEV, 0);
    ui_label(g_win, ID_L_TEXT, 10, 156, 280, 18, "&Describe it (what you did, what happened):");
    ui_text(g_win, ID_TEXT, 10, 176, 280, 200, "");
    ui_label(g_win, ID_L_SHOT, PX, 10, PW, 18, "Screenshot (drag on it to cut or blur a part):");
    ui_control(g_win, UI_CANVAS, PX, PY, PW, PH, "", ID_SHOT);
    ui_radio(g_win, ID_CROP, PX, PY + PH + 6, 110, 20, "&Crop");
    ui_radio(g_win, ID_BLUR, PX + 110, PY + PH + 6, 150, 20, "B&lur (hide)");
    ui_set_value(g_win, ID_CROP, 1);
    ui_button(g_win, ID_RESET, PX + PW - 90, PY + PH + 4, 90, 23, "&Reset");
    ui_check(g_win, ID_USE_SHOT, PX, PY + PH + 34, PW, 20, "Send the &screenshot", 1);
    ui_check(g_win, ID_USE_LOGS, PX, PY + PH + 56, PW, 20, "Send the last &log lines and the computer's facts", 1);
    char app[300];
    snprintf(app, sizeof app, "%s %s", ui_t("Window:"), g_app[0] ? g_app : "-");
    ui_label(g_win, ID_APP, 10, 386, 280, 36, app);
    ui_label(g_win, ID_HINT, 10, H - 30, 420, 18, "Nothing leaves the computer: the report goes to your outbox.");
    ui_button(g_win, ID_SAVE, W - 200, H - 34, 100, 25, "&Save Report");
    ui_button(g_win, ID_CANCEL, W - 92, H - 34, 82, 25, "Cancel");
    if (argc > 1 && strcmp(argv[1], "-")) load_shot(argv[1]);
    else layout_preview();
    if (!g_orig) {
        ui_set_value(g_win, ID_USE_SHOT, 0);
        ui_enable(g_win, ID_USE_SHOT, 0), ui_enable(g_win, ID_CROP, 0), ui_enable(g_win, ID_BLUR, 0), ui_enable(g_win, ID_RESET, 0);
    }
    ui_focus(g_win, ID_TEXT);
    draw();

    ui_event2 ev;
    while (ui_next(&ev, -1) > 0) {
        if (ev.type == UI_EV_CLOSE) break;
        if (ev.type == UI_EV_MOUSE_DOWN && ev.id == ID_SHOT && g_img && ev.extra == 1) {
            g_dragging = 1, g_ax = g_bx = ev.x, g_ay = g_by = ev.y;
        } else if (ev.type == UI_EV_MOUSE_MOVE && ev.id == ID_SHOT && g_dragging) {
            g_bx = ev.x, g_by = ev.y;
            draw();
        } else if (ev.type == UI_EV_MOUSE_UP && ev.id == ID_SHOT && g_dragging) {
            g_dragging = 0, g_bx = ev.x, g_by = ev.y;
            int x0, y0, x1, y1;
            to_img(g_ax < g_bx ? g_ax : g_bx, g_ay < g_by ? g_ay : g_by, &x0, &y0);
            to_img(g_ax < g_bx ? g_bx : g_ax, g_ay < g_by ? g_by : g_ay, &x1, &y1);
            if (g_mode == ID_CROP) crop(x0, y0, x1, y1);
            else blur(x0, y0, x1, y1);
            draw();
        } else if (ev.type == UI_EV_COMMAND) {
            if (ev.id == ID_CROP || ev.id == ID_BLUR) g_mode = ev.id;
            else if (ev.id == ID_RESET) reset_picture(), draw();
            else if (ev.id == ID_CANCEL || ev.id == 102) break;
            else if (ev.id == 104) my_reports();
            else if (ev.id == 103)
                ui_msgbox(g_win, "About Feedback", "Kestrel Feedback\n\nCtrl+Alt+F, from anywhere: what is wrong, missing or could be better.", UI_MB_OK);
            else if (ev.id == ID_SAVE || ev.id == 101) {
                int tl = ui_get_text(g_win, ID_TEXT, NULL, 0);
                if (tl <= 0) {
                    ui_msgbox(g_win, "Send Feedback", "Please describe it in a few words first.", UI_MB_OK);
                    ui_focus(g_win, ID_TEXT);
                    continue;
                }
                char where[1200], msg[1400];
                if (save_report(where, sizeof where) < 0) {
                    ui_msgbox(g_win, "Send Feedback", "The report could not be saved.", UI_MB_OK);
                    continue;
                }
                snprintf(msg, sizeof msg, "%s\n\n%s", ui_t("Thank you. The report is in your outbox:"), where);
                ui_msgbox(g_win, "Send Feedback", msg, UI_MB_OK);
                break;
            }
        }
    }
    if (g_shot_path[0]) k_remove(g_shot_path); /* the screen as it was: not kept */
    ui_close(g_win);
    return 0;
}
