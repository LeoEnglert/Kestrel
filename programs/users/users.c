/* users                          list the users
 * users add NAME [-a] [FULL NAME]  add a user (-a: administrator); asks for the password
 * users del NAME                 remove a user (their folder stays)
 * users admin NAME on|off        make an administrator / a normal user
 * Changing users needs an administrator. */
#include <kestrel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail(const char *what, int rc) {
    if (rc == -1) fprintf(stderr, "users: only an administrator can do that\n");
    else if (rc == -16) fprintf(stderr, "users: %s: not the last administrator or the one signed in\n", what);
    else if (rc == -17) fprintf(stderr, "users: %s exists already\n", what);
    else if (rc == -22) fprintf(stderr, "users: %s: names have small letters, digits, - and _\n", what);
    else fprintf(stderr, "users: %s: %s\n", what, strerror(-rc));
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        static char buf[8192];
        int n = k_users(buf, sizeof buf);
        if (n < 0) return fail("list", n);
        char me[64];
        k_whoami(me, sizeof me);
        printf("%-16s %-14s %-9s %s\n", "NAME", "KIND", "PASSWORD", "FULL NAME");
        for (char *l = buf; *l;) {
            char *nl = strchr(l, '\n');
            if (nl) *nl = 0;
            char name[40];
            int nl_ = (int)strcspn(l, " ");
            snprintf(name, sizeof name, "%.*s", nl_, l);
            const char *p = l + nl_;
            int admin = p[0] && p[1] == '1', pw = p[0] && p[1] && p[2] && p[3] == '1', off = nl_ + 5 <= (int)strlen(l) ? nl_ + 5 : (int)strlen(l);
            if (*p)
                printf("%-16s %-14s %-9s %s%s\n", name, admin ? "administrator" : "user", pw ? "yes" : "no", l + off,
                       !strcmp(name, me) ? "  <- you" : "");
            if (!nl) break;
            l = nl + 1;
        }
        return 0;
    }
    if (!strcmp(argv[1], "add") && argc >= 3) {
        int admin = 0, i = 3;
        if (i < argc && !strcmp(argv[i], "-a")) admin = 1, i++;
        char full[64] = "";
        for (; i < argc; i++) { strncat(full, full[0] ? " " : "", sizeof full - strlen(full) - 1); strncat(full, argv[i], sizeof full - strlen(full) - 1); }
        char pw[256], again[256];
        fprintf(stderr, "Password for %s (empty: none): \033[8m", argv[2]);
        fflush(stderr);
        if (!fgets(pw, sizeof pw, stdin)) pw[0] = 0;
        pw[strcspn(pw, "\r\n")] = 0;
        fprintf(stderr, "\033[28mType it again: \033[8m");
        fflush(stderr);
        if (!fgets(again, sizeof again, stdin)) again[0] = 0;
        fprintf(stderr, "\033[28m");
        fflush(stderr);
        again[strcspn(again, "\r\n")] = 0;
        if (strcmp(pw, again)) { fprintf(stderr, "users: the two passwords differ; nobody added\n"); return 1; }
        int rc = k_user_add(argv[2], pw, full, admin);
        memset(pw, 0, sizeof pw), memset(again, 0, sizeof again);
        if (rc < 0) return fail(argv[2], rc);
        printf("added %s%s (folder /users/%s)\n", argv[2], admin ? ", an administrator" : "", argv[2]);
        return 0;
    }
    if (!strcmp(argv[1], "del") && argc == 3) {
        int rc = k_user_remove(argv[2]);
        if (rc < 0) return fail(argv[2], rc);
        printf("removed %s (the folder /users/%s stays)\n", argv[2], argv[2]);
        return 0;
    }
    if (!strcmp(argv[1], "admin") && argc == 4) {
        int on = !strcmp(argv[3], "on");
        int rc = k_user_admin(argv[2], on);
        if (rc < 0) return fail(argv[2], rc);
        printf("%s is %s\n", argv[2], on ? "an administrator" : "a normal user");
        return 0;
    }
    fprintf(stderr, "usage: users [add NAME [-a] [FULL NAME] | del NAME | admin NAME on|off]\n");
    return 2;
}
