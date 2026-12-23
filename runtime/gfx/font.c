/* Bitmap font engine: builds 1-bit glyph bitmaps from the hand-drawn source
 * in font_data.c, composes accented Latin-1 letters from base glyphs plus
 * accent marks, derives bold, and draws/measures UTF-8 text. */
#include "gfx/font_impl.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    u8 w;                      /* advance width; 0 = glyph missing */
    u16 rows[GFX_GLYPH_MAX_ROWS]; /* bit x set = ink at column x */
} glyph;

#define DIRECT_MAX 0x180 /* code points below this live in a flat table */

#define BOX_FIRST 0x2500 /* box drawing + block elements (console font) */
#define BOX_COUNT 0xA0

#define PUNCT_FIRST 0x2010 /* general punctuation: dashes, quotes, bullet, ellipsis */
#define PUNCT_COUNT 0x30

struct gfx_font {
    int height, ascent;        /* line height, top of the line to the baseline */
    glyph direct[DIRECT_MAX];
    glyph euro;    /* U+20AC */
    glyph missing; /* U+FFFD */
    glyph box[BOX_COUNT];
    glyph punct[PUNCT_COUNT]; /* made from the font's own glyphs (derive_punct) */
};

/* All fonts are built exactly once (pthread_once) and immutable afterwards. */
static struct gfx_font g_fonts[4];
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static glyph *slot(struct gfx_font *f, u32 cp) {
    if (cp < DIRECT_MAX) return &f->direct[cp];
    if (cp == 0x20AC) return &f->euro;
    if (cp == 0xFFFD) return &f->missing;
    if (cp >= BOX_FIRST && cp < BOX_FIRST + BOX_COUNT) return &f->box[cp - BOX_FIRST];
    if (cp >= PUNCT_FIRST && cp < PUNCT_FIRST + PUNCT_COUNT) return &f->punct[cp - PUNCT_FIRST];
    return NULL;
}

static void load_src(struct gfx_font *f, const gfx_glyph_src *src, int n) {
    for (int i = 0; i < n; i++) {
        glyph *g = slot(f, src[i].cp);
        if (!g) k_panic("font: no slot for U+%04X", src[i].cp);
        memset(g, 0, sizeof *g);
        int w = (int)strlen(src[i].rows[0]);
        if (w <= 0 || w > GFX_GLYPH_MAX_W) k_panic("font: bad width for U+%04X", src[i].cp);
        g->w = (u8)w;
        for (int r = 0; src[i].rows[r]; r++) {
            int y = src[i].top + r;
            if (y >= f->height || (int)strlen(src[i].rows[r]) != w)
                k_panic("font: bad row %d in U+%04X", r, src[i].cp);
            for (int x = 0; x < w; x++)
                if (src[i].rows[r][x] == '#') g->rows[y] |= (u16)(1u << x);
        }
    }
}

/* ---- accent composition ----------------------------------------------- */
typedef enum { AC_GRAVE, AC_ACUTE, AC_CIRC, AC_TILDE, AC_DIAER, AC_RING, AC_CEDILLA } accent_kind;

typedef struct { int w, h; const char *rows[3]; } accent_art;

static const accent_art ACCENTS[] = {
    [AC_GRAVE]   = {2, 2, {"#.", ".#"}},
    [AC_ACUTE]   = {2, 2, {".#", "#."}},
    [AC_CIRC]    = {3, 2, {".#.", "#.#"}},
    [AC_TILDE]   = {4, 2, {".#.#", "#.#."}},
    [AC_DIAER]   = {3, 1, {"#.#"}},   /* "#..#" variant for even ink widths */
    [AC_RING]    = {3, 3, {".#.", "#.#", ".#."}},
    [AC_CEDILLA] = {2, 2, {".#", "##"}},
};

typedef struct { u16 cp, base; u8 accent; } compose_rule;

static const compose_rule COMPOSE[] = {
    {0xC0, 'A', AC_GRAVE}, {0xC1, 'A', AC_ACUTE}, {0xC2, 'A', AC_CIRC}, {0xC3, 'A', AC_TILDE},
    {0xC4, 'A', AC_DIAER}, {0xC5, 'A', AC_RING},  {0xC7, 'C', AC_CEDILLA},
    {0xC8, 'E', AC_GRAVE}, {0xC9, 'E', AC_ACUTE}, {0xCA, 'E', AC_CIRC}, {0xCB, 'E', AC_DIAER},
    {0xCC, 'I', AC_GRAVE}, {0xCD, 'I', AC_ACUTE}, {0xCE, 'I', AC_CIRC}, {0xCF, 'I', AC_DIAER},
    {0xD1, 'N', AC_TILDE},
    {0xD2, 'O', AC_GRAVE}, {0xD3, 'O', AC_ACUTE}, {0xD4, 'O', AC_CIRC}, {0xD5, 'O', AC_TILDE},
    {0xD6, 'O', AC_DIAER},
    {0xD9, 'U', AC_GRAVE}, {0xDA, 'U', AC_ACUTE}, {0xDB, 'U', AC_CIRC}, {0xDC, 'U', AC_DIAER},
    {0xDD, 'Y', AC_ACUTE},
    {0xE0, 'a', AC_GRAVE}, {0xE1, 'a', AC_ACUTE}, {0xE2, 'a', AC_CIRC}, {0xE3, 'a', AC_TILDE},
    {0xE4, 'a', AC_DIAER}, {0xE5, 'a', AC_RING},  {0xE7, 'c', AC_CEDILLA},
    {0xE8, 'e', AC_GRAVE}, {0xE9, 'e', AC_ACUTE}, {0xEA, 'e', AC_CIRC}, {0xEB, 'e', AC_DIAER},
    {0xEC, 0x131, AC_GRAVE}, {0xED, 0x131, AC_ACUTE}, {0xEE, 0x131, AC_CIRC}, {0xEF, 0x131, AC_DIAER},
    {0xF1, 'n', AC_TILDE},
    {0xF2, 'o', AC_GRAVE}, {0xF3, 'o', AC_ACUTE}, {0xF4, 'o', AC_CIRC}, {0xF5, 'o', AC_TILDE},
    {0xF6, 'o', AC_DIAER},
    {0xF9, 'u', AC_GRAVE}, {0xFA, 'u', AC_ACUTE}, {0xFB, 'u', AC_CIRC}, {0xFC, 'u', AC_DIAER},
    {0xFD, 'y', AC_ACUTE}, {0xFF, 'y', AC_DIAER},
};

static void ink_extent(const glyph *g, int *x0, int *x1) {
    u16 all = 0;
    for (int y = 0; y < GFX_GLYPH_MAX_ROWS; y++) all |= g->rows[y];
    *x0 = 0;
    *x1 = g->w - 2;
    if (!all) return;
    *x0 = __builtin_ctz(all);
    *x1 = 15 - __builtin_clz((unsigned)all << 16);
}

static void compose(struct gfx_font *f, const compose_rule *rule, bool bold) {
    glyph *dst = slot(f, rule->cp);
    if (dst->w) return; /* hand-drawn glyph wins */
    glyph g = *slot(f, rule->base);
    K_ASSERT(g.w);
    bool upper = g.rows[3] != 0 && g.rows[4] != 0 && rule->base != 0x131 &&
                 !(rule->base >= 'a' && rule->base <= 'z');
    accent_art a = ACCENTS[rule->accent];
    int x0, x1;
    ink_extent(&g, &x0, &x1);
    int iw = x1 - x0 + 1;
    if (rule->accent == AC_DIAER) { /* two dots, 2 px wide in bold */
        static const char *const variants[2][2] = {{"#.#", "#..#"}, {"##.##", "##..##"}};
        a.rows[0] = variants[bold][iw % 2 == 0];
        a.w = (int)strlen(a.rows[0]);
    }
    /* Acute leans right, so round its offset up; everything else rounds down. */
    int ax = x0 + (iw - a.w + (rule->accent == AC_ACUTE ? 1 : 0)) / 2;
    if (ax < 0) { /* accent wider than the base: shift base right */
        int sh = -ax;
        for (int y = 0; y < GFX_GLYPH_MAX_ROWS; y++) g.rows[y] = (u16)(g.rows[y] << sh);
        g.w = (u8)(g.w + sh);
        ax = 0;
    }
    int need = ax + a.w + 1;
    if (need > g.w) g.w = (u8)need;
    int top;
    switch (rule->accent) {
    case AC_DIAER: top = upper ? 1 : 3; break;
    case AC_RING: top = upper ? 0 : 1; break;
    case AC_CEDILLA: top = 11; break;
    default: top = upper ? 0 : 2; break;
    }
    for (int r = 0; r < a.h; r++)
        for (int x = 0; x < a.w; x++)
            if (a.rows[r][x] == '#') g.rows[top + r] |= (u16)(1u << (ax + x));
    *dst = g;
}

static void embolden(struct gfx_font *f) {
    for (u32 cp = 0; cp < DIRECT_MAX + 2; cp++) {
        glyph *g = cp < DIRECT_MAX ? &f->direct[cp] : cp == DIRECT_MAX ? &f->euro : &f->missing;
        if (!g->w) continue;
        for (int y = 0; y < GFX_GLYPH_MAX_ROWS; y++) g->rows[y] = (u16)(g->rows[y] | g->rows[y] << 1);
        g->w++;
    }
}

/* ---- general punctuation from the font's own glyphs -------------------------
 * (web page titles and texts use them: "Kestrel – Wikipedia", „Zitat“, …) */
static int ink_lo(const glyph *g) {
    u16 all = 0;
    for (int y = 0; y < GFX_GLYPH_MAX_ROWS; y++) all |= g->rows[y];
    return all ? __builtin_ctz(all) : 0;
}
static int ink_w(const glyph *g) {
    u16 all = 0;
    for (int y = 0; y < GFX_GLYPH_MAX_ROWS; y++) all |= g->rows[y];
    return all ? 16 - __builtin_clz((unsigned)all << 16) - __builtin_ctz(all) : 0;
}
/* src's ink moved so that it starts at column x */
static void put_at(glyph *dst, const glyph *src, int x) {
    int lo = ink_lo(src);
    for (int y = 0; y < GFX_GLYPH_MAX_ROWS; y++) {
        u32 r = src->rows[y] >> lo;
        dst->rows[y] |= (u16)(r << x);
    }
}
/* a bar on the rows where the hyphen has ink, columns [x0, x1) */
static void bar(glyph *dst, const glyph *hy, int x0, int x1) {
    for (int y = 0; y < GFX_GLYPH_MAX_ROWS; y++)
        if (hy->rows[y]) for (int x = x0; x < x1; x++) dst->rows[y] |= (u16)(1u << x);
}

static void derive_punct(struct gfx_font *f, bool mono) {
    const glyph *hy = &f->direct['-'], *com = &f->direct[','], *ap = &f->direct['\''], *dq = &f->direct['"'];
    const glyph *gr = &f->direct['`'], *dot = &f->direct['.'], *mid = &f->direct[0xB7];
    glyph *P = f->punct;
    memset(P, 0, sizeof f->punct);
#define G(cp) (&P[(cp) - PUNCT_FIRST])
    int cell = mono ? f->direct['M'].w : 0;
    *G(0x2010) = *hy, *G(0x2011) = *hy;
    int en = mono ? cell : K_MIN(f->direct['n'].w + 1, GFX_GLYPH_MAX_W), em = mono ? cell : K_MIN(f->direct['M'].w + 2, GFX_GLYPH_MAX_W);
    G(0x2012)->w = G(0x2013)->w = (u8)en, bar(G(0x2013), hy, 0, en - (mono ? 0 : 1)), *G(0x2012) = *G(0x2013);
    G(0x2014)->w = G(0x2015)->w = (u8)em, bar(G(0x2014), hy, 0, em - (mono ? 0 : 1)), *G(0x2015) = *G(0x2014);
    *G(0x2018) = *gr, *G(0x2019) = *ap, *G(0x201A) = *com, *G(0x201B) = *gr;
    *G(0x201C) = *dq, *G(0x201D) = *dq, *G(0x201F) = *dq;
    { /* „: two commas */
        int cw = ink_w(com), w = mono ? cell : 2 * cw + 3;
        glyph *g = G(0x201E);
        g->w = (u8)w;
        int x = mono ? K_MAX(0, (cell - 2 * cw - 1) / 2) : 1;
        put_at(g, com, x), put_at(g, com, x + cw + 1);
    }
    { /* •: the middle dot, larger */
        glyph *g = G(0x2022);
        int lo = ink_lo(mid), w = mono ? cell : ink_w(mid) + 4;
        int x = mono ? K_MAX(0, (cell - ink_w(mid) - 2) / 2) : 1;
        g->w = (u8)w;
        for (int y = 1; y + 1 < GFX_GLYPH_MAX_ROWS; y++) {
            u32 r = (u32)(mid->rows[y - 1] | mid->rows[y] | mid->rows[y + 1]) >> lo;
            r |= r << 1 | r << 2;
            g->rows[y] |= (u16)(r << x);
        }
    }
    { /* …: three periods */
        int dw = ink_w(dot), step = mono ? (cell + 1) / 3 : dw + 2, w = mono ? cell : 3 * step;
        glyph *g = G(0x2026);
        g->w = (u8)K_MIN(w, GFX_GLYPH_MAX_W);
        for (int i = 0; i < 3; i++) put_at(g, dot, (mono ? 0 : 1) + i * step);
    }
    *G(0x2032) = *ap, *G(0x2033) = *dq;
    *G(0x2039) = f->direct['<'], *G(0x203A) = f->direct['>'];
#undef G
}

static void build_fonts(void) {
    struct gfx_font *reg = &g_fonts[GFX_FONT_REGULAR], *bold = &g_fonts[GFX_FONT_BOLD];
    reg->height = GFX_FONT_HEIGHT, reg->ascent = GFX_FONT_ASCENT;
    load_src(reg, gfx_font_regular_src, gfx_font_regular_count);
    /* Bold: embolden the plain glyphs first, then compose accents on top so
     * the accent marks themselves are not smeared together. */
    *bold = *reg;
    embolden(bold);
    load_src(bold, gfx_font_bold_src, gfx_font_bold_count);
    for (usize i = 0; i < K_ARRAY_LEN(COMPOSE); i++) {
        compose(reg, &COMPOSE[i], false);
        compose(bold, &COMPOSE[i], true);
    }
    /* Console font: fixed 8-px cells, every glyph supplied by the source;
     * bold glyphs it lacks fall back to the regular ones. */
    struct gfx_font *mono = &g_fonts[GFX_FONT_MONO], *mbold = &g_fonts[GFX_FONT_MONO_BOLD];
    mono->height = gfx_font_mono_height, mono->ascent = gfx_font_mono_ascent;
    load_src(mono, gfx_font_mono_src, gfx_font_mono_count);
    *mbold = *mono;
    load_src(mbold, gfx_font_mono_bold_src, gfx_font_mono_bold_count);
    derive_punct(reg, false), derive_punct(bold, false), derive_punct(mono, true), derive_punct(mbold, true);
}

const gfx_font *gfx_font_get(gfx_font_style style) {
    pthread_once(&g_once, build_fonts);
    return &g_fonts[style >= GFX_FONT_REGULAR && style <= GFX_FONT_MONO_BOLD ? style : 0];
}

static const glyph *lookup(const gfx_font *f, u32 cp) {
    const glyph *g = slot((struct gfx_font *)f, cp);
    if (g && g->w) return g;
    return &f->missing;
}

bool gfx_font_has_glyph(const gfx_font *f, u32 cp) {
    const glyph *g = slot((struct gfx_font *)f, cp);
    return g && g->w && cp != 0xFFFD;
}

int gfx_font_advance(const gfx_font *f, u32 cp) { return lookup(f, cp)->w; }
int gfx_font_height(const gfx_font *f) { return f->height; }
int gfx_font_ascent(const gfx_font *f) { return f->ascent; }

/* ---- UTF-8 -------------------------------------------------------------- */
u32 gfx_utf8_next(const char **ps, const char *end) {
    const u8 *s = (const u8 *)*ps, *e = (const u8 *)end;
    if (s >= e) return 0;
    u8 c = *s++;
    u32 cp;
    int extra;
    if (c < 0x80) { *ps = (const char *)s; return c; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
    else { *ps = (const char *)s; return 0xFFFD; }
    for (int i = 0; i < extra; i++) {
        if (s >= e || (*s & 0xC0) != 0x80) { *ps = (const char *)s; return 0xFFFD; }
        cp = cp << 6 | (*s++ & 0x3F);
    }
    *ps = (const char *)s;
    static const u32 min_for[4] = {0, 0x80, 0x800, 0x10000};
    if (cp < min_for[extra] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0xFFFD;
    return cp;
}

/* ---- measuring and drawing -------------------------------------------- */
int gfx_text_width_n(const gfx_font *f, const char *s, usize len) {
    const char *end = s + len;
    int w = 0;
    while (s < end) w += lookup(f, gfx_utf8_next(&s, end))->w;
    return w;
}

int gfx_text_width(const gfx_font *f, const char *s) { return gfx_text_width_n(f, s, strlen(s)); }

usize gfx_text_fit(const gfx_font *f, const char *s, int max_w) {
    const char *p = s, *end = s + strlen(s);
    int w = 0;
    while (p < end) {
        const char *q = p;
        int a = lookup(f, gfx_utf8_next(&q, end))->w;
        if (w + a > max_w) break;
        w += a;
        p = q;
    }
    return (usize)(p - s);
}

/* ---- letters for UI scaling (125..175%) -------------------------------------
 * Made once from the hand-drawn ones with one-pixel strokes (gfx_draw_thin);
 * bold is the regular letter, thin, one screen pixel wider. */
#define SCALED_ROWS 48
typedef struct { u64 rows[SCALED_ROWS]; int dx; } sglyph; /* dx: screen pixels to the right */

typedef struct {
    int scale;
    sglyph *g[4]; /* per font: DIRECT_MAX + euro + missing + box glyphs */
} scaled_set;

static scaled_set g_scaled;
static pthread_mutex_t g_scaled_lock = PTHREAD_MUTEX_INITIALIZER;

#define GLYPH_SLOTS (DIRECT_MAX + 2 + BOX_COUNT + PUNCT_COUNT)

static int glyph_index(const struct gfx_font *f, const glyph *g) {
    if (g >= f->direct && g < f->direct + DIRECT_MAX) return (int)(g - f->direct);
    if (g == &f->euro) return DIRECT_MAX;
    if (g == &f->missing) return DIRECT_MAX + 1;
    if (g >= f->punct && g < f->punct + PUNCT_COUNT) return DIRECT_MAX + 2 + BOX_COUNT + (int)(g - f->punct);
    return DIRECT_MAX + 2 + (int)(g - f->box);
}

static const glyph *glyph_at(const struct gfx_font *f, int i) {
    if (i < DIRECT_MAX) return &f->direct[i];
    if (i == DIRECT_MAX) return &f->euro;
    if (i == DIRECT_MAX + 1) return &f->missing;
    if (i < DIRECT_MAX + 2 + BOX_COUNT) return &f->box[i - DIRECT_MAX - 2];
    return &f->punct[i - DIRECT_MAX - 2 - BOX_COUNT];
}

static bool glyph_ink(const void *ud, int x, int y) {
    const glyph *g = ud;
    return y < GFX_GLYPH_MAX_ROWS && (g->rows[y] >> x & 1);
}

static void build_scaled(int scale) {
    for (int fi = 0; fi < 4; fi++) {
        free(g_scaled.g[fi]);
        g_scaled.g[fi] = k_xcalloc(GLYPH_SLOTS, sizeof(sglyph));
        bool bold = fi == GFX_FONT_BOLD || fi == GFX_FONT_MONO_BOLD, from_regular = bold && scale % 100;
        struct gfx_font *f = &g_fonts[from_regular ? fi - 1 : fi];
        for (int i = 0; i < GLYPH_SLOTS; i++) {
            const glyph *g = glyph_at(f, i);
            if (!g->w) continue;
            u64 *rows = g_scaled.g[fi][i].rows;
            gfx_thin_bits(g->w, f->height, glyph_ink, g, scale, rows, SCALED_ROWS);
            if (from_regular) {
                for (int r = 0; r < SCALED_ROWS; r++) rows[r] |= rows[r] << 1;
                /* centred in the bold letter's (sometimes wider) space */
                const glyph *b = i < DIRECT_MAX ? &g_fonts[fi].direct[i] : NULL;
                int extra = b && b->w > g->w + 1 ? b->w - g->w - 1 : 0;
                g_scaled.g[fi][i].dx = extra * scale / 200;
            }
        }
    }
    g_scaled.scale = scale;
}

static const sglyph *scaled_glyph(const gfx_font *f, const glyph *g, int scale) {
    if (g_scaled.scale != scale) {
        pthread_mutex_lock(&g_scaled_lock);
        if (g_scaled.scale != scale) build_scaled(scale);
        pthread_mutex_unlock(&g_scaled_lock);
    }
    return &g_scaled.g[f - g_fonts][glyph_index(f, g)];
}

static void draw_glyph_scaled(gfx_fb *fb, const gfx_font *f, const glyph *g, int x, int y, gfx_color c) {
    if (!gfx_rect_overlaps((gfx_rect){x, y, g->w, f->height}, gfx_clip(fb))) return;
    const sglyph *sg = scaled_glyph(f, g, fb->scale);
    int ox = gfx_dev(fb, x) + sg->dx, oy = gfx_dev(fb, y);
    gfx_rect cl = gfx_dev_clip(fb);
    int rows = K_MIN(SCALED_ROWS, (f->height * fb->scale + 99) / 100 + 1);
    for (int row = 0; row < rows; row++) {
        u64 bits = sg->rows[row];
        int py = oy + row;
        if (!bits || py < cl.y || py >= cl.y + cl.h) continue;
        u32 *p = fb->pixels + (usize)py * (usize)fb->stride;
        for (int col = 0; bits; col++, bits >>= 1)
            if ((bits & 1) && ox + col >= cl.x && ox + col < cl.x + cl.w) p[ox + col] = c;
    }
}

void gfx_font_prepare_scale(int scale) {
    pthread_once(&g_once, build_fonts);
    if (scale == 100 || g_scaled.scale == scale) return;
    pthread_mutex_lock(&g_scaled_lock);
    build_scaled(scale);
    pthread_mutex_unlock(&g_scaled_lock);
}

static void draw_glyph(gfx_fb *fb, const gfx_font *f, const glyph *g, int x, int y, gfx_color c) {
    if (fb->scale != 100) { draw_glyph_scaled(fb, f, g, x, y, c); return; }
    gfx_rect clip = gfx_clip(fb);
    gfx_rect box = gfx_rect_intersect((gfx_rect){x, y, g->w, f->height}, clip);
    if (gfx_rect_empty(box)) return;
    for (int row = box.y - y; row < box.y + box.h - y; row++) {
        u16 bits = g->rows[row];
        if (!bits) continue;
        u32 *p = fb->pixels + (usize)(y + row) * (usize)fb->stride;
        for (int col = box.x - x; col < box.x + box.w - x; col++)
            if (bits >> col & 1) p[x + col] = c;
    }
}

int gfx_draw_text_n(gfx_fb *fb, const gfx_font *f, int x, int y, const char *s, usize len,
                    gfx_color c) {
    const char *end = s + len;
    while (s < end) {
        const glyph *g = lookup(f, gfx_utf8_next(&s, end));
        draw_glyph(fb, f, g, x, y, c);
        x += g->w;
    }
    return x;
}

int gfx_draw_text(gfx_fb *fb, const gfx_font *f, int x, int y, const char *s, gfx_color c) {
    return gfx_draw_text_n(fb, f, x, y, s, strlen(s), c);
}

int gfx_draw_text_ellipsis(gfx_fb *fb, const gfx_font *f, int x, int y, int max_w,
                           const char *s, gfx_color c) {
    if (gfx_text_width(f, s) <= max_w) return gfx_draw_text(fb, f, x, y, s, c);
    int dots = gfx_text_width(f, "...");
    if (dots > max_w) return x;
    usize n = gfx_text_fit(f, s, max_w - dots);
    x = gfx_draw_text_n(fb, f, x, y, s, n, c);
    return gfx_draw_text(fb, f, x, y, "...", c);
}

int gfx_draw_text_wrapped(gfx_fb *fb, const gfx_font *f, gfx_rect r, const char *s, gfx_color c) {
    const char *end = s + strlen(s);
    int lines = 0;
    while (s < end) {
        /* Find the longest prefix (breaking at spaces) that fits. */
        const char *p = s, *brk = NULL;
        int w = 0;
        while (p < end && *p != '\n') {
            if (*p == ' ') brk = p;
            const char *q = p;
            int a = lookup(f, gfx_utf8_next(&q, end))->w;
            if (w + a > r.w && p > s) break;
            w += a;
            p = q;
        }
        const char *line_end, *next;
        if (p >= end || *p == '\n') { line_end = p; next = p < end ? p + 1 : p; }
        else if (brk && brk > s) { line_end = brk; next = brk + 1; }
        else { line_end = p; next = p; } /* hard break inside a long word */
        if (fb) gfx_draw_text_n(fb, f, r.x, r.y + lines * f->height, s, (usize)(line_end - s), c);
        lines++;
        s = next;
    }
    return lines * f->height;
}
