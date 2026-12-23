/* System Properties, Network, Permissions of programs (KST-166). */
#include "cpl.h"

#define SW 420
#define SH 440
#define PW (SW - 34)

/* ---- System: General, Computer Name, Hardware (Device Manager) ---- */
enum { Y_ICON = 1, Y_TEXT, Y_NAME_L, Y_NAME, Y_NAME_BTN, Y_NAME_NOTE, Y_DEV_L, Y_DEV, Y_ICON2 };

int cpl_system(void) {
    ks_sheet s;
    if (ks_open_ex(&s, "System Properties", SW, SH, "General\nComputer Name\nHardware", 0) < 0) return 1;
    char ver[64], cpus[16], mt[32], mf[32], v[64], user[64], scr[32], up[32], disk[64] = "", t[900];
    cpl_info("version", ver, sizeof ver), cpl_info("cpus", cpus, sizeof cpus), cpl_info("user", user, sizeof user);
    cpl_info("screen", scr, sizeof scr);
    kc_human(atoll(cpl_info("mem_total", v, sizeof v)), mt, sizeof mt);
    kc_human(atoll(cpl_info("mem_free", v, sizeof v)), mf, sizeof mf);
    long u = atol(cpl_info("uptime", v, sizeof v));
    snprintf(up, sizeof up, "%ld h %02ld min", u / 3600, u / 60 % 60);
    int64_t b[2];
    if (k_space("/", b) == 0) {
        char s1[32], s2[32];
        kc_human(b[1], s1, sizeof s1), kc_human(b[0], s2, sizeof s2);
        snprintf(disk, sizeof disk, "%s free of %s", s1, s2);
    }
    char cpu[200] = "";
    {   /* the processor's name, from the device list */
        static char devs[16384];
        if (k_devices(devs, sizeof devs) >= 0 && !strncmp(devs, "Processors\t", 11))
            snprintf(cpu, sizeof cpu, "%.*s", (int)strcspn(devs + 11, "\n"), devs + 11);
    }
    ks_on(&s, 0);
    ks_icon(&s, 0, 0, KI_COMPUTER, Y_ICON);
    snprintf(t, sizeof t,
             "System:\n    Kestrel %s\n    on the Linux kernel; every program verified\n\n"
             "Signed in:\n    %s\n\n"
             "Computer:\n    %s\n    %s processor(s), %s memory (%s free)\n    Disk: %s\n    Screen: %s\n\n"
             "Running for %s. The whole source of this system is in\n/system/src.",
             ver, user, *cpu ? cpu : "Processor", cpus, mt, mf, disk, scr, up);
    ks_add(&s, UI_LABEL, 48, 0, PW - 48, 300, t, Y_TEXT);
    ks_on(&s, 1);
    ks_icon(&s, 0, 0, KI_NETWORK, Y_ICON2);
    ks_add(&s, UI_LABEL, 48, 0, PW - 48, 36, "Kestrel uses this name for the computer on the network.", Y_NAME_NOTE);
    ks_add(&s, UI_LABEL, 0, 52, 120, 18, "Computer &name:", Y_NAME_L);
    if (k_setting_get("hostname", v, sizeof v) < 0) snprintf(v, sizeof v, "kestrel");
    ks_add(&s, UI_FIELD, 120, 49, 160, 22, v, Y_NAME);
    ks_add(&s, UI_BUTTON, 290, 48, 80, 23, "&Change", Y_NAME_BTN);
    if (!ks_admin()) ui_enable(s.win, Y_NAME, 0), ui_enable(s.win, Y_NAME_BTN, 0);
    ks_on(&s, 2);
    ks_add(&s, UI_LABEL, 0, 0, PW, 18, "Device Manager: the hardware Kestrel found.", Y_DEV_L);
    static char devs[16384];
    char *table = malloc(20000);
    snprintf(table, 20000, "Kind:170\tDevice\n");
    if (k_devices(devs, sizeof devs) >= 0) strncat(table, devs, 20000 - strlen(table) - 1);
    ks_add(&s, UI_TABLE, 0, 22, PW, 300, table, Y_DEV);
    free(table);
    ks_show(&s, 0);
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, -1);
        if (r < 0) continue;
        if (r == KS_CANCEL || r == KS_OK) break;
        if (r == KS_NONE && ev.type == UI_EV_COMMAND && ev.id == Y_NAME_BTN) {
            ui_get_text(s.win, Y_NAME, v, sizeof v);
            int rc = k_setting_set("hostname", v);
            if (rc == -22) ui_msgbox(s.win, "System Properties", "A computer name has letters, digits and - (up to 63).", UI_MB_OK);
            else if (rc < 0) cpl_fail(s.win, "System Properties", "The name cannot be changed.", rc);
            else ui_msgbox(s.win, "System Properties", "The computer is now called that.", UI_MB_OK);
        }
    }
    ui_close(s.win);
    return 0;
}

/* ---- Network ---- */
enum { N_ICON = 1, N_STATE, N_G1, N_TEXT, N_REFRESH, N_G2, N_WIFI, N_WSTATE, N_LIST, N_CONNECT, N_FORGET, N_SCAN, N_NOTE };

static void net_refresh(int win) {
    char st[256], t[700];
    if (k_net_status(st, sizeof st) < 0) { ui_set_text(win, N_TEXT, "The network cannot be read."); return; }
    char state[32] = "", ip[32] = "", gw[32] = "", dns[32] = "";
    int n = 0;
    for (char *p = st, *w[4] = {state, ip, gw, dns}; *p && n < 4; n++) {
        size_t l = strcspn(p, " ");
        snprintf(w[n], 32, "%.*s", (int)l, p);
        p += l;
        while (*p == ' ') p++;
    }
    if (!strcmp(state, "up")) {
        ui_set_text(win, N_STATE, "Connected");
        snprintf(t, sizeof t, "Address:    %s\nGateway:    %s\nDNS server: %s\n\nThe address came from the network (DHCP).", ip, gw, dns);
    } else {
        ui_set_text(win, N_STATE, "Not connected");
        const char *why = strchr(st, ' ') ? strchr(st, ' ') + 1 : st;
        snprintf(t, sizeof t, "%s\n\nTo connect: join a Wi-Fi network (the Wi-Fi tab), plug in\na network cable or a USB network adapter, or share your\n"
                              "phone's internet over USB (\"USB tethering\"). Kestrel\nfinds a cable or phone by itself.", why);
    }
    ui_set_text(win, N_TEXT, t);
}

/* ---- Wi-Fi (KST-184) ---- */
#define MAXW 64
static char g_wssid[MAXW][128], g_wsec[MAXW][8];
static int g_wsaved[MAXW], g_nw, g_wifi_ok = 1, g_wrong; /* g_wrong: the last try failed for its password */

static void wifi_status(int win) {
    char st[512], v[160], t[400];
    int rc = k_wifi("status", "", "", st, sizeof st);
    if (rc == -19 || (rc >= 0 && !strncmp(st, "state=none", 10))) {
        g_wifi_ok = 0;
        ui_set_text(win, N_WSTATE, "This computer has no Wi-Fi adapter Kestrel can use.");
        return;
    }
    if (rc < 0) { ui_set_text(win, N_WSTATE, "Wi-Fi cannot be read."); return; }
    g_wifi_ok = 1;
    g_wrong = strstr(st, "state=wrong-password") != NULL;
    char state[32], ssid[128], sig[16], ip[32];
    snprintf(state, sizeof state, "%s", ks_info(st, "state", v, sizeof v));
    snprintf(ssid, sizeof ssid, "%s", ks_info(st, "ssid", v, sizeof v));
    snprintf(sig, sizeof sig, "%s", ks_info(st, "signal", v, sizeof v));
    snprintf(ip, sizeof ip, "%s", ks_info(st, "ip", v, sizeof v));
    if (!strcmp(state, "connected"))
        snprintf(t, sizeof t, "Connected to \"%s\" (signal %s%%)%s%s", ssid, sig, *ip ? ", address " : ", asking for an address...", ip);
    else if (!strcmp(state, "connecting")) snprintf(t, sizeof t, "Connecting...");
    else if (!strcmp(state, "wrong-password")) snprintf(t, sizeof t, "Could not join: the password is probably wrong.");
    else if (!strcmp(state, "scanning")) snprintf(t, sizeof t, "Looking for networks...");
    else if (!strcmp(state, "off")) snprintf(t, sizeof t, "Wi-Fi is starting...");
    else snprintf(t, sizeof t, "Not connected. Pick a network and press Connect.");
    ui_set_text(win, N_WSTATE, t);
}

static void wifi_list(int win) {
    if (!g_wifi_ok) return;
    static char out[16384];
    char keep[128] = "";
    int sel = ui_get_value(win, N_LIST);
    if (sel >= 0 && sel < g_nw) snprintf(keep, sizeof keep, "%s", g_wssid[sel]);
    if (k_wifi("list", "", "", out, sizeof out) < 0) return;
    static char t[MAXW * 200];
    int o = snprintf(t, sizeof t, "Network:190\tSignal:60\tSecurity:70\t\n"), newsel = -1;
    g_nw = 0;
    for (char *l = out, *nl; l && *l && g_nw < MAXW; l = nl) {
        nl = strchr(l, '\n');
        if (nl) *nl++ = 0;
        char *f[4] = {l};
        int k = 1;
        for (char *p = l; *p && k < 4; p++)
            if (*p == '\t') { *p = 0; f[k++] = p + 1; }
        if (k < 4) continue;
        snprintf(g_wssid[g_nw], 128, "%s", f[3]);
        snprintf(g_wsec[g_nw], 8, "%s", f[1]);
        g_wsaved[g_nw] = atoi(f[2]);
        int pct = atoi(f[0]);
        const char *bars = pct >= 75 ? "||||" : pct >= 50 ? "|||" : pct >= 25 ? "||" : "|";
        o += snprintf(t + o, sizeof t - (size_t)o, "%s%s\t%s %d%%\t%s\n", f[3], g_wsaved[g_nw] ? "  (saved)" : "", bars, pct,
                      !strcmp(f[1], "open") ? "none" : f[1]);
        if (!strcmp(keep, f[3])) newsel = g_nw;
        g_nw++;
    }
    ui_set_text(win, N_LIST, t);
    ui_set_value(win, N_LIST, newsel);
    ui_enable(win, N_CONNECT, newsel >= 0);
    ui_enable(win, N_FORGET, newsel >= 0 && g_wsaved[newsel]);
}

/* the password (and for 802.1X the user name) in a small window; 1 = OK */
static int ask_password(int parent, const char *ssid, int enterprise, char *user, int ucap, char *pw, int pcap) {
    enum { D_TEXT = 1, D_UL, D_USER, D_PL, D_PW, D_SHOW, D_PWV, D_OK, D_CANCEL };
    int h = enterprise ? 176 : 146, y = 46;
    char title[180];
    snprintf(title, sizeof title, "Connect to %s", ssid);
    int w = ui_window(title, 340, h, UI_CLIENT_SIZE);
    if (w < 0) return 0;
    ui_set_icon(w, "network");
    char t[220];
    snprintf(t, sizeof t, "\"%s\" needs %s.", ssid, enterprise ? "your user name and password" : "its password (network key)");
    ui_label(w, D_TEXT, 12, 12, 316, 30, t);
    if (enterprise) {
        ui_label(w, D_UL, 12, y + 3, 90, 16, "&User name:");
        ui_field(w, D_USER, 104, y, 224, 22, "");
        y += 30;
    }
    ui_label(w, D_PL, 12, y + 3, 90, 16, "&Password:");
    ui_password(w, D_PW, 104, y, 224, 22);
    ui_field(w, D_PWV, 104, y, 224, 22, "");
    ui_show(w, D_PWV, 0);
    ui_check(w, D_SHOW, 104, y + 28, 200, 18, "&Show characters", 0);
    ui_button(w, D_OK, 172, h - 33, 75, 23, "Connect");
    ui_button(w, D_CANCEL, 253, h - 33, 75, 23, "Cancel");
    ui_set_value(w, D_OK, 1);
    ui_enable(parent, KS_ID_OK, 0);
    int ok = 0, shown = 0;
    ui_event2 ev;
    while (ui_next(&ev, -1) > 0) {
        if (ev.win != w) continue;
        if (ev.type == UI_EV_CLOSE || ui_clicked(&ev, D_CANCEL)) break;
        if (ui_clicked(&ev, D_SHOW)) { /* the same text in a visible or a hidden field */
            char cur[160];
            ui_get_text(w, shown ? D_PWV : D_PW, cur, sizeof cur);
            shown = ui_get_value(w, D_SHOW);
            ui_set_text(w, shown ? D_PWV : D_PW, cur);
            ui_show(w, D_PWV, shown);
            ui_show(w, D_PW, !shown);
            memset(cur, 0, sizeof cur);
            continue;
        }
        if (ui_clicked(&ev, D_OK) || ui_clicked(&ev, D_PW) || ui_clicked(&ev, D_PWV)) {
            ui_get_text(w, shown ? D_PWV : D_PW, pw, pcap);
            if (enterprise) ui_get_text(w, D_USER, user, ucap);
            int pl = (int)strlen(pw);
            if (!enterprise && (pl < 8 || pl > 63)) {
                ui_msgbox(w, "Connect", "A Wi-Fi password has 8 to 63 characters.", UI_MB_OK);
                continue;
            }
            ok = 1;
            break;
        }
    }
    ui_close(w);
    ui_enable(parent, KS_ID_OK, 1);
    return ok;
}

static void wifi_connect(int win) {
    int i = ui_get_value(win, N_LIST);
    if (i < 0 || i >= g_nw) return;
    char user[128] = "", pw[160] = "", both[300] = "";
    int enterprise = !strcmp(g_wsec[i], "802.1X");
    if (!strcmp(g_wsec[i], "WEP")) {
        ui_msgbox(win, "Wi-Fi", "This network uses WEP, an old encryption that can be broken in minutes.\nKestrel does not join it.", UI_MB_OK);
        return;
    }
    int ask = strcmp(g_wsec[i], "open") && (!g_wsaved[i] || g_wrong); /* a saved one asks again after a wrong password */
    if (ask && !ask_password(win, g_wssid[i], enterprise, user, sizeof user, pw, sizeof pw))
        return;
    if (enterprise && ask) snprintf(both, sizeof both, "%s\n%s", user, pw);
    else snprintf(both, sizeof both, "%s", pw);
    /* a saved network keeps its password: an empty one is not sent */
    int rc = g_wsaved[i] && !*both ? k_wifi("connect", g_wssid[i], "", NULL, 0) : k_wifi("connect", g_wssid[i], both, NULL, 0);
    memset(pw, 0, sizeof pw), memset(both, 0, sizeof both);
    if (rc < 0) cpl_fail(win, "Wi-Fi", "Kestrel cannot join this network.", rc);
    ui_set_text(win, N_WSTATE, "Connecting...");
}

int cpl_network(void) {
    ks_sheet s;
    if (ks_open_ex(&s, "Network", SW, SH, "Connection\nWi-Fi", 0) < 0) return 1;
    ui_set_icon(s.win, "network");
    ks_on(&s, 0);
    ks_icon(&s, 0, 0, KI_NETWORK, N_ICON);
    ks_add(&s, UI_LABEL, 48, 8, PW - 48, 20, "", N_STATE);
    ks_add(&s, UI_GROUP, 0, 44, PW, 200, "Connection", N_G1);
    ks_add(&s, UI_LABEL, 12, 66, PW - 24, 170, "", N_TEXT);
    ks_add(&s, UI_BUTTON, PW - 90, 254, 90, 23, "&Refresh", N_REFRESH);
    ks_on(&s, 1);
    ks_add(&s, UI_LABEL, 0, 4, PW, 32, "", N_WSTATE);
    ks_add(&s, UI_LABEL, 0, 40, PW, 16, "&Networks in range:", N_WIFI);
    ks_add(&s, UI_TABLE, 0, 58, PW, 220, "Network:190\tSignal:60\tSecurity:70\t\n", N_LIST);
    ks_add(&s, UI_BUTTON, 0, 286, 90, 23, "&Connect...", N_CONNECT);
    ks_add(&s, UI_BUTTON, 96, 286, 90, 23, "&Forget", N_FORGET);
    ks_add(&s, UI_BUTTON, PW - 90, 286, 90, 23, "&Look again", N_SCAN);
    ks_add(&s, UI_LABEL, 0, 316, PW, 30, "Kestrel remembers the networks you join and joins them again by itself.", N_NOTE);
    net_refresh(s.win);
    wifi_status(s.win);
    k_wifi("scan", "", "", NULL, 0);
    ks_show(&s, 0);
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, 3000);
        if (r < 0) {
            net_refresh(s.win);
            wifi_status(s.win);
            if (s.page == 1) wifi_list(s.win);
            continue;
        }
        if (r == KS_CANCEL || r == KS_OK) break;
        if (r == KS_PAGE && s.page == 1) { wifi_status(s.win); wifi_list(s.win); }
        if (r != KS_NONE || ev.type != UI_EV_COMMAND) continue;
        switch (ev.id) {
        case N_REFRESH: net_refresh(s.win); break;
        case N_SCAN:
            k_wifi("scan", "", "", NULL, 0);
            ui_set_text(s.win, N_WSTATE, "Looking for networks...");
            break;
        case N_LIST:
            ui_enable(s.win, N_CONNECT, ev.x >= 0);
            ui_enable(s.win, N_FORGET, ev.x >= 0 && ev.x < g_nw && g_wsaved[ev.x]);
            if (ev.y == 1) wifi_connect(s.win); /* double click */
            break;
        case N_CONNECT: wifi_connect(s.win); break;
        case N_FORGET: {
            int i = ui_get_value(s.win, N_LIST);
            if (i < 0 || i >= g_nw) break;
            char q[200];
            snprintf(q, sizeof q, "Forget \"%s\" and its password?", g_wssid[i]);
            if (ui_msgbox(s.win, "Wi-Fi", q, UI_MB_YES_NO_CANCEL) != UI_YES) break;
            int rc = k_wifi("forget", g_wssid[i], "", NULL, 0);
            if (rc < 0) cpl_fail(s.win, "Wi-Fi", "The network cannot be forgotten.", rc);
            wifi_list(s.win);
            break;
        }
        }
    }
    ui_close(s.win);
    return 0;
}

/* ---- Permissions of programs ---- */
enum { Q_L1 = 1, Q_LIST, Q_TEXT, Q_NONE, Q_DEFAULT, Q_ICON };

static char g_pname[256][64];
static char g_pgrants[256][300];
static int g_np;

static const char *explain(const char *tok) {
    static const struct { const char *g, *what; } E[] = {
        {"log", "write to the system log"}, {"time", "read the clock"}, {"ui", "open windows"},
        {"spawn", "start other programs"}, {"net", "use the network"}, {"procs", "see and end other programs"},
        {"policy", "change the permissions of programs"}, {"syslog", "read the system log"},
        {"install", "install programs"}, {"users", "manage users"}, {"session", "sign users in"},
        {"settings", "change keyboard, time and screen"}, {"fs", "use its own folder"},
    };
    for (unsigned i = 0; i < sizeof E / sizeof E[0]; i++) if (!strcmp(E[i].g, tok)) return E[i].what;
    if (!strncmp(tok, "fs:read:", 8)) return "read files";
    if (!strncmp(tok, "fs:write:", 9)) return "change files";
    return "";
}

static void perms_refresh(int win) {
    char *table = strdup("Program:120\tMay\n");
    g_np = 0;
    int err = 0, pos = 0;
    char type, *name, *list = kc_list("/system/programs", &err);
    while (list && (name = kc_next(list, &pos, &type)) && g_np < 256) {
        size_t l = strlen(name);
        if (type != 'f' || l < 5 || strcmp(name + l - 4, ".kxe")) continue;
        snprintf(g_pname[g_np], 64, "%.*s", (int)(l - 4), name);
        if (k_policy_effective(g_pname[g_np], g_pgrants[g_np], 300) < 0) g_pgrants[g_np][0] = 0;
        char row[420];
        snprintf(row, sizeof row, "%s\t%s\n", g_pname[g_np], g_pgrants[g_np]);
        size_t have = strlen(table);
        table = realloc(table, have + strlen(row) + 1);
        strcpy(table + have, row);
        g_np++;
    }
    free(list);
    ui_set_text(win, Q_LIST, table);
    free(table);
}

static void perms_show(int win, int i) {
    if (i < 0 || i >= g_np) return;
    char t[2000], g[300];
    int changed = g_pgrants[i][0] == '*';
    snprintf(g, sizeof g, "%s", g_pgrants[i] + (changed ? 2 : 0));
    snprintf(t, sizeof t, "%s may%s:\n", g_pname[i], changed ? " (changed by an administrator)" : "");
    int any = 0;
    for (char *tok = g; *tok;) {
        size_t n = strcspn(tok, " ,");
        char one[100], line[200];
        snprintf(one, sizeof one, "%.*s", (int)n, tok);
        if (*one) {
            snprintf(line, sizeof line, "  %s%s%s\n", explain(one), *explain(one) ? " - " : "", one);
            strncat(t, line, sizeof t - strlen(t) - 1);
            any = 1;
        }
        tok += n;
        while (*tok == ' ' || *tok == ',') tok++;
    }
    if (!any) strncat(t, "  nothing\n", sizeof t - strlen(t) - 1);
    ui_set_text(win, Q_TEXT, t);
}

int cpl_permissions(void) {
    ks_sheet s;
    if (ks_open_ex(&s, "Permissions", SW + 60, SH, "Programs", 0) < 0) return 1;
    int pw = SW + 60 - 34;
    ks_on(&s, 0);
    ks_icon(&s, 0, 0, KI_SECURITY, Q_ICON);
    ks_add(&s, UI_LABEL, 44, 0, pw - 44, 36, "What each program may do. Kestrel checks every program\nbefore it runs and holds it to these permissions.", Q_L1);
    ks_add(&s, UI_TABLE, 0, 44, pw, 180, "", Q_LIST);
    ks_add(&s, UI_LABEL, 0, 232, pw, 100, "Choose a program to see what it may do.", Q_TEXT);
    ks_add(&s, UI_BUTTON, pw - 2 * 126 - 6, 338, 126, 23, "&Take all away", Q_NONE);
    ks_add(&s, UI_BUTTON, pw - 126, 338, 126, 23, "&Back to default", Q_DEFAULT);
    perms_refresh(s.win);
    if (!ks_admin()) ui_enable(s.win, Q_NONE, 0), ui_enable(s.win, Q_DEFAULT, 0);
    ks_show(&s, 0);
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, -1);
        if (r < 0) continue;
        if (r == KS_CANCEL || r == KS_OK) break;
        if (r != KS_NONE || ev.type != UI_EV_COMMAND) continue;
        if (ev.id == Q_LIST) perms_show(s.win, ev.x);
        else if (ev.id == Q_NONE || ev.id == Q_DEFAULT) {
            int i = ui_get_value(s.win, Q_LIST);
            if (i < 0 || i >= g_np) { ui_msgbox(s.win, "Permissions", "Choose a program first.", UI_MB_OK); continue; }
            char err[200] = "", prog[64];
            snprintf(prog, sizeof prog, "%s", g_pname[i]);
            int rc = ev.id == Q_NONE ? k_policy_set(prog, "", err, sizeof err) : k_policy_clear(prog);
            if (rc < 0) cpl_fail(s.win, "Permissions", "The permissions cannot be changed.", rc);
            perms_refresh(s.win);
            ui_set_value(s.win, Q_LIST, i);
            perms_show(s.win, i);
        }
    }
    ui_close(s.win);
    return 0;
}

/* ---- Properties of one program: General and Security (KST-45) ----------
 * settings security PATH  -- Explorer's File > Properties on a .kxe. The
 * Security tab shows what the program may do as check boxes; an
 * administrator changes them (Apply / OK save them as the program's
 * permissions: by its installed name, else its signing key, else exactly
 * this file). Permissions without a box are kept as they are. */
enum { P_ICON = 1, P_NAME, P_L1, P_L2, P_L3, P_L4, P_V1, P_V2, P_V3, P_V4, P_SIGN,
       P_SL, P_SWHO, P_BOX0 = 20, P_OTHER = 60, P_NOTE, P_DEFAULT };

static const struct { const char *grant, *label; } SEC_BOXES[] = {
    {"ui", "Open &windows"},
    {"fs:read:/", "&Read all files"},
    {"fs:write:~", "&Change your files"},
    {"fs:write:/", "Change &all files"},
    {"net", "Use the &network"},
    {"spawn", "&Start other programs"},
    {"time", "Read the &clock"},
    {"log", "Write to the system &log"},
    {"procs", "See and &end other programs"},
    {"syslog", "Read the system and security &logs"},
    {"settings", "Change &keyboard, time and screen"},
    {"install", "&Install programs"},
    {"users", "Manage &users"},
    {"policy", "Change &permissions"},
};
#define N_SEC ((int)(sizeof SEC_BOXES / sizeof SEC_BOXES[0]))

static int has_grant(const char *grants, const char *g) {
    size_t n = strlen(g);
    for (const char *p = grants; (p = strstr(p, g)); p += n)
        if ((p == grants || p[-1] == ' ' || p[-1] == ',') && (!p[n] || p[n] == ' ' || p[n] == ',')) return 1;
    return 0;
}

/* the permissions without a box, as they are */
static void other_grants(const char *grants, char *out, size_t n) {
    out[0] = 0;
    for (const char *p = grants; *p;) {
        size_t len = strcspn(p, " ,");
        char t[100];
        snprintf(t, sizeof t, "%.*s", (int)len, p);
        p += len;
        while (*p == ' ' || *p == ',') p++;
        if (!*t) continue;
        int boxed = 0;
        for (int i = 0; i < N_SEC; i++) boxed |= !strcmp(t, SEC_BOXES[i].grant);
        if (!boxed) { if (*out) strncat(out, " ", n - strlen(out) - 1); strncat(out, t, n - strlen(out) - 1); }
    }
}

int cpl_security(const char *path) {
    char key[200] = "", who[200], grants[400] = "", other[400], sig[300] = "", name[100];
    const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    snprintf(name, sizeof name, "%s", base);
    char *dot = strrchr(name, '.');
    if (dot && !strcmp(dot, ".kxe")) *dot = 0;
    /* whose permissions: installed programs by name, else the key or the file */
    int installed = !strncmp(path, "/system/programs/", 17) || !strncmp(path, "/programs/", 10);
    int signer = 0;
    if (k_pkg_identify(path, sig, sizeof sig) >= 0) {
        char *k = strstr(sig, "key:");
        signer = k != NULL;
        if (!installed) {
            if (k) snprintf(key, sizeof key, "%.*s", (int)strcspn(k, "\n"), k);
            else snprintf(key, sizeof key, "%.*s", (int)strcspn(sig, "\n"), sig);
        }
    }
    if (installed) snprintf(key, sizeof key, "%s", name);
    int changed = 0;
    if (installed) {
        k_policy_effective(name, grants, sizeof grants);
        changed = grants[0] == '*';
        if (changed) memmove(grants, grants + 2, strlen(grants + 2) + 1);
    } else if (*key && k_policy_get(key, grants, sizeof grants) == 1) changed = 1;
    else snprintf(grants, sizeof grants, "log time");
    other_grants(grants, other, sizeof other);
    if (installed) snprintf(who, sizeof who, "These permissions belong to the program \"%s\".", name);
    else if (signer) snprintf(who, sizeof who, "These permissions belong to every program signed with %s.", key);
    else snprintf(who, sizeof who, "These permissions belong to exactly this file: a changed file starts\nwithout them.");

    char title[160];
    snprintf(title, sizeof title, "%s Properties", name);
    ks_sheet s;
    if (ks_open(&s, title, SW, SH + 30, "General\nSecurity") < 0) return 1;
    int pw = SW - 34;
    /* General */
    ks_on(&s, 0);
    ks_icon(&s, 0, 0, KI_SECURITY, P_ICON);
    ks_add(&s, UI_LABEL, 44, 8, pw - 44, 20, name, P_NAME);
    k_stat_t st;
    char size[40] = "?", when[40] = "?";
    if (k_stat(path, &st) == 0) {
        kc_human(st.size, size, sizeof size);
        kc_tm t = kc_localtime(st.mtime_ms);
        snprintf(when, sizeof when, "%04d-%02d-%02d %02d:%02d", t.year, t.month, t.day, t.hour, t.min);
    }
    ks_add(&s, UI_LABEL, 0, 50, 90, 18, "Type:", P_L1);
    ks_add(&s, UI_LABEL, 96, 50, pw - 96, 18, "Kestrel program (verified before it runs)", P_V1);
    ks_add(&s, UI_LABEL, 0, 74, 90, 18, "Location:", P_L2);
    ks_add(&s, UI_LABEL, 96, 74, pw - 96, 18, path, P_V2);
    ks_add(&s, UI_LABEL, 0, 98, 90, 18, "Size:", P_L3);
    ks_add(&s, UI_LABEL, 96, 98, pw - 96, 18, size, P_V3);
    ks_add(&s, UI_LABEL, 0, 122, 90, 18, "Modified:", P_L4);
    ks_add(&s, UI_LABEL, 96, 122, pw - 96, 18, when, P_V4);
    char signtext[400];
    snprintf(signtext, sizeof signtext, "%s%s", signer ? "Signed: " : "Not signed. ",
             signer ? strstr(sig, "key:") : "Kestrel knows it by its contents (sha256).");
    signtext[strcspn(signtext, "\n")] = 0;
    ks_add(&s, UI_LABEL, 0, 154, pw, 36, signtext, P_SIGN);
    /* Security */
    ks_on(&s, 1);
    ks_add(&s, UI_LABEL, 0, 0, pw, 32, who, P_SWHO);
    ks_add(&s, UI_LABEL, 0, 36, pw, 16, "This program may:", P_SL);
    for (int i = 0; i < N_SEC; i++) {
        int col = i % 2, row = i / 2;
        ks_add(&s, UI_CHECK, col * (pw / 2), 56 + row * 22, pw / 2 - 4, 20, SEC_BOXES[i].label, P_BOX0 + i);
        ui_set_value(s.win, P_BOX0 + i, has_grant(grants, SEC_BOXES[i].grant));
    }
    int y = 56 + ((N_SEC + 1) / 2) * 22 + 4;
    char otext[460];
    snprintf(otext, sizeof otext, "Other permissions: %s", *other ? other : "none");
    ks_add(&s, UI_LABEL, 0, y, pw, 32, otext, P_OTHER);
    ks_add(&s, UI_LABEL, 0, y + 34, pw - 130, 32,
           ks_admin() ? (changed ? "Changed from Kestrel's default." : "Kestrel's default.")
                      : "Only an administrator can change these.", P_NOTE);
    ks_add(&s, UI_BUTTON, pw - 120, y + 34, 120, 23, "&Default", P_DEFAULT);
    if (!ks_admin() || !*key) {
        for (int i = 0; i < N_SEC; i++) ui_enable(s.win, P_BOX0 + i, 0);
        ui_enable(s.win, P_DEFAULT, 0);
    }
    ks_show(&s, 1);
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, -1);
        if (r < 0) continue;
        if (r == KS_CANCEL) break;
        if (r == KS_OK || r == KS_APPLY) {
            if (s.dirty && ks_admin() && *key) {
                char want[600] = "", err[200] = "";
                for (int i = 0; i < N_SEC; i++)
                    if (ui_get_value(s.win, P_BOX0 + i)) {
                        if (*want) strncat(want, " ", sizeof want - strlen(want) - 1);
                        strncat(want, SEC_BOXES[i].grant, sizeof want - strlen(want) - 1);
                    }
                if (*other) { if (*want) strncat(want, " ", sizeof want - strlen(want) - 1); strncat(want, other, sizeof want - strlen(want) - 1); }
                int rc = k_policy_set(key, want, err, sizeof err);
                if (rc < 0) { cpl_fail(s.win, title, *err ? err : "The permissions cannot be changed.", rc); continue; }
                ui_set_text(s.win, P_NOTE, "Changed from Kestrel's default.");
                ks_applied(&s);
            }
            if (r == KS_OK) break;
            continue;
        }
        if (r != KS_NONE || ev.type != UI_EV_COMMAND) continue;
        if (ev.id >= P_BOX0 && ev.id < P_BOX0 + N_SEC) ks_changed(&s);
        else if (ev.id == P_DEFAULT) {
            int rc = k_policy_clear(key);
            if (rc < 0) { cpl_fail(s.win, title, "The permissions cannot be changed.", rc); continue; }
            grants[0] = 0;
            if (installed) k_policy_effective(name, grants, sizeof grants);
            else snprintf(grants, sizeof grants, "log time");
            char *g = grants[0] == '*' ? grants + 2 : grants;
            for (int i = 0; i < N_SEC; i++) ui_set_value(s.win, P_BOX0 + i, has_grant(g, SEC_BOXES[i].grant));
            ui_set_text(s.win, P_NOTE, "Kestrel's default.");
            ks_applied(&s);
        }
    }
    ui_close(s.win);
    return 0;
}
