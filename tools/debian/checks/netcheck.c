/* netcheck: HTTPS through libsoup 3, GIO's TLS (glib-networking + OpenSSL)
 * and Kestrel's network on a Debian-built stack (KST-198). Needs the
 * permission "net". netcheck [URL]: prints status, TLS and the start of the
 * page. Exit code 0 when the page came with status 200. */
#include <libsoup/soup.h>
#include <stdio.h>

void g_io_openssl_load(GIOModule *module);

int main(int argc, char **argv)
{
    const char *url = argc > 1 ? argv[1] : "https://example.org/";
    g_io_openssl_load(NULL); /* GIO's TLS backend, linked in */
    SoupSession *s = soup_session_new_with_options("timeout", 20, NULL);
    SoupMessage *m = soup_message_new("GET", url);
    if (!m) { fprintf(stderr, "netcheck: not a URL: %s\n", url); return 2; }
    GError *err = NULL;
    GBytes *body = soup_session_send_and_read(s, m, NULL, &err);
    if (!body) { printf("netcheck: %s\n", err->message); return 1; }
    guint status = soup_message_get_status(m);
    GTlsCertificateFlags tls = soup_message_get_tls_peer_certificate_errors(m);
    gsize n;
    const char *data = g_bytes_get_data(body, &n);
    printf("%s: HTTP %u, %s, %s, %zu bytes\n", url, status, soup_message_get_http_version(m) == SOUP_HTTP_2_0 ? "HTTP/2" : "HTTP/1.1",
           soup_message_get_tls_peer_certificate(m) ? (tls ? "TLS (certificate NOT trusted)" : "TLS verified") : "no TLS", n);
    printf("%.*s\n", (int)(n < 160 ? n : 160), data);
    return status == 200 ? 0 : 1;
}
