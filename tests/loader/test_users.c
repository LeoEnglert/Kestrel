/* KST-165: users, passwords, the session. */
#include "ktest.h"
#include "core/paths.h"
#include "loader/users.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static char g_root[256];

static void setup(void) {
    if (g_root[0]) return;
    snprintf(g_root, sizeof g_root, "/tmp/kestrel-userstest-XXXXXX");
    if (!mkdtemp(g_root)) abort();
    setenv("KESTREL_ROOT", g_root, 1);
    k_paths_init(false);
    ku_init();
}

KTEST(pbkdf2_matches_rfc7914) {
    unsigned char out[32];
    ku_pbkdf2("passwd", (const unsigned char *)"salt", 4, 1, out);
    static const unsigned char want[8] = {0x55, 0xac, 0x04, 0x6e, 0x56, 0xe3, 0x08, 0x9f};
    KCHECK(!memcmp(out, want, sizeof want));
}

KTEST(first_user_is_an_admin_without_password) {
    setup();
    ku_user u[8];
    KCHECK_EQ(ku_list(u, 8), 1);
    KCHECK_STR(u[0].name, "user");
    KCHECK(u[0].admin && !u[0].has_password);
    char name[64];
    KCHECK(ku_auto_login(name, sizeof name));
    KCHECK_EQ(ku_check("user", ""), 0);
    KCHECK_EQ(ku_check("user", "x"), -EACCES);
}

KTEST(passwords_admins_and_privacy) {
    setup();
    KCHECK_EQ(ku_add("alice", "geheim", false, "Alice"), 0);
    KCHECK_EQ(ku_add("alice", "x", false, ""), -EEXIST);
    KCHECK_EQ(ku_add("Bad Name", "x", false, ""), -EINVAL);
    KCHECK_EQ(ku_check("alice", "geheim"), 0);
    KCHECK_EQ(ku_check("alice", "Geheim"), -EACCES);
    KCHECK_EQ(ku_check("nobody", ""), -EACCES);
    char name[64];
    KCHECK(!ku_auto_login(name, sizeof name)); /* two users: the login screen */
    /* the password is not in the file */
    char path[512], buf[4096] = "";
    snprintf(path, sizeof path, "%s/system/config/users", g_root);
    FILE *f = fopen(path, "r");
    KCHECK(f != NULL);
    if (f) { buf[fread(buf, 1, sizeof buf - 1, f)] = 0; fclose(f); }
    KCHECK(strstr(buf, "geheim") == NULL);
    struct stat st;
    KCHECK(stat(path, &st) == 0 && (st.st_mode & 077) == 0);
    /* never the last administrator */
    KCHECK_EQ(ku_remove("user"), -EBUSY);
    KCHECK_EQ(ku_set_admin("user", false), -EBUSY);
    KCHECK_EQ(ku_set_admin("alice", true), 0);
    KCHECK_EQ(ku_set_admin("user", false), 0);
    /* the session: ~ follows the user */
    KCHECK_EQ(ku_session_begin("alice"), 0);
    KCHECK(ku_session_admin());
    KCHECK(strstr(k_path(KP_HOME), "/users/alice") != NULL);
    KCHECK_EQ(ku_remove("alice"), -EBUSY); /* signed in */
    KCHECK_EQ(ku_set_password("alice", "neu"), 0);
    KCHECK_EQ(ku_check("alice", "geheim"), -EACCES);
    KCHECK_EQ(ku_check("alice", "neu"), 0);
    ku_session_end();
    KCHECK(!ku_may_administer() == false); /* nobody signed in: the console */
    KCHECK_EQ(ku_remove("alice"), -EBUSY); /* the last administrator now */
}

KTEST_MAIN()
