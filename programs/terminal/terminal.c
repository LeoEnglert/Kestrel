/* terminal: the "Kestrel Shell" window (KST-162). A verified program like
 * any other: it starts shell.kxe (or the command given) with two terminal
 * pipes as its stdin and stdout/stderr, shows what it writes and sends it
 * the keys typed. Like the Windows console it edits a line itself while the
 * shell runs a program ("line mode"), and at the prompt every key goes to
 * the shell's own line editor.
 *
 *   terminal [PROGRAM ARGS...]      (default: shell -i)
 *
 * The mouse selects text (drag); Ctrl+C or a right click copies it (Ctrl+C
 * without a selection ends what the shell runs), Ctrl+V or a right click
 * without a selection pastes; the wheel scrolls back. The caret blinks.
 */
#include <kestrel.h>
#include <ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINES 1000      /* scrollback */
#define LINE_MAX 1024
#define HIST 32
#define ID_SCREEN 1
#define BACK 0xFFFFFF
#define FORE 0x000000
#define MARGIN 4

static int g_win, g_w = 720, g_h = 420, g_lh = 13, g_cw = 8;
static int g_in = -1, g_out = -1, g_proc = -1;
static char *g_lines[LINES];
static int g_nlines;
static char g_cur[LINE_MAX];
static int g_col, g_scroll, g_dirty = 1;
static char g_pend[16];
static int g_npend;
static int g_conceal; /* ESC[8m .. ESC[28m / ESC[0m: typed text shows as '*' (passwords) */
/* line mode */
static char g_cooked[LINE_MAX];
static int g_ncooked, g_ccur;
static char *g_hist[HIST];
static int g_nhist, g_hpos;
/* selection: (line, byte) positions; line g_nlines is the current line */
static int g_sel, g_sel_drag, g_sa_line, g_sa_off, g_sb_line, g_sb_off;
static int g_blink_ticks, g_caret_on = 1; /* the caret blinks (530 ms), shown while typing */

/* ---- output: a small terminal ---- */
static void push_line(const char *s) {
    if (g_nlines == LINES) {
        free(g_lines[0]);
        memmove(g_lines, g_lines + 1, (LINES - 1) * sizeof *g_lines);
        g_nlines--;
    }
    g_lines[g_nlines++] = strdup(s);
    g_scroll = 0;
}

/* printable bytes, CR, LF, and ESC [ K / n D / n C / 2 J / H; other
 * sequences (colours) are ignored */
static void feed(const char *p, int n) {
    g_dirty = 1;
    for (int i = 0; i < n; i++) {
        char ch = p[i];
        if (g_npend) {
            if (g_npend == 1) { g_npend = ch == '[' ? 2 : 0; continue; }
            if (ch >= 0x30 && ch <= 0x3f) {
                if (g_npend < (int)sizeof g_pend - 1) g_pend[g_npend++ - 2] = ch;
                continue;
            }
            if (ch >= 0x20 && ch <= 0x2f) continue;
            g_pend[g_npend - 2] = 0;
            int param = atoi(g_pend);
            if (ch == 'K') g_cur[g_col] = 0;
            else if (ch == 'D') { g_col -= param > 0 ? param : 1; if (g_col < 0) g_col = 0; }
            else if (ch == 'C') {
                int len = (int)strlen(g_cur);
                g_col += param > 0 ? param : 1;
                if (g_col > len) g_col = len;
            } else if (ch == 'J') {
                for (int l = 0; l < g_nlines; l++) free(g_lines[l]);
                g_nlines = 0;
                g_cur[0] = 0;
                g_col = 0;
            } else if (ch == 'H') g_col = 0;
            else if (ch == 'm') { /* colours are ignored; 8 conceals what is typed */
                for (char *p = g_pend; *p;) {
                    int v = atoi(p);
                    if (v == 8) g_conceal = 1;
                    else if (v == 28 || v == 0) g_conceal = 0;
                    p += strcspn(p, ";");
                    if (*p) p++;
                }
            }
            g_npend = 0;
            continue;
        }
        if (ch == 0x1b) { g_npend = 1; continue; }
        if (ch == '\r') { g_col = 0; continue; }
        if (ch == '\n') { push_line(g_cur); g_cur[0] = 0; g_col = 0; continue; }
        if (ch == '\t') ch = ' ';
        if ((unsigned char)ch < 0x20) continue;
        if (g_col + 1 >= LINE_MAX) { push_line(g_cur); g_cur[0] = 0; g_col = 0; }
        int at_end = g_cur[g_col] == 0;
        g_cur[g_col++] = ch;
        if (at_end) g_cur[g_col] = 0;
    }
}

/* ---- painting ---- */
static int cols(void) { int c = (g_w - 2 * MARGIN) / g_cw; return c < 8 ? 8 : c; }

/* bytes of s that make `n` characters (UTF-8) */
static int bytes_for(const char *s, int len, int n) {
    int b = 0;
    while (b < len && n > 0) {
        b++;
        while (b < len && ((unsigned char)s[b] & 0xC0) == 0x80) b++;
        n--;
    }
    return b;
}

static int chars_in(const char *s, int len) {
    int n = 0;
    for (int i = 0; i < len; i++) n += ((unsigned char)s[i] & 0xC0) != 0x80;
    return n;
}

typedef struct { const char *s; int len, cur, start, li; } row;
static row g_shown[512]; /* the rows on the screen, top first (for the mouse) */
static int g_nshown;

static int pos_before(int la, int oa, int lb, int ob) { return la < lb || (la == lb && oa < ob); }

/* the selected bytes [from, to) of line li, or 0 */
static int sel_range(int li, int len, int *from, int *to) {
    if (!g_sel) return 0;
    int al = g_sa_line, ao = g_sa_off, bl = g_sb_line, bo = g_sb_off;
    if (pos_before(bl, bo, al, ao)) { int t = al; al = bl, bl = t; t = ao; ao = bo, bo = t; }
    if (li < al || li > bl) return 0;
    *from = li == al ? ao : 0;
    *to = li == bl ? bo : len + 1; /* +1: the line break is selected too */
    return *to > *from;
}

static void paint(void) {
    if (!g_dirty) return;
    g_dirty = 0;
    int rows = (g_h - 2 * MARGIN) / g_lh;
    if (rows < 1) rows = 1;
    int need = rows + g_scroll, nvis = 0, c = cols();
    static row vis[4096];
    if (need > 4096) need = 4096;
    for (int li = g_nlines; li >= 0 && nvis < need; li--) {
        const char *s = li == g_nlines ? g_cur : g_lines[li];
        int len = (int)strlen(s);
        static row lr[256];
        int nr = 0, off = 0;
        do {
            int l = bytes_for(s + off, len - off, c);
            if (nr == 256) { memmove(lr, lr + 1, 255 * sizeof *lr); nr = 255; }
            lr[nr++] = (row){ s + off, l, li == g_nlines, off, li };
            off += l;
        } while (off < len);
        for (int r = nr - 1; r >= 0 && nvis < need; r--) vis[nvis++] = lr[r];
    }
    ui_fill(g_win, ID_SCREEN, 0, 0, g_w, g_h, BACK);
    int y = MARGIN, last = g_scroll < nvis ? g_scroll : nvis;
    g_nshown = 0;
    for (int i = nvis - 1; i >= last; i--) {
        row *r = &vis[i];
        if (g_nshown < 512) g_shown[g_nshown++] = *r;
        char t[LINE_MAX + 1];
        memcpy(t, r->s, (size_t)r->len);
        t[r->len] = 0;
        ui_text_font(g_win, ID_SCREEN, MARGIN, y, t, FORE, UI_FONT_MONO);
        int lf, lt;
        const char *ls = r->li == g_nlines ? g_cur : g_lines[r->li];
        if (sel_range(r->li, (int)strlen(ls), &lf, &lt)) { /* the selection: white on dark blue */
            int a = lf - r->start, b = lt - r->start;
            if (a < 0) a = 0;
            if (b > r->len) b = r->len + (lt > r->start + r->len && r->start + r->len == (int)strlen(ls) ? 1 : 0);
            if (b > a) {
                int x0 = MARGIN + chars_in(r->s, a > r->len ? r->len : a) * g_cw;
                int w = (chars_in(r->s, b > r->len ? r->len : b) - chars_in(r->s, a > r->len ? r->len : a) + (b > r->len)) * g_cw;
                ui_fill(g_win, ID_SCREEN, x0, y, w, g_lh, 0x000080);
                if (a < r->len) {
                    int e = b > r->len ? r->len : b;
                    memcpy(t, r->s + a, (size_t)(e - a));
                    t[e - a] = 0;
                    ui_text_font(g_win, ID_SCREEN, x0, y, t, 0xFFFFFF, UI_FONT_MONO);
                }
            }
        }
        int last_of_cur = r->cur && (i == 0 || !vis[i - 1].cur);
        if (g_caret_on && r->cur && g_col >= r->start && (g_col < r->start + r->len || last_of_cur)) {
            int x = MARGIN + chars_in(r->s, g_col - r->start) * g_cw;
            ui_fill(g_win, ID_SCREEN, x, y + g_lh - 2, g_cw, 2, FORE); /* the console caret */
        }
        y += g_lh;
    }
}

/* ---- input ---- */
static void send(const char *s, int n) {
    if (g_in >= 0) k_write(g_in, s, n);
}

/* the text position under the mouse */
static void mouse_pos(int x, int y, int *li, int *off) {
    int r = (y - MARGIN) / g_lh;
    if (y < MARGIN) r = 0;
    if (!g_nshown) { *li = g_nlines, *off = 0; return; }
    if (r >= g_nshown) { row *last = &g_shown[g_nshown - 1]; *li = last->li, *off = last->start + last->len; return; }
    row *rw = &g_shown[r];
    int col = (x - MARGIN + g_cw / 2) / g_cw;
    if (col < 0) col = 0;
    *li = rw->li;
    *off = rw->start + bytes_for(rw->s, rw->len, col);
}

static void copy_selection(void) {
    int al = g_sa_line, ao = g_sa_off, bl = g_sb_line, bo = g_sb_off;
    if (pos_before(bl, bo, al, ao)) { int t = al; al = bl, bl = t; t = ao; ao = bo, bo = t; }
    size_t cap = 4096, n = 0;
    char *text = malloc(cap);
    if (!text) return;
    for (int li = al; li <= bl && li <= g_nlines; li++) {
        const char *ls = li == g_nlines ? g_cur : g_lines[li];
        int len = (int)strlen(ls), from = li == al ? ao : 0, to = li == bl ? bo : len;
        if (from > len) from = len;
        if (to > len) to = len;
        size_t need = n + (size_t)(to - from) + 2;
        if (need > cap) { while (cap < need) cap *= 2; char *t = realloc(text, cap); if (!t) { free(text); return; } text = t; }
        memcpy(text + n, ls + from, (size_t)(to - from));
        n += (size_t)(to - from);
        if (li < bl) text[n++] = '\n';
    }
    ui_clipboard_set(text, (int)n);
    free(text);
    g_sel = 0;
    g_dirty = 1;
}

static void cooked_text(const char *s);
static int line_mode(void);
static void paste(void) {
    int n = ui_clipboard_get(NULL, 0);
    if (n <= 0) return;
    char *t = malloc((size_t)n + 1);
    if (!t) return;
    n = ui_clipboard_get(t, n);
    t[n] = 0;
    g_scroll = 0;
    if (line_mode()) { /* the line being typed: one line of it */
        for (char *c = t; *c; c++) if (*c == '\r' || *c == '\n') { *c = 0; break; }
        cooked_text(t);
    } else {
        for (int i = 0; i < n; i++) if (t[i] == '\n') t[i] = '\r';
        send(t, n);
    }
    free(t);
}

static int line_mode(void) { return g_proc >= 0 && k_busy(g_proc) == 1; }

static void cooked_redraw(int shown) {
    char esc[24];
    if (g_conceal) return; /* the stars stay */
    if (shown > 0) feed(esc, snprintf(esc, sizeof esc, "\033[%dD", shown));
    feed("\033[K", 3);
    feed(g_cooked, g_ncooked);
    int back = g_ncooked - g_ccur;
    if (back > 0) feed(esc, snprintf(esc, sizeof esc, "\033[%dD", back));
}

static int utf8_prev(const char *s, int pos) {
    if (pos <= 0) return 0;
    do pos--; while (pos > 0 && ((unsigned char)s[pos] & 0xC0) == 0x80);
    return pos;
}

static int utf8_next(const char *s, int len, int pos) {
    if (pos >= len) return len;
    do pos++; while (pos < len && ((unsigned char)s[pos] & 0xC0) == 0x80);
    return pos;
}

static void cooked_set(const char *text) {
    int shown = g_ccur, n = (int)strlen(text);
    if (n > LINE_MAX - 2) n = LINE_MAX - 2;
    memcpy(g_cooked, text, (size_t)n);
    g_ncooked = g_ccur = n;
    cooked_redraw(shown);
}

static void cooked_reset(void) { g_ncooked = g_ccur = 0; g_hpos = g_nhist; }

static void cooked_text(const char *s) {
    int n = (int)strlen(s);
    if (g_ncooked + n >= LINE_MAX - 1) return;
    int shown = g_ccur;
    memmove(g_cooked + g_ccur + n, g_cooked + g_ccur, (size_t)(g_ncooked - g_ccur));
    memcpy(g_cooked + g_ccur, s, (size_t)n);
    g_ncooked += n;
    g_ccur += n;
    if (g_conceal) feed("*", 1);
    else if (g_ccur == g_ncooked) feed(s, n);
    else cooked_redraw(shown);
}

static void cooked_key(int key) {
    int shown = g_ccur;
    switch (key) {
    case UI_KEY_ENTER:
        if (g_ccur < g_ncooked && !g_conceal) feed(g_cooked + g_ccur, g_ncooked - g_ccur);
        feed("\n", 1);
        if (g_ncooked && !g_conceal) { /* passwords are not kept */
            g_cooked[g_ncooked] = 0;
            if (!g_nhist || strcmp(g_hist[g_nhist - 1], g_cooked)) {
                if (g_nhist == HIST) { free(g_hist[0]); memmove(g_hist, g_hist + 1, sizeof *g_hist * (HIST - 1)); g_nhist--; }
                g_hist[g_nhist++] = strdup(g_cooked);
            }
        }
        g_cooked[g_ncooked++] = '\n';
        send(g_cooked, g_ncooked);
        cooked_reset();
        return;
    case UI_KEY_BACKSPACE: {
        if (!g_ccur) return;
        int from = utf8_prev(g_cooked, g_ccur);
        memmove(g_cooked + from, g_cooked + g_ccur, (size_t)(g_ncooked - g_ccur));
        g_ncooked -= g_ccur - from;
        g_ccur = from;
        cooked_redraw(shown);
        return;
    }
    case UI_KEY_DELETE: {
        if (g_ccur == g_ncooked) return;
        int to = utf8_next(g_cooked, g_ncooked, g_ccur);
        memmove(g_cooked + g_ccur, g_cooked + to, (size_t)(g_ncooked - to));
        g_ncooked -= to - g_ccur;
        cooked_redraw(shown);
        return;
    }
    case UI_KEY_LEFT: g_ccur = utf8_prev(g_cooked, g_ccur); break;
    case UI_KEY_RIGHT: g_ccur = utf8_next(g_cooked, g_ncooked, g_ccur); break;
    case UI_KEY_HOME: g_ccur = 0; break;
    case UI_KEY_END: g_ccur = g_ncooked; break;
    case UI_KEY_UP: if (g_hpos > 0) { g_hpos--; cooked_set(g_hist[g_hpos]); } return;
    case UI_KEY_DOWN: if (g_hpos < g_nhist) { g_hpos++; cooked_set(g_hpos < g_nhist ? g_hist[g_hpos] : ""); } return;
    case UI_KEY_ESCAPE: cooked_reset(); cooked_redraw(shown); return;
    default: return;
    }
    char esc[24];
    if (g_ccur < shown) feed(esc, snprintf(esc, sizeof esc, "\033[%dD", shown - g_ccur));
    else if (g_ccur > shown) feed(esc, snprintf(esc, sizeof esc, "\033[%dC", g_ccur - shown));
}

static void key(int k, int mods) {
    int ctrl = mods & UI_MOD_CTRL;
    g_caret_on = 1, g_blink_ticks = 0; /* the caret shows while typing */
    if (ctrl && k == 'c' && g_sel) { copy_selection(); return; }
    if (ctrl && k == 'v') { paste(); return; }
    if (!ctrl && k != UI_KEY_PAGE_UP && k != UI_KEY_PAGE_DOWN && g_sel) g_sel = 0, g_dirty = 1;
    if (!ctrl && line_mode()) { cooked_key(k); return; }
    if (ctrl && k == 'd' && line_mode()) { /* end of input, as on a terminal: at the start of a line */
        if (g_ncooked == 0 && g_in >= 0) k_write(g_in, "", 0);
        return;
    }
    if (ctrl && k >= 'a' && k <= 'z') {
        if (k == 'c' && g_proc >= 0 && k_interrupt(g_proc) > 0) { /* Ctrl+C ends what the shell runs */
            cooked_reset();
            feed("^C\n", 3);
            return;
        }
        if (strchr("cdlaebfkuwpn", k)) { char b = (char)(k - 'a' + 1); send(&b, 1); }
        return;
    }
    switch (k) {
    case UI_KEY_ENTER: send("\r", 1); break;
    case UI_KEY_BACKSPACE: send("\x7f", 1); break;
    case UI_KEY_TAB: if (mods & UI_MOD_SHIFT) send("\033[Z", 3); else send("\t", 1); break;
    case UI_KEY_DELETE: send("\033[3~", 4); break;
    case UI_KEY_HOME: send("\033[H", 3); break;
    case UI_KEY_END: send("\033[F", 3); break;
    case UI_KEY_UP: send("\033[A", 3); break;
    case UI_KEY_DOWN: send("\033[B", 3); break;
    case UI_KEY_LEFT: send("\033[D", 3); break;
    case UI_KEY_RIGHT: send("\033[C", 3); break;
    case UI_KEY_PAGE_UP: g_scroll += 10; g_dirty = 1; break;
    case UI_KEY_PAGE_DOWN: g_scroll = g_scroll > 10 ? g_scroll - 10 : 0; g_dirty = 1; break;
    }
}

static void character(int cp) {
    char s[5];
    int n;
    if (cp < 0x80) s[0] = (char)cp, n = 1;
    else if (cp < 0x800) s[0] = (char)(0xC0 | cp >> 6), s[1] = (char)(0x80 | (cp & 0x3F)), n = 2;
    else s[0] = (char)(0xE0 | cp >> 12), s[1] = (char)(0x80 | ((cp >> 6) & 0x3F)), s[2] = (char)(0x80 | (cp & 0x3F)), n = 3;
    s[n] = 0;
    if (cp < 0x20 || cp == 0x7f) return;
    g_scroll = 0;
    if (line_mode()) cooked_text(s);
    else send(s, n);
}

static int start(int argc, char **argv) {
    int in[2], out[2];
    if (k_tpipe(in) < 0 || k_tpipe(out) < 0) return -1;
    int io[3] = { in[0], out[1], out[1] };
    static const char *def[] = { "shell", "-i" };
    int p = argc > 1 ? k_spawn((const char *const *)argv + 1, argc - 1, io) : k_spawn(def, 2, io);
    k_close(in[0]);
    k_close(out[1]); /* the program holds them now: its end is our end of file */
    g_in = in[1];
    g_out = out[0];
    return p;
}

int main(int argc, char **argv) {
    g_win = ui_window("Kestrel Shell", g_w, g_h, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    int fs = ui_font_size(UI_FONT_MONO);
    if (fs > 0) g_lh = fs >> 16, g_cw = fs & 0xFFFF;
    ui_control(g_win, UI_CANVAS, 0, 0, g_w, g_h, "", ID_SCREEN);
    ui_set_value(g_win, ID_SCREEN, 1); /* every key, Tab too */
    g_proc = start(argc, argv);
    if (argc > 1) { /* the command in the title, as Windows does */
        char t[200] = "";
        for (int i = 1; i < argc && strlen(t) < 150; i++) {
            if (i > 1) strcat(t, " ");
            strncat(t, argv[i], sizeof t - strlen(t) - 1);
        }
        ui_set_title(g_win, t);
    }
    if (g_proc < 0) {
        char m[200];
        snprintf(m, sizeof m, "Cannot start %s: %s\n", argc > 1 ? argv[1] : "shell", strerror(-g_proc));
        feed(m, (int)strlen(m));
    }
    int ended = g_proc < 0, closing = 0, more = 0;
    for (;;) {
        paint();
        ui_event2 ev;
        int r = ui_next(&ev, ended ? -1 : more ? 0 : 15);
        if (!ended) { /* what the shell wrote */
            static char buf[8192];
            int n;
            /* at most 128 KB of output per frame: a program that prints
             * without end (for (;;) printf...) keeps the pipe full, and
             * draining it "until empty" would never paint or see Ctrl+C */
            int got = 0;
            while ((n = k_read_nb(g_out, buf, sizeof buf)) > 0) {
                feed(buf, n);
                if ((got += n) >= 128 * 1024) break;
            }
            more = n > 0; /* more is waiting: paint, look at the keys, go on at once */
            if (n == 0) { /* every writer is gone: the program has ended */
                ended = 1;
                int code = k_wait(g_proc);
                g_proc = -1;
                if (closing || argc <= 1) break; /* the shell exited: the window goes */
                /* a command (Start > Run...): its output stays until the window is closed */
                char m[120];
                snprintf(m, sizeof m, "\r\n[%s ended%s - close this window when you are done]\r\n", argv[1],
                         code ? " with an error" : "");
                feed(m, (int)strlen(m));
            }
        }
        if (r == 0 && ++g_blink_ticks >= 35) { /* about 530 ms of 15 ms waits */
            g_blink_ticks = 0;
            g_caret_on = !g_caret_on;
            g_dirty = 1;
        }
        if (r <= 0) continue;
        if (ev.type == UI_EV_CLOSE) {
            if (ended) break;
            closing = 1;
            if (g_in >= 0) { k_close(g_in); g_in = -1; } /* end of input: the shell exits */
            if (k_busy(g_proc) == 1) k_kill(g_proc);
            continue;
        }
        if (ev.type == UI_EV_RESIZE) {
            g_w = ev.x, g_h = ev.y;
            ui_place(g_win, ID_SCREEN, 0, 0, g_w, g_h);
            g_dirty = 1;
            continue;
        }
        if (ev.id != ID_SCREEN) continue;
        if (ev.type == UI_EV_KEY) key(ev.x, ev.y);
        else if (ev.type == UI_EV_CHAR) character(ev.x);
        else if (ev.type == UI_EV_MOUSE_DOWN) {
            ui_set_value(g_win, ID_SCREEN, 1); /* the keyboard */
            if ((ev.extra & 0xFF) == 3) { if (g_sel) copy_selection(); else paste(); } /* right click, as Windows' console */
            else {
                mouse_pos(ev.x, ev.y, &g_sa_line, &g_sa_off);
                g_sb_line = g_sa_line, g_sb_off = g_sa_off;
                g_sel = 0, g_sel_drag = 1;
            }
        } else if (ev.type == UI_EV_MOUSE_MOVE && g_sel_drag && ev.extra) {
            mouse_pos(ev.x, ev.y, &g_sb_line, &g_sb_off);
            g_sel = g_sa_line != g_sb_line || g_sa_off != g_sb_off;
        } else if (ev.type == UI_EV_MOUSE_UP) g_sel_drag = 0;
        else if (ev.type == UI_EV_WHEEL) {
            g_scroll += ev.extra * 3;
            if (g_scroll < 0) g_scroll = 0;
        }
        g_dirty = 1;
    }
    ui_close(g_win);
    return 0;
}
