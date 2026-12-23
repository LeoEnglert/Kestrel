/* Test program (run by tests/shell/test_shell.c): a program that starts
 * others without waiting for them, as desktop.kxe, explorer.kxe and
 * welcome.kxe do, must never run out of places for started programs. */
#include <kestrel.h>
#include <stdio.h>
#include <string.h>

/* 0, or why it failed: -spawn's error - 1000, release's - 2000 */
static int start(int release) {
    const char *argv[] = { "echo", "x" };
    int p = k_spawn(argv, 2, NULL);
    if (p < 0) { char m[80]; snprintf(m, sizeof m, "TEST spawn failed: %s", strerror(-p)); k_log(3, m); return 1; }
    if (release && k_release(p) < 0) { k_log(3, "TEST release failed"); return 2; }
    return 0;
}

int main(void) {
    for (int i = 0; i < 60; i++) { /* release at once: the handle is free again */
        int r = start(1);
        if (r) return r * 100 + i;
        k_sleep_ms(10); /* programs run one after another (cooperative): let them end */
    }
    for (int i = 0; i < 60; i++) { /* never waited: ended programs give their places up */
        int r = start(0);
        if (r) return (r < 1000 ? 200 : r - 900) + i;
        k_sleep_ms(30); /* let them end without a wait */
    }
    const char *argv[] = { "echo", "x" };
    int p = k_spawn(argv, 2, NULL);
    if (p < 0) return 300;
    return k_wait(p) ? 301 : 0; /* waiting still gives the exit code */
}
