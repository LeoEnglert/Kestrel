/* Users and Passwords, Add/Remove Programs (KST-166). */
#include "cpl.h"

#define SW 420
#define SH 440
#define PW (SW - 34)

/* ---- Users and Passwords ---- */
enum { U_AUTO = 1, U_L1, U_LIST, U_ADD, U_REMOVE, U_PROPS, U_G1, U_PW_L, U_PASSWD, U_ICON };

static char g_users[64][40];
static int g_admin_of[64], g_nusers;
static char g_me[64];

static void users_refresh(int win) {
    static char buf[8192];
    char *table = malloc(16384);
    snprintf(table, 16384, "User Name:110\tKind:120\tFull Name\n");
    g_nusers = 0;
    if (k_users(buf, sizeof buf) >= 0)
        for (char *l = buf; *l && g_nusers < 64;) {
            char *nl = strchr(l, '\n');
            if (nl) *nl = 0;
            char name[40] = "", full[80] = "";
            int admin = 0, pw = 0;
            /* "NAME ADMIN HAS_PASSWORD FULL NAME" */
            char *p = l;
            size_t k = strcspn(p, " ");
            snprintf(name, sizeof name, "%.*s", (int)k, p);
            p += k; while (*p == ' ') p++;
            admin = atoi(p); p += strcspn(p, " "); while (*p == ' ') p++;
            pw = atoi(p); p += strcspn(p, " "); while (*p == ' ') p++;
            snprintf(full, sizeof full, "%s", p);
            snprintf(g_users[g_nusers], 40, "%s", name);
            g_admin_of[g_nusers++] = admin;
            char row[200];
            snprintf(row, sizeof row, "%s\t%s%s\t%s\n", name, admin ? "Administrator" : "User", pw ? "" : " (no password)", full);
            strncat(table, row, 16384 - strlen(table) - 1);
            if (!nl) break;
            l = nl + 1;
        }
    ui_set_text(win, U_LIST, table);
    free(table);
}

/* a dialog: name, full name, password twice (new users), administrator */
static int user_dialog(int with_name, const char *title, char *name, char *full, char *pw, int *admin, char *old) {
    int d = ui_window(title, 340, with_name ? 230 : old ? 172 : 140, UI_CLIENT_SIZE);
    if (d < 0) return 0;
    int y = 12;
    if (with_name) {
        ui_control(d, UI_LABEL, 12, y + 3, 100, 20, "&User name:", 10);
        ui_control(d, UI_FIELD, 120, y, 205, 22, "", 1);
        y += 32;
        ui_control(d, UI_LABEL, 12, y + 3, 100, 20, "&Full name:", 11);
        ui_control(d, UI_FIELD, 120, y, 205, 22, "", 2);
        y += 32;
    }
    if (old) {
        ui_control(d, UI_LABEL, 12, y + 3, 100, 20, "Password &now:", 14);
        ui_control(d, UI_PASSWORD, 120, y, 205, 22, "", 8);
        y += 32;
    }
    ui_control(d, UI_LABEL, 12, y + 3, 100, 20, "&Password:", 12);
    ui_control(d, UI_PASSWORD, 120, y, 205, 22, "", 3);
    y += 32;
    ui_control(d, UI_LABEL, 12, y + 3, 100, 20, "&Confirm:", 13);
    ui_control(d, UI_PASSWORD, 120, y, 205, 22, "", 4);
    y += 32;
    if (with_name) { ui_control(d, UI_CHECK, 120, y, 205, 20, "&Administrator", 5); y += 28; }
    ui_control(d, UI_BUTTON, 150, y + 4, 84, 24, "OK", 6);
    ui_control(d, UI_BUTTON, 242, y + 4, 84, 24, "Cancel", 7);
    ui_set_value(d, 6, 1);
    int ok = 0;
    for (;;) {
        ui_event2 ev;
        if (ui_next(&ev, -1) <= 0 || ev.win != d) continue;
        if (ev.type == UI_EV_CLOSE || (ev.type == UI_EV_COMMAND && ev.id == 7)) break;
        if (ev.type != UI_EV_COMMAND || ev.id != 6) continue;
        char again[256];
        if (with_name) { ui_get_text(d, 1, name, 40); ui_get_text(d, 2, full, 64); *admin = ui_get_value(d, 5) == 1; }
        ui_get_text(d, 3, pw, 256);
        if (old) ui_get_text(d, 8, old, 256);
        ui_get_text(d, 4, again, sizeof again);
        int same = !strcmp(pw, again);
        memset(again, 0, sizeof again);
        if (!same) { ui_msgbox(d, title, "The passwords you typed do not match.", UI_MB_OK); continue; }
        if (with_name && !*name) { ui_msgbox(d, title, "Type a user name.", UI_MB_OK); continue; }
        ok = 1;
        break;
    }
    ui_close(d);
    return ok;
}

static void users_fail(int win, const char *what, int rc) {
    char m[300];
    if (rc == -16) snprintf(m, sizeof m, "%s\n\nNot the last administrator, and not the user signed in.", what);
    else if (rc == -17) snprintf(m, sizeof m, "%s\n\nThat name is taken.", what);
    else if (rc == -22) snprintf(m, sizeof m, "%s\n\nUser names have small letters, digits, - and _.", what);
    else { cpl_fail(win, "Users and Passwords", what, rc); return; }
    ui_msgbox(win, "Users and Passwords", m, UI_MB_OK);
}

int cpl_users(void) {
    ks_sheet s;
    if (ks_open_ex(&s, "Users and Passwords", SW, SH, "Users", 0) < 0) return 1;
    int admin = k_whoami(g_me, sizeof g_me) == 1;
    ks_on(&s, 0);
    ks_icon(&s, 0, 0, KI_USERS, U_ICON);
    ks_add(&s, UI_LABEL, 44, 0, PW - 44, 36, "The people who use this computer. Administrators may\ninstall programs, change permissions and manage users.", U_L1);
    ks_add(&s, UI_CHECK, 0, 44, PW, 20, "Users &must enter a user name and password to use this computer", U_AUTO);
    ks_add(&s, UI_TABLE, 0, 72, PW, 180, "", U_LIST);
    ks_add(&s, UI_BUTTON, PW - 3 * 82 + 6, 260, 76, 23, "A&dd...", U_ADD);
    ks_add(&s, UI_BUTTON, PW - 2 * 82 + 6, 260, 76, 23, "&Remove", U_REMOVE);
    ks_add(&s, UI_BUTTON, PW - 82 + 6, 260, 76, 23, "Admi&n", U_PROPS);
    ks_add(&s, UI_GROUP, 0, 296, PW, 56, "Password", U_G1);
    ks_add(&s, UI_LABEL, 12, 318, PW - 140, 18, "Change the chosen user's password.", U_PW_L);
    ks_add(&s, UI_BUTTON, PW - 128, 314, 116, 23, "Set &Password...", U_PASSWD);
    char who[64];
    ui_set_value(s.win, U_AUTO, k_setting_get("autologin", who, sizeof who) < 0 || !*who);
    users_refresh(s.win);
    if (!admin) {
        int ids[] = {U_AUTO, U_ADD, U_REMOVE, U_PROPS};
        for (int i = 0; i < 4; i++) ui_enable(s.win, ids[i], 0);
    }
    ks_show(&s, 0);
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, -1);
        if (r < 0) continue;
        if (r == KS_CANCEL || r == KS_OK) break;
        if (r != KS_NONE || ev.type != UI_EV_COMMAND) continue;
        int i = ui_get_value(s.win, U_LIST);
        char name[40] = "", full[64] = "", pw[256] = "", old[256] = "";
        int adm = 0, rc = 0;
        if (ev.id == U_AUTO) {
            /* off: the chosen user (or you) signs in by itself */
            const char *auto_user = ev.x ? "" : (i >= 0 && i < g_nusers ? g_users[i] : g_me);
            rc = k_setting_set("autologin", auto_user);
            if (rc < 0) users_fail(s.win, "Signing in cannot be changed.", rc);
        } else if (ev.id == U_ADD) {
            if (!user_dialog(1, "Add User", name, full, pw, &adm, NULL)) continue;
            rc = k_user_add(name, pw, full, adm);
            if (rc < 0) users_fail(s.win, "The user cannot be added.", rc);
        } else if (i < 0 || i >= g_nusers) {
            if (ev.id == U_REMOVE || ev.id == U_PROPS || ev.id == U_PASSWD)
                ui_msgbox(s.win, "Users and Passwords", "Choose a user in the list first.", UI_MB_OK);
            continue;
        } else if (ev.id == U_REMOVE) {
            char q[200];
            snprintf(q, sizeof q, "Remove the user %s? Their folder /users/%s stays.", g_users[i], g_users[i]);
            if (ui_msgbox(s.win, "Remove User", q, UI_MB_YES_NO_CANCEL) != UI_YES) continue;
            rc = k_user_remove(g_users[i]);
            if (rc < 0) users_fail(s.win, "The user cannot be removed.", rc);
        } else if (ev.id == U_PROPS || (ev.id == U_LIST && ev.y == 1 && admin)) {
            rc = k_user_admin(g_users[i], !g_admin_of[i]);
            if (rc < 0) users_fail(s.win, "This cannot be changed.", rc);
        } else if (ev.id == U_PASSWD) {
            int mine = !strcmp(g_users[i], g_me);
            char title[80];
            snprintf(title, sizeof title, "Set Password for %s", g_users[i]);
            if (!user_dialog(0, title, name, full, pw, &adm, mine || !admin ? old : NULL)) continue;
            rc = k_passwd(g_users[i], old, pw);
            if (rc == -13) ui_msgbox(s.win, title, "The password you typed now is not right.", UI_MB_OK);
            else if (rc < 0) users_fail(s.win, "The password cannot be set.", rc);
            else ui_msgbox(s.win, title, "The password was changed.", UI_MB_OK);
        } else continue;
        memset(pw, 0, sizeof pw), memset(old, 0, sizeof old);
        users_refresh(s.win);
        if (i >= 0 && i < g_nusers) ui_set_value(s.win, U_LIST, i);
    }
    ui_close(s.win);
    return 0;
}

/* ---- Add/Remove Programs ---- */
enum { P_ICON = 1, P_L1, P_LIST, P_REMOVE, P_ADD, P_INFO };

static char g_progs[256][64];
static int g_user_prog[256], g_nprogs;

static void list_folder(const char *dir, int user, char **table) {
    int err = 0, pos = 0;
    char type, *name, *list = kc_list(dir, &err);
    while (list && (name = kc_next(list, &pos, &type)) && g_nprogs < 256) {
        size_t l = strlen(name);
        if (type != 'f' || l < 5 || strcmp(name + l - 4, ".kxe")) continue;
        char path[1100], size[32] = "", row[200];
        kc_join(dir, name, path, sizeof path);
        k_stat_t st;
        if (k_stat(path, &st) == 0) kc_human(st.size, size, sizeof size);
        snprintf(g_progs[g_nprogs], 64, "%.*s", (int)(l - 4), name);
        g_user_prog[g_nprogs++] = user;
        snprintf(row, sizeof row, "%.*s\t%s\t%s\n", (int)(l - 4), name, user ? "Installed by you" : "Part of Kestrel", size);
        size_t have = strlen(*table);
        *table = realloc(*table, have + strlen(row) + 1);
        strcpy(*table + have, row);
    }
    free(list);
}

static void programs_refresh(int win) {
    char *table = strdup("Program:150\tFrom:130\tSize\n");
    g_nprogs = 0;
    list_folder("/programs", 1, &table);
    list_folder("/system/programs", 0, &table);
    ui_set_text(win, P_LIST, table);
    free(table);
}

int cpl_programs(void) {
    ks_sheet s;
    if (ks_open_ex(&s, "Add/Remove Programs", SW + 80, SH, "Programs", 0) < 0) return 1;
    int pw = SW + 80 - 34;
    ks_on(&s, 0);
    ks_icon(&s, 0, 0, KI_ADDREMOVE, P_ICON);
    ks_add(&s, UI_LABEL, 44, 0, pw - 44, 36, "Programs on this computer. Those you installed can be\nremoved; Kestrel's own programs belong to the system.", P_L1);
    ks_add(&s, UI_TABLE, 0, 44, pw, 250, "", P_LIST);
    ks_add(&s, UI_BUTTON, pw - 2 * 120 - 6, 302, 120, 23, "&Add New Program...", P_ADD);
    ks_add(&s, UI_BUTTON, pw - 120, 302, 120, 23, "&Remove", P_REMOVE);
    ks_add(&s, UI_LABEL, 0, 336, pw, 18, "Only an administrator can install and remove programs.", P_INFO);
    programs_refresh(s.win);
    if (!ks_admin()) ui_enable(s.win, P_ADD, 0), ui_enable(s.win, P_REMOVE, 0);
    else ui_set_text(s.win, P_INFO, "");
    ks_show(&s, 0);
    for (;;) {
        ui_event2 ev;
        int r = cpl_next(&s, &ev, -1);
        if (r < 0) continue;
        if (r == KS_CANCEL || r == KS_OK) break;
        if (r != KS_NONE || ev.type != UI_EV_COMMAND) continue;
        if (ev.id == P_ADD) {
            char path[1024];
            if (ui_file_dialog(s.win, UI_FILE_OPEN, "Add New Program", "~", "", "*.kxe", path, sizeof path) <= 0) continue;
            const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
            char name[64];
            snprintf(name, sizeof name, "%.*s", (int)strcspn(base, "."), base);
            int rc = k_pkg_install(path, name);
            if (rc < 0) cpl_fail(s.win, "Add/Remove Programs", "The program cannot be installed.", rc);
            else {
                char m[200];
                snprintf(m, sizeof m, "%s was installed. Start it from Start > Programs.", name);
                ui_msgbox(s.win, "Add/Remove Programs", m, UI_MB_OK);
            }
            programs_refresh(s.win);
        } else if (ev.id == P_REMOVE) {
            int i = ui_get_value(s.win, P_LIST);
            if (i < 0 || i >= g_nprogs) { ui_msgbox(s.win, "Add/Remove Programs", "Choose a program first.", UI_MB_OK); continue; }
            if (!g_user_prog[i]) { ui_msgbox(s.win, "Add/Remove Programs", "This program is part of Kestrel and cannot be removed.", UI_MB_OK); continue; }
            char q[200];
            snprintf(q, sizeof q, "Remove %s from this computer?", g_progs[i]);
            if (ui_msgbox(s.win, "Add/Remove Programs", q, UI_MB_YES_NO_CANCEL) != UI_YES) continue;
            int rc = k_pkg_remove(g_progs[i]);
            if (rc < 0) cpl_fail(s.win, "Add/Remove Programs", "The program cannot be removed.", rc);
            programs_refresh(s.win);
        }
    }
    ui_close(s.win);
    return 0;
}
