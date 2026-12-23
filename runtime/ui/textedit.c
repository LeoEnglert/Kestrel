/* Edit control: see textedit.h. Text is one UTF-8 buffer; line starts are
 * recomputed after each change (fine for documents up to a few MB). */
#include "ui/textedit.h"

#include "gfx/theme.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define TAB_STOP 8     /* characters per tab stop (Notepad) */
#define PAD_X 2

struct ui_textedit {
    bool multiline;
    bool password;        /* shows a '*' per character; never copied (KST-165) */
    bool readonly;        /* the user may select and copy, not change (the program may: set_text) */
    gfx_rect rect;
    char *buf;
    usize len, cap;
    usize *lines; /* start offset of each line */
    int nlines, caplines;
    usize caret, anchor;
    int want_x;           /* preferred x for Up/Down (-1 = from caret) */
    int top;              /* first visible line */
    int scroll_x;         /* pixels scrolled horizontally */
    bool modified;
    bool selecting;       /* mouse button held */
    bool dragging_thumb;
    int thumb_grab;
    /* one-level undo: the whole previous text */
    char *undo_buf;
    usize undo_len, undo_caret;
    bool undo_valid;
    bool coalesce;        /* typing run: keep the undo state of its start */
    const gfx_font *font; /* the UI font, or the monospaced one (Notes) */
    int lh;               /* its line height */
    /* code mode (IDE, KST-31): C colours, line numbers, auto-indent */
    bool code;
    u8 *in_comment;       /* per line: it starts inside a block comment */
    int capcomment;
    /* code assistance (KST-234): marks, words, the completion list, the parameter hint */
    u8 gen;               /* counts changes (text_state bits 1..7) */
    struct te_mark { usize a, b; int kind; char *msg; } *marks;
    int nmarks, hover;    /* hover: the mark under the mouse, -1 none */
    char *wblob;
    struct te_word { const char *name, *sig, *doc; int nl, sl, dl; } *words;
    int nwords;
    int *pop, npop, pop_sel, pop_top; /* the list: indexes into words */
    bool pop_on;
    gfx_rect pop_rect;    /* where it was painted (client-relative) */
    int hint;             /* the function whose parameters are shown, -1 none */
    usize hint_pos;       /* its '(' */
};

static void marks_edit(ui_textedit *t, usize a, usize b, usize n);
static void marks_clear(ui_textedit *t);

/* ---- clipboard ---------------------------------------------------------------- */
static char *g_clip;
static usize g_clip_len;

void ui_clipboard_set(const char *s, usize len) {
    char *n = k_xmalloc(len + 1);
    memcpy(n, s, len);
    n[len] = 0;
    free(g_clip);
    g_clip = n;
    g_clip_len = len;
}

const char *ui_clipboard_get(usize *len) {
    if (len) *len = g_clip ? g_clip_len : 0;
    return g_clip ? g_clip : "";
}

/* ---- buffer -------------------------------------------------------------------- */
static void relines(ui_textedit *t) {
    t->nlines = 0;
    usize start = 0;
    for (usize i = 0; i <= t->len; i++) {
        if (i == t->len || t->buf[i] == '\n') {
            if (t->nlines == t->caplines) {
                t->caplines = t->caplines ? t->caplines * 2 : 64;
                t->lines = k_xrealloc(t->lines, (usize)t->caplines * sizeof *t->lines);
            }
            t->lines[t->nlines++] = start;
            start = i + 1;
        }
    }
    if (!t->code) return;
    if (t->capcomment < t->nlines) {
        t->capcomment = t->caplines;
        t->in_comment = k_xrealloc(t->in_comment, (usize)t->capcomment);
    }
    /* block comments are the only C state that spans lines (strings end at
     * the line in practice); one pass over the text */
    bool in = false;
    int l = 0;
    for (usize i = 0; i <= t->len && l < t->nlines; i++) {
        if (i == t->lines[l]) t->in_comment[l++] = in;
        if (i == t->len) break;
        char c = t->buf[i];
        if (in) { if (c == '*' && t->buf[i + 1] == '/') in = false, i++; continue; }
        if (c == '/' && t->buf[i + 1] == '*') { in = true; i++; continue; }
        if (c == '/' && t->buf[i + 1] == '/') { while (i + 1 < t->len && t->buf[i + 1] != '\n') i++; continue; }
        if (c == '"' || c == '\'') {
            while (i + 1 < t->len && t->buf[i + 1] != '\n') {
                i++;
                if (t->buf[i] == '\\') { if (i + 1 < t->len && t->buf[i + 1] != '\n') i++; continue; }
                if (t->buf[i] == c) break;
            }
        }
    }
}

static int line_of(const ui_textedit *t, usize pos) {
    int lo = 0, hi = t->nlines - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (t->lines[mid] <= pos) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

static usize line_end(const ui_textedit *t, int l) {
    return l + 1 < t->nlines ? t->lines[l + 1] - 1 : t->len;
}

void ui_textedit_set_font(ui_textedit *t, gfx_font_style style) {
    t->font = gfx_font_get(style);
    t->lh = gfx_font_height(t->font);
}

ui_textedit *ui_textedit_create(bool multiline) {
    ui_textedit *t = K_NEW(ui_textedit);
    t->multiline = multiline;
    t->cap = 256;
    t->buf = k_xmalloc(t->cap);
    t->buf[0] = 0;
    t->want_x = -1;
    t->hint = t->hover = -1;
    t->font = gfx_font_get(GFX_FONT_REGULAR);
    t->lh = gfx_font_height(t->font);
    relines(t);
    return t;
}

void ui_textedit_destroy(ui_textedit *t) {
    if (!t) return;
    free(t->buf);
    free(t->lines);
    free(t->undo_buf);
    free(t->in_comment);
    marks_clear(t);
    free(t->wblob);
    free(t->words);
    free(t->pop);
    free(t);
}

void ui_textedit_set_rect(ui_textedit *t, gfx_rect r) { t->rect = r; }
gfx_rect ui_textedit_rect(const ui_textedit *t) { return t->rect; }
bool ui_textedit_modified(const ui_textedit *t) { return t->modified; }
void ui_textedit_set_modified(ui_textedit *t, bool m) { t->modified = m; }
usize ui_textedit_caret(const ui_textedit *t) { return t->caret; }
int ui_textedit_line_count(const ui_textedit *t) { return t->nlines; }
bool ui_textedit_has_selection(const ui_textedit *t) { return t->caret != t->anchor; }

const char *ui_textedit_text(const ui_textedit *t, usize *len) {
    if (len) *len = t->len;
    return t->buf;
}

void ui_textedit_selection(const ui_textedit *t, usize *a, usize *b) {
    *a = K_MIN(t->caret, t->anchor);
    *b = K_MAX(t->caret, t->anchor);
}

static void reserve(ui_textedit *t, usize n) {
    if (n + 1 <= t->cap) return;
    while (t->cap < n + 1) t->cap *= 2;
    t->buf = k_xrealloc(t->buf, t->cap);
}

void ui_textedit_set_text(ui_textedit *t, const char *s, usize len) {
    reserve(t, len);
    memcpy(t->buf, s, len);
    t->buf[len] = 0;
    t->len = len;
    if (!t->multiline)
        for (usize i = 0; i < len; i++)
            if (t->buf[i] == '\n' || t->buf[i] == '\r') t->buf[i] = ' ';
    t->caret = t->anchor = 0;
    t->top = t->scroll_x = 0;
    t->want_x = -1;
    t->modified = false;
    t->undo_valid = false;
    marks_clear(t);
    t->pop_on = false;
    t->hint = -1;
    t->gen++;
    relines(t);
}

static void save_undo(ui_textedit *t) {
    if (t->coalesce) return;
    t->undo_buf = k_xrealloc(t->undo_buf, t->len + 1);
    memcpy(t->undo_buf, t->buf, t->len + 1);
    t->undo_len = t->len;
    t->undo_caret = t->caret;
    t->undo_valid = true;
}

bool ui_textedit_undo(ui_textedit *t) {
    if (!t->undo_valid || t->readonly) return false;
    /* undo swaps: a second undo redoes, like Notepad */
    char *cur = k_xmalloc(t->len + 1);
    memcpy(cur, t->buf, t->len + 1);
    usize cur_len = t->len, cur_caret = t->caret;
    reserve(t, t->undo_len);
    memcpy(t->buf, t->undo_buf, t->undo_len + 1);
    t->len = t->undo_len;
    t->caret = t->anchor = K_MIN(t->undo_caret, t->len);
    free(t->undo_buf);
    t->undo_buf = cur;
    t->undo_len = cur_len;
    t->undo_caret = cur_caret;
    t->modified = true;
    t->coalesce = false;
    t->want_x = -1;
    marks_clear(t);
    t->pop_on = false;
    t->hint = -1;
    t->gen++;
    relines(t);
    return true;
}

/* Replace [a, b) with s (no undo bookkeeping). */
static void replace(ui_textedit *t, usize a, usize b, const char *s, usize n) {
    marks_edit(t, a, b, n);
    t->gen++;
    reserve(t, t->len - (b - a) + n);
    memmove(t->buf + a + n, t->buf + b, t->len - b + 1);
    memcpy(t->buf + a, s, n);
    t->len = t->len - (b - a) + n;
    t->caret = t->anchor = a + n;
    t->modified = true;
    t->want_x = -1;
    relines(t);
}

void ui_textedit_insert(ui_textedit *t, const char *s, usize n) {
    if (t->readonly) return;
    usize a, b;
    ui_textedit_selection(t, &a, &b);
    save_undo(t);
    if (t->multiline) {
        /* CRLF and CR become LF */
        char *tmp = k_xmalloc(n + 1);
        usize m = 0;
        for (usize i = 0; i < n; i++) {
            if (s[i] == '\r') {
                tmp[m++] = '\n';
                if (i + 1 < n && s[i + 1] == '\n') i++;
            } else {
                tmp[m++] = s[i];
            }
        }
        replace(t, a, b, tmp, m);
        free(tmp);
    } else {
        char *tmp = k_xmalloc(n + 1);
        usize m = 0;
        for (usize i = 0; i < n && s[i] != '\n' && s[i] != '\r'; i++) tmp[m++] = s[i];
        replace(t, a, b, tmp, m);
        free(tmp);
    }
}

void ui_textedit_select_all(ui_textedit *t) {
    t->anchor = 0;
    t->caret = t->len;
    t->coalesce = false;
}

void ui_textedit_set_password(ui_textedit *t, bool on) { t->password = on; }
void ui_textedit_set_readonly(ui_textedit *t, bool on) { t->readonly = on; }
bool ui_textedit_readonly(const ui_textedit *t) { return t->readonly; }

void ui_textedit_copy(ui_textedit *t) {
    if (t->password) return;
    usize a, b;
    ui_textedit_selection(t, &a, &b);
    if (a < b) ui_clipboard_set(t->buf + a, b - a);
}

void ui_textedit_cut(ui_textedit *t) {
    if (t->readonly) { ui_textedit_copy(t); return; }
    usize a, b;
    ui_textedit_selection(t, &a, &b);
    if (a == b) return;
    ui_textedit_copy(t);
    t->coalesce = false;
    save_undo(t);
    replace(t, a, b, "", 0);
}

void ui_textedit_paste(ui_textedit *t) {
    usize n;
    const char *s = ui_clipboard_get(&n);
    if (!n) return;
    t->coalesce = false;
    ui_textedit_insert(t, s, n);
}

static usize next_char(const ui_textedit *t, usize p) {
    if (p >= t->len) return t->len;
    p++;
    while (p < t->len && ((unsigned char)t->buf[p] & 0xC0) == 0x80) p++;
    return p;
}

static usize prev_char(const ui_textedit *t, usize p) {
    if (p == 0) return 0;
    p--;
    while (p > 0 && ((unsigned char)t->buf[p] & 0xC0) == 0x80) p--;
    return p;
}

void ui_textedit_delete(ui_textedit *t) {
    if (t->readonly) return;
    usize a, b;
    ui_textedit_selection(t, &a, &b);
    if (a == b) b = next_char(t, a);
    if (a == b) return;
    t->coalesce = false;
    save_undo(t);
    replace(t, a, b, "", 0);
}

static void backspace(ui_textedit *t) {
    if (t->readonly) return;
    usize a, b;
    ui_textedit_selection(t, &a, &b);
    if (a == b) a = prev_char(t, b);
    if (a == b) return;
    t->coalesce = false;
    save_undo(t);
    replace(t, a, b, "", 0);
}

void ui_textedit_set_caret(ui_textedit *t, usize pos, bool extend) {
    if (pos > t->len) pos = t->len;
    while (pos > 0 && pos < t->len && ((unsigned char)t->buf[pos] & 0xC0) == 0x80) pos--;
    t->caret = pos;
    if (!extend) t->anchor = pos;
    t->coalesce = false;
}

void ui_textedit_caret_line_col(const ui_textedit *t, int *line, int *col) {
    int l = line_of(t, t->caret);
    int c = 0;
    for (usize p = t->lines[l]; p < t->caret; p = next_char(t, p)) c++;
    *line = l;
    *col = c;
}

/* ---- geometry ----------------------------------------------------------------- */


/* Client-relative rect of the text area (inside the edge, left of the bar). */
static int gutter_w(const ui_textedit *t) { return t->code ? gfx_text_width(t->font, "00000") + 6 : 0; }

static gfx_rect text_rect(const ui_textedit *t) {
    int g = gutter_w(t);
    gfx_rect r = {t->rect.x + 2 + g, t->rect.y + 2, t->rect.w - 4 - g, t->rect.h - 4};
    if (t->multiline) r.w -= THEME_SCROLLBAR_W;
    return r;
}

static gfx_rect bar_rect(const ui_textedit *t) {
    gfx_rect tr = text_rect(t);
    return (gfx_rect){tr.x + tr.w, tr.y, THEME_SCROLLBAR_W, tr.h};
}

static int visible_lines(const ui_textedit *t) {
    int n = (text_rect(t).h - 2) / t->lh;
    return n < 1 ? 1 : n;
}

/* Pixel width of buf[from, to) on one line, starting at column x0 (tabs). */
static usize chars_between(const ui_textedit *t, usize from, usize to) {
    usize n = 0;
    for (usize p = from; p < to; p++) n += ((unsigned char)t->buf[p] & 0xC0) != 0x80;
    return n;
}

static int span_width(const ui_textedit *t, usize from, usize to) {
    const gfx_font *f = t->font;
    if (t->password) return (int)chars_between(t, from, to) * gfx_text_width(f, "*");
    int tab = gfx_text_width(f, "x") * TAB_STOP; /* average character width */
    int x = 0;
    usize seg = from;
    for (usize p = from; p <= to; p++) {
        if (p == to || t->buf[p] == '\t') {
            x += gfx_text_width_n(f, t->buf + seg, p - seg);
            if (p < to) x = (x / tab + 1) * tab;
            seg = p + 1;
        }
    }
    return x;
}

/* Offset on line l nearest to pixel x (text coordinates). */
static usize offset_at_x(const ui_textedit *t, int l, int x) {
    usize s = t->lines[l], e = line_end(t, l);
    usize best = s;
    int prev = 0;
    for (usize p = s; p < e;) {
        usize n = next_char(t, p);
        int w = span_width(t, s, n);
        if (x < (prev + w) / 2) return p;
        prev = w;
        best = n;
        p = n;
    }
    return best;
}

static void scroll_to_caret(ui_textedit *t) {
    int l = line_of(t, t->caret);
    int vis = visible_lines(t);
    if (l < t->top) t->top = l;
    if (l >= t->top + vis) t->top = l - vis + 1;
    int maxtop = K_MAX(0, t->nlines - vis);
    if (t->top > maxtop) t->top = maxtop;
    gfx_rect tr = text_rect(t);
    int cx = span_width(t, t->lines[l], t->caret);
    int w = tr.w - 2 * PAD_X - 2;
    if (cx < t->scroll_x) t->scroll_x = K_MAX(0, cx - w / 4);
    if (cx > t->scroll_x + w) t->scroll_x = cx - w + w / 4;
}

static void move_vertical(ui_textedit *t, int dl, bool extend) {
    int l = line_of(t, t->caret);
    if (t->want_x < 0) t->want_x = span_width(t, t->lines[l], t->caret);
    int nl = K_CLAMP(l + dl, 0, t->nlines - 1);
    int wx = t->want_x;
    usize pos = nl == l && dl < 0 ? t->lines[l] : nl == l && dl > 0 ? line_end(t, l) : offset_at_x(t, nl, wx);
    ui_textedit_set_caret(t, pos, extend);
    t->want_x = wx;
}

/* ---- input ---------------------------------------------------------------------- */
static usize pos_at_point(ui_textedit *t, int x, int y) {
    gfx_rect tr = text_rect(t);
    int l = t->top + (y - tr.y - 1) / t->lh;
    if (y < tr.y) l = t->top - 1;
    l = K_CLAMP(l, 0, t->nlines - 1);
    return offset_at_x(t, l, x - tr.x - PAD_X + t->scroll_x);
}

static bool bar_event(ui_textedit *t, const plat_event *ev) {
    gfx_rect b = bar_rect(t);
    int vis = visible_lines(t);
    int maxtop = K_MAX(0, t->nlines - vis);
    if (ev->type == PLAT_EV_MOUSE_DOWN) {
        if (ev->y < b.y + THEME_SCROLLBAR_W) t->top = K_MAX(0, t->top - 1);
        else if (ev->y >= b.y + b.h - THEME_SCROLLBAR_W) t->top = K_MIN(maxtop, t->top + 1);
        else {
            int track = b.h - 2 * THEME_SCROLLBAR_W;
            int range = K_MAX(t->nlines, 1);
            int thumb = K_MAX(8, track * vis / K_MAX(range, vis));
            int ty = b.y + THEME_SCROLLBAR_W + (maxtop ? (track - thumb) * t->top / maxtop : 0);
            if (ev->y < ty) t->top = K_MAX(0, t->top - vis);
            else if (ev->y >= ty + thumb) t->top = K_MIN(maxtop, t->top + vis);
            else {
                t->dragging_thumb = true;
                t->thumb_grab = ev->y - ty;
            }
        }
        return true;
    }
    return false;
}

static void thumb_drag(ui_textedit *t, int y) {
    gfx_rect b = bar_rect(t);
    int vis = visible_lines(t);
    int maxtop = K_MAX(0, t->nlines - vis);
    int track = b.h - 2 * THEME_SCROLLBAR_W;
    int thumb = K_MAX(8, track * vis / K_MAX(t->nlines, vis));
    int pos = y - t->thumb_grab - (b.y + THEME_SCROLLBAR_W);
    if (track - thumb > 0) t->top = K_CLAMP(pos * maxtop / (track - thumb), 0, maxtop);
}

static bool assist_key(ui_textedit *t, const plat_event *ev, bool ctrl);
static bool assist_text(ui_textedit *t, char c);
static bool assist_mouse(ui_textedit *t, const plat_event *ev);

bool ui_textedit_event(ui_textedit *t, const plat_event *ev) {
    bool shift = ev->mods & PLAT_MOD_SHIFT;
    bool ctrl = (ev->mods & PLAT_MOD_CTRL) && !(ev->mods & PLAT_MOD_ALTGR);
    if (t->code && assist_mouse(t, ev)) return true;
    switch (ev->type) {
    case PLAT_EV_MOUSE_DOWN:
        if (ev->button != PLAT_BTN_LEFT) return false;
        t->pop_on = false;
        if (t->multiline && gfx_rect_contains(bar_rect(t), ev->x, ev->y)) return bar_event(t, ev);
        ui_textedit_set_caret(t, pos_at_point(t, ev->x, ev->y), shift);
        t->want_x = -1;
        t->selecting = true;
        scroll_to_caret(t);
        return true;
    case PLAT_EV_MOUSE_MOVE:
        if (t->dragging_thumb) {
            thumb_drag(t, ev->y);
            return true;
        }
        if (!t->selecting) return t->code; /* code mode: the hover tooltip may change */
        ui_textedit_set_caret(t, pos_at_point(t, ev->x, ev->y), true);
        scroll_to_caret(t);
        return true;
    case PLAT_EV_MOUSE_UP:
        t->selecting = t->dragging_thumb = false;
        return false;
    case PLAT_EV_WHEEL: {
        if (!t->multiline) return false;
        int maxtop = K_MAX(0, t->nlines - visible_lines(t));
        t->top = K_CLAMP(t->top - ev->wheel_dy * 3, 0, maxtop);
        return true;
    }
    case PLAT_EV_TEXT: {
        if (ctrl) return false;
        unsigned char c0 = (unsigned char)ev->text[0];
        if (c0 < 0x20 || c0 == 0x7f) return false; /* control characters come as keys */
        ui_textedit_insert(t, ev->text, strlen(ev->text));
        t->coalesce = true; /* a typing run is undone at once */
        if (t->code) assist_text(t, ev->text[1] ? 0 : ev->text[0]);
        scroll_to_caret(t);
        return true;
    }
    case PLAT_EV_KEY_DOWN:
        break;
    default:
        return false;
    }
    u32 k = ev->keysym;
    if (t->code && assist_key(t, ev, ctrl)) {
        scroll_to_caret(t);
        return true;
    }
    if (ctrl && !shift) {
        switch (k) {
        case 'a': ui_textedit_select_all(t); return true;
        case 'c': ui_textedit_copy(t); return true;
        case 'x': ui_textedit_cut(t); scroll_to_caret(t); return true;
        case 'v': ui_textedit_paste(t); scroll_to_caret(t); return true;
        case 'z': ui_textedit_undo(t); scroll_to_caret(t); return true;
        default: break;
        }
    }
    int line = line_of(t, t->caret);
    switch (k) {
    case KSYM_LEFT: case KSYM_KP_LEFT: {
        usize a, b;
        ui_textedit_selection(t, &a, &b);
        ui_textedit_set_caret(t, (a != b && !shift) ? a : prev_char(t, t->caret), shift);
        t->want_x = -1;
        break;
    }
    case KSYM_RIGHT: case KSYM_KP_RIGHT: {
        usize a, b;
        ui_textedit_selection(t, &a, &b);
        ui_textedit_set_caret(t, (a != b && !shift) ? b : next_char(t, t->caret), shift);
        t->want_x = -1;
        break;
    }
    case KSYM_UP: case KSYM_KP_UP: move_vertical(t, -1, shift); break;
    case KSYM_DOWN: case KSYM_KP_DOWN: move_vertical(t, 1, shift); break;
    case KSYM_PAGE_UP: case KSYM_KP_PAGE_UP: move_vertical(t, -visible_lines(t), shift); break;
    case KSYM_PAGE_DOWN: case KSYM_KP_PAGE_DOWN: move_vertical(t, visible_lines(t), shift); break;
    case KSYM_HOME: case KSYM_KP_HOME:
        ui_textedit_set_caret(t, ctrl ? 0 : t->lines[line], shift);
        t->want_x = -1;
        break;
    case KSYM_END: case KSYM_KP_END:
        ui_textedit_set_caret(t, ctrl ? t->len : line_end(t, line), shift);
        t->want_x = -1;
        break;
    case KSYM_BACKSPACE:
        backspace(t);
        if (t->pop_on) assist_text(t, 'a'); /* the list follows the shorter word */
        break;
    case KSYM_DELETE: case KSYM_KP_DELETE:
        if (shift) ui_textedit_cut(t);
        else ui_textedit_delete(t);
        break;
    case KSYM_INSERT: case KSYM_KP_INSERT:
        if (shift) ui_textedit_paste(t);
        else if (ctrl) ui_textedit_copy(t);
        else return false;
        break;
    case KSYM_RETURN: case KSYM_KP_ENTER:
        if (!t->multiline) return false; /* dialogs use Enter for the default button */
        t->coalesce = false;
        if (t->code) { /* keep the indentation; one level more after { */
            usize ls = t->lines[line_of(t, t->caret)], e = ls;
            while (e < t->caret && (t->buf[e] == ' ' || t->buf[e] == '\t')) e++;
            char ind[260] = "\n";
            usize n = K_MIN(e - ls, sizeof ind - 6);
            memcpy(ind + 1, t->buf + ls, n);
            usize q = t->caret;
            while (q > ls && t->buf[q - 1] == ' ') q--;
            bool open = q > ls && t->buf[q - 1] == '{';
            if (open) memcpy(ind + 1 + n, "    ", 4), n += 4;
            usize r = t->caret;
            while (r < t->len && t->buf[r] == ' ') r++;
            if (open && r < t->len && t->buf[r] == '}' && !ui_textedit_has_selection(t)) {
                /* {|} -> {, the caret indented on its own line, } below at the outer indentation */
                char both[530];
                usize outer = n - 4;
                memcpy(both, ind, n + 1);
                both[n + 1] = '\n';
                memcpy(both + n + 2, ind + 1, outer);
                t->anchor = r; /* the spaces before } go */
                ui_textedit_insert(t, both, n + 2 + outer);
                t->caret = t->anchor = t->caret - outer - 1;
            } else ui_textedit_insert(t, ind, n + 1);
        } else ui_textedit_insert(t, "\n", 1);
        break;
    case KSYM_TAB:
        if (!t->multiline || ctrl) return false;
        if (t->code) { /* to the next multiple of 4 columns */
            usize ls = t->lines[line_of(t, t->caret)];
            int col = (int)(t->caret - ls);
            ui_textedit_insert(t, "    ", (usize)(4 - col % 4));
        } else ui_textedit_insert(t, "\t", 1);
        break;
    default:
        return false;
    }
    scroll_to_caret(t);
    return true;
}

/* ---- code mode ----------------------------------------------------------------------- */
#define C_KEYWORD GFX_RGB(0, 0, 192)
#define C_COMMENT GFX_RGB(0, 128, 0)
#define C_STRING GFX_RGB(163, 21, 21)
#define C_NUMBER GFX_RGB(128, 64, 0)
#define C_PREPROC GFX_RGB(128, 0, 160)

static bool is_keyword(const char *s, usize n) {
    static const char *const K[] = {
        "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum",
        "extern", "float", "for", "goto", "if", "inline", "int", "long", "register", "restrict", "return",
        "short", "signed", "sizeof", "static", "struct", "switch", "typedef", "union", "unsigned", "void",
        "volatile", "while", "bool", "true", "false", "NULL", "_Bool", "size_t", "uint8_t", "uint16_t",
        "uint32_t", "uint64_t", "int8_t", "int16_t", "int32_t", "int64_t",
    };
    for (usize i = 0; i < K_ARRAY_LEN(K); i++)
        if (strlen(K[i]) == n && !memcmp(K[i], s, n)) return true;
    return false;
}

static bool ident_char(char c) { return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

/* colour of each byte of line l, written to col[0 .. e - s) */
static void c_colours(const ui_textedit *t, int l, usize s, usize e, gfx_color *col) {
    const char *b = t->buf;
    bool in = t->in_comment[l];
    usize i = s;
    usize first = s;
    while (first < e && (b[first] == ' ' || b[first] == '\t')) first++;
    bool pre = first < e && b[first] == '#';
    while (i < e) {
        usize st = i;
        gfx_color c = pre ? C_PREPROC : THEME_TEXT;
        if (in) {
            while (i < e && !(b[i] == '*' && i + 1 < e && b[i + 1] == '/')) i++;
            if (i < e) i += 2, in = false;
            c = C_COMMENT;
        } else if (b[i] == '/' && i + 1 < e && b[i + 1] == '*') {
            in = true;
            i += 2;
            while (i < e && !(b[i] == '*' && i + 1 < e && b[i + 1] == '/')) i++;
            if (i < e) i += 2, in = false;
            c = C_COMMENT;
        } else if (b[i] == '/' && i + 1 < e && b[i + 1] == '/') {
            i = e;
            c = C_COMMENT;
        } else if (b[i] == '"' || b[i] == '\'' || (pre && b[i] == '<' && st > first && !memcmp(b + first, "#include", K_MIN(8, e - first)))) {
            char q = b[i] == '<' ? '>' : b[i];
            i++;
            while (i < e && b[i] != q) i += b[i] == '\\' && i + 1 < e ? 2 : 1;
            if (i < e) i++;
            c = C_STRING;
        } else if (b[i] >= '0' && b[i] <= '9' && (i == s || !ident_char(b[i - 1]))) {
            while (i < e && (ident_char(b[i]) || b[i] == '.')) i++;
            c = C_NUMBER;
        } else if (ident_char(b[i])) {
            while (i < e && ident_char(b[i])) i++;
            if (!pre && is_keyword(b + st, i - st)) c = C_KEYWORD;
        } else i++;
        for (usize k = st; k < i; k++) col[k - s] = c;
    }
}

static void draw_code_line(ui_textedit *t, gfx_fb *fb, int x0, int y, int l, usize s, usize e) {
    gfx_color stack[512], *col = e - s <= 512 ? stack : k_xmalloc((e - s) * sizeof *col);
    c_colours(t, l, s, e, col);
    const gfx_font *f = t->font;
    int tab = gfx_text_width(f, "x") * TAB_STOP;
    int x = 0;
    usize seg = s;
    for (usize p = s; p <= e; p++) { /* runs of one colour, tabs expanded */
        if (p == e || t->buf[p] == '\t' || col[p - s] != col[seg - s]) {
            if (p > seg) {
                gfx_draw_text_n(fb, f, x0 + x, y, t->buf + seg, p - seg, col[seg - s]);
                x += gfx_text_width_n(f, t->buf + seg, p - seg);
            }
            if (p < e && t->buf[p] == '\t') { x = (x / tab + 1) * tab; seg = p + 1; }
            else seg = p;
        }
    }
    if (col != stack) free(col);
}

void ui_textedit_set_code(ui_textedit *t, bool on) {
    t->code = on;
    relines(t);
}

void ui_textedit_goto_line(ui_textedit *t, int line) {
    int l = K_CLAMP(line - 1, 0, t->nlines - 1);
    usize p = t->lines[l], e = line_end(t, l);
    while (p < e && (t->buf[p] == ' ' || t->buf[p] == '\t')) p++; /* at the first character */
    ui_textedit_set_caret(t, p, false);
    int vis = visible_lines(t);
    t->top = K_CLAMP(l - vis / 3, 0, K_MAX(0, t->nlines - vis));
    t->want_x = -1;
}

/* ---- code assistance (KST-234) -------------------------------------------------------
 * The program (the IDE) gives the control its error marks and the words it
 * knows (with signature and documentation); the control does the rest while
 * the user types, without asking the program: the completion list, the
 * parameter hint, red underlines that follow edits, the hover tooltip. */
#define POP_ROWS 9
#define POP_MAX 400
#define TIP_W 420
#define C_ERROR GFX_RGB(230, 0, 0)
#define C_WARNING GFX_RGB(0, 150, 0)

static void marks_clear(ui_textedit *t) {
    for (int i = 0; i < t->nmarks; i++) free(t->marks[i].msg);
    free(t->marks);
    t->marks = NULL;
    t->nmarks = 0;
    t->hover = -1;
}

/* [a, b) became n bytes: marks after it move, marks around it stretch */
static void marks_edit(ui_textedit *t, usize a, usize b, usize n) {
    for (int i = 0; i < t->nmarks; i++) {
        struct te_mark *m = &t->marks[i];
        if (m->b < a || (m->b == a && m->a < a)) continue;
        if (m->a >= b) { m->a = m->a - (b - a) + n; m->b = m->b - (b - a) + n; continue; }
        m->a = K_MIN(m->a, a);
        m->b = m->b >= b ? m->b - (b - a) + n : a + n;
    }
}

/* "LINE COL LEN KIND MESSAGE\n": line and column 1-based (column in bytes),
 * KIND 0 error, 1 warning */
void ui_textedit_set_marks(ui_textedit *t, const char *spec) {
    marks_clear(t);
    int cap = 0;
    for (const char *p = spec; *p;) {
        const char *nl = strchr(p, '\n');
        usize n = nl ? (usize)(nl - p) : strlen(p);
        int line, col, len, kind, off = 0;
        if (sscanf(p, "%d %d %d %d %n", &line, &col, &len, &kind, &off) == 4 && off && line >= 1 && line <= t->nlines) {
            usize ls = t->lines[line - 1], le = line_end(t, line - 1);
            usize a = K_MIN(ls + (usize)K_MAX(col - 1, 0), le), b = K_MIN(a + (usize)K_MAX(len, 1), le);
            if (t->nmarks == cap) t->marks = k_xrealloc(t->marks, (usize)(cap = cap ? cap * 2 : 8) * sizeof *t->marks);
            struct te_mark *m = &t->marks[t->nmarks++];
            m->a = a, m->b = b, m->kind = kind;
            usize ml = n > (usize)off ? n - (usize)off : 0;
            m->msg = k_xmalloc(ml + 1);
            memcpy(m->msg, p + off, ml);
            m->msg[ml] = 0;
        }
        p += n + (nl != NULL);
    }
}

/* "NAME\tSIGNATURE\tDOCUMENTATION\n", sorted by name */
static int word_find(const ui_textedit *t, const char *s, usize n);
static void pop_update(ui_textedit *t, bool force);

void ui_textedit_set_words(ui_textedit *t, const char *spec) {
    char hint_name[128] = ""; /* the hint and the list stay (the program sends new words while the user types) */
    if (t->hint >= 0) snprintf(hint_name, sizeof hint_name, "%.*s", t->words[t->hint].nl, t->words[t->hint].name);
    bool was_on = t->pop_on;
    free(t->wblob);
    free(t->words);
    usize n = strlen(spec);
    t->wblob = k_xmalloc(n + 1);
    memcpy(t->wblob, spec, n + 1);
    t->words = NULL;
    t->nwords = 0;
    int cap = 0;
    for (char *p = t->wblob; *p;) {
        char *nl = strchr(p, '\n'), *end = nl ? nl : p + strlen(p);
        char *t1 = memchr(p, '\t', (usize)(end - p)), *t2 = t1 ? memchr(t1 + 1, '\t', (usize)(end - t1 - 1)) : NULL;
        if (end > p) {
            if (t->nwords == cap) t->words = k_xrealloc(t->words, (usize)(cap = cap ? cap * 2 : 256) * sizeof *t->words);
            struct te_word *w = &t->words[t->nwords++];
            w->name = p, w->nl = (int)((t1 ? t1 : end) - p);
            w->sig = t1 ? t1 + 1 : end, w->sl = t1 ? (int)((t2 ? t2 : end) - t1 - 1) : 0;
            w->doc = t2 ? t2 + 1 : end, w->dl = t2 ? (int)(end - t2 - 1) : 0;
        }
        if (!nl) break;
        p = nl + 1;
    }
    t->hint = hint_name[0] ? word_find(t, hint_name, strlen(hint_name)) : -1;
    t->pop_on = false;
    if (was_on) pop_update(t, true);
}

int ui_textedit_generation(const ui_textedit *t) { return t->gen; }

static usize word_start(const ui_textedit *t, usize p) {
    while (p > 0 && ident_char(t->buf[p - 1])) p--;
    return p;
}

/* the caret is in code, not in a comment or a string */
static bool caret_in_code(const ui_textedit *t) {
    int l = line_of(t, t->caret);
    usize s = t->lines[l], e = line_end(t, l);
    if (t->caret == s) return !(t->in_comment && t->in_comment[l]);
    gfx_color stack[512], *col = e - s <= 512 ? stack : k_xmalloc((e - s) * sizeof *col);
    c_colours(t, l, s, e, col);
    gfx_color c = col[t->caret - 1 - s];
    if (col != stack) free(col);
    return c != C_COMMENT && c != C_STRING;
}

static int word_find(const ui_textedit *t, const char *s, usize n) {
    for (int i = 0; i < t->nwords; i++)
        if ((usize)t->words[i].nl == n && !memcmp(t->words[i].name, s, n)) return i;
    return -1;
}

/* the name as shown and inserted: a struct member "TYPE.member" is "member" */
static const char *wname(const struct te_word *w, int *len) {
    const char *dot = memchr(w->name, '.', (usize)w->nl);
    if (!dot) { *len = w->nl; return w->name; }
    *len = (int)(w->name + w->nl - dot - 1);
    return dot + 1;
}

static bool is_function(const struct te_word *w) { /* its declaration has the name, then '(' */
    int nl;
    const char *name = wname(w, &nl);
    for (int i = 0; i + nl < w->sl; i++)
        if (!memcmp(w->sig + i, name, (usize)nl) && w->sig[i + nl] == '(' && (i == 0 || !ident_char(w->sig[i - 1])))
            return true;
    return false;
}

/* ---- member completion: the type of the expression before '.' or '->' ---- */
static bool skip_type_word(const char *s, usize n) {
    static const char *const kw[] = { "return", "sizeof", "case", "goto", "else", "do", "struct", "union", "enum", "typedef", NULL };
    for (int i = 0; kw[i]; i++)
        if (strlen(kw[i]) == n && !memcmp(kw[i], s, n)) return true;
    return false;
}

/* in a declaration s[0, sn): the type name of NAME (the identifier before it; * and & skipped) */
static bool decl_type(const char *s, usize sn, const char *name, usize nl, char *out, usize cap) {
    for (usize i = 0; i + nl <= sn; i++) {
        if (memcmp(s + i, name, nl) || (i && ident_char(s[i - 1])) || (i + nl < sn && ident_char(s[i + nl]))) continue;
        usize p = i;
        while (p > 0 && (s[p - 1] == ' ' || s[p - 1] == '*' || s[p - 1] == '&' || s[p - 1] == '\t')) p--;
        usize e = p;
        while (p > 0 && ident_char(s[p - 1])) p--;
        if (e > p && e - p < cap && !(s[p] >= '0' && s[p] <= '9')) {
            if (e - p == 5 && !memcmp(s + p, "const", 5)) continue;
            memcpy(out, s + p, e - p);
            out[e - p] = 0;
            return true;
        }
    }
    return false;
}

static bool has_members(const ui_textedit *t, const char *T) {
    usize n = strlen(T);
    for (int i = 0; i < t->nwords; i++)
        if ((usize)t->words[i].nl > n + 1 && t->words[i].name[n] == '.' && !memcmp(t->words[i].name, T, n)) return true;
    return false;
}

/* T: a type with members, following typedefs (typedef struct foo *foo_p) */
static bool type_resolve(const ui_textedit *t, char *T, usize cap) {
    for (int k = 0; k < 6; k++) {
        if (has_members(t, T)) return true;
        int w = word_find(t, T, strlen(T));
        if (w < 0 || t->words[w].sl < 8 || memcmp(t->words[w].sig, "typedef ", 8)) return false;
        char nt[96];
        if (!decl_type(t->words[w].sig, (usize)t->words[w].sl, T, strlen(T), nt, sizeof nt) || !strcmp(nt, T)) return false;
        snprintf(T, cap, "%s", nt);
    }
    return false;
}

static usize back_space(const ui_textedit *t, usize p) {
    while (p > 0 && (t->buf[p - 1] == ' ' || t->buf[p - 1] == '\t' || t->buf[p - 1] == '\n')) p--;
    return p;
}

/* the declared type of variable s[0, n) used at `before`: its nearest declaration above */
static bool var_type(const ui_textedit *t, const char *s, usize n, usize before, char *T, usize cap) {
    for (usize p = before; p-- > 0;) {
        if (t->buf[p] != s[0] || p + n > t->len || memcmp(t->buf + p, s, n)) continue;
        if ((p && ident_char(t->buf[p - 1])) || (p + n < t->len && ident_char(t->buf[p + n]))) continue;
        usize a = p + n;
        while (a < t->len && (t->buf[a] == ' ' || t->buf[a] == '\t')) a++;
        if (a >= t->len || !strchr(";,=)[", t->buf[a])) continue;
        usize q = p;
        while (q > 0 && (t->buf[q - 1] == ' ' || t->buf[q - 1] == '\t' || t->buf[q - 1] == '*' || t->buf[q - 1] == '&')) q--;
        if (q > 0 && ident_char(t->buf[q - 1])) {
            usize e = q;
            while (q > 0 && ident_char(t->buf[q - 1])) q--;
            if (skip_type_word(t->buf + q, e - q) || e - q >= cap || (t->buf[q] >= '0' && t->buf[q] <= '9')) continue;
            memcpy(T, t->buf + q, e - q);
            T[e - q] = 0;
            return true;
        }
        if (q > 0 && t->buf[q - 1] == ',') { /* int a, b: the type before the first name of the list */
            usize st = q - 1;
            int depth = 0;
            while (st > 0) {
                char c = t->buf[st - 1];
                if (c == ')' || c == ']') depth++;
                else if ((c == '(' || c == '[') && depth) depth--;
                else if (!depth && strchr(";{}(", c)) break;
                st--;
            }
            char prev[96] = "";
            for (usize i = st; i < q;) {
                if (!ident_char(t->buf[i])) { i++; continue; }
                usize b = i;
                while (i < q && ident_char(t->buf[i])) i++;
                usize j = i;
                while (j < q && (t->buf[j] == ' ' || t->buf[j] == '\t')) j++;
                if (j < q && strchr(",=[;", t->buf[j]) && prev[0]) { snprintf(T, cap, "%s", prev); return true; }
                if (i - b < sizeof prev && !(t->buf[b] >= '0' && t->buf[b] <= '9')) memcpy(prev, t->buf + b, i - b), prev[i - b] = 0;
            }
        }
    }
    return false;
}

/* the struct type of the expression that ends at `end` (where its '.' or '->' starts) */
static bool expr_type(const ui_textedit *t, usize end, char *T, usize cap, int depth) {
    usize p = back_space(t, end);
    while (p > 0 && t->buf[p - 1] == ']') { /* a[i].x */
        int d = 0;
        while (p > 0) {
            char c = t->buf[--p];
            if (c == ']') d++;
            else if (c == '[' && --d == 0) break;
        }
        p = back_space(t, p);
    }
    usize ie = p;
    while (p > 0 && ident_char(t->buf[p - 1])) p--;
    usize is = p;
    if (is == ie || (t->buf[is] >= '0' && t->buf[is] <= '9')) return false;
    usize q = back_space(t, is);
    bool dot = q > 0 && t->buf[q - 1] == '.', arrow = q > 1 && t->buf[q - 2] == '-' && t->buf[q - 1] == '>';
    if (dot || arrow) { /* a.b.c: the type of member b of a's type */
        if (depth > 6 || !expr_type(t, q - (dot ? 1 : 2), T, cap, depth + 1)) return false;
        char m[200];
        int n = snprintf(m, sizeof m, "%s.%.*s", T, (int)(ie - is), t->buf + is);
        int w = n > 0 && n < (int)sizeof m ? word_find(t, m, (usize)n) : -1;
        if (w < 0 || !decl_type(t->words[w].sig, (usize)t->words[w].sl, t->buf + is, ie - is, T, cap)) return false;
        return type_resolve(t, T, cap);
    }
    if (var_type(t, t->buf + is, ie - is, is, T, cap)) return type_resolve(t, T, cap);
    int w = word_find(t, t->buf + is, ie - is); /* a global of a header */
    return w >= 0 && decl_type(t->words[w].sig, (usize)t->words[w].sl, t->buf + is, ie - is, T, cap) && type_resolve(t, T, cap);
}

/* the caret's word follows '.' or '->': *member set (T its struct type, "" if not known) */
static bool member_context(const ui_textedit *t, usize ws, char *T, usize cap) {
    T[0] = 0;
    usize op;
    if (ws > 0 && t->buf[ws - 1] == '.') op = ws - 1;
    else if (ws > 1 && t->buf[ws - 2] == '-' && t->buf[ws - 1] == '>') op = ws - 2;
    else return false;
    if (op > 0 && t->buf[op - 1] >= '0' && t->buf[op - 1] <= '9' && t->buf[ws - 1] == '.') { /* 3.14 */
        usize b = op;
        while (b > 0 && ident_char(t->buf[b - 1])) b--;
        if (t->buf[b] >= '0' && t->buf[b] <= '9') return false;
    }
    if (!expr_type(t, op, T, cap, 0)) T[0] = 0;
    return true;
}

/* a name of the file only (no documentation): offered only if it is written
 * somewhere else than where the caret is (not the word being typed) */
static bool occurs_elsewhere(const ui_textedit *t, const char *s, usize n, usize ws) {
    for (usize p = 0; p + n <= t->len; p++) {
        if (t->buf[p] != s[0] || memcmp(t->buf + p, s, n)) continue;
        if ((p && ident_char(t->buf[p - 1])) || (p + n < t->len && ident_char(t->buf[p + n])) || p == ws) continue;
        return true;
    }
    return false;
}

/* the list for the word before the caret (force: Ctrl+Space, also short words) */
static void pop_update(ui_textedit *t, bool force) {
    usize ws = word_start(t, t->caret), n = t->caret - ws;
    t->pop_on = false;
    if ((n && t->buf[ws] >= '0' && t->buf[ws] <= '9') || !caret_in_code(t)) return;
    char T[96];
    bool member = member_context(t, ws, T, sizeof T);
    if (member && !T[0]) return; /* after '.' or '->' of an unknown type: nothing (not every name) */
    if (!member && !force && n < 2) return;
    usize tl = strlen(T);
    if (!t->pop) t->pop = k_xmalloc(POP_MAX * sizeof *t->pop);
    t->npop = 0;
    for (int pass = 0; pass < 2; pass++) /* the same case first */
        for (int i = 0; i < t->nwords && t->npop < POP_MAX; i++) {
            const struct te_word *w = &t->words[i];
            if (member ? ((usize)w->nl <= tl || w->name[tl] != '.' || memcmp(w->name, T, tl)) : memchr(w->name, '.', (usize)w->nl) != NULL)
                continue;
            int nl;
            const char *name = wname(w, &nl);
            if ((usize)nl < n) continue;
            bool same = !memcmp(name, t->buf + ws, n);
            if (pass == 0 ? !same : same || strncasecmp(name, t->buf + ws, n)) continue;
            if (!member && !w->dl && n && !occurs_elsewhere(t, name, (usize)nl, ws)) continue;
            t->pop[t->npop++] = i;
        }
    if (t->npop == 1) {
        int nl;
        const char *name = wname(&t->words[t->pop[0]], &nl);
        if ((usize)nl == n && !memcmp(name, t->buf + ws, n)) return; /* already written in full */
    }
    t->pop_on = t->npop > 0;
    t->pop_sel = t->pop_top = 0;
}

static void pop_accept(ui_textedit *t) {
    const struct te_word *w = &t->words[t->pop[t->pop_sel]];
    usize ws = word_start(t, t->caret), we = t->caret;
    while (we < t->len && ident_char(t->buf[we])) we++;
    t->pop_on = false;
    t->coalesce = false;
    t->anchor = ws, t->caret = we;
    int nl;
    const char *name = wname(w, &nl);
    ui_textedit_insert(t, name, (usize)nl);
    if (is_function(w)) {
        if (t->caret >= t->len || t->buf[t->caret] != '(') ui_textedit_insert(t, "(", 1);
        else t->caret = t->anchor = t->caret + 1;
        t->hint = t->pop[t->pop_sel];
        t->hint_pos = t->caret - 1;
    }
}

/* which parameter the caret is in (0-based), -1: the hint no longer applies */
static int hint_param(const ui_textedit *t) {
    if (t->hint < 0 || t->caret <= t->hint_pos || t->hint_pos >= t->len || t->buf[t->hint_pos] != '(') return -1;
    if (line_of(t, t->caret) != line_of(t, t->hint_pos)) return -1;
    int depth = 0, param = 0;
    char q = 0;
    for (usize p = t->hint_pos + 1; p < t->caret; p++) {
        char c = t->buf[p];
        if (q) { if (c == '\\') p++; else if (c == q) q = 0; continue; }
        if (c == '"' || c == '\'') q = c;
        else if (c == '(' || c == '[' || c == '{') depth++;
        else if (c == ')' || c == ']' || c == '}') { if (--depth < 0) return -1; }
        else if (c == ',' && depth == 0) param++;
    }
    return param;
}

static bool assist_text(ui_textedit *t, char c) {
    if (ident_char(c) || c == '.' || (c == '>' && t->caret > 1 && t->buf[t->caret - 2] == '-')) {
        pop_update(t, false);
        return true;
    }
    t->pop_on = false;
    if (c == '(') { /* a known function: its parameters */
        usize p = t->caret - 1, ws = word_start(t, p);
        int w = p > ws ? word_find(t, t->buf + ws, p - ws) : -1;
        if (w >= 0 && is_function(&t->words[w])) t->hint = w, t->hint_pos = p;
    }
    if (hint_param(t) < 0) t->hint = -1;
    return true;
}

static bool assist_key(ui_textedit *t, const plat_event *ev, bool ctrl) {
    u32 k = ev->keysym;
    if (ctrl && k == ' ') { pop_update(t, true); return true; }
    if (t->pop_on) {
        int last = t->npop - 1;
        switch (k) {
        case KSYM_UP: case KSYM_KP_UP: t->pop_sel = K_MAX(t->pop_sel - 1, 0); break;
        case KSYM_DOWN: case KSYM_KP_DOWN: t->pop_sel = K_MIN(t->pop_sel + 1, last); break;
        case KSYM_PAGE_UP: case KSYM_KP_PAGE_UP: t->pop_sel = K_MAX(t->pop_sel - POP_ROWS, 0); break;
        case KSYM_PAGE_DOWN: case KSYM_KP_PAGE_DOWN: t->pop_sel = K_MIN(t->pop_sel + POP_ROWS, last); break;
        case KSYM_RETURN: case KSYM_KP_ENTER: case KSYM_TAB: pop_accept(t); return true;
        case KSYM_ESCAPE: t->pop_on = false; return true;
        case KSYM_BACKSPACE: return false;
        default: t->pop_on = false; return false;
        }
        if (t->pop_sel < t->pop_top) t->pop_top = t->pop_sel;
        if (t->pop_sel >= t->pop_top + POP_ROWS) t->pop_top = t->pop_sel - POP_ROWS + 1;
        return true;
    }
    if (k == KSYM_ESCAPE && t->hint >= 0) { t->hint = -1; return true; }
    return false;
}

static bool assist_mouse(ui_textedit *t, const plat_event *ev) {
    if (ev->type == PLAT_EV_MOUSE_MOVE && !t->selecting && !t->dragging_thumb) { /* the mark under the mouse */
        int was = t->hover;
        t->hover = -1;
        gfx_rect tr = text_rect(t);
        if (gfx_rect_contains(tr, ev->x, ev->y) && t->nmarks) {
            usize p = pos_at_point(t, ev->x, ev->y);
            for (int i = 0; i < t->nmarks; i++)
                if (p >= t->marks[i].a && p <= t->marks[i].b && line_of(t, p) == line_of(t, t->marks[i].a)) { t->hover = i; break; }
        }
        return t->hover != was;
    }
    if (ev->type == PLAT_EV_WHEEL && t->pop_on && gfx_rect_contains(t->pop_rect, ev->x, ev->y)) {
        t->pop_top = K_CLAMP(t->pop_top - ev->wheel_dy * 3, 0, K_MAX(0, t->npop - POP_ROWS));
        return true;
    }
    if (ev->type == PLAT_EV_MOUSE_DOWN && ev->button == PLAT_BTN_LEFT && t->pop_on && gfx_rect_contains(t->pop_rect, ev->x, ev->y)) {
        int row = (ev->y - t->pop_rect.y - 1) / t->lh;
        if (t->pop_top + row < t->npop) {
            t->pop_sel = t->pop_top + row;
            pop_accept(t);
        }
        return true;
    }
    return false;
}

/* text wrapped into width w from (x, y); returns the lines used (draw: false only counts) */
static int wrap_text(gfx_fb *fb, const gfx_font *f, int x, int y, int w, const char *s, int n, gfx_color c, int max, bool draw) {
    int lines = 0, lh = gfx_font_height(f);
    while (n > 0 && lines < max) {
        while (n > 0 && *s == ' ') s++, n--;
        int fit = 0, brk = 0;
        while (fit < n && s[fit] != '\n' && gfx_text_width_n(f, s, (usize)fit + 1) <= w) { fit++; if (s[fit - 1] == ' ') brk = fit; }
        if (fit < n && s[fit] != '\n' && brk) fit = brk;
        if (!fit) fit = n && s[0] == '\n' ? 0 : 1;
        if (lines == max - 1 && fit < n && s[fit] != '\n') {
            if (draw) { gfx_draw_text_n(fb, f, x, y + lines * lh, s, (usize)K_MAX(fit - 3, 0), c); gfx_draw_text(fb, f, x + gfx_text_width_n(f, s, (usize)K_MAX(fit - 3, 0)), y + lines * lh, "...", c); }
            return lines + 1;
        }
        if (draw) gfx_draw_text_n(fb, f, x, y + lines * lh, s, (usize)fit, c);
        s += fit, n -= fit;
        if (n > 0 && *s == '\n') s++, n--;
        lines++;
    }
    return lines;
}

/* a tooltip box: signature (bold; one parameter highlighted), documentation */
static gfx_rect tip_box(const ui_textedit *t, const struct te_word *w, int param, bool draw, gfx_fb *fb, int x, int y) {
    const gfx_font *bold = gfx_font_get(GFX_FONT_BOLD), *reg = gfx_font_get(GFX_FONT_REGULAR);
    int lh = gfx_font_height(reg), iw = TIP_W - 8;
    int ns = w->sl ? wrap_text(fb, bold, 0, 0, iw, w->sig, w->sl, 0, 3, false) : 0;
    int nd = w->dl ? wrap_text(fb, reg, 0, 0, iw, w->doc, w->dl, 0, 8, false) : 0;
    int sw = ns == 1 ? gfx_text_width_n(bold, w->sig, (usize)w->sl) : iw, dw = nd == 1 ? gfx_text_width_n(reg, w->doc, (usize)w->dl) : nd ? iw : 0;
    gfx_rect r = {x, y, K_MAX(sw, dw) + 8, (ns + nd) * lh + 6 + (ns && nd ? 3 : 0)};
    if (!draw) return r;
    gfx_fill_rect(fb, r, THEME_INFO_BK);
    gfx_rect_outline(fb, r, GFX_RGB(0, 0, 0));
    if (ns) {
        wrap_text(fb, bold, x + 4, y + 3, iw, w->sig, w->sl, GFX_RGB(0, 0, 0), 3, true);
        if (param >= 0 && ns == 1) { /* the parameter being typed, in blue */
            const char *open = memchr(w->sig, '(', (usize)w->sl), *end = w->sig + w->sl;
            if (open) {
                const char *a = open + 1;
                int depth = 0, i = 0;
                for (const char *q = a; q < end; q++) {
                    if (*q == '(') depth++;
                    else if ((*q == ',' && !depth) || (*q == ')' && !depth--)) {
                        if (i++ == param) {
                            while (a < q && *a == ' ') a++;
                            int ax = gfx_text_width_n(bold, w->sig, (usize)(a - w->sig));
                            gfx_fill_rect(fb, (gfx_rect){x + 4 + ax, y + 3, gfx_text_width_n(bold, a, (usize)(q - a)), lh}, THEME_INFO_BK);
                            gfx_draw_text_n(fb, bold, x + 4 + ax, y + 3, a, (usize)(q - a), GFX_RGB(0, 0, 220));
                            break;
                        }
                        a = q + 1;
                        if (*q == ')') break;
                    }
                }
            }
        }
    }
    if (nd) wrap_text(fb, reg, x + 4, y + 3 + ns * lh + (ns ? 3 : 0), iw, w->doc, w->dl, GFX_RGB(0, 0, 0), 8, true);
    return r;
}

static void squiggle(gfx_fb *fb, int x, int y, int w, gfx_color c) {
    for (int i = 0; i < w; i++) gfx_put_pixel(fb, x + i, y + ((i >> 1) & 1), c);
}

/* in the line loop: the marks of line l */
static void paint_marks(ui_textedit *t, gfx_fb *fb, int x0, int y, int l, usize s, usize e) {
    for (int i = 0; i < t->nmarks; i++) {
        const struct te_mark *m = &t->marks[i];
        if (m->b < s || m->a > e || (m->a == e && m->b == e && line_of(t, m->a) != l)) continue;
        usize a = K_MAX(m->a, s), b = K_MIN(m->b, e);
        int xa = x0 + span_width(t, s, a), xb = x0 + span_width(t, s, b);
        if (xb - xa < 6) xa -= 3, xb = xa + 6; /* an empty mark (`;' expected): a short one */
        squiggle(fb, xa, y + t->lh - 2, xb - xa, m->kind ? C_WARNING : C_ERROR);
    }
}

/* after everything: the list, the hint, the tooltip; clipped to the control */
static void paint_assist(ui_textedit *t, gfx_fb *fb, int ox, int oy, gfx_rect tr, int x0, bool focused) {
    gfx_rect outer = {t->rect.x + ox, t->rect.y + oy, t->rect.w, t->rect.h};
    gfx_push_clip(fb, outer);
    if (t->nmarks) { /* the gutter: a red bar at lines with errors */
        for (int i = 0; i < t->nmarks; i++) {
            int r = line_of(t, t->marks[i].a) - t->top;
            if (r >= 0 && r <= visible_lines(t)) gfx_fill_rect(fb, (gfx_rect){outer.x + 2, tr.y + 1 + r * t->lh, 3, t->lh}, t->marks[i].kind ? C_WARNING : C_ERROR);
        }
    }
    int cl = line_of(t, t->caret), row = cl - t->top;
    bool caret_vis = focused && row >= 0 && row < visible_lines(t);
    int cx = x0 + span_width(t, t->lines[cl], word_start(t, t->caret)), cy = tr.y + 1 + row * t->lh;
    t->pop_rect = (gfx_rect){0, 0, 0, 0};
    if (t->pop_on && caret_vis) {
        int rows = K_MIN(t->npop, POP_ROWS), w = 120;
        for (int i = 0; i < t->npop && i < 60; i++) {
            int nl;
            const char *name = wname(&t->words[t->pop[i]], &nl);
            w = K_MAX(w, gfx_text_width_n(t->font, name, (usize)nl) + 26);
        }
        w = K_MIN(w, 320);
        gfx_rect r = {cx - 2, cy + t->lh + 1, w, rows * t->lh + 2};
        if (r.y + r.h > outer.y + outer.h && cy - r.h - 1 >= outer.y) r.y = cy - r.h - 1;
        if (r.x + r.w > outer.x + outer.w) r.x = K_MAX(outer.x, outer.x + outer.w - r.w);
        gfx_fill_rect(fb, r, THEME_WINDOW);
        gfx_rect_outline(fb, r, GFX_RGB(0, 0, 0));
        for (int i = 0; i < rows; i++) {
            int idx = t->pop_top + i;
            const struct te_word *wd = &t->words[t->pop[idx]];
            gfx_rect rr = {r.x + 1, r.y + 1 + i * t->lh, r.w - 2, t->lh};
            bool sel = idx == t->pop_sel;
            if (sel) gfx_fill_rect(fb, rr, THEME_SELECTION);
            bool fn = is_function(wd); /* a small mark: purple box = function, blue = anything else */
            gfx_fill_rect(fb, (gfx_rect){rr.x + 4, rr.y + t->lh / 2 - 3, 7, 7}, fn ? GFX_RGB(128, 0, 160) : GFX_RGB(0, 90, 200));
            int nl;
            const char *name = wname(wd, &nl);
            gfx_draw_text_n(fb, t->font, rr.x + 16, rr.y, name, (usize)nl, sel ? THEME_SELECTION_TEXT : THEME_TEXT);
        }
        if (t->npop > rows) { /* where in the list: a thin bar */
            int bh = K_MAX(6, r.h * rows / t->npop), by = r.y + (r.h - bh) * t->pop_top / K_MAX(1, t->npop - rows);
            gfx_fill_rect(fb, (gfx_rect){r.x + r.w - 4, by, 3, bh}, GFX_RGB(160, 160, 160));
        }
        t->pop_rect = (gfx_rect){r.x - ox, r.y - oy, r.w, r.h};
        const struct te_word *wd = &t->words[t->pop[t->pop_sel]];
        if (wd->sl || wd->dl) { /* its signature and documentation beside the list */
            gfx_rect b = tip_box(t, wd, -1, false, fb, 0, 0);
            b.x = r.x + r.w + 2, b.y = r.y;
            if (b.x + b.w > outer.x + outer.w) b.x = K_MAX(outer.x, r.x - b.w - 2);
            tip_box(t, wd, -1, true, fb, b.x, b.y);
        }
    } else if (t->hint >= 0 && caret_vis) {
        int param = hint_param(t);
        if (param >= 0) {
            const struct te_word *wd = &t->words[t->hint];
            gfx_rect b = tip_box(t, wd, param, false, fb, 0, 0);
            int hx = x0 + span_width(t, t->lines[cl], word_start(t, t->hint_pos));
            b.x = K_MAX(outer.x, K_MIN(hx, outer.x + outer.w - b.w));
            b.y = cy - b.h - 2 >= outer.y ? cy - b.h - 2 : cy + t->lh + 2;
            tip_box(t, wd, param, true, fb, b.x, b.y);
        } else t->hint = -1;
    }
    if (t->hover >= 0 && t->hover < t->nmarks && !t->pop_on) { /* the error under the mouse */
        const struct te_mark *m = &t->marks[t->hover];
        int ml = line_of(t, m->a), r = ml - t->top;
        if (r >= 0 && r < visible_lines(t)) {
            struct te_word w = {"", m->msg, "", 0, (int)strlen(m->msg), 0};
            gfx_rect b = tip_box(t, &w, -1, false, fb, 0, 0);
            b.x = K_MAX(outer.x, K_MIN(x0 + span_width(t, t->lines[ml], m->a), outer.x + outer.w - b.w));
            b.y = tr.y + 1 + (r + 1) * t->lh + 2;
            if (b.y + b.h > outer.y + outer.h) b.y = tr.y + 1 + r * t->lh - b.h - 2;
            tip_box(t, &w, -1, true, fb, b.x, b.y);
        }
    }
    gfx_pop_clip(fb);
}

/* ---- painting -------------------------------------------------------------------- */
static void draw_span(ui_textedit *t, gfx_fb *fb, int x0, int y, usize from, usize to, gfx_color c) {
    const gfx_font *f = t->font;
    if (t->password) {
        int sw = gfx_text_width(f, "*");
        for (usize i = 0, n = chars_between(t, from, to); i < n; i++) gfx_draw_text(fb, f, x0 + (int)i * sw, y, "*", c);
        return;
    }
    int tab = gfx_text_width(f, "x") * TAB_STOP; /* average character width */
    int x = 0;
    usize seg = from;
    for (usize p = from; p <= to; p++) {
        if (p == to || t->buf[p] == '\t') {
            gfx_draw_text_n(fb, f, x0 + x, y, t->buf + seg, p - seg, c);
            x += gfx_text_width_n(f, t->buf + seg, p - seg);
            if (p < to) x = (x / tab + 1) * tab;
            seg = p + 1;
        }
    }
}

void ui_textedit_paint(ui_textedit *t, gfx_fb *fb, int ox, int oy, bool focused) {
    gfx_rect outer = {t->rect.x + ox, t->rect.y + oy, t->rect.w, t->rect.h};
    theme_draw_edge_fill(fb, outer, THEME_EDGE_SUNKEN, THEME_WINDOW);
    gfx_rect tr = text_rect(t);
    tr.x += ox, tr.y += oy;
    gfx_fill_rect(fb, tr, THEME_WINDOW);
    usize sa, sb;
    ui_textedit_selection(t, &sa, &sb);
    gfx_push_clip(fb, tr);
    int vis = visible_lines(t) + 1;
    int x0 = tr.x + PAD_X - t->scroll_x;
    for (int i = 0; i < vis && t->top + i < t->nlines; i++) {
        int l = t->top + i;
        usize s = t->lines[l], e = line_end(t, l);
        int y = tr.y + 1 + i * t->lh;
        if (t->code) draw_code_line(t, fb, x0, y, l, s, e);
        else draw_span(t, fb, x0, y, s, e, THEME_TEXT);
        if (t->nmarks) paint_marks(t, fb, x0, y, l, s, e);
        /* selection: highlight and redraw in white, clipped to the highlight */
        usize a = K_MAX(sa, s), b = K_MIN(sb, e);
        bool nl_selected = sb > e && sa <= e && l + 1 < t->nlines;
        if (sa < sb && (a < b || nl_selected)) {
            int xa = x0 + span_width(t, s, a), xb = x0 + span_width(t, s, b) + (nl_selected ? 4 : 0);
            gfx_rect hr = {xa, y, xb - xa, t->lh};
            gfx_fill_rect(fb, hr, THEME_SELECTION);
            gfx_push_clip(fb, hr);
            draw_span(t, fb, x0, y, s, e, THEME_SELECTION_TEXT);
            gfx_pop_clip(fb);
        }
        if (focused && l == line_of(t, t->caret)) {
            int cx = x0 + span_width(t, s, t->caret);
            gfx_vline(fb, cx, y, t->lh, THEME_TEXT);
        }
    }
    gfx_pop_clip(fb);
    if (t->code) { /* line numbers */
        int g = gutter_w(t);
        gfx_rect gr = {t->rect.x + ox + 2, tr.y, g, tr.h};
        gfx_fill_rect(fb, gr, GFX_RGB(240, 240, 240));
        gfx_push_clip(fb, gr);
        for (int i = 0; i < vis && t->top + i < t->nlines; i++) {
            char num[16];
            snprintf(num, sizeof num, "%d", t->top + i + 1);
            int w = gfx_text_width(t->font, num);
            gfx_draw_text(fb, t->font, gr.x + g - 4 - w, tr.y + 1 + i * t->lh, num, GFX_RGB(128, 128, 128));
        }
        gfx_pop_clip(fb);
    }
    if (t->multiline) {
        gfx_rect b = bar_rect(t);
        b.x += ox, b.y += oy;
        int pagelines = visible_lines(t);
        theme_draw_vscrollbar(fb, b, t->top, pagelines, K_MAX(t->nlines, pagelines));
    }
    if (t->code) paint_assist(t, fb, ox, oy, tr, x0, focused);
}
