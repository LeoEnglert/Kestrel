/* fs: permission demo. Reads secret.txt in its own data folder and replaces
 * it with "written by a domain". Exit code: the error (negative) or 1000 +
 * bytes written. Without permissions it gets -13 (not allowed). */
#include <kestrel.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    char dir[512], path[600], buf[256];
    int r = k_datadir(dir, sizeof dir);
    if (r < 0) return r;
    snprintf(path, sizeof path, "%s/secret.txt", dir);
    int h = k_open(path, K_O_READ);
    if (h >= 0) {
        int n = k_read(h, buf, sizeof buf - 1);
        k_close(h);
        buf[n > 0 ? n : 0] = 0;
        printf("fs read: %s", buf);
    } else if (h != -2) return h;
    h = k_open(path, K_O_WRITE | K_O_CREATE | K_O_TRUNC);
    if (h < 0) return h;
    static const char msg[] = "written by a domain\n";
    int w = k_write(h, msg, sizeof msg - 1);
    k_close(h);
    printf("fs wrote %s\n", path);
    return 1000 + w;
}
