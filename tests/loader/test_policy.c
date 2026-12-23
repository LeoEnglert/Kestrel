#include "ktest.h"
#include "core/paths.h"
#include "loader/loader.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_home[256];

static void setup(void) {
    if (g_home[0]) return;
    snprintf(g_home, sizeof g_home, "/tmp/kestrel-policy-XXXXXX");
    if (!mkdtemp(g_home)) abort();
    setenv("KESTREL_ROOT", g_home, 1); /* the Kestrel tree (ADR-0014) */
    unsetenv("KESTREL_POLICY");
    k_paths_init(false);
}

KTEST(save_get_clear) {
    setup();
    char g[256], err[256];
    KCHECK(!kld_policy_get("notes", g, sizeof g));
    KCHECK_EQ(kld_policy_set("notes", "log,fs:write", err, sizeof err), 0);
    KCHECK(kld_policy_get("notes", g, sizeof g));
    KCHECK_STR(g, "log,fs:write");
    /* its own data folder was created */
    char data[512];
    snprintf(data, sizeof data, "%s/users/user/appdata/notes", g_home);
    struct stat st;
    KCHECK(stat(data, &st) == 0 && S_ISDIR(st.st_mode));
    KCHECK_EQ(kld_policy_set("notes", "", err, sizeof err), 0); /* nothing */
    KCHECK(kld_policy_get("notes", g, sizeof g));
    KCHECK_STR(g, "");
    KCHECK_EQ(kld_policy_clear("notes"), 0);
    KCHECK(!kld_policy_get("notes", g, sizeof g));
}

KTEST(invalid_input_is_refused) {
    setup();
    char err[256];
    KCHECK_EQ(kld_policy_set("../evil", "log", err, sizeof err), -EINVAL);
    KCHECK_EQ(kld_policy_set("a/b", "log", err, sizeof err), -EINVAL);
    KCHECK_EQ(kld_policy_set("notes", "log,network", err, sizeof err), -EINVAL);
    KCHECK(strstr(err, "network") != NULL);
    KCHECK(!kld_program_name_ok(""));
    KCHECK(kld_program_name_ok("my-app_2"));
}

KTEST(no_write_access_to_system_or_programs) {
    setup();
    char err[256], spec[600];
    /* the root contains /system and /programs */
    snprintf(spec, sizeof spec, "fs:write:%s", g_home);
    KCHECK_EQ(kld_policy_set("notes", spec, err, sizeof err), -EINVAL);
    KCHECK(strstr(err, "permissions") != NULL);
    static const char *const prot[] = {"system", "system/programs", "system/config/permissions", "programs"};
    for (usize i = 0; i < K_ARRAY_LEN(prot); i++) {
        snprintf(spec, sizeof spec, "fs:write:%s/%s", g_home, prot[i]);
        KCHECK_EQ(kld_policy_set("notes", spec, err, sizeof err), -EINVAL);
    }
    KCHECK_EQ(kld_policy_set("notes", "fs:write:/", err, sizeof err), -EINVAL);
    /* reading them is fine, and so is writing into the user's folder */
    snprintf(spec, sizeof spec, "fs:read:%s/system", g_home);
    KCHECK_EQ(kld_policy_set("notes", spec, err, sizeof err), 0);
    snprintf(spec, sizeof spec, "fs:write:%s/users/user/Documents", g_home);
    KCHECK_EQ(kld_policy_set("notes", spec, err, sizeof err), 0);
}

KTEST_MAIN()
