/* Security log (KST-73): events append one line each; reading starts at a whole line. */
#include "ktest.h"
#include "core/core.h"
#include "core/paths.h"
#include "core/seclog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

KTEST(seclog_lines) {
    char root[] = "/tmp/kseclogXXXXXX";
    KCHECK(mkdtemp(root) != NULL);
    setenv("KESTREL_ROOT", root, 1);
    k_paths_init(false);
    k_log_set_level(K_LOG_ERROR);
    k_seclog(K_SEC_FAILURE, "Launch", "bad", "refused to start: %s", "verifier");
    k_seclog(K_SEC_SUCCESS, "Permission", "notes", "allowed\tto\nread"); /* tabs, newlines: blanks */
    k_seclog(K_SEC_INFO, "Policy", NULL, "x");
    char buf[2048];
    int n = k_seclog_read(buf, sizeof buf - 1);
    KCHECK(n > 0);
    buf[n > 0 ? n : 0] = 0;
    int lines = 0;
    for (char *p = buf; *p; p++) lines += *p == '\n';
    KCHECK_EQ(lines, 3);
    KCHECK(strstr(buf, "\tfailure\tLaunch\tbad\trefused to start: verifier\n") != NULL);
    KCHECK(strstr(buf, "\tsuccess\tPermission\tnotes\tallowed to read\n") != NULL);
    KCHECK(strstr(buf, "\tinfo\tPolicy\tsystem\tx\n") != NULL);
    n = k_seclog_read(buf, 60); /* only the end: from a line start */
    KCHECK(n > 0 && n <= 60);
    buf[n > 0 ? n : 0] = 0;
    KCHECK(!strncmp(buf, "20", 2)); /* a date, not the middle of a line */
    char cmd[64];
    snprintf(cmd, sizeof cmd, "rm -rf %s", root);
    KCHECK(system(cmd) == 0);
}

KTEST_MAIN()
