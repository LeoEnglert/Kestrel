/* Date/Time Properties and Regional Options (KST-166). */
#include "cpl.h"

#define SW 400
#define SH 400
#define PW (SW - 34)

/* ---- Date/Time: Date & Time (set the clock), Time Zone ---- */
enum { T_G1 = 1, T_NOW, T_DATE_L, T_DATE, T_TIME_L, T_TIME, T_NOTE, T_ZONE_L, T_ZONES, T_ZONE_NOW };

static char *g_zones;
static int g_nzones;

static const char *zone_at(int i, char *out, int n) {
    const char *p = g_zones;
    for (int k = 0; p && *p && k < i; k++) p += strcspn(p, "\n") + 1;
    snprintf(out, (size_t)n, "%.*s", p ? (int)strcspn(p, "\n") : 0, p ? p : "");
    return out;
}

static void show_now(int win) {
    kc_tm tm = kc_localtime(k_now_ms());
    static const char *D[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *M[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September",
                              "October", "November", "December"};
    char t[120];
    snprintf(t, sizeof t, "%s, %d %s %d     %02d:%02d:%02d", D[tm.wday], tm.day, M[(tm.month + 11) % 12], tm.year,
             tm.hour, tm.min, tm.sec);
    ui_set_text(win, T_NOW, t);
}

int cpl_time(void) {
    ks_sheet s;
    if (ks_open(&s, "Date/Time Properties", SW, SH, "Date & Time\nTime Zone") < 0) return 1;
    int admin = ks_admin();
    ks_on(&s, 0);
    ks_add(&s, UI_GROUP, 0, 0, PW, 70, "Now", T_G1);
    ks_add(&s, UI_LABEL, 14, 30, PW - 28, 20, "", T_NOW);
    kc_tm tm = kc_localtime(k_now_ms());
    char d[32], t[32];
    snprintf(d, sizeof d, "%04d-%02d-%02d", tm.year, tm.month, tm.day);
    snprintf(t, sizeof t, "%02d:%02d:%02d", tm.hour, tm.min, tm.sec);
    ks_add(&s, UI_LABEL, 0, 92, 80, 18, "&Date:", T_DATE_L);
    ks_add(&s, UI_FIELD, 80, 89, 120, 22, d, T_DATE);
    ks_add(&s, UI_LABEL, 0, 124, 80, 18, "&Time:", T_TIME_L);
    ks_add(&s, UI_FIELD, 80, 121, 120, 22, t, T_TIME);
    ks_add(&s, UI_LABEL, 0, 160, PW, 40, "Type the date as year-month-day and the time as hours:minutes:seconds\n"
                                         "and press Apply. The computer's own clock is set too.", T_NOTE);
    ks_on(&s, 1);
    ks_add(&s, UI_LABEL, 0, 0, PW, 18, "", T_ZONE_NOW);
    ks_add(&s, UI_LABEL, 0, 24, PW, 18, "Choose your &time zone:", T_ZONE_L);
    int need = k_timezones(NULL, 0);
    g_zones = malloc((size_t)(need > 0 ? need : 0) + 16);
    if (k_timezones(g_zones, need + 1) < 0) strcpy(g_zones, "UTC\n");
    for (char *p = g_zones; *p; p++) g_nzones += *p == '\n';
    ks_add(&s, UI_LIST, 0, 46, PW, 240, g_zones, T_ZONES);
    char tz[80], z[80], line[120];
    cpl_info("timezone", tz, sizeof tz);
    snprintf(line, sizeof line, "Time zone now: %s", tz);
    ui_set_text(s.win, T_ZONE_NOW, line);
    for (int i = 0; i < g_nzones; i++)
        if (!strcmp(zone_at(i, z, sizeof z), tz)) ui_set_value(s.win, T_ZONES, i);
    if (!admin) {
        int ids[] = {T_DATE, T_TIME, T_ZONES};
        for (int i = 0; i < 3; i++) ui_enable(s.win, ids[i], 0);
    }
    ks_show(&s, 0);
    show_now(s.win);
    int date_changed = 0, zone_changed = 0;
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, 1000);
        show_now(s.win);
        if (r < 0) continue;
        if (r == KS_CANCEL) break;
        if (r == KS_OK || r == KS_APPLY) {
            if (date_changed) {
                char v[64];
                ui_get_text(s.win, T_DATE, d, sizeof d), ui_get_text(s.win, T_TIME, t, sizeof t);
                snprintf(v, sizeof v, "%s %s", d, t);
                int rc = k_setting_set("clock", v);
                if (rc < 0) { cpl_fail(s.win, "Date/Time Properties", "The clock cannot be set: type the date as 2026-12-31 and the time as 13:45:00.", rc); continue; }
                date_changed = 0;
            }
            if (zone_changed) {
                int i = ui_get_value(s.win, T_ZONES);
                int rc = i >= 0 ? k_set_timezone(zone_at(i, z, sizeof z)) : 0;
                if (rc < 0) cpl_fail(s.win, "Date/Time Properties", "The time zone cannot be set.", rc);
                cpl_info("timezone", tz, sizeof tz);
                snprintf(line, sizeof line, "Time zone now: %s", tz);
                ui_set_text(s.win, T_ZONE_NOW, line);
                zone_changed = 0;
            }
            ks_applied(&s);
            if (r == KS_OK) break;
            continue;
        }
        if (r != KS_NONE || ev.type != UI_EV_COMMAND) continue;
        if (ev.id == T_DATE || ev.id == T_TIME) date_changed = 1, ks_changed(&s);
        if (ev.id == T_ZONES) zone_changed = 1, ks_changed(&s);
    }
    ui_close(s.win);
    return 0;
}

/* ---- Regional Options: Locale, Time, Date, Numbers ---- */
enum { R_L1 = 1, R_LOCALE, R_L2, R_TIME, R_TIME_EX, R_L3, R_DATE, R_DATE_EX, R_L4, R_DEC, R_L5, R_THOU, R_NUM_EX, R_LANG_L, R_LANG, R_LANG_NOTE };

static const struct { const char *name, *key, *time, *date, *dec, *thou; } LOCALES[] = {
    {"German (Germany)", "de-DE", "HH:mm:ss", "dd.MM.yyyy", ",", "."},
    {"English (United States)", "en-US", "h:mm:ss tt", "MM/dd/yyyy", ".", ","},
    {"English (United Kingdom)", "en-GB", "HH:mm:ss", "dd/MM/yyyy", ".", ","},
};
static const char *const TIMES[] = {"HH:mm:ss", "H:mm:ss", "h:mm:ss tt", "hh:mm:ss tt"};
static const char *const DATES[] = {"dd.MM.yyyy", "MM/dd/yyyy", "dd/MM/yyyy", "yyyy-MM-dd"};
static const char *const SEPS[] = {",", ".", " "};

static int index_of(const char *const *list, int n, const char *v) {
    for (int i = 0; i < n; i++) if (!strcmp(list[i], v)) return i;
    return 0;
}

static void examples(int win) {
    kc_tm tm = kc_localtime(k_now_ms());
    char t[64], d[64], n[64];
    int ti = ui_get_value(win, R_TIME), di = ui_get_value(win, R_DATE);
    int h12 = tm.hour % 12 ? tm.hour % 12 : 12;
    switch (ti) {
    case 1: snprintf(t, sizeof t, "Example: %d:%02d:%02d", tm.hour, tm.min, tm.sec); break;
    case 2: snprintf(t, sizeof t, "Example: %d:%02d:%02d %s", h12, tm.min, tm.sec, tm.hour < 12 ? "AM" : "PM"); break;
    case 3: snprintf(t, sizeof t, "Example: %02d:%02d:%02d %s", h12, tm.min, tm.sec, tm.hour < 12 ? "AM" : "PM"); break;
    default: snprintf(t, sizeof t, "Example: %02d:%02d:%02d", tm.hour, tm.min, tm.sec);
    }
    switch (di) {
    case 1: snprintf(d, sizeof d, "Example: %02d/%02d/%04d", tm.month, tm.day, tm.year); break;
    case 2: snprintf(d, sizeof d, "Example: %02d/%02d/%04d", tm.day, tm.month, tm.year); break;
    case 3: snprintf(d, sizeof d, "Example: %04d-%02d-%02d", tm.year, tm.month, tm.day); break;
    default: snprintf(d, sizeof d, "Example: %02d.%02d.%04d", tm.day, tm.month, tm.year);
    }
    const char *dec = SEPS[K_CLAMP(ui_get_value(win, R_DEC), 0, 2)], *th = SEPS[K_CLAMP(ui_get_value(win, R_THOU), 0, 2)];
    snprintf(n, sizeof n, "Example: 123%s456%s789%s25", th, th, dec);
    ui_set_text(win, R_TIME_EX, t), ui_set_text(win, R_DATE_EX, d), ui_set_text(win, R_NUM_EX, n);
}

int cpl_regional(void) {
    ks_sheet s;
    if (ks_open(&s, "Regional Options", SW, SH, "General\nTime\nDate\nNumbers") < 0) return 1;
    char v[64], list[512] = "";
    ks_on(&s, 0);
    ks_add(&s, UI_LABEL, 0, 0, PW, 36, "Your locale (location): it sets how numbers, times\nand dates are shown, here and in the taskbar.", R_L1);
    for (unsigned i = 0; i < sizeof LOCALES / sizeof LOCALES[0]; i++) strcat(list, LOCALES[i].name), strcat(list, "\n");
    ks_add(&s, UI_COMBO, 0, 44, 260, 21, list, R_LOCALE);
    k_setting_get("locale", v, sizeof v);
    for (unsigned i = 0; i < sizeof LOCALES / sizeof LOCALES[0]; i++) if (!strcmp(v, LOCALES[i].key)) ui_set_value(s.win, R_LOCALE, (int)i);
    /* the language of menus and dialogs (KST-56): /system/lang tables */
    ks_add(&s, UI_LABEL, 0, 84, PW, 18, "&Language of menus and dialogs:", R_LANG_L);
    ks_add(&s, UI_COMBO, 0, 104, 260, 21, "English\nDeutsch (German)", R_LANG);
    ks_add(&s, UI_LABEL, 0, 132, PW, 32, "Programs started from now on use it; open ones keep\ntheir words until they start again.", R_LANG_NOTE);
    k_setting_get("language", v, sizeof v);
    ui_set_value(s.win, R_LANG, !strcmp(v, "de"));
    ks_on(&s, 1);
    ks_add(&s, UI_LABEL, 0, 0, PW, 18, "&Time format:", R_L2);
    ks_add(&s, UI_COMBO, 0, 20, 200, 21, "HH:mm:ss\nH:mm:ss\nh:mm:ss tt\nhh:mm:ss tt", R_TIME);
    ks_add(&s, UI_LABEL, 0, 52, PW, 18, "", R_TIME_EX);
    k_setting_get("time_format", v, sizeof v);
    ui_set_value(s.win, R_TIME, index_of(TIMES, 4, v));
    ks_on(&s, 2);
    ks_add(&s, UI_LABEL, 0, 0, PW, 18, "Short &date format:", R_L3);
    ks_add(&s, UI_COMBO, 0, 20, 200, 21, "dd.MM.yyyy\nMM/dd/yyyy\ndd/MM/yyyy\nyyyy-MM-dd", R_DATE);
    ks_add(&s, UI_LABEL, 0, 52, PW, 18, "", R_DATE_EX);
    k_setting_get("date_format", v, sizeof v);
    ui_set_value(s.win, R_DATE, index_of(DATES, 4, v));
    ks_on(&s, 3);
    ks_add(&s, UI_LABEL, 0, 3, 160, 18, "&Decimal symbol:", R_L4);
    ks_add(&s, UI_COMBO, 170, 0, 80, 21, ", (comma)\n. (point)\n(space)", R_DEC);
    ks_add(&s, UI_LABEL, 0, 35, 160, 18, "Digit &grouping symbol:", R_L5);
    ks_add(&s, UI_COMBO, 170, 32, 80, 21, ", (comma)\n. (point)\n(space)", R_THOU);
    ks_add(&s, UI_LABEL, 0, 70, PW, 18, "", R_NUM_EX);
    k_setting_get("decimal", v, sizeof v);
    ui_set_value(s.win, R_DEC, index_of(SEPS, 3, v));
    k_setting_get("thousands", v, sizeof v);
    ui_set_value(s.win, R_THOU, index_of(SEPS, 3, v));
    examples(s.win);
    ks_show(&s, 0);
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, -1);
        if (r < 0) continue;
        if (r == KS_CANCEL) break;
        if (r == KS_OK || r == KS_APPLY) {
            int l = K_MAX(0, ui_get_value(s.win, R_LOCALE));
            k_setting_set("locale", LOCALES[l].key);
            k_setting_set("time_format", TIMES[K_CLAMP(ui_get_value(s.win, R_TIME), 0, 3)]);
            k_setting_set("date_format", DATES[K_CLAMP(ui_get_value(s.win, R_DATE), 0, 3)]);
            k_setting_set("decimal", SEPS[K_CLAMP(ui_get_value(s.win, R_DEC), 0, 2)]);
            k_setting_set("thousands", SEPS[K_CLAMP(ui_get_value(s.win, R_THOU), 0, 2)]);
            k_setting_set("language", ui_get_value(s.win, R_LANG) == 1 ? "de" : "en");
            ks_applied(&s);
            if (r == KS_OK) break;
            continue;
        }
        if (r != KS_NONE || ev.type != UI_EV_COMMAND) continue;
        if (ev.id == R_LOCALE && ev.x >= 0) { /* a locale brings its formats */
            ui_set_value(s.win, R_TIME, index_of(TIMES, 4, LOCALES[ev.x].time));
            ui_set_value(s.win, R_DATE, index_of(DATES, 4, LOCALES[ev.x].date));
            ui_set_value(s.win, R_DEC, index_of(SEPS, 3, LOCALES[ev.x].dec));
            ui_set_value(s.win, R_THOU, index_of(SEPS, 3, LOCALES[ev.x].thou));
        }
        examples(s.win);
        ks_changed(&s);
    }
    ui_close(s.win);
    return 0;
}
