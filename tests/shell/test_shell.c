/* ADR-0015: the shell is the verified program shell.kxe; every command is a
 * program with its own permissions. End to end, in a temporary Kestrel tree:
 * pipes, redirection, built-ins, permissions (allow), refused writes into
 * /system, path programs without the installed program's rights, faults. */
#include "ktest.h"
#include "core/paths.h"
#include "loader/loader.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>

static char g_root[256];
static char g_out[65536];

static void setup(void)
{
    if (g_root[0]) return;
    snprintf(g_root, sizeof g_root, "/tmp/kestrel-shtest-%ld", (long)getpid());
    setenv("KESTREL_ROOT", g_root, 1);
    unsetenv("KESTREL_POLICY");
    k_paths_init(false);
    if (kld_install_programs("build/programs")) abort(); /* make programs first */
}

typedef struct { const char *line; int code; } job;

static void body(void *arg)
{
    job *j = arg;
    kld_pipe *p = kld_pipe_create();
    kld_stream *w1 = kld_stream_pipe_end(p, true), *w2 = kld_stream_pipe_end(p, true), *r = kld_stream_pipe_end(p, false);
    kld_pipe *ip = kld_pipe_create();
    kld_stream *in = kld_stream_pipe_end(ip, false);
    const char *argv[] = { "shell", "-c", j->line };
    char err[512];
    kld_domain *d = kld_launch("shell", 3, argv, "/users/user", in, w1, w2, err, sizeof err);
    kld_stream_unref(w1), kld_stream_unref(w2), kld_stream_unref(in);
    usize len = 0;
    int64_t n;
    while ((n = kld_stream_read(r, g_out + len, sizeof g_out - 1 - len, true)) > 0) len += (usize)n;
    g_out[len] = 0;
    j->code = d ? kld_domain_wait(d) : -999;
    if (!d) snprintf(g_out, sizeof g_out, "launch: %s", err);
    if (d) kld_domain_free(d);
    kld_stream_unref(r);
    kld_pipe_unref(p), kld_pipe_unref(ip);
}

static int sh(const char *line)
{
    setup();
    job j = { line, 0 };
    sched_t *s = sched_create(NULL);
    kld_runtime_init(s);
    sched_spawn(s, "test", body, &j);
    sched_run(s);
    sched_destroy(s);
    return j.code;
}

KTEST(pipes_redirection_builtins)
{
    KCHECK_EQ(sh("echo from the shell | upper"), 0);
    KCHECK_STR(g_out, "FROM THE SHELL\n");
    KCHECK_EQ(sh("echo one > a.txt; echo two >> a.txt; cat < a.txt | upper; pwd"), 0);
    KCHECK_STR(g_out, "ONE\nTWO\n/users/user\n");
    KCHECK_EQ(sh("mkdir d; mv a.txt d; ls d; cd d; pwd; rm a.txt; ls"), 0);
    KCHECK_STR(g_out, "a.txt\n/users/user/d\n");
    KCHECK_EQ(sh("hello a b"), 7);
    KCHECK(strstr(g_out, "(2 arguments)") != NULL);
    KCHECK_EQ(sh("nope"), 127);
    KCHECK(strstr(g_out, "nope: command not found") != NULL);
    KCHECK_EQ(sh("exit 5"), 5);
    KCHECK_EQ(sh("echo 'a  b' \"c $HOME\" x\\ y"), 0);
    KCHECK_STR(g_out, "a  b c /users/user x y\n");
}

/* The isolator's code on this machine: function tables, stack-passed
 * arguments, memory.copy/fill, saturating conversions (programs/selftest). */
KTEST(selftest_program_passes)
{
    KCHECK_EQ(sh("selftest"), 0);
}

/* Ports: standard C programs on wasi-libc (built unless `make PORTS=0`). */
KTEST(wasi_programs_run)
{
    if (access("build/programs/wasitest.kxe", F_OK) || access("build/programs/sqlite3.kxe", F_OK)) {
        fprintf(stderr, "  skipped: ports not built (make PORTS=0)\n");
        return;
    }
    KCHECK_EQ(sh("wasitest"), 0);
    KCHECK(strstr(g_out, "all checks passed") != NULL);
    KCHECK_EQ(sh("wasitest sjlj"), 0); /* setjmp/longjmp: nested runtime calls */
    KCHECK(strstr(g_out, "0 failures") != NULL);
    /* KST-195: pipe, dup/dup2, popen, system, posix_spawn, waitpid, exec */
    KCHECK_EQ(sh("wasitest proc"), 0);
    KCHECK(strstr(g_out, "all checks passed") != NULL);
    /* KST-196: socket pairs, a memfd passed to another program, shared memory */
    KCHECK_EQ(sh("wasitest ipc"), 0);
    if (!strstr(g_out, "all checks passed")) fprintf(stderr, "%s", g_out);
    KCHECK(strstr(g_out, "all checks passed") != NULL);
    /* SQLite: a database file in the user's folder, read back by a second run;
     * a pipe is not a terminal (no prompt) */
    KCHECK_EQ(sh("echo 'create table t(a); insert into t values (7),(35);' | sqlite3 t.db"), 0);
    KCHECK_EQ(sh("echo 'select sum(a) from t;' | sqlite3 t.db"), 0);
    KCHECK_STR(g_out, "42\n");
    KCHECK_EQ(sh("ls"), 0);
    KCHECK(strstr(g_out, "t.db") != NULL);
}

/* KST-197: programs rebuilt from Debian source packages */
KTEST(debian_programs_run)
{
    if (access("build/programs/bc.kxe", F_OK) || access("build/programs/lua.kxe", F_OK)) {
        fprintf(stderr, "  skipped: Debian packages not built (make PORTS=0)\n");
        return;
    }
    KCHECK_EQ(sh("echo '2^64; scale=5; 4*a(1)' | bc -l"), 0);
    KCHECK_STR(g_out, "18446744073709551616\n3.14156\n");
    KCHECK_EQ(sh("lua -e 'print(string.format(\"%d %s\", 6*7, _VERSION))'"), 0);
    KCHECK_STR(g_out, "42 Lua 5.4\n");
    /* KST-198: GLib, GObject, GIO (main loop, signals via libffi, threads, regex, files, zlib) */
    if (!access("build/programs/glibcheck.kxe", F_OK)) {
        KCHECK_EQ(sh("glibcheck"), 0);
        KCHECK(strstr(g_out, "all checks passed") != NULL);
    }
}

/* An echo server on 127.0.0.1 (a host thread), for `wasitest net PORT`. */
static void *echo_client(void *arg)
{
    int c = (int)(intptr_t)arg;
    char buf[4096];
    ssize_t n;
    while ((n = recv(c, buf, sizeof buf, 0)) > 0) send(c, buf, (size_t)n, MSG_NOSIGNAL);
    close(c);
    return NULL;
}

static void *echo_server(void *arg)
{
    int s = (int)(intptr_t)arg;
    for (int c; (c = accept(s, NULL, NULL)) >= 0;) {
        pthread_t t;
        pthread_create(&t, NULL, echo_client, (void *)(intptr_t)c);
        pthread_detach(t);
    }
    return NULL;
}

KTEST(wasi_programs_use_the_network_with_permission)
{
    if (access("build/programs/wasitest.kxe", F_OK)) {
        fprintf(stderr, "  skipped: ports not built (make PORTS=0)\n");
        return;
    }
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t al = sizeof a;
    KCHECK(!bind(s, (struct sockaddr *)&a, sizeof a) && !listen(s, 8) && !getsockname(s, (struct sockaddr *)&a, &al));
    pthread_t t;
    pthread_create(&t, NULL, echo_server, (void *)(intptr_t)s);
    pthread_detach(t);
    char line[128];
    /* the default permissions have no "net": no socket */
    snprintf(line, sizeof line, "wasitest net %d", ntohs(a.sin_port));
    KCHECK(sh(line) != 0);
    KCHECK(strstr(g_out, "socket                               FAILED") != NULL);
    snprintf(line, sizeof line, "allow wasitest time fs:read:/ fs:write:~ net; wasitest net %d", ntohs(a.sin_port));
    KCHECK_EQ(sh(line), 0);
    KCHECK(strstr(g_out, "all checks passed") != NULL);
    sh("allow wasitest default");
}

/* One HTTP/1.0 answer per connection, for curl. */
static void *http_server(void *arg)
{
    int s = (int)(intptr_t)arg;
    for (int c; (c = accept(s, NULL, NULL)) >= 0;) {
        char req[2048];
        ssize_t n = recv(c, req, sizeof req, 0);
        (void)n;
        static const char reply[] = "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 16\r\n\r\n"
                                    "Hallo, Grüße!\n";
        send(c, reply, sizeof reply - 1, MSG_NOSIGNAL);
        close(c);
    }
    return NULL;
}

KTEST(curl_fetches_over_http)
{
    if (access("build/programs/curl.kxe", F_OK)) {
        fprintf(stderr, "  skipped: ports not built (make PORTS=0)\n");
        return;
    }
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t al = sizeof a;
    KCHECK(!bind(s, (struct sockaddr *)&a, sizeof a) && !listen(s, 8) && !getsockname(s, (struct sockaddr *)&a, &al));
    pthread_t t;
    pthread_create(&t, NULL, http_server, (void *)(intptr_t)s);
    pthread_detach(t);
    char line[160];
    snprintf(line, sizeof line, "curl -sS http://127.0.0.1:%d/", ntohs(a.sin_port));
    KCHECK_EQ(sh(line), 0);
    KCHECK_STR(g_out, "Hallo, Grüße!\n");
    snprintf(line, sizeof line, "curl -sS -o page.txt http://127.0.0.1:%d/; cat page.txt | upper", ntohs(a.sin_port));
    KCHECK_EQ(sh(line), 0);
    KCHECK_STR(g_out, "HALLO, GRÜßE!\n");
    /* without "net" there is no connection */
    snprintf(line, sizeof line, "allow curl fs:read:/; curl -sS http://127.0.0.1:%d/", ntohs(a.sin_port));
    KCHECK(sh(line) != 0);
    sh("allow curl default");
}

KTEST(the_shell_cannot_change_the_system)
{
    KCHECK_EQ(sh("echo x > /system/config/permissions/fs"), 1);
    KCHECK(strstr(g_out, "Not allowed") != NULL);
    KCHECK(sh("rm /system/programs/ls.kxe") != 0);
    KCHECK(sh("mv /system/programs/ls.kxe /users/user/") != 0);
    KCHECK_EQ(sh("ls /system/programs | cat > list.txt; cat list.txt"), 0);
    KCHECK(strstr(g_out, "shell.kxe") != NULL);
}

KTEST(programs_get_their_own_permissions)
{
    KCHECK_EQ(sh("allow fs default"), 0);
    KCHECK_EQ(sh("fs"), -13); /* no file access by default */
    KCHECK_EQ(sh("allow fs log fs:write"), 0);
    KCHECK(sh("fs") > 1000); /* fs exits with 1000 + bytes written */
    char path[512], text[128] = "";
    snprintf(path, sizeof path, "%s/users/user/appdata/fs/secret.txt", g_root);
    FILE *f = fopen(path, "r");
    KCHECK(f != NULL);
    if (f) { KCHECK(fgets(text, sizeof text, f) != NULL); fclose(f); }
    KCHECK(strstr(text, "written by a domain") != NULL);
    /* a program's folder is its own (KST-46): cat may read "/", not this */
    KCHECK_EQ(sh("cat $HOME/appdata/fs/secret.txt"), 1);
    KCHECK(strstr(g_out, "Not allowed") != NULL);
    KCHECK(sh("mv $HOME/appdata $HOME/x") != 0);
    KCHECK_EQ(sh("allow fs"), 0);
    KCHECK_STR(g_out, "fs may: log,fs:write\n");
    KCHECK_EQ(sh("allow fs fs:write:/system"), 1);
    KCHECK(strstr(g_out, "change the system") != NULL);
    KCHECK_EQ(sh("allow fs default"), 0);
    /* a copy of an installed program started by path gets "log,time" only */
    KCHECK_EQ(sh("cat /system/programs/ls.kxe > myls.kxe; ./myls.kxe /"), 1);
    KCHECK(strstr(g_out, "Not allowed") != NULL);
    KCHECK_EQ(sh("ls /"), 0);
    KCHECK_STR(g_out, "programs/  system/    users/\n"); /* columns */
}

KTEST(faults_end_only_the_program)
{
    KCHECK(sh("crash") < 0);
    KCHECK(strstr(g_out, "crash: ended with") != NULL);
    KCHECK(sh("crash div") < 0);
    KCHECK_EQ(sh("echo still here"), 0);
    KCHECK_STR(g_out, "still here\n");
}

/* KST-46: cc signs with the user's key; permissions can belong to the key
 * (every program it signed, started from anywhere) or to one exact file. A
 * changed signed program is refused; the key stays private to sign. */
KTEST(signed_programs_get_their_publishers_permissions)
{
    char path[512];
    snprintf(path, sizeof path, "%s/users/user/rd.c", g_root);
    FILE *f = fopen(path, "w");
    KCHECK(f != NULL);
    if (!f) return;
    fputs("#include <stdio.h>\nint main(void) { FILE *f = fopen(\"/system/sdk/examples/hello.c\", \"r\");\n"
          "  puts(f ? \"rd: read\" : \"rd: no access\"); return !f; }\n", f);
    fclose(f);
    KCHECK_EQ(sh("cc rd.c"), 0);
    KCHECK(strstr(g_out, "signed rd.kxe (key ") != NULL);
    KCHECK_EQ(sh("./rd.kxe"), 1);
    KCHECK(strstr(g_out, "rd: no access") != NULL);
    /* the user is told what is missing and how to allow it (KST-154) */
    KCHECK(strstr(g_out, "rd: not allowed to read all files. To allow it: allow key:") != NULL);
    KCHECK(strstr(g_out, " log time fs:read:/\n") != NULL);
    KCHECK_EQ(sh("allow -k rd.kxe log time fs:read:/"), 0);
    KCHECK(strstr(g_out, "key:") == g_out);
    KCHECK_EQ(sh("./rd.kxe"), 0);
    KCHECK(strstr(g_out, "rd: read") != NULL);
    /* change one byte: the signature no longer matches, it does not start */
    snprintf(path, sizeof path, "%s/users/user/rd.kxe", g_root);
    for (int round = 0; round < 2; round++) { /* change, then restore */
        f = fopen(path, "r+b");
        KCHECK(f != NULL);
        if (!f) return;
        fseek(f, 5000, SEEK_SET);
        int c = fgetc(f);
        fseek(f, 5000, SEEK_SET);
        fputc(c ^ 1, f);
        fclose(f);
        if (round == 0) {
            KCHECK(sh("./rd.kxe") != 0);
            KCHECK(strstr(g_out, "signature does not match") != NULL);
        }
    }
    KCHECK_EQ(sh("./rd.kxe"), 0); /* the original bytes again: valid */
    /* re-signing keeps it a program of the key */
    KCHECK_EQ(sh("sign rd.kxe; ./rd.kxe"), 0);
    KCHECK(strstr(g_out, "rd: read") != NULL);
    /* permissions for one exact file */
    KCHECK_EQ(sh("allow -k rd.kxe default"), 0);
    KCHECK_EQ(sh("./rd.kxe"), 1);
    KCHECK_EQ(sh("allow rd.kxe log fs:read:/"), 0);
    KCHECK(strstr(g_out, "sha256:") == g_out);
    KCHECK_EQ(sh("./rd.kxe"), 0);
    KCHECK_EQ(sh("cp rd.kxe other.kxe; ./other.kxe"), 0); /* the same bytes under another name */
    /* the key is sign's alone */
    KCHECK(sh("cat $HOME/appdata/sign/key.pem") != 0);
    KCHECK(strstr(g_out, "Not allowed") != NULL);
    KCHECK(sh("cp $HOME/appdata/sign/key.pem k.pem") != 0);
}

/* Tab in the line editor: a single match is taken, several are cycled
 * (Tab forward, Shift+Tab = ESC [ Z back), names are escaped. */
KTEST(tab_cycles_through_file_names)
{
    char path[512];
    const char *files[] = { "tabs/a.txt", "tabs/b.txt", "tabs/my notes.txt" };
    snprintf(path, sizeof path, "%s/users/user/tabs", g_root);
    mkdir(path, 0755);
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "%s/users/user/%s", g_root, files[i]);
        FILE *f = fopen(path, "w");
        if (f) { fputs(files[i], f); fclose(f); }
    }
    snprintf(path, sizeof path, "%s/users/user/keys.txt", g_root);
    FILE *f = fopen(path, "w");
    KCHECK(f != NULL);
    if (!f) return;
    fputs("ec\t T1\n"                /* program name, one match: "echo " */
          "cat ta\t\t\t\033[Z\n"  /* tabs/ -> a.txt -> b.txt -> back to a.txt */
          "cat tabs/m\t\n"           /* my\ notes.txt */
          "exit\n", f);
    fclose(f);
    KCHECK_EQ(sh("shell -i < keys.txt"), 0);
    KCHECK(strstr(g_out, "\nT1\n") != NULL);
    KCHECK(strstr(g_out, "cat tabs/a.txt\033[K\ntabs/a.txt") != NULL); /* cat ran on a.txt */
    KCHECK(strstr(g_out, "cat tabs/my\\ notes.txt ") != NULL);
    KCHECK(strstr(g_out, "\033[K\ntabs/my notes.txt") != NULL);
}

/* rm -r checks the whole tree first: one entry that may not go and nothing
 * is removed; "." and ".." are refused (KST-152). */
KTEST(rm_r_removes_all_or_nothing)
{
    KCHECK_EQ(sh("mkdir keep; echo x > keep/file.txt"), 0);
    KCHECK_EQ(sh("rm -r ."), 1);
    KCHECK(strstr(g_out, "refusing to remove '.'") != NULL);
    KCHECK_EQ(sh("rm -r keep/.."), 1);
    KCHECK_EQ(sh("rm -r $HOME"), 1);
    KCHECK(strstr(g_out, "nothing was removed") != NULL);
    KCHECK_EQ(sh("cat keep/file.txt"), 0);
    KCHECK_STR(g_out, "x\n");
    KCHECK_EQ(sh("rm -r keep; ls keep"), 1);
}

/* * ? [..] expand to the sorted matching names (KST-153); quoted or
 * escaped they stay; no match leaves the word; hundreds of names fit. */
KTEST(wildcards_select_files)
{
    char path[512];
    const char *files[] = { "g/a.txt", "g/b.txt", "g/c.c", "g/.hidden", "g/my file.txt", "g/sub/z.c" };
    snprintf(path, sizeof path, "%s/users/user/g", g_root);
    mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/users/user/g/sub", g_root);
    mkdir(path, 0755);
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        snprintf(path, sizeof path, "%s/users/user/%s", g_root, files[i]);
        FILE *f = fopen(path, "w");
        if (f) fclose(f);
    }
    KCHECK_EQ(sh("cd g; echo *"), 0);
    KCHECK_STR(g_out, "a.txt b.txt c.c my file.txt sub\n");
    KCHECK_EQ(sh("echo g/*.txt"), 0);
    KCHECK_STR(g_out, "g/a.txt g/b.txt g/my file.txt\n");
    KCHECK_EQ(sh("echo g/?.c g/[ab].txt g/[!a].txt g/*/*.c"), 0);
    KCHECK_STR(g_out, "g/c.c g/a.txt g/b.txt g/b.txt g/sub/z.c\n");
    KCHECK_EQ(sh("echo '*' \"g/*\" g/\\* g/none*"), 0);
    KCHECK_STR(g_out, "* g/* g/* g/none*\n");
    KCHECK_EQ(sh("rm g/*.txt; ls g"), 0);
    KCHECK_STR(g_out, "c.c   sub/\n"); /* * does not match .hidden */
    KCHECK_EQ(sh("ls -A g"), 0);
    KCHECK_STR(g_out, ".hidden  c.c      sub/\n"); /* ls hides it without -a / -A */
    /* many names in one command */
    snprintf(path, sizeof path, "%s/users/user/many", g_root);
    mkdir(path, 0755);
    for (int i = 0; i < 300; i++) {
        snprintf(path, sizeof path, "%s/users/user/many/file%03d.txt", g_root, i);
        FILE *f = fopen(path, "w");
        if (f) fclose(f);
    }
    KCHECK_EQ(sh("rm many/*; ls many"), 0);
    KCHECK_STR(g_out, "");
}

/* KST-164: the usual commands, as programs */
/* desktop.kxe, explorer.kxe and welcome.kexe start programs without waiting:
 * after 16 the places were used up ("Too many open files") */
static void body_image(void *arg)
{
    job *j = arg;
    char err[512];
    kld_opts o = { .grants = "log,time,spawn", .auto_release = true };
    kld_domain *d = kld_load_file("build/tests/shell/spawnmany.kxe", &o, err, sizeof err);
    if (!d) { snprintf(g_out, sizeof g_out, "load: %s", err); j->code = -999; return; }
    j->code = kld_domain_start(d, NULL) ? -998 : kld_domain_wait(d);
    kld_domain_free(d);
}

static int run_image(void)
{
    setup();
    job j = { NULL, 0 };
    g_out[0] = 0;
    sched_t *s = sched_create(NULL);
    kld_runtime_init(s);
    sched_spawn(s, "test", body_image, &j);
    sched_run(s);
    sched_destroy(s);
    return j.code;
}

KTEST(starting_programs_without_waiting_never_runs_out_of_places)
{
    int rc = run_image();
    if (rc) fprintf(stderr, "  spawnmany: %d %s\n", rc, g_out);
    KCHECK_EQ(rc, 0);
}

KTEST(file_and_text_commands)
{
    KCHECK_EQ(sh("mkdir -p t/a/b; touch t/a/x.txt; echo hello > t/a/b/h.c; echo world >> t/a/b/h.c"), 0);
    KCHECK_EQ(sh("tree t"), 0);
    KCHECK_STR(g_out, "t\n`-- a/\n    |-- b/\n    |   `-- h.c\n    `-- x.txt\n\n2 folders, 2 files\n");
    KCHECK_EQ(sh("find t -name '*.c'"), 0);
    KCHECK_STR(g_out, "t/a/b/h.c\n");
    KCHECK_EQ(sh("grep -rn wor t"), 0);
    KCHECK_STR(g_out, "t/a/b/h.c:2:world\n");
    KCHECK_EQ(sh("grep -c '^h.*o$' t/a/b/h.c"), 0);
    KCHECK_STR(g_out, "1\n");
    KCHECK_EQ(sh("cat t/a/b/h.c | sort -r | head -n 1"), 0);
    KCHECK_STR(g_out, "world\n");
    KCHECK_EQ(sh("tail -1 t/a/b/h.c"), 0);
    KCHECK_STR(g_out, "world\n");
    KCHECK_EQ(sh("wc -l t/a/b/h.c"), 0);
    KCHECK_STR(g_out, "      2 t/a/b/h.c\n");
    KCHECK_EQ(sh("echo b; echo a; echo b"), 0);
    KCHECK_EQ(sh("cp -r t t2; ls -1 t2/a"), 0);
    KCHECK_STR(g_out, "b/\nx.txt\n");
    KCHECK_EQ(sh("ls -l t2/a/b"), 0);
    KCHECK(strstr(g_out, "total 12\n-        12  ") != NULL);
    KCHECK_EQ(sh("rm -rf t2 nothere; ls t2"), 1);
    KCHECK_EQ(sh("rm t"), 1);
    KCHECK(strstr(g_out, "use rm -r") != NULL);
    KCHECK_EQ(sh("basename /a/b.txt .txt; dirname /a/b.txt; which ls"), 0);
    KCHECK_STR(g_out, "b\n/a\n/system/programs/ls.kxe\n");
    KCHECK_EQ(sh("rm -r t"), 0);
    /* KST-171 */
    KCHECK_EQ(sh("cp /system/programs/hello.kxe hi.kxe; install hi.kxe; uninstall hi"), 0);
    KCHECK(strstr(g_out, "uninstalled hi") != NULL);
    KCHECK_EQ(sh("uninstall ls"), 1);
    KCHECK(strstr(g_out, "part of the system") != NULL);
}

KTEST_MAIN()
