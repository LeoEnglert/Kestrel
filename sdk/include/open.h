/* kestrel_open.h: open a path, a web address or a command line in the right
 * program, as the desktop, Explorer, Run and Search do (KST-181).
 *
 *   ko_open("/users/me/notes.txt");        -> notes
 *   ko_open("/users/me");                  -> explorer
 *   ko_open("https://example.org");        -> browser
 *   ko_run("ls -l /system");               -> in a Kestrel Shell window
 *
 * Returns 0 or a negative error (kestrel.h). Needs the "spawn" permission
 * (and fs:read for the paths it looks at). */
#ifndef KESTREL_OPEN_H
#define KESTREL_OPEN_H

#include <kestrel.h>
#include <stdio.h>
#include <string.h>

/* 1 if a and b are the same text ignoring ASCII case ("TXT" equals "txt"). */
static inline int ko_ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if ((*a | 32) != (*b | 32)) return 0;
    return *a == *b;
}

/* The extension of a path without its dot ("c" for "/a/b.c"), "" when it has none. */
static inline const char *ko_ext(const char *path) {
    const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');
    return dot && (!slash || dot > slash) ? dot + 1 : "";
}

/* the program for a file: by its kind (extension) */
static inline const char *ko_program_for(const char *path) {
    const char *x = ko_ext(path);
    if (ko_ieq(x, "c") || ko_ieq(x, "h") || ko_ieq(x, "mk") || !strcmp(strrchr(path, '/') ? strrchr(path, '/') + 1 : path, "Makefile"))
        return "ide";
    if (ko_ieq(x, "ppm") || ko_ieq(x, "bmp") || ko_ieq(x, "png")) return "imageview";
    if (ko_ieq(x, "htm") || ko_ieq(x, "html")) return "browser";
    return "notes";
}

/* Starts a program on its own (k_spawn, then k_release: nobody waits for it). 0 or -errno. */
static inline int ko_start(const char *const *argv, int argc) {
    int p = k_spawn(argv, argc, NULL);
    if (p >= 0) k_release(p); /* it runs on its own */
    return p < 0 ? p : 0;
}

/* 1 if s is a web address (starts with http://, https:// or www.). */
static inline int ko_is_web(const char *s) {
    return !strncmp(s, "http://", 7) || !strncmp(s, "https://", 8) || !strncmp(s, "www.", 4);
}

/* open a folder, a file or a web address */
static inline int ko_open(const char *path) {
    if (ko_is_web(path)) {
        const char *argv[] = { "browser", path };
        return ko_start(argv, 2);
    }
    k_stat_t st;
    int rc = k_stat(path, &st);
    if (rc < 0) return rc;
    if (st.type == K_FT_DIR) {
        const char *argv[] = { "explorer", path };
        return ko_start(argv, 2);
    }
    size_t n = strlen(path);
    if (n > 4 && ko_ieq(path + n - 4, ".kxe")) { /* a program: start it */
        const char *argv[] = { path };
        return ko_start(argv, 1);
    }
    const char *argv[] = { ko_program_for(path), path };
    return ko_start(argv, 2);
}

/* is `prog` a program with windows? (the Start menu's programs are; others
 * are commands that write text: they get a Kestrel Shell window) */
static inline int ko_windowed(const char *prog) {
    static const char *const GUI[] = { "explorer", "terminal", "notes", "ide", "browser", "calc", "paint",
                                       "imageview", "taskmgr", "settings", "welcome", "help", "search", "run",
                                       "desktop", "login" };
    for (unsigned i = 0; i < sizeof GUI / sizeof GUI[0]; i++)
        if (!strcmp(prog, GUI[i])) return 1;
    return 0;
}

/* run a command line: a path or web address opens; a windowed program
 * starts; any other command runs in a Kestrel Shell window */
static inline int ko_run(const char *line) {
    while (*line == ' ') line++;
    if (!*line) return -22;
    if (ko_is_web(line) || line[0] == '/' || line[0] == '~') {
        k_stat_t st;
        if (ko_is_web(line) || k_stat(line, &st) == 0) return ko_open(line);
    }
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", line);
    const char *argv[33];
    int argc = 0;
    argv[argc++] = "terminal"; /* left out for windowed programs */
    for (char *t = buf; *t && argc < 32;) { /* words split at blanks */
        while (*t == ' ' || *t == '\t') *t++ = 0;
        if (!*t) break;
        argv[argc++] = t;
        while (*t && *t != ' ' && *t != '\t') t++;
    }
    if (argc < 2) return -22;
    if (ko_windowed(argv[1])) return ko_start(argv + 1, argc - 1);
    return ko_start(argv, argc); /* terminal COMMAND ARGS */
}

#endif
