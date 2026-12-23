/* Gap telemetry (KST-51): each different gap counts once. */
#include "ktest.h"
#include "core/core.h"
#include "core/gaps.h"
#include "core/paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

KTEST(gaps_once_each) {
    char root[] = "/tmp/kgapsXXXXXX";
    KCHECK(mkdtemp(root) != NULL);
    setenv("KESTREL_ROOT", root, 1);
    k_paths_init(false); /* makes the tree, logs included */
    const char *logs = k_path(KP_LOGS);
    k_log_set_level(K_LOG_WARN);
    unsigned n0 = k_gap_count();
    k_gap("call", "prog", "%s.%s", "wasi", "path_symlink");
    k_gap("call", "prog", "%s.%s", "wasi", "path_symlink");
    k_gap("call", "other", "%s.%s", "wasi", "path_symlink");
    k_gap("key", NULL, "scancode %u", 183u);
    KCHECK_EQ(k_gap_count() - n0, 3u);
    char path[600], buf[512];
    snprintf(path, sizeof path, "%s/gaps.log", logs);
    FILE *f = fopen(path, "r");
    KCHECK(f != NULL);
    size_t got = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    buf[got] = 0;
    if (f) fclose(f);
    int lines = 0;
    for (char *p = buf; *p; p++) lines += *p == '\n';
    KCHECK_EQ(lines, 3);
    KCHECK(strstr(buf, "\tkey\t-\tscancode 183\n") != NULL);
    unlink(path);
    char cmd[64];
    snprintf(cmd, sizeof cmd, "rm -rf %s", root); /* the tree k_paths_init made */
    KCHECK(system(cmd) == 0);
}

KTEST_MAIN()
