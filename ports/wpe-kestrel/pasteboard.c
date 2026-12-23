/* Copy and paste in web pages through Kestrel's clipboard (KST-215).
 *
 * WebKit reaches the clipboard through libwpe's pasteboard, which asks its
 * backend library for "_wpe_pasteboard_interface": libwpe dlopen()s
 * libWPEBackend-default.so for that and calls abort() when it cannot. Kestrel
 * has no dlopen, so the browser answers that one request itself: dlopen of
 * the backend's name gives this file's handle, whose loader hands out a
 * pasteboard on ui_clipboard_get / ui_clipboard_set (the clipboard of every
 * text field). Every other library name still fails as before. */
#include <wpe/wpe.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"

static const char *g_err = "dlopen not implemented";

static void *pb_initialize(struct wpe_pasteboard *pb) { (void)pb; return NULL; }

static int clip_text(char **out) {
    int n = ui_clipboard_get(NULL, 0);
    if (n <= 0) return 0;
    char *s = malloc((size_t)n + 1);
    if (!s) return 0;
    int got = ui_clipboard_get(s, n);
    if (got < n) n = got > 0 ? got : 0;
    s[n] = 0;
    *out = s;
    return n;
}

static void pb_get_types(void *data, struct wpe_pasteboard_string_vector *v) {
    (void)data;
    v->strings = NULL, v->length = 0;
    if (ui_clipboard_get(NULL, 0) <= 0) return;
    static const char *const types[] = {"text/plain;charset=utf-8", "text/plain"};
    v->strings = calloc(2, sizeof *v->strings);
    if (!v->strings) return;
    for (int i = 0; i < 2; i++) wpe_pasteboard_string_initialize(&v->strings[i], types[i], strlen(types[i]));
    v->length = 2;
}

static void pb_get_string(void *data, const char *type, struct wpe_pasteboard_string *out) {
    (void)data;
    out->data = NULL, out->length = 0;
    if (strncmp(type, "text/plain", 10)) return; /* text only: Kestrel's clipboard holds text */
    char *s;
    int n = clip_text(&s);
    if (!n) return;
    wpe_pasteboard_string_initialize(out, s, (uint64_t)n);
    free(s);
}

static void pb_write(void *data, struct wpe_pasteboard_string_map *map) {
    (void)data;
    for (uint64_t i = 0; i < map->length; i++) {
        const struct wpe_pasteboard_string_pair *p = &map->pairs[i];
        if (p->type.data && !strncmp(p->type.data, "text/plain", 10) && p->string.data) {
            ui_clipboard_set(p->string.data, (int)p->string.length);
            return;
        }
    }
}

static struct wpe_pasteboard_interface g_pasteboard = {
    .initialize = pb_initialize, .get_types = pb_get_types, .get_string = pb_get_string, .write = pb_write,
};

static void *load_object(const char *name) {
    return !strcmp(name, "_wpe_pasteboard_interface") ? &g_pasteboard : NULL;
}

/* replaces libwpe's empty, weak one (tools/debian/recipes/libwpe.sh) */
struct wpe_loader_interface _wpe_loader_interface = { .load_object = load_object };
static char g_handle;

void *dlopen(const char *name, int flags) {
    (void)flags;
    if (name && !strcmp(name, "libWPEBackend-default.so")) return &g_handle;
    g_err = "dlopen not implemented";
    return NULL;
}

void *dlsym(void *handle, const char *name) {
    if (handle == &g_handle && name && !strcmp(name, "_wpe_loader_interface")) return &_wpe_loader_interface;
    g_err = "symbol not found";
    return NULL;
}

char *dlerror(void) { return (char *)g_err; }

int dlclose(void *handle) { (void)handle; return 0; }
