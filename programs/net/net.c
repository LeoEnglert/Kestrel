/* net                 network status
 * net lookup NAME     DNS lookup
 * net get URL         HTTP GET, the body to stdout (http:// only for now) */
#include <kestrel.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    char buf[512];
    if (argc == 1) {
        int n = k_net_status(buf, sizeof buf);
        if (n < 0) { fprintf(stderr, "net: %s\n", strerror(-n)); return 1; }
        char *f[5] = {0};
        int nf = 0;
        for (char *p = buf; nf < 5 && *p;) { f[nf++] = p; while (*p && *p != ' ') p++; if (*p) *p++ = 0; }
        if (nf == 5 && !strcmp(f[0], "up"))
            printf("network: up\naddress: %s\ngateway: %s\nDNS:     %s\nlease:   %s s\n", f[1], f[2], f[3], f[4]);
        else printf("network: %s%s%s\n", buf, nf > 1 ? " " : "", nf > 1 ? f[1] : "");
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "lookup")) {
        int n = k_net_lookup(argv[2], buf, sizeof buf);
        if (n < 0) { fprintf(stderr, "net: %s: %s\n", argv[2], strerror(-n)); return 1; }
        printf("%s: %s\n", argv[2], buf);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "get")) {
        int st = k_http_get(argv[2], 1);
        if (st < 0) { fprintf(stderr, "net: %s: %s\n", argv[2], strerror(-st)); return 1; }
        fprintf(stderr, "\n[HTTP %d]\n", st);
        return st >= 200 && st < 300 ? 0 : 1;
    }
    fprintf(stderr, "usage: net | net lookup NAME | net get http://HOST/PATH\n");
    return 2;
}
