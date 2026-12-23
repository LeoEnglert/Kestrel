/* glibcheck: GLib, GObject and GIO rebuilt from Debian work on Kestrel
 * (KST-198): main loop, signals through the generic marshaller (libffi),
 * threads, regular expressions (PCRE2), files, zlib. Exit code = failures. */
#include <gio/gio.h>
#include <glib-object.h>
#include <glib.h>
#include <glib/gstdio.h>

static int fails;
#define CHECK(what, ok) do { gboolean _ok = (ok); g_print("%-40s %s\n", what, _ok ? "ok" : "FAILED"); if (!_ok) fails++; } while (0)

static gboolean tick(gpointer data) { int *n = data; return ++*n < 3 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE; }
static gboolean stop(gpointer loop) { g_main_loop_quit(loop); return G_SOURCE_REMOVE; }
static double got_x; static int got_n; static char got_s[32];
static void on_pressed(GObject *o, int n, double x, const char *s, gpointer user) { (void)o; (void)user; got_n = n; got_x = x; g_strlcpy(got_s, s, sizeof got_s); }
static void work(gpointer item, gpointer user) { (void)item; g_atomic_int_add((int *)user, 1); }

int main(void)
{
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    int ticks = 0;
    g_timeout_add(10, tick, &ticks);
    g_timeout_add(100, stop, loop);
    g_main_loop_run(loop);
    CHECK("main loop + timeouts", ticks == 3);

    guint sig = g_signal_new("pressed", G_TYPE_OBJECT, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 3,
                             G_TYPE_INT, G_TYPE_DOUBLE, G_TYPE_STRING);
    GObject *obj = g_object_new(G_TYPE_OBJECT, NULL);
    g_signal_connect(obj, "pressed", G_CALLBACK(on_pressed), NULL);
    g_signal_emit(obj, sig, 0, 2, 10.5, "hallo");
    CHECK("signal, generic marshaller (libffi)", got_n == 2 && got_x == 10.5 && !g_strcmp0(got_s, "hallo"));
    g_object_unref(obj);

    int done = 0;
    GThreadPool *pool = g_thread_pool_new(work, &done, 4, FALSE, NULL);
    for (int i = 0; i < 100; i++) g_thread_pool_push(pool, GINT_TO_POINTER(i + 1), NULL);
    g_thread_pool_free(pool, FALSE, TRUE);
    CHECK("thread pool", done == 100);

    GRegex *re = g_regex_new("(\\w+)@(\\w+)\\.de", 0, 0, NULL);
    GMatchInfo *mi;
    gboolean m = g_regex_match(re, "mail an leo@kestrel.de bitte", 0, &mi);
    char *who = m ? g_match_info_fetch(mi, 1) : NULL;
    CHECK("regex (PCRE2)", who && !strcmp(who, "leo"));
    g_free(who); g_match_info_free(mi); g_regex_unref(re);

    GError *err = NULL;
    char *path = g_build_filename(g_get_home_dir(), "glibtest.tmp", NULL);
    CHECK("file write", g_file_set_contents(path, "Grüße aus GLib\n", -1, &err));
    char *text = NULL;
    CHECK("file read (GIO)", g_file_load_contents(g_file_new_for_path(path), NULL, &text, NULL, NULL, NULL) &&
          g_str_has_prefix(text, "Grüße"));
    g_free(text);
    g_unlink(path);

    GZlibCompressor *zc = g_zlib_compressor_new(G_ZLIB_COMPRESSOR_FORMAT_GZIP, 6);
    GOutputStream *mem = g_memory_output_stream_new_resizable();
    GOutputStream *gz = g_converter_output_stream_new(mem, G_CONVERTER(zc));
    for (int i = 0; i < 1000; i++) g_output_stream_write(gz, "kestrel ", 8, NULL, NULL);
    g_output_stream_close(gz, NULL, NULL);
    gsize zlen = g_memory_output_stream_get_data_size(G_MEMORY_OUTPUT_STREAM(mem));
    CHECK("gzip through GIO converters (zlib)", zlen > 10 && zlen < 200);

    char *s = g_strdup_printf("%s %d %.1f", g_get_user_name(), g_get_num_processors(), 2.5);
    g_print("user, CPUs: %s\n", s);
    g_free(s);
    g_print(fails ? "%d FAILED\n" : "all checks passed\n", fails);
    return fails;
}
