/* Power Options (KST-236), in the manner of Windows 2000's.
 *
 *   Power Schemes   when the screen turns off (on mains; on a laptop also on
 *                   batteries), as Home/Office Desk, Portable/Laptop,
 *                   Always On or your own
 *   Power Meter     a laptop's battery: how full, charging or not, time
 *                   left, its health (the charge it holds now against when
 *                   it was new), charge cycles, maker
 *   History         a graph of the charge over the last day, week or month
 *                   (the runtime writes it down every minute) and how fast
 *                   it fell on batteries
 *
 * A computer without a battery shows Power Schemes only, and says that it
 * runs on mains. The taskbar's battery opens this (settings power). */
#include "cpl.h"

#define SW 420
#define SH 440
#define PW (SW - 34)
#define GW PW            /* the graph */
#define GH 200

enum { P_SCHEME_L = 1, P_SCHEME, P_GROUP, P_AC_L, P_AC, P_BAT_L, P_BAT, P_SOURCE, P_ICON,
       M_ICON, M_METER, M_BIG, M_TEXT, M_VALS,
       H_RANGE_L, H_RANGE, H_GRAPH, H_TEXT };

/* minutes, as Windows 2000 offers them; 0: never */
static const int MINUTES[] = {1, 2, 3, 5, 10, 15, 20, 25, 30, 45, 60, 120, 180, 240, 300, 0};
#define NMIN (int)(sizeof MINUTES / sizeof MINUTES[0])
static const char MIN_LIST[] = "After 1 min\nAfter 2 mins\nAfter 3 mins\nAfter 5 mins\nAfter 10 mins\nAfter 15 mins\n"
                               "After 20 mins\nAfter 25 mins\nAfter 30 mins\nAfter 45 mins\nAfter 1 hour\nAfter 2 hours\n"
                               "After 3 hours\nAfter 4 hours\nAfter 5 hours\nNever";

typedef struct { const char *name; int ac, bat; } scheme;
static const scheme SCHEMES[] = {
    {"Home/Office Desk", 20, 15}, {"Portable/Laptop", 15, 5}, {"Always On", 0, 0}, {"Presentation", 0, 0},
    {"Max Battery", 15, 1},
};
#define NSCHEMES (int)(sizeof SCHEMES / sizeof SCHEMES[0])

static char g_info[800];
static int g_laptop;

static const char *pw(const char *key, char *out, int n) { return ks_info(g_info, key, out, n); }
static int pw_int(const char *key) { char v[32]; return atoi(pw(key, v, sizeof v)); }
static void pw_read(void) { if (k_power(g_info, sizeof g_info) < 0) g_info[0] = 0; }

static int min_index(int m) {
    for (int i = 0; i < NMIN; i++) if (MINUTES[i] == m) return i;
    int best = 0;
    for (int i = 0; i < NMIN - 1; i++) if (MINUTES[i] <= m) best = i;
    return m <= 0 ? NMIN - 1 : best;
}

static int scheme_of(int ac, int bat) {
    for (int i = 0; i < NSCHEMES; i++) if (SCHEMES[i].ac == ac && (!g_laptop || SCHEMES[i].bat == bat)) return i;
    return -1;
}

/* ---- Power Meter ---- */
static void minutes_text(int m, char *out, int n) {
    if (m < 0) snprintf(out, n, "unknown");
    else if (m < 60) snprintf(out, n, "%d min", m);
    else snprintf(out, n, "%d h %02d min", m / 60, m % 60);
}

static void draw_battery(int win, int id, int pct, int charging) {
    int face = ks_face();
    ui_fill(win, id, 0, 0, 120, 56, face);
    ui_fill(win, id, 4, 6, 100, 44, 0x000000);
    ui_fill(win, id, 104, 18, 8, 20, 0x000000);
    ui_fill(win, id, 7, 9, 94, 38, 0xFFFFFF);
    int w = 94 * K_CLAMP(pct, 0, 100) / 100;
    int c = pct < 10 ? 0xDC0000 : pct < 30 ? 0xE6BE00 : 0x00AA28;
    if (w > 0) ui_fill(win, id, 7, 9, w, 38, c);
    if (charging) /* a bolt: down to the left, across, down to the left */
        for (int d = -2; d <= 2; d++) {
            ui_line(win, id, 64 + d, 11, 52 + d, 29, d == -2 || d == 2 ? 0x000000 : 0xFFE000);
            ui_line(win, id, 52, 28 + d / 2, 62, 28 + d / 2, 0xFFE000);
            ui_line(win, id, 62 + d, 28, 50 + d, 46, d == -2 || d == 2 ? 0x000000 : 0xFFE000);
        }
}

static void meter_refresh(int win) {
    pw_read();
    char left[40], v[64], maker[64], model[64], tech[32], state[32];
    int pct = pw_int("percent"), ac = pw_int("ac"), health = pw_int("health"), cycles = pw_int("cycles");
    pw("state", state, sizeof state);
    int charging = !strcmp(state, "charging");
    minutes_text(pw_int("minutes"), left, sizeof left);
    draw_battery(win, M_METER, pct, charging || ac);
    snprintf(v, sizeof v, "%d %%", pct);
    ui_set_text(win, M_BIG, v);
    const char *what = !strcmp(state, "charging") ? "Charging" : !strcmp(state, "discharging") ? "Running on batteries"
                     : !strcmp(state, "full") ? "Fully charged" : !strcmp(state, "not charging") ? "Plugged in, not charging"
                     : ac ? "Plugged in" : "Running on batteries";
    /* two columns: the names, and their values beside them */
    char names[400] = "Power source:\n", vals[600];
    snprintf(vals, sizeof vals, "%s\n", what);
    size_t o = strlen(vals);
    if (!strcmp(state, "discharging")) strcat(names, "Time left:\n"), o += (size_t)snprintf(vals + o, sizeof vals - o, "%s\n", left);
    else if (charging) strcat(names, "Full in:\n"), o += (size_t)snprintf(vals + o, sizeof vals - o, "%s\n", left);
    long rate = atol(pw("rate_mw", v, sizeof v));
    if (rate > 0) strcat(names, "Power now:\n"), o += (size_t)snprintf(vals + o, sizeof vals - o, "%.1f W\n", rate / 1000.0);
    long full = atol(pw("full_mwh", v, sizeof v)), design = atol(pw("design_mwh", v, sizeof v));
    strcat(names, "\nBattery health:\n\n");
    if (health >= 0)
        o += (size_t)snprintf(vals + o, sizeof vals - o, "\n%d %%: holds %.1f Wh (%.1f Wh when new)\n%s\n", health, full / 1000.0,
                              design / 1000.0, health >= 80 ? "good" : health >= 60 ? "worn: it holds less than it did" : "worn out: think of a new battery");
    else o += (size_t)snprintf(vals + o, sizeof vals - o, "\nunknown (the battery does not tell)\n\n");
    strcat(names, "Charge cycles:\nBattery:");
    char cyc[40] = "unknown";
    if (cycles > 0) snprintf(cyc, sizeof cyc, "%d", cycles);
    pw("maker", maker, sizeof maker), pw("model", model, sizeof model), pw("technology", tech, sizeof tech);
    snprintf(vals + o, sizeof vals - o, "%s\n%s %s%s%s%s", cyc, maker, model, *tech ? " (" : "", tech, *tech ? ")" : "");
    ui_set_text(win, M_TEXT, names);
    ui_set_text(win, M_VALS, vals);
}

/* ---- History ---- */
static const int RANGES[] = {6 * 3600, 24 * 3600, 7 * 24 * 3600, 30 * 24 * 3600};
#define GX 30            /* the graph's left edge (room for 0..100 %) */
#define GB (GH - 16)     /* its bottom (room for the times) */

static void history_paint(int win, int range_i) {
    int secs = RANGES[K_CLAMP(range_i, 0, 3)];
    int face = ks_face();
    ui_fill(win, H_GRAPH, 0, 0, GW, GH, face);
    int pw_ = GW - GX - 4, ph = GB - 4;
    ui_fill(win, H_GRAPH, GX, 4, pw_, ph, 0xFFFFFF);
    for (int p = 0; p <= 100; p += 25) { /* the lines at 0, 25, 50, 75, 100 % */
        int y = 4 + ph - ph * p / 100;
        ui_fill(win, H_GRAPH, GX, y, pw_, 1, p % 50 ? 0xE8E8E8 : 0xC8C8C8);
        char l[8];
        snprintf(l, sizeof l, "%d%%", p);
        ui_text_at(win, H_GRAPH, 0, y - 6, l, 0x000000);
    }
    int64_t now_ms = k_now_ms();
    long now = (long)(now_ms / 1000);
    long start = now - secs;
    /* the times under it: 4 marks */
    for (int i = 0; i <= 4; i++) {
        long t = start + (long)secs * i / 4;
        kc_tm tm = kc_localtime((int64_t)t * 1000);
        char l[24];
        if (secs <= 24 * 3600) snprintf(l, sizeof l, "%02d:%02d", tm.hour, tm.min);
        else snprintf(l, sizeof l, "%d.%d.", tm.day, tm.month);
        int x = GX + pw_ * i / 4;
        ui_fill(win, H_GRAPH, x, 4 + ph, 1, 3, 0x000000);
        ui_text_at(win, H_GRAPH, K_CLAMP(x - 14, 0, GW - 34), GB + 2, l, 0x000000);
    }
    int need = k_power_history(secs, NULL, 0);
    char *h = need > 1 ? malloc((size_t)need + 1) : NULL;
    if (!h || k_power_history(secs, h, need + 1) < 0) {
        ui_text_at(win, H_GRAPH, GX + 10, 4 + ph / 2 - 6, "No history yet: Kestrel writes the charge down every minute.", 0x808080);
        ui_set_text(win, H_TEXT, "");
        free(h);
        return;
    }
    /* one column each pixel: the last value in it; a gap (the computer was
     * off) breaks the line */
    int px = -1, py = -1;
    long prev_t = 0;
    long gap = K_MAX(5 * 60L, (long)secs / pw_ * 3);
    double drain_pct = 0, drain_s = 0, charge_pct = 0, charge_s = 0;
    long pt = 0;
    int pp = -1;
    char pst[16] = "";
    int lo = 101, hi = -1;
    for (char *l = h; *l;) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        long t = 0;
        int p = -1;
        char st[16] = "";
        char *e1, *e2;
        t = strtol(l, &e1, 10);
        p = e1 > l ? (int)strtol(e1, &e2, 10) : -1;
        if (p >= 0 && e2 > e1) {
            while (*e2 == ' ') e2++;
            snprintf(st, sizeof st, "%s", e2);
        }
        if (p >= 0 && p <= 100 && t >= start) {
            int x = GX + (int)((double)(t - start) * pw_ / secs), y = 4 + ph - ph * p / 100;
            int c = !strcmp(st, "discharging") ? 0x0050C0 : 0x00A030; /* blue on batteries, green on mains */
            if (px >= 0 && t - prev_t <= gap) {
                ui_line(win, H_GRAPH, px, py, x, y, c);
                ui_line(win, H_GRAPH, px, py + 1, x, y + 1, c);
            } else ui_fill(win, H_GRAPH, x, y, 2, 2, c);
            if (pp >= 0 && t - pt <= gap) { /* how fast: on batteries and charging */
                if (!strcmp(pst, "discharging") && p <= pp) drain_pct += pp - p, drain_s += (double)(t - pt);
                if (!strcmp(pst, "charging") && p >= pp) charge_pct += p - pp, charge_s += (double)(t - pt);
            }
            px = x, py = y, prev_t = t, pt = t, pp = p;
            snprintf(pst, sizeof pst, "%s", st);
            lo = K_MIN(lo, p), hi = K_MAX(hi, p);
        }
        if (!nl) break;
        l = nl + 1;
    }
    free(h);
    char t[600], a[200] = "", b[200] = "";
    if (drain_s >= 600 && drain_pct > 0) {
        double per_h = drain_pct * 3600 / drain_s;
        snprintf(a, sizeof a, "On batteries it fell by %.1f %% an hour: a full charge lasts\nabout %.1f hours like this (%.1f h on batteries here).",
                 per_h, 100 / per_h, drain_s / 3600);
    } else snprintf(a, sizeof a, "It did not run on batteries long enough here to tell how\nfast it falls.");
    if (charge_s >= 600 && charge_pct > 0) snprintf(b, sizeof b, "\nCharging: %.0f %% an hour.", charge_pct * 3600 / charge_s);
    if (hi >= 0) snprintf(t, sizeof t, "%s%s\nBetween %d %% and %d %%. Blue: on batteries; green: plugged in.", a, b, lo, hi);
    else snprintf(t, sizeof t, "No charge was written down in this time.");
    ui_set_text(win, H_TEXT, t);
}

int cpl_power(void) {
    pw_read();
    g_laptop = pw_int("battery") == 1;
    ks_sheet s;
    if (ks_open(&s, "Power Options Properties", SW, SH, g_laptop ? "Power Schemes\nPower Meter\nHistory" : "Power Schemes") < 0) return 1;
    int ac_min = cpl_get_int("monitor_off", 0), bat_min = cpl_get_int("monitor_off_battery", 0);
    ks_on(&s, 0);
    ks_icon(&s, 0, 0, KI_POWER, P_ICON);
    ks_add(&s, UI_LABEL, 48, 0, PW - 48, 44,
           "Choose the power scheme with the settings best for this\ncomputer. Changing the settings below changes the scheme.", P_SCHEME_L);
    char list[400] = "";
    for (int i = 0; i < NSCHEMES; i++) strcat(list, SCHEMES[i].name), strcat(list, "\n");
    strcat(list, "(your own)");
    ks_add(&s, UI_COMBO, 0, 52, PW, 21, list, P_SCHEME);
    int sc = scheme_of(ac_min, bat_min);
    ui_set_value(s.win, P_SCHEME, sc >= 0 ? sc : NSCHEMES);
    ks_add(&s, UI_GROUP, 0, 88, PW, g_laptop ? 104 : 72, "Settings for this power scheme", P_GROUP);
    ks_add(&s, UI_LABEL, 12, g_laptop ? 110 : 114, 160, g_laptop ? 32 : 18, g_laptop ? "Turn off monitor:\n  when plugged in" : "Turn off &monitor:", P_AC_L);
    ks_add(&s, UI_COMBO, 180, 110, PW - 196, 21, MIN_LIST, P_AC);
    ui_set_value(s.win, P_AC, min_index(ac_min));
    if (g_laptop) {
        ks_add(&s, UI_LABEL, 12, 152, 160, 32, "Turn off monitor:\n  running on batteries", P_BAT_L);
        ks_add(&s, UI_COMBO, 180, 152, PW - 196, 21, MIN_LIST, P_BAT);
        ui_set_value(s.win, P_BAT, min_index(bat_min));
    }
    ks_add(&s, UI_LABEL, 0, g_laptop ? 206 : 172, PW, 60,
           g_laptop ? "" : "This computer has no battery: it runs on mains power.\n"
                           "The screen turns dark after the time above without\nkeyboard or mouse.", P_SOURCE);
    if (g_laptop) {
        ks_on(&s, 1);
        ks_add(&s, UI_CANVAS, 0, 0, 120, 56, "", M_METER);
        ks_add(&s, UI_LABEL, 132, 16, 120, 24, "", M_BIG);
        ks_add(&s, UI_LABEL, 0, 70, 110, 230, "", M_TEXT);
        ks_add(&s, UI_LABEL, 110, 70, PW - 110, 230, "", M_VALS);
        meter_refresh(s.win);
        ks_on(&s, 2);
        ks_add(&s, UI_LABEL, 0, 3, 60, 18, "&Show:", H_RANGE_L);
        ks_add(&s, UI_COMBO, 60, 0, 160, 21, "Last 6 hours\nLast 24 hours\nLast 7 days\nLast 30 days", H_RANGE);
        ui_set_value(s.win, H_RANGE, 1);
        ks_add(&s, UI_CANVAS, 0, 30, GW, GH, "", H_GRAPH);
        ks_add(&s, UI_LABEL, 0, 36 + GH, PW, 70, "", H_TEXT);
        history_paint(s.win, 1);
    }
    ks_show(&s, 0);
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, g_laptop ? 5000 : -1);
        if (r < 0) { /* every 5 s: the meter, and the graph a minute later */
            static int ticks;
            if (g_laptop) {
                meter_refresh(s.win);
                if (++ticks % 12 == 0) history_paint(s.win, ui_get_value(s.win, H_RANGE));
            }
            continue;
        }
        if (r == KS_CANCEL) break;
        if (r == KS_OK || r == KS_APPLY) {
            int a = MINUTES[K_CLAMP(ui_get_value(s.win, P_AC), 0, NMIN - 1)];
            int rc = cpl_set_int("monitor_off", a);
            if (g_laptop) rc = rc ? rc : cpl_set_int("monitor_off_battery", MINUTES[K_CLAMP(ui_get_value(s.win, P_BAT), 0, NMIN - 1)]);
            if (rc < 0) cpl_fail(s.win, "Power Options", "The power scheme cannot be saved.", rc);
            ks_applied(&s);
            if (r == KS_OK) break;
            continue;
        }
        if (r != KS_NONE || ev.type != UI_EV_COMMAND) continue;
        if (ev.id == P_SCHEME && ev.x >= 0 && ev.x < NSCHEMES) {
            ui_set_value(s.win, P_AC, min_index(SCHEMES[ev.x].ac));
            if (g_laptop) ui_set_value(s.win, P_BAT, min_index(SCHEMES[ev.x].bat));
            ks_changed(&s);
        } else if (ev.id == P_AC || ev.id == P_BAT) {
            int ac = MINUTES[K_CLAMP(ui_get_value(s.win, P_AC), 0, NMIN - 1)];
            int bat = g_laptop ? MINUTES[K_CLAMP(ui_get_value(s.win, P_BAT), 0, NMIN - 1)] : 0;
            int i = scheme_of(ac, bat);
            ui_set_value(s.win, P_SCHEME, i >= 0 ? i : NSCHEMES);
            ks_changed(&s);
        } else if (ev.id == H_RANGE && ev.x >= 0) history_paint(s.win, ev.x);
    }
    ui_close(s.win);
    return 0;
}
