/* passwd [NAME]: change your password (an administrator: anyone's).
 * The passwords are read from the input:
 *   passwd            asks: current password, new password, again
 * In a pipe: passwd < file with those lines. An empty new password
 * removes it. */
#include <kestrel.h>
#include <stdio.h>
#include <string.h>

/* asks with the typing hidden (the terminal shows '*') */
static int ask(const char *prompt, char *buf, int n) {
    fprintf(stderr, "%s\033[8m", prompt);
    fflush(stderr);
    char *r = fgets(buf, n, stdin);
    fprintf(stderr, "\033[28m");
    fflush(stderr);
    if (!r) return -1;
    buf[strcspn(buf, "\r\n")] = 0;
    return 0;
}

int main(int argc, char **argv) {
    char me[64], name[64], old[256] = "", pw[256], again[256];
    int admin = k_whoami(me, sizeof me);
    snprintf(name, sizeof name, "%s", argc > 1 ? argv[1] : me);
    if (strcmp(name, me) || !admin) {
        if (!strcmp(name, me) && ask("Current password: ", old, sizeof old)) return 1;
    } else if (ask("Current password: ", old, sizeof old)) return 1;
    if (ask("New password: ", pw, sizeof pw) || ask("Type it again: ", again, sizeof again)) return 1;
    if (strcmp(pw, again)) { fprintf(stderr, "passwd: the two passwords differ; nothing changed\n"); return 1; }
    int rc = k_passwd(name, old, pw);
    memset(old, 0, sizeof old), memset(pw, 0, sizeof pw), memset(again, 0, sizeof again);
    if (rc == -13) { fprintf(stderr, "passwd: wrong password\n"); return 1; }
    if (rc == -1) { fprintf(stderr, "passwd: only an administrator can change another user's password\n"); return 1; }
    if (rc < 0) { fprintf(stderr, "passwd: %s: %s\n", name, strerror(-rc)); return 1; }
    printf("password of %s %s\n", name, *pw ? "changed" : "changed");
    return 0;
}
