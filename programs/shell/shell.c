/* Kestrel Shell: a verified program like any other (ADR-0015).
 *
 * It reads command lines, starts programs with kestrel.proc.spawn and
 * connects them with pipes and files. It has no power of its own over the
 * programs it starts: each one runs with ITS permissions (allow), never the
 * shell's. The shell itself may read the whole tree, write in the user's
 * folder and start programs ("log time fs:read:/ fs:write:~ spawn").
 *
 *   a | b | c          pipeline            a < in > out >> log   redirection
 *   a 2> err  a 2>&1   errors to a file / to the output
 *   a ; b              one after the other $?  $HOME  $PWD $NAME expansion
 *   a &                in the background   jobs  wait            background
 *   NAME=value         a shell variable    set  unset NAME       variables
 *   'x y'  "x $y"  \   quoting             cd pwd exit help      built-ins
 *   *  ?  [a-z] [!x]   file name patterns (unquoted; no match: the word stays)
 *
 * shell -i: interactive, with the line editor (the terminal window echoes
 * nothing itself: the shell draws the line). Without -i it reads plain lines
 * (scripts, pipes). shell -c "LINE" runs one line. */
#include <ctype.h>
#include <kestrel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_WORDS 2048
#define MAX_CMDS 8
#define LINE_MAX 16384 /* long command lines (a linker's arguments) are not cut */
#define HIST_MAX 64

typedef struct {
    char *v[MAX_WORDS + 1];
    int n;
    char *in, *out, *err;
    int append, err_append, err_to_out; /* 2>> FILE, 2>&1 */
} cmd;

/* ---- shell variables (NAME=value) ---- */
#define VARS_MAX 128
static struct { char name[64]; char *value; } g_vars[VARS_MAX];
static int g_nvars;

static const char *var_get(const char *name) {
    for (int i = 0; i < g_nvars; i++)
        if (!strcmp(g_vars[i].name, name)) return g_vars[i].value;
    return getenv(name); /* what the shell was started with */
}

static int var_set(const char *name, const char *value) {
    for (int i = 0; i < g_nvars; i++)
        if (!strcmp(g_vars[i].name, name)) { free(g_vars[i].value); g_vars[i].value = strdup(value); return 0; }
    if (g_nvars == VARS_MAX || strlen(name) >= sizeof g_vars[0].name) return -1;
    snprintf(g_vars[g_nvars].name, sizeof g_vars[0].name, "%s", name);
    g_vars[g_nvars++].value = strdup(value);
    return 0;
}

static void var_unset(const char *name) {
    for (int i = 0; i < g_nvars; i++)
        if (!strcmp(g_vars[i].name, name)) {
            free(g_vars[i].value);
            g_vars[i] = g_vars[--g_nvars];
            return;
        }
}

/* "NAME=value": the length of NAME, else 0 */
static size_t assignment(const char *w) {
    size_t i = 0;
    if (!(isalpha((unsigned char)w[0]) || w[0] == '_')) return 0;
    while (isalnum((unsigned char)w[i]) || w[i] == '_') i++;
    return w[i] == '=' ? i : 0;
}

static int g_status;
static int g_exit = -1;
static char g_home[512] = "/users/user";

static void err(const char *fmt, const char *a, const char *b) {
    fprintf(stderr, fmt, a, b);
}

/* ---- parsing -------------------------------------------------------------- */
static char *expand(const char *word) {
    char out[LINE_MAX];
    size_t o = 0;
    if (word[0] == '~' && (word[1] == 0 || word[1] == '/')) { /* ~ and ~/x: the user's folder */
        o = (size_t)snprintf(out, sizeof out, "%s", g_home);
        if (o >= sizeof out) o = sizeof out - 1;
        word++;
    }
    for (const char *p = word; *p && o + 1 < sizeof out; p++) {
        if (*p != '$') { out[o++] = *p; continue; }
        char val[600] = "", name[64];
        size_t nl = 0;
        if (p[1] == '?') { snprintf(val, sizeof val, "%d", g_status); p++; }
        else {
            const char *s = p + 1;
            int brace = *s == '{';
            if (brace) s++;
            while ((isalnum((unsigned char)*s) || *s == '_') && nl + 1 < sizeof name) name[nl++] = *s++;
            name[nl] = 0;
            if (!nl || (brace && *s != '}')) { out[o++] = *p; continue; }
            p = brace ? s : s - 1;
            if (!strcmp(name, "HOME")) snprintf(val, sizeof val, "%s", g_home);
            else if (!strcmp(name, "PWD")) k_getcwd(val, sizeof val);
            else { const char *v = var_get(name); if (v) snprintf(val, sizeof val, "%s", v); }
        }
        for (char *v = val; *v && o + 1 < sizeof out; v++) out[o++] = *v;
    }
    out[o] = 0;
    return strdup(out);
}

static void cmd_free(cmd *c) {
    for (int i = 0; i < c->n; i++) free(c->v[i]);
    free(c->in);
    free(c->out);
    free(c->err);
    memset(c, 0, sizeof *c);
}

static int add_word(cmd *c, char *s) {
    if (c->n == MAX_WORDS) { free(s); return 0; }
    c->v[c->n++] = s;
    return 1;
}

/* ---- file name patterns ------------------------------------------------------------
 * Unquoted * ? [ are marked while parsing (quoted or escaped ones stay
 * literal); a marked word becomes the sorted matching paths, matched folder
 * by folder: "*.c", "docs/[a-c]?.txt", "../notes*". Names starting with "."
 * only match a pattern starting with ".". No match: the word as typed. */
#define G_STAR '\x01'
#define G_ONE '\x02'
#define G_SET '\x03'

static int utf8_len(const char *s) {
    unsigned char c = (unsigned char)*s;
    int n = c < 0xc0 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4; /* a stray continuation byte: 1 */
    for (int i = 1; i < n; i++) if (!s[i]) return i;
    return n;
}

/* [set]: at p just after the marker; *end set past ']'. -1: not a set. */
static int set_match(const char *p, const char *name, const char **end) {
    int neg = *p == '!' || *p == '^', hit = 0;
    if (neg) p++;
    const char *q = p;
    unsigned char c = (unsigned char)*name;
    do {
        if (!*q) return -1;
        if (q[1] == '-' && q[2] && q[2] != ']') {
            if (c >= (unsigned char)q[0] && c <= (unsigned char)q[2]) hit = 1;
            q += 3;
        } else {
            if (c == (unsigned char)*q) hit = 1;
            q++;
        }
    } while (*q != ']');
    *end = q + 1;
    return hit != neg;
}

static int gmatch(const char *p, const char *n) {
    for (; *p; ) {
        if (*p == G_STAR) {
            while (*p == G_STAR) p++;
            if (!*p) return 1;
            for (; *n; n += utf8_len(n))
                if (gmatch(p, n)) return 1;
            return gmatch(p, n);
        }
        if (!*n) return 0;
        if (*p == G_ONE) { p++; n += utf8_len(n); continue; }
        if (*p == G_SET) {
            const char *end;
            int r = set_match(p + 1, n, &end);
            if (r >= 0) { if (!r) return 0; p = end; n += utf8_len(n); continue; }
            if (*n != '[') return 0; /* no closing ]: a plain [ */
            p++, n++;
            continue;
        }
        if (*p != *n) return 0;
        p++, n++;
    }
    return !*n;
}

static int has_marks(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (s[i] == G_STAR || s[i] == G_ONE || s[i] == G_SET) return 1;
    return 0;
}

static void unmark(char *s) {
    for (; *s; s++) *s = *s == G_STAR ? '*' : *s == G_ONE ? '?' : *s == G_SET ? '[' : *s;
}

typedef struct { char **v; int n, cap; } strs;

static void strs_add(strs *r, const char *s) {
    if (r->n == r->cap) r->v = realloc(r->v, (size_t)(r->cap = r->cap * 2 + 16) * sizeof *r->v);
    r->v[r->n++] = strdup(s);
}

/* matches of the components in `rest` below `have` ("" = the current folder) */
static void glob_walk(const char *have, const char *rest, strs *r) {
    while (*rest == '/') rest++;
    if (!*rest) { strs_add(r, have); return; }
    const char *slash = strchr(rest, '/');
    size_t cl = slash ? (size_t)(slash - rest) : strlen(rest);
    char comp[512], path[LINE_MAX];
    if (cl >= sizeof comp) return;
    memcpy(comp, rest, cl);
    comp[cl] = 0;
    const char *sep = *have && have[strlen(have) - 1] != '/' ? "/" : "";
    if (!has_marks(comp, cl)) { /* a plain component: must exist */
        snprintf(path, sizeof path, "%s%s%s", have, sep, comp);
        k_stat_t st;
        if (k_stat(path, &st)) return;
        if (slash && st.type != K_FT_DIR) return;
        glob_walk(path, rest + cl, r);
        return;
    }
    static char buf[65536];
    int n = k_list(*have ? have : ".", buf, sizeof buf - 1);
    if (n <= 0) return;
    buf[n] = 0;
    char *copy = strdup(buf); /* the static buffer is reused deeper down */
    for (char *l = copy; *l; ) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        if (l[0] && l[1] == ' ') {
            const char *name = l + 2;
            if ((name[0] != '.' || comp[0] == '.') && (!slash || l[0] == 'd') && gmatch(comp, name)) {
                snprintf(path, sizeof path, "%s%s%s", have, sep, name);
                glob_walk(path, rest + cl, r);
            }
        }
        if (!nl) break;
        l = nl + 1;
    }
    free(copy);
}

static int str_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int add_word(cmd *c, char *s);

static void add_glob(cmd *c, char *w) {
    if (!has_marks(w, strlen(w))) { add_word(c, w); return; }
    strs r = {0};
    glob_walk(w[0] == '/' ? "/" : "", w[0] == '/' ? w + 1 : w, &r);
    if (!r.n) { unmark(w); add_word(c, w); free(r.v); return; }
    free(w);
    qsort(r.v, (size_t)r.n, sizeof *r.v, str_cmp);
    for (int i = 0; i < r.n; i++)
        if (!add_word(c, r.v[i])) { for (int j = i + 1; j < r.n; j++) free(r.v[j]); break; }
    free(r.v);
}

/* One command: words and redirections. '...' literal, "..." with \ escapes
 * and $ expansion, \ escapes outside quotes. */
static int parse_cmd(const char *s, cmd *c, char *e, size_t en) {
    memset(c, 0, sizeof *c);
    char word[LINE_MAX];
    size_t wl = 0;
    int quoted = 0;
    for (; *s; s++) {
        char ch = *s;
        if (ch == ' ' || ch == '\t') {
            if (wl || quoted) { word[wl] = 0; add_glob(c, expand(word)); wl = 0; quoted = 0; }
            continue;
        }
        if (wl == 1 && word[0] == '2' && !quoted && ch == '>') { /* 2> FILE, 2>> FILE, 2>&1 */
            wl = 0;
            if (s[1] == '&' && s[2] == '1') { c->err_to_out = 1; s += 2; continue; }
            char target[LINE_MAX];
            size_t tl = 0;
            int append = s[1] == '>';
            if (append) s++;
            while (s[1] == ' ') s++;
            while (s[1] && s[1] != ' ' && s[1] != '\t' && s[1] != '<' && s[1] != '>' && tl + 1 < sizeof target) target[tl++] = *++s;
            target[tl] = 0;
            if (!tl) { snprintf(e, en, "missing file name after 2>"); return 0; }
            free(c->err);
            c->err = expand(target);
            c->err_append = append;
            continue;
        }
        if (!wl && !quoted && (ch == '<' || ch == '>')) {
            char target[LINE_MAX];
            size_t tl = 0;
            int append = ch == '>' && s[1] == '>';
            if (append) s++;
            while (s[1] == ' ') s++;
            while (s[1] && s[1] != ' ' && s[1] != '\t' && s[1] != '<' && s[1] != '>' && tl + 1 < sizeof target) target[tl++] = *++s;
            target[tl] = 0;
            if (!tl) { snprintf(e, en, "missing file name after %c", ch); return 0; }
            if (ch == '<') { free(c->in); c->in = expand(target); }
            else { free(c->out); c->out = expand(target); c->append = append; }
            continue;
        }
        if (ch == '\'') {
            quoted = 1;
            while (*++s && *s != '\'') if (wl + 1 < sizeof word) word[wl++] = *s;
            if (!*s) { snprintf(e, en, "unterminated quote"); return 0; }
            continue;
        }
        if (ch == '"') {
            quoted = 1;
            while (*++s && *s != '"') {
                char x = *s;
                if (x == '\\' && (s[1] == '"' || s[1] == '\\')) x = *++s;
                if (wl + 1 < sizeof word) word[wl++] = x;
            }
            if (!*s) { snprintf(e, en, "unterminated quote"); return 0; }
            continue;
        }
        if (ch == '\\' && s[1]) ch = *++s;
        else if (ch == '*') ch = G_STAR; /* unquoted pattern characters */
        else if (ch == '?' && !(wl && word[wl - 1] == '$')) ch = G_ONE; /* $? is the exit code */
        else if (ch == '[') ch = G_SET;
        if (wl + 1 < sizeof word) word[wl++] = ch;
    }
    if (wl || quoted) { word[wl] = 0; add_glob(c, expand(word)); }
    c->v[c->n] = NULL;
    return 1;
}

static int parse_pipeline(char *line, cmd *cmds, char *e, size_t en) {
    int n = 0;
    char *start = line;
    for (char *p = line;; p++) {
        if (*p == '\'') { while (*++p && *p != '\'') {} if (!*p) p--; }
        else if (*p == '"') { while (*++p && *p != '"') {} if (!*p) p--; }
        else if (*p == '|' || !*p) {
            char end = *p;
            *p = 0;
            if (n == MAX_CMDS) { snprintf(e, en, "too many commands in the pipeline"); goto bad; }
            if (!parse_cmd(start, &cmds[n], e, en)) goto bad;
            if (!cmds[n].n) { cmd_free(&cmds[n]); snprintf(e, en, "empty command in the pipeline"); goto bad; }
            n++;
            if (!end) break;
            start = p + 1;
        }
    }
    return n;
bad:
    for (int i = 0; i < n; i++) cmd_free(&cmds[i]);
    return -1;
}

/* ---- built-ins --------------------------------------------------------------- */
static const char HELP[] =
    "Kestrel Shell - every command is a verified program with its own permissions.\n"
    "files:      ls [-laRh] cat cp [-r] mv rm [-rf] mkdir [-p] rmdir touch tree\n"
    "            find PATH -name '*.c'   du [-sh]   df [-h]   basename dirname which\n"
    "text:       grep [-rinv] head [-n N] tail [-n N] wc sort [-rnu] uniq [-c] echo\n"
    "programs:   install FILE.kxe [GRANT...]   uninstall NAME   allow PROG GRANT...\n"
    "system:     ps  kill ID|NAME  log [N]  date  sleep N  clear\n"
    "  net             net lookup NAME       net get http://HOST/PATH\n"
    "  allow           allow PROG [GRANT...|nothing|default]   (permissions)\n"
    "  hello  fs       demo programs\n"
    "built-ins:  cd [DIR]   pwd   exit [CODE]   help   set   unset NAME   jobs   wait\n"
    "pipelines:  a | b      redirection: a < FILE   a > FILE   a >> FILE   a 2> FILE   a 2>&1   a ; b\n"
    "background: a &        variables:   NAME=value   echo $NAME   ($? the last exit code)\n"
    "patterns:   *  ?  [abc] [a-z] [!x]   e.g. rm *.txt   cp docs/* backup   ('*' or \\* = a star)\n"
    "grants:     log time fs fs:read:DIR fs:write:DIR spawn procs policy net syslog ui\n"
    "keys:       arrows, Home/End, Backspace/Del, Up/Down history, Ctrl-A/E/K/U/W/L/C\n"
    "            Tab / Shift+Tab: cycle through matching files (programs in the first word)\n";

static int is_builtin(const char *n) {
    return !strcmp(n, "cd") || !strcmp(n, "pwd") || !strcmp(n, "exit") || !strcmp(n, "help") || !strcmp(n, "set") ||
           !strcmp(n, "unset") || !strcmp(n, "export") || !strcmp(n, "jobs") || !strcmp(n, "wait");
}

/* ---- background jobs (a &) ---- */
#define JOBS_MAX 16
static struct { int id; int procs[MAX_CMDS]; int n; char name[80]; } g_jobs[JOBS_MAX];
static int g_njobs, g_next_job = 1;

static void job_add(const int *procs, int n, const char *name) {
    if (g_njobs == JOBS_MAX) { /* full: wait for the oldest */
        for (int i = 0; i < g_jobs[0].n; i++) if (g_jobs[0].procs[i] >= 0) k_wait(g_jobs[0].procs[i]);
        memmove(g_jobs, g_jobs + 1, sizeof g_jobs[0] * (JOBS_MAX - 1));
        g_njobs--;
    }
    g_jobs[g_njobs].id = g_next_job++;
    g_jobs[g_njobs].n = n;
    memcpy(g_jobs[g_njobs].procs, procs, sizeof(int) * (size_t)n);
    snprintf(g_jobs[g_njobs].name, sizeof g_jobs[0].name, "%s", name);
    char b[120];
    snprintf(b, sizeof b, "[%d] %s\n", g_jobs[g_njobs].id, name);
    k_write(2, b, (int)strlen(b));
    g_njobs++;
}

/* jobs that ended: "[n] Done  name" (wait_all: wait for every job first) */
static void jobs_reap(int wait_all) {
    for (int j = 0; j < g_njobs;) {
        int running = 0, code = 0;
        for (int i = 0; i < g_jobs[j].n; i++) {
            int p = g_jobs[j].procs[i];
            if (p < 0) continue;
            int r = wait_all ? k_wait(p) : k_poll(p);
            if (r == -11 && !wait_all) { running = 1; continue; } /* -EAGAIN: still running */
            g_jobs[j].procs[i] = -1;
            if (i == g_jobs[j].n - 1) code = r;
        }
        if (running) { j++; continue; }
        char b[160];
        if (code) snprintf(b, sizeof b, "[%d] Exit %d  %s\n", g_jobs[j].id, code, g_jobs[j].name);
        else snprintf(b, sizeof b, "[%d] Done  %s\n", g_jobs[j].id, g_jobs[j].name);
        k_write(2, b, (int)strlen(b));
        g_jobs[j] = g_jobs[--g_njobs];
    }
}

static int builtin(cmd *c, int out) {
    const char *name = c->v[0];
    char buf[1024];
    if (!strcmp(name, "cd")) {
        const char *dir = c->n > 1 ? c->v[1] : g_home;
        int r = k_chdir(dir);
        if (r < 0) { err("cd: %s: %s\n", dir, strerror(-r)); return 1; }
        return 0;
    }
    if (!strcmp(name, "pwd")) {
        int n = k_getcwd(buf, sizeof buf - 1);
        if (n < 0) return 1;
        strcat(buf, "\n");
        k_write(out, buf, (int)strlen(buf));
        return 0;
    }
    if (!strcmp(name, "help")) { k_write(out, HELP, sizeof HELP - 1); return 0; }
    if (!strcmp(name, "set")) { /* the shell's variables */
        for (int i = 0; i < g_nvars; i++) {
            char b[1200];
            snprintf(b, sizeof b, "%s=%s\n", g_vars[i].name, g_vars[i].value);
            k_write(out, b, (int)strlen(b));
        }
        return 0;
    }
    if (!strcmp(name, "unset")) { for (int i = 1; i < c->n; i++) var_unset(c->v[i]); return 0; }
    if (!strcmp(name, "export")) { /* export NAME=value: as NAME=value (programs get no environment yet) */
        for (int i = 1; i < c->n; i++) {
            size_t nl = assignment(c->v[i]);
            if (nl) { c->v[i][nl] = 0; var_set(c->v[i], c->v[i] + nl + 1); }
        }
        return 0;
    }
    if (!strcmp(name, "jobs")) {
        for (int i = 0; i < g_njobs; i++) {
            char b[120];
            snprintf(b, sizeof b, "[%d] Running  %s\n", g_jobs[i].id, g_jobs[i].name);
            k_write(out, b, (int)strlen(b));
        }
        return 0;
    }
    if (!strcmp(name, "wait")) { jobs_reap(1); return 0; }
    g_exit = c->n > 1 ? atoi(c->v[1]) : g_status; /* exit */
    return g_exit;
}

/* ---- running a pipeline ---------------------------------------------------------- */
static int open_redirect(const char *path, int write, int append) {
    int h = k_open(path, write ? (K_O_WRITE | K_O_CREATE | (append ? K_O_APPEND : K_O_TRUNC)) : K_O_READ);
    if (h < 0) err("%s: %s\n", path, strerror(-h));
    return h;
}

static int run_pipeline(cmd *cmds, int n, int background, const char *text) {
    int procs[MAX_CMDS], status = 0;
    /* NAME=value [NAME=value...] alone: shell variables */
    if (n == 1 && assignment(cmds[0].v[0])) {
        int all = 1;
        for (int i = 0; i < cmds[0].n; i++) all &= assignment(cmds[0].v[i]) > 0;
        if (all) {
            for (int i = 0; i < cmds[0].n; i++) {
                size_t nl = assignment(cmds[0].v[i]);
                cmds[0].v[i][nl] = 0;
                if (var_set(cmds[0].v[i], cmds[0].v[i] + nl + 1)) err("shell: too many variables%s%s\n", "", "");
            }
            return 0;
        }
    }
    int prev_read = K_INHERIT;
    for (int i = 0; i < n; i++) procs[i] = -1;
    for (int i = 0; i < n; i++) {
        cmd *c = &cmds[i];
        int in = prev_read, out = K_INHERIT, errh = K_INHERIT, pipefd[2] = {-1, -1}, rin = -1, rout = -1, rerr = -1;
        if (i + 1 < n) {
            if (k_pipe(pipefd) < 0) { err("%s%s: cannot create a pipe\n", "", c->v[0]); status = 1; break; }
            out = pipefd[1];
        }
        if (c->in && (in = rin = open_redirect(c->in, 0, 0)) < 0) { status = 1; goto next; }
        if (c->out && (out = rout = open_redirect(c->out, 1, c->append)) < 0) { status = 1; goto next; }
        if (c->err && (errh = rerr = open_redirect(c->err, 1, c->err_append)) < 0) { status = 1; goto next; }
        if (c->err_to_out) errh = out == K_INHERIT ? 1 : out;
        if (is_builtin(c->v[0])) {
            status = builtin(c, out == K_INHERIT ? 1 : out);
        } else {
            int stdio[3] = {in, out, errh};
            int p = k_spawn((const char *const *)c->v, c->n, stdio);
            if (p < 0) {
                if (p == -2) err("%s: command not found (type help)%s\n", c->v[0], "");
                else if (p == -13) err("%s: not allowed to start programs%s\n", c->v[0], "");
                status = p == -2 ? 127 : 126;
            } else procs[i] = p;
        }
    next:
        /* the shell's copies of the ends it handed over */
        if (prev_read != K_INHERIT) k_close(prev_read);
        if (pipefd[1] >= 0) k_close(pipefd[1]);
        if (rin >= 0) k_close(rin);
        if (rout >= 0) k_close(rout);
        if (rerr >= 0) k_close(rerr);
        prev_read = pipefd[0] >= 0 ? pipefd[0] : K_INHERIT;
    }
    if (prev_read != K_INHERIT) k_close(prev_read);
    if (background) {
        int any = 0;
        for (int i = 0; i < n; i++) any |= procs[i] >= 0;
        if (any) job_add(procs, n, text);
        return status;
    }
    for (int i = 0; i < n; i++) {
        if (procs[i] < 0) continue;
        int code = k_wait(procs[i]);
        if (i == n - 1) status = code;
        if (code < 0 && i == n - 1) fprintf(stderr, "%s: ended with %d (%s)\n", cmds[i].v[0], code, strerror(-code));
    }
    return status;
}

static void run_line(const char *text) {
    char buf[LINE_MAX];
    snprintf(buf, sizeof buf, "%s", text);
    char *start = buf;
    for (char *p = buf;; p++) {
        if (*p == '\'') { while (*++p && *p != '\'') {} if (!*p) p--; }
        else if (*p == '"') { while (*++p && *p != '"') {} if (!*p) p--; }
        else if (*p == ';' || !*p || (*p == '&' && !(p > buf && p[-1] == '>')) || (*p == '#' && (p == buf || p[-1] == ' '))) {
            char end = *p;
            *p = 0;
            while (*start == ' ') start++;
            if (*start) {
                static cmd cmds[MAX_CMDS]; /* large (MAX_WORDS); run_line does not nest */
                char e[128];
                int n = parse_pipeline(start, cmds, e, sizeof e);
                if (n < 0) { err("shell: %s%s\n", e, ""); g_status = 2; }
                else {
                    char name[80];
                    snprintf(name, sizeof name, "%s", start);
                    g_status = run_pipeline(cmds, n, end == '&', name);
                    for (int i = 0; i < n; i++) cmd_free(&cmds[i]);
                }
            }
            if (!end || end == '#' || g_exit >= 0) break;
            start = p + 1;
        }
    }
}

/* ---- line editor ----------------------------------------------------------------- */
static char *g_hist[HIST_MAX];
static int g_hist_n;

static int rd(void) {
    unsigned char c;
    return k_read(0, &c, 1) == 1 ? c : -1;
}

static void out(const char *s) { k_write(1, s, (int)strlen(s)); }

static void redraw(const char *prompt, const char *line, size_t pos) {
    char buf[LINE_MAX + 128];
    size_t back = strlen(line) - pos;
    int n = snprintf(buf, sizeof buf, "\r\033[K%s%s\033[K", prompt, line);
    if (back && n > 0 && (size_t)n < sizeof buf) snprintf(buf + n, sizeof buf - (size_t)n, "\033[%zuD", back);
    out(buf);
}

static int cont(unsigned char c) { return (c & 0xc0) == 0x80; }
static size_t prev_char(const char *l, size_t pos) { if (!pos) return 0; size_t i = pos - 1; while (i && cont((unsigned char)l[i])) i--; return pos - i; }
static size_t next_char(const char *l, size_t pos) { size_t n = strlen(l), i = pos + 1; while (i < n && cont((unsigned char)l[i])) i++; return i - pos; }

static void del(char *l, size_t *pos, size_t from, size_t to) {
    size_t n = strlen(l);
    if (to > n) to = n;
    if (from >= to) return;
    memmove(l + from, l + to, n - to + 1);
    if (*pos > to) *pos -= to - from;
    else if (*pos > from) *pos = from;
}

enum { K_NONE, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_DEL, K_BTAB };

static int escape_key(void) {
    int b = rd();
    if (b != '[' && b != 'O') return K_NONE;
    int c = rd();
    switch (c) {
    case 'A': return K_UP;
    case 'B': return K_DOWN;
    case 'C': return K_RIGHT;
    case 'D': return K_LEFT;
    case 'H': return K_HOME;
    case 'F': return K_END;
    case 'Z': return K_BTAB;
    default:
        if (c >= '1' && c <= '9') {
            int f;
            while ((f = rd()) >= '0' && f <= '9') {}
            if (f != '~') return K_NONE;
            return c == '1' ? K_HOME : c == '4' ? K_END : c == '3' ? K_DEL : K_NONE;
        }
        return K_NONE;
    }
}

static void hist_add(const char *l) {
    if (!*l || (g_hist_n && !strcmp(g_hist[g_hist_n - 1], l))) return;
    if (g_hist_n == HIST_MAX) { free(g_hist[0]); memmove(g_hist, g_hist + 1, (HIST_MAX - 1) * sizeof *g_hist); g_hist_n--; }
    g_hist[g_hist_n++] = strdup(l);
}

/* ---- Tab: cycle through the matching names ---------------------------------------
 * Tab replaces the word at the cursor by the first file (or folder, shown with
 * a trailing /) whose name starts with it; each further Tab shows the next,
 * Shift+Tab the previous, like the Windows command prompt. In the first word
 * of a command the names are programs. One match is taken at once. */
#define CMP_MAX 512
static struct {
    char *names[CMP_MAX];
    int n, at;
    size_t start, end; /* the replaced word in the line */
    char dir[LINE_MAX]; /* typed folder part, kept as typed */
} g_cmp;

static int special(char ch) { return ch == ' ' || ch == ';' || ch == '|' || ch == '<' || ch == '>' || ch == '\'' || ch == '"' || ch == '\\' || ch == '$'; }

static int name_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void cmp_add(const char *name) {
    if (g_cmp.n == CMP_MAX) return;
    for (int i = 0; i < g_cmp.n; i++)
        if (!strcmp(g_cmp.names[i], name)) return;
    g_cmp.names[g_cmp.n++] = strdup(name);
}

/* entries of folder `dir` starting with `pre`; programs: *.kxe files and
 * folders of installed programs, without ".kxe" */
static void cmp_list(const char *dir, const char *pre, int programs, int installed) {
    static char buf[65536];
    int n = k_list(*dir ? dir : ".", buf, sizeof buf - 1);
    if (n <= 0) return;
    buf[n] = 0;
    size_t pl = strlen(pre);
    for (char *l = buf; *l; ) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        if (l[0] && l[1] == ' ') {
            char type = l[0], *name = l + 2, item[300];
            if (!strncmp(name, pre, pl) && (name[0] != '.' || pre[0] == '.')) {
                size_t len = strlen(name);
                if (installed) { if (type == 'd') cmp_add(name); }
                else if (programs) { if (type == 'f' && len > 4 && !strcmp(name + len - 4, ".kxe")) { snprintf(item, sizeof item, "%.*s", (int)len - 4, name); cmp_add(item); } }
                else { snprintf(item, sizeof item, "%s%s", name, type == 'd' ? "/" : ""); cmp_add(item); }
            }
        }
        if (!nl) break;
        l = nl + 1;
    }
}

static void cmp_clear(void) {
    for (int i = 0; i < g_cmp.n; i++) free(g_cmp.names[i]);
    g_cmp.n = 0;
}

/* replace [start, end) with dir + names[at] (escaped); returns the new pos */
static size_t cmp_put(char *line, size_t cap, int final) {
    char word[LINE_MAX * 2], *w = word;
    const char *parts[2] = { g_cmp.dir, g_cmp.names[g_cmp.at] };
    for (int p = 0; p < 2; p++)
        for (const char *s = parts[p]; *s && w < word + sizeof word - 3; s++) {
            if (special(*s)) *w++ = '\\';
            *w++ = *s;
        }
    size_t nl = strlen(g_cmp.names[g_cmp.at]);
    if (final && nl && g_cmp.names[g_cmp.at][nl - 1] != '/') *w++ = ' ';
    *w = 0;
    size_t wl = strlen(word), tail = strlen(line + g_cmp.end);
    if (g_cmp.start + wl + tail + 1 > cap) return g_cmp.end;
    memmove(line + g_cmp.start + wl, line + g_cmp.end, tail + 1);
    memcpy(line + g_cmp.start, word, wl);
    g_cmp.end = g_cmp.start + wl;
    return g_cmp.end;
}

/* a new completion at pos; returns 1 if the line changed */
static int complete(char *line, size_t cap, size_t *pos, int dir_step) {
    cmp_clear();
    /* the word: from the last unescaped separator before pos */
    size_t start = 0;
    for (size_t i = 0; i < *pos; i++) {
        if (line[i] == '\\' && i + 1 < *pos) { i++; continue; }
        if (line[i] == ' ' || line[i] == ';' || line[i] == '|' || line[i] == '<' || line[i] == '>') start = i + 1;
    }
    char word[LINE_MAX];
    size_t wl = 0;
    for (size_t i = start; i < *pos && wl + 1 < sizeof word; i++) {
        if (line[i] == '\\' && i + 1 < *pos) i++;
        word[wl++] = line[i];
    }
    word[wl] = 0;
    /* first word of a command? */
    size_t b = start;
    while (b && line[b - 1] == ' ') b--;
    int first = b == 0 || line[b - 1] == ';' || line[b - 1] == '|';
    char *slash = strrchr(word, '/');
    if (slash) {
        snprintf(g_cmp.dir, sizeof g_cmp.dir, "%.*s", (int)(slash - word + 1), word);
        char d[LINE_MAX];
        snprintf(d, sizeof d, "%s", g_cmp.dir);
        cmp_list(d, slash + 1, 0, 0);
    } else {
        g_cmp.dir[0] = 0;
        if (first) {
            static const char *builtins[] = { "cd", "pwd", "exit", "help" };
            for (size_t i = 0; i < sizeof builtins / sizeof *builtins; i++)
                if (!strncmp(builtins[i], word, wl)) cmp_add(builtins[i]);
            cmp_list("/system/programs", word, 1, 0);
            cmp_list("/programs", word, 0, 1);
        } else cmp_list("", word, 0, 0);
    }
    if (!g_cmp.n) return 0;
    qsort(g_cmp.names, (size_t)g_cmp.n, sizeof *g_cmp.names, name_cmp);
    g_cmp.start = start;
    g_cmp.end = *pos;
    g_cmp.at = dir_step > 0 ? 0 : g_cmp.n - 1;
    *pos = cmp_put(line, cap, g_cmp.n == 1);
    if (g_cmp.n == 1) cmp_clear();
    return 1;
}

/* 1 = a line, 0 = end of input. */
static int edit_line(const char *prompt, char *line, size_t cap) {
    size_t pos = 0;
    int hp = g_hist_n;
    line[0] = 0;
    out(prompt);
    for (;;) {
        int c = rd();
        if (c < 0) { out("\n"); return 0; }
        int key = K_NONE;
        if (c == 0x1b) key = escape_key();
        int step = c == '\t' ? 1 : key == K_BTAB ? -1 : 0;
        if (step) {
            if (g_cmp.n > 1 && pos == g_cmp.end) { /* the next / previous name */
                g_cmp.at = (g_cmp.at + step + g_cmp.n) % g_cmp.n;
                pos = cmp_put(line, cap, 0);
            } else if (!complete(line, cap, &pos, step)) continue;
            redraw(prompt, line, pos);
            continue;
        }
        cmp_clear(); /* any other key takes the name shown */
        if (c == '\r' || c == '\n') { out("\n"); hist_add(line); return 1; }
        if (c == 0x7f || c == 0x08) del(line, &pos, pos - prev_char(line, pos), pos);
        else if (c == 0x01) pos = 0;
        else if (c == 0x05) pos = strlen(line);
        else if (c == 0x0b) line[pos] = 0;
        else if (c == 0x15) del(line, &pos, 0, pos);
        else if (c == 0x17) { size_t i = pos; while (i && line[i - 1] == ' ') i--; while (i && line[i - 1] != ' ') i--; del(line, &pos, i, pos); }
        else if (c == 0x0c) out("\033[2J\033[H");
        else if (c == 0x03) { out("^C\n"); line[0] = 0; pos = 0; }
        else if (c == 0x04) { if (!line[0]) { out("\n"); return 0; } del(line, &pos, pos, pos + next_char(line, pos)); }
        else if (c == 0x10 || c == 0x0e || key == K_UP || key == K_DOWN) {
            int want = hp + (c == 0x10 || key == K_UP ? -1 : 1);
            if (want >= 0 && want <= g_hist_n) {
                hp = want;
                snprintf(line, cap, "%s", want == g_hist_n ? "" : g_hist[want]);
                pos = strlen(line);
            }
        } else if (key == K_LEFT || c == 0x02) pos -= prev_char(line, pos);
        else if (key == K_RIGHT || c == 0x06) { if (pos < strlen(line)) pos += next_char(line, pos); }
        else if (key == K_HOME) pos = 0;
        else if (key == K_END) pos = strlen(line);
        else if (key == K_DEL) del(line, &pos, pos, pos + next_char(line, pos));
        else if (c >= 0x20 && c != 0x7f && strlen(line) + 2 < cap) {
            memmove(line + pos + 1, line + pos, strlen(line) - pos + 1);
            line[pos++] = (char)c;
        }
        redraw(prompt, line, pos);
    }
}

static int plain_line(char *line, size_t cap) {
    size_t n = 0;
    for (;;) {
        int c = rd();
        if (c < 0) { line[n] = 0; return n != 0; }
        if (c == '\n') break;
        if (c != '\r' && n + 1 < cap) line[n++] = (char)c;
    }
    line[n] = 0;
    return 1;
}

int main(int argc, char **argv) {
    int interactive = 0;
    const char *one = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-i")) interactive = 1;
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) one = argv[++i];
    }
    k_getcwd(g_home, sizeof g_home); /* started in the user's folder */
    if (one) { run_line(one); jobs_reap(1); return g_exit >= 0 ? g_exit : g_status; }
    char line[LINE_MAX];
    if (interactive) printf("Kestrel Shell - type help for the commands.\n");
    while (g_exit < 0) {
        jobs_reap(0); /* background jobs that ended: told before the prompt */
        char cwd[512], prompt[600];
        if (k_getcwd(cwd, sizeof cwd) < 0) snprintf(cwd, sizeof cwd, "?");
        size_t hl = strlen(g_home);
        if (!strncmp(cwd, g_home, hl) && (cwd[hl] == 0 || cwd[hl] == '/')) snprintf(prompt, sizeof prompt, "~%s$ ", cwd + hl);
        else snprintf(prompt, sizeof prompt, "%s$ ", cwd);
        if (!(interactive ? edit_line(prompt, line, sizeof line) : plain_line(line, sizeof line))) break;
        run_line(line);
    }
    jobs_reap(1); /* the end of a script waits for what it started */
    return g_exit >= 0 ? g_exit : g_status;
}
