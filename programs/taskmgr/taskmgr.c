/* Task Manager (KST-190): the running programs with their CPU, memory and
 * open files (End Process stops one), and the machine's load: CPU, memory
 * and network as Windows 2000 style graphs. Ctrl+Alt+Del's friend.
 *
 * Permissions: "time ui procs" (procs: the list of programs, ending them).
 * Data: k_proc_info ("id state cpu_ms mem_kb files name" per program) and
 * k_sysinfo (cpu_busy/cpu_total jiffies, mem_total, mem_avail, net_rx/tx,
 * uptime, cpus), read once a second. */
#include <kestrel.h>
#include <ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    ID_TABS = 1, ID_TABLE, ID_END, ID_STATUS,
    /* performance page */
    ID_G_CPU, ID_G_CPUH, ID_G_MEM, ID_G_MEMH, ID_G_NET, ID_G_NETH, ID_G_TOT, ID_G_PHYS,
    ID_CPU_BAR, ID_CPU_HIST, ID_MEM_BAR, ID_MEM_HIST, ID_NET_BAR, ID_NET_HIST,
    ID_TOTALS, ID_PHYS, ID_TOTALS_V, ID_PHYS_V,
    CMD_REFRESH = 100, CMD_END, CMD_EXIT, CMD_ABOUT, CMD_SLOW, CMD_NORMAL, CMD_FAST,
};

#define MAXP 128
#define HIST 120 /* samples kept for the graphs */

typedef struct { int id; char state[16]; unsigned long long cpu_ms, mem_kb; int files; char name[48]; } proc;

static int g_win, g_page, g_w = 420, g_h = 460, g_period = 1000;
static proc g_p[MAXP], g_prev[MAXP];
static int g_np, g_nprev, g_row_id[MAXP];
static double g_cpu_hist[HIST], g_mem_hist[HIST], g_net_hist[HIST];
static int g_hist_n;
static unsigned long long g_busy0, g_total0, g_rx0, g_tx0, g_t0;
static double g_net_peak = 64 * 1024; /* graph scale: bytes/s */

static const char MENU[] =
    "&File\n"
    "  &End Process\tDel\t101\n"
    "  -\n"
    "  E&xit Task Manager\t\t102\n"
    "&View\n"
    "  &Refresh Now\tF5\t100\n"
    "  -\n"
    "  Update Speed: &High (half a second)\t\t106\n"
    "  Update Speed: &Normal (a second)\t\t105\n"
    "  Update Speed: &Low (four seconds)\t\t104\n"
    "&Help\n"
    "  &About Task Manager\t\t103\n";

/* a decimal number at *p, moving past it and the blanks after it */
static unsigned long long num(const char **p) {
    unsigned long long v = 0;
    while (**p >= '0' && **p <= '9') v = v * 10 + (unsigned)(*(*p)++ - '0');
    while (**p == ' ') (*p)++;
    return v;
}

/* a word at *p (up to a blank) into out */
static void word(const char **p, char *out, int cap) {
    int n = 0;
    while (**p && **p != ' ' && **p != '\n') {
        if (n < cap - 1) out[n++] = **p;
        (*p)++;
    }
    out[n] = 0;
    while (**p == ' ') (*p)++;
}

static unsigned long long info_num(const char *info, const char *key) {
    char k[40];
    snprintf(k, sizeof k, "\n%s=", key);
    const char *p = strstr(info, k);
    if (!p && !strncmp(info, k + 1, strlen(k + 1))) p = info - 1;
    if (!p) return 0;
    const char *q = p + strlen(k);
    return num(&q);
}

static void fmt_kb(char *out, int cap, unsigned long long kb) {
    /* "12,345 K" like Windows */
    char d[32], r[40];
    snprintf(d, sizeof d, "%llu", kb);
    int n = (int)strlen(d), o = 0;
    for (int i = 0; i < n; i++) {
        if (i && (n - i) % 3 == 0) r[o++] = '.';
        r[o++] = d[i];
    }
    r[o] = 0;
    snprintf(out, (size_t)cap, "%s K", r);
}

static void fmt_rate(char *out, int cap, double bps) {
    if (bps >= 1024 * 1024) snprintf(out, (size_t)cap, "%.1f MB/s", bps / (1024 * 1024));
    else if (bps >= 1024) snprintf(out, (size_t)cap, "%.1f KB/s", bps / 1024);
    else snprintf(out, (size_t)cap, "%.0f B/s", bps);
}

/* ---- graphs: green on black like Windows 2000 ---- */
static unsigned *g_px;
static int g_px_cap;

static unsigned *pixels(int w, int h) {
    if (w * h > g_px_cap) {
        free(g_px);
        g_px_cap = w * h;
        g_px = malloc((size_t)g_px_cap * sizeof *g_px);
    }
    return g_px;
}

/* the meter: a column of lit and unlit segments with the value below */
static void draw_bar(int id, int w, int h, double frac, const char *label) {
    if (w < 8 || h < 30) return;
    unsigned *px = pixels(w, h);
    if (!px) return;
    for (int i = 0; i < w * h; i++) px[i] = 0x000000;
    int top = 4, bottom = h - 18, segs = (bottom - top) / 3;
    int lit = (int)(frac * segs + 0.5);
    for (int s = 0; s < segs; s++) {
        int y = bottom - (s + 1) * 3;
        unsigned c = s < lit ? 0x00FF00 : 0x004000;
        for (int x = w / 2 - 16; x < w / 2 + 16; x++) {
            if (x < 0 || x >= w) continue;
            if (x == w / 2) continue; /* two columns, like the original */
            px[y * w + x] = c;
            px[(y + 1) * w + x] = c;
        }
    }
    ui_pixels(g_win, id, 0, 0, w, h, px);
    ui_text_at(g_win, id, (w - (int)strlen(label) * 7) / 2, h - 15, label, 0x00FF00);
}

static void draw_hist(int id, int w, int h, const double *v, int n, int offset) {
    if (w < 8 || h < 8) return;
    unsigned *px = pixels(w, h);
    if (!px) return;
    for (int i = 0; i < w * h; i++) px[i] = 0x000000;
    /* the grid scrolls with the samples */
    int step = 12;
    for (int y = h - 1; y >= 0; y -= step)
        for (int x = 0; x < w; x++) px[y * w + x] = 0x008040;
    for (int x = w - 1 - (offset * 4) % step; x >= 0; x -= step)
        for (int y = 0; y < h; y++) px[y * w + x] = 0x008040;
    /* the line: newest sample at the right, 4 px per sample */
    int prev_y = -1;
    for (int i = 0; i < n; i++) {
        int x1 = w - 1 - i * 4;
        if (x1 < 0) break;
        double f = v[i] < 0 ? 0 : v[i] > 1 ? 1 : v[i];
        int y1 = h - 2 - (int)(f * (h - 3));
        if (prev_y >= 0) { /* a line from the previous (newer) point */
            int x0 = x1 + 4, y0 = prev_y;
            for (int x = x1; x <= x0 && x < w; x++) {
                int y = y1 + (y0 - y1) * (x - x1) / 4;
                int lo = y < prev_y ? y : prev_y, hi = y < prev_y ? prev_y : y;
                (void)lo; (void)hi;
                if (y >= 0 && y < h) px[y * w + x] = 0x00FF00;
            }
            /* fill vertical gaps so steep changes stay connected */
            int a = y0 < y1 ? y0 : y1, b = y0 < y1 ? y1 : y0;
            for (int y = a; y <= b && x1 + 2 < w; y++) px[y * w + x1 + 2] = 0x00FF00;
        } else if (y1 >= 0 && y1 < h) px[y1 * w + x1] = 0x00FF00;
        prev_y = y1;
    }
    ui_pixels(g_win, id, 0, 0, w, h, px);
}

/* ---- layout ---- */
static const int PROC_IDS[] = { ID_TABLE, ID_END };
static const int PERF_IDS[] = { ID_G_CPU, ID_G_CPUH, ID_G_MEM, ID_G_MEMH, ID_G_NET, ID_G_NETH, ID_G_TOT, ID_G_PHYS,
                                ID_CPU_BAR, ID_CPU_HIST, ID_MEM_BAR, ID_MEM_HIST, ID_NET_BAR, ID_NET_HIST,
                                ID_TOTALS, ID_PHYS, ID_TOTALS_V, ID_PHYS_V };
#define N(a) (int)(sizeof a / sizeof *a)

/* the places of everything for a client area of w x h */
typedef struct { int x, y, w, h; } rect;
static rect g_r[ID_PHYS_V + 1];

static void layout(int w, int h) {
    g_w = w, g_h = h;
    int tx = 6, ty = 6, tw = w - 12, th = h - 30;
    g_r[ID_TABS] = (rect){ tx, ty, tw, th };
    int px = tx + 8, py = ty + 28, pw = tw - 16, ph = th - 36; /* the page */
    g_r[ID_TABLE] = (rect){ px, py, pw, ph - 34 };
    g_r[ID_END] = (rect){ px + pw - 96, py + ph - 27, 96, 23 };
    g_r[ID_STATUS] = (rect){ 6, h - 20, w - 12, 16 };
    /* performance: three rows of [meter | history], then two boxes */
    int boxes_h = 92, rows = 3, gap = 6;
    int row_h = (ph - boxes_h - gap * rows) / rows;
    if (row_h < 50) row_h = 50;
    int mw = 78, hw = pw - mw - gap;
    int gids[3][2] = { { ID_G_CPU, ID_G_CPUH }, { ID_G_MEM, ID_G_MEMH }, { ID_G_NET, ID_G_NETH } };
    int cids[3][2] = { { ID_CPU_BAR, ID_CPU_HIST }, { ID_MEM_BAR, ID_MEM_HIST }, { ID_NET_BAR, ID_NET_HIST } };
    for (int r = 0; r < rows; r++) {
        int y = py + r * (row_h + gap);
        g_r[gids[r][0]] = (rect){ px, y, mw, row_h };
        g_r[gids[r][1]] = (rect){ px + mw + gap, y, hw, row_h };
        g_r[cids[r][0]] = (rect){ px + 8, y + 18, mw - 16, row_h - 26 };
        g_r[cids[r][1]] = (rect){ px + mw + gap + 8, y + 18, hw - 16, row_h - 26 };
    }
    int by = py + rows * (row_h + gap), bw = (pw - gap) / 2;
    g_r[ID_G_TOT] = (rect){ px, by, bw, boxes_h };
    g_r[ID_G_PHYS] = (rect){ px + bw + gap, by, pw - bw - gap, boxes_h };
    int bw2 = pw - bw - gap;
    g_r[ID_TOTALS] = (rect){ px + 10, by + 18, 80, boxes_h - 24 };
    g_r[ID_TOTALS_V] = (rect){ px + 92, by + 18, bw - 100, boxes_h - 24 };
    g_r[ID_PHYS] = (rect){ px + bw + gap + 10, by + 18, 84, boxes_h - 24 };
    g_r[ID_PHYS_V] = (rect){ px + bw + gap + 96, by + 18, bw2 - 104, boxes_h - 24 };
    for (int id = ID_TABS; id <= ID_PHYS_V; id++) {
        rect r = g_r[id];
        if (r.w > 0) ui_place(g_win, id, r.x, r.y, r.w, r.h);
    }
}

static void show_page(int page) {
    g_page = page;
    for (int i = 0; i < N(PROC_IDS); i++) ui_show(g_win, PROC_IDS[i], page == 0);
    for (int i = 0; i < N(PERF_IDS); i++) ui_show(g_win, PERF_IDS[i], page == 1);
    ui_set_value(g_win, ID_TABS, page);
}

/* ---- refreshing ---- */
static const proc *prev_of(int id) {
    for (int i = 0; i < g_nprev; i++)
        if (g_prev[i].id == id) return &g_prev[i];
    return NULL;
}

static int by_name(const void *a, const void *b) {
    const proc *x = a, *y = b;
    int c = strcmp(x->name, y->name);
    return c ? c : x->id - y->id;
}

static void refresh(void) {
    static char buf[16384], info[2048];
    unsigned long long now = (unsigned long long)k_now_ms();
    double dt = g_t0 ? (double)(now - g_t0) : 0;
    /* programs */
    memcpy(g_prev, g_p, sizeof g_p);
    g_nprev = g_np;
    g_np = 0;
    int n = k_proc_info(buf, sizeof buf - 1);
    if (n > 0) {
        buf[n < (int)sizeof buf ? n : (int)sizeof buf - 1] = 0;
        for (char *l = buf, *nl; l && *l && g_np < MAXP; l = nl) {
            nl = strchr(l, '\n');
            if (nl) *nl++ = 0;
            proc p = { 0 };
            const char *q = l;
            p.id = (int)num(&q);
            word(&q, p.state, sizeof p.state);
            p.cpu_ms = num(&q), p.mem_kb = num(&q), p.files = (int)num(&q);
            word(&q, p.name, sizeof p.name);
            if (p.name[0] && !strcmp(p.state, "running")) g_p[g_np++] = p;
        }
    }
    qsort(g_p, (size_t)g_np, sizeof *g_p, by_name);
    /* the machine */
    n = k_sysinfo(info, sizeof info - 1);
    info[n > 0 ? (n < (int)sizeof info ? n : (int)sizeof info - 1) : 0] = 0;
    unsigned long long busy = info_num(info, "cpu_busy"), total = info_num(info, "cpu_total");
    unsigned long long mem_total = info_num(info, "mem_total"), mem_avail = info_num(info, "mem_avail");
    unsigned long long rx = info_num(info, "net_rx"), tx = info_num(info, "net_tx");
    unsigned long long uptime = info_num(info, "uptime"), cpus = info_num(info, "cpus");
    if (!cpus) cpus = 1;
    double cpu = total > g_total0 && g_total0 ? (double)(busy - g_busy0) / (double)(total - g_total0) : 0;
    double net = dt > 0 && g_t0 ? (double)((rx - g_rx0) + (tx - g_tx0)) * 1000.0 / dt : 0;
    double rx_s = dt > 0 && g_t0 ? (double)(rx - g_rx0) * 1000.0 / dt : 0;
    double tx_s = dt > 0 && g_t0 ? (double)(tx - g_tx0) * 1000.0 / dt : 0;
    double mem = mem_total ? (double)(mem_total - mem_avail) / (double)mem_total : 0;
    g_busy0 = busy, g_total0 = total, g_rx0 = rx, g_tx0 = tx;
    int first = !g_t0;
    g_t0 = now;
    if (!first) {
        memmove(g_cpu_hist + 1, g_cpu_hist, (HIST - 1) * sizeof *g_cpu_hist);
        memmove(g_mem_hist + 1, g_mem_hist, (HIST - 1) * sizeof *g_mem_hist);
        memmove(g_net_hist + 1, g_net_hist, (HIST - 1) * sizeof *g_net_hist);
        g_cpu_hist[0] = cpu, g_mem_hist[0] = mem;
        if (net > g_net_peak) g_net_peak = net;
        g_net_hist[0] = net;
        if (g_hist_n < HIST) g_hist_n++;
    }

    /* the table, keeping the selected program selected */
    if (g_page == 0) {
        int sel = ui_get_value(g_win, ID_TABLE), sel_id = sel >= 0 && sel < MAXP ? g_row_id[sel] : -1;
        static char t[MAXP * 120];
        int o = snprintf(t, sizeof t, "Image Name:150\tPID:50\tCPU:45\tMem Usage:90\tFiles:45\n");
        int new_sel = -1;
        for (int i = 0; i < g_np; i++) {
            const proc *p = &g_p[i], *q = prev_of(p->id);
            int pct = q && dt > 0 ? (int)((double)(p->cpu_ms - q->cpu_ms) * 100.0 / dt / (double)cpus + 0.5) : 0;
            if (pct > 99) pct = 99;
            char mem_s[32];
            fmt_kb(mem_s, sizeof mem_s, p->mem_kb);
            o += snprintf(t + o, sizeof t - (size_t)o, "%s.kxe\t%d\t%02d\t%s\t%d\n", p->name, p->id, pct, mem_s, p->files);
            g_row_id[i] = p->id;
            if (p->id == sel_id) new_sel = i;
        }
        ui_set_text(g_win, ID_TABLE, t);
        ui_set_value(g_win, ID_TABLE, new_sel);
        ui_enable(g_win, ID_END, new_sel >= 0);
    } else {
        char s[64];
        rect r;
        snprintf(s, sizeof s, "%d %%", (int)(cpu * 100 + 0.5));
        r = g_r[ID_CPU_BAR], draw_bar(ID_CPU_BAR, r.w, r.h, cpu, s);
        r = g_r[ID_CPU_HIST], draw_hist(ID_CPU_HIST, r.w, r.h, g_cpu_hist, g_hist_n, g_hist_n);
        snprintf(s, sizeof s, "%llu MB", (mem_total - mem_avail) >> 20);
        r = g_r[ID_MEM_BAR], draw_bar(ID_MEM_BAR, r.w, r.h, mem, s);
        r = g_r[ID_MEM_HIST], draw_hist(ID_MEM_HIST, r.w, r.h, g_mem_hist, g_hist_n, g_hist_n);
        double scaled[HIST];
        for (int i = 0; i < g_hist_n; i++) scaled[i] = g_net_hist[i] / g_net_peak;
        fmt_rate(s, sizeof s, net);
        r = g_r[ID_NET_BAR], draw_bar(ID_NET_BAR, r.w, r.h, net / g_net_peak, s);
        r = g_r[ID_NET_HIST], draw_hist(ID_NET_HIST, r.w, r.h, scaled, g_hist_n, g_hist_n);
        char a[64], b[64], t[400];
        int files = 0;
        for (int i = 0; i < g_np; i++) files += g_p[i].files;
        snprintf(t, sizeof t, "%d\n%d\n%llu\n%llu:%02llu:%02llu", g_np, files, cpus, uptime / 3600, uptime / 60 % 60,
                 uptime % 60);
        ui_set_text(g_win, ID_TOTALS_V, t);
        fmt_kb(a, sizeof a, mem_total / 1024);
        fmt_kb(b, sizeof b, mem_avail / 1024);
        char rs[32], ts[32];
        fmt_rate(rs, sizeof rs, rx_s);
        fmt_rate(ts, sizeof ts, tx_s);
        snprintf(t, sizeof t, "%s\n%s\n%s\n%s", a, b, rs, ts);
        ui_set_text(g_win, ID_PHYS_V, t);
    }
    char st[160];
    snprintf(st, sizeof st, "Programs: %d        CPU Usage: %d%%        Mem Usage: %lluM / %lluM", g_np,
             (int)(cpu * 100 + 0.5), (mem_total - mem_avail) >> 20, mem_total >> 20);
    ui_set_text(g_win, ID_STATUS, st);
}

static void end_process(void) {
    int sel = ui_get_value(g_win, ID_TABLE);
    if (sel < 0 || sel >= g_np) return;
    const proc *p = NULL;
    for (int i = 0; i < g_np; i++)
        if (g_p[i].id == g_row_id[sel]) p = &g_p[i];
    if (!p) return;
    char q[300];
    snprintf(q, sizeof q,
             "Do you want to end %s.kxe?\n\nIt stops at once: what it has not saved is lost.", p->name);
    if (ui_msgbox(g_win, "Task Manager Warning", q, UI_MB_YES_NO_CANCEL) != UI_YES) return;
    int r = k_kill_id(p->id);
    if (r < 0) {
        snprintf(q, sizeof q, "%s.kxe could not be ended (%d).", p->name, r);
        ui_msgbox(g_win, "Task Manager", q, UI_MB_OK);
    }
    refresh();
}

int main(void) {
    g_win = ui_window("Kestrel Task Manager", g_w, g_h, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    ui_set_icon(g_win, "taskmgr");
    ui_menu(g_win, MENU);
    ui_control(g_win, UI_TABS, 0, 0, 10, 10, "Processes\nPerformance", ID_TABS);
    ui_control(g_win, UI_TABLE, 0, 0, 10, 10, "Image Name\n", ID_TABLE);
    ui_button(g_win, ID_END, 0, 0, 10, 10, "&End Process");
    ui_group(g_win, ID_G_CPU, 0, 0, 10, 10, "CPU Usage");
    ui_group(g_win, ID_G_CPUH, 0, 0, 10, 10, "CPU Usage History");
    ui_group(g_win, ID_G_MEM, 0, 0, 10, 10, "MEM Usage");
    ui_group(g_win, ID_G_MEMH, 0, 0, 10, 10, "Memory Usage History");
    ui_group(g_win, ID_G_NET, 0, 0, 10, 10, "Network");
    ui_group(g_win, ID_G_NETH, 0, 0, 10, 10, "Network History");
    ui_group(g_win, ID_G_TOT, 0, 0, 10, 10, "Totals");
    ui_group(g_win, ID_G_PHYS, 0, 0, 10, 10, "Memory and Network");
    for (int id = ID_CPU_BAR; id <= ID_NET_HIST; id++) ui_canvas(g_win, id, 0, 0, 10, 10);
    ui_label(g_win, ID_TOTALS, 0, 0, 10, 10, "Programs\nOpen files\nProcessors\nUp Time");
    ui_label(g_win, ID_TOTALS_V, 0, 0, 10, 10, "");
    ui_label(g_win, ID_PHYS, 0, 0, 10, 10, "Memory total\nAvailable\nReceived\nSent");
    ui_label(g_win, ID_PHYS_V, 0, 0, 10, 10, "");
    ui_label(g_win, ID_STATUS, 0, 0, 10, 10, "");
    layout(g_w, g_h);
    show_page(0);
    refresh();

    ui_event2 ev;
    unsigned long long next = (unsigned long long)k_now_ms() + (unsigned)g_period;
    for (;;) {
        long long wait = (long long)next - (long long)k_now_ms();
        int r = ui_next(&ev, wait > 0 ? (int)wait : 0);
        if (r < 0) break;
        if (r == 0 || (unsigned long long)k_now_ms() >= next) {
            refresh();
            next = (unsigned long long)k_now_ms() + (unsigned)g_period;
            if (r == 0) continue;
        }
        if (ev.type == UI_EV_CLOSE || ui_clicked(&ev, CMD_EXIT)) break;
        if (ev.type == UI_EV_RESIZE) { layout(ev.x, ev.y); refresh(); continue; }
        if (ev.type != UI_EV_COMMAND) continue;
        switch (ev.id) {
        case ID_TABS: show_page(ev.x); refresh(); break;
        case ID_TABLE: ui_enable(g_win, ID_END, ev.x >= 0); break;
        case ID_END: case CMD_END: end_process(); break;
        case CMD_REFRESH: refresh(); break;
        case CMD_FAST: g_period = 500; break;
        case CMD_NORMAL: g_period = 1000; break;
        case CMD_SLOW: g_period = 4000; break;
        case CMD_ABOUT:
            ui_msgbox(g_win, "About Task Manager",
                      "Kestrel Task Manager\n\nThe programs that run, what they use, and how busy the computer is.",
                      UI_MB_OK);
            break;
        }
    }
    ui_close(g_win);
    return 0;
}
