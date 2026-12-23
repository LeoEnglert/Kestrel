/* whoami [-a]: who is signed in (-a: and whether they are an administrator). */
#include <kestrel.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    char me[64];
    int admin = k_whoami(me, sizeof me);
    if (admin < 0) return 1;
    printf("%s%s\n", me, argc > 1 && !strcmp(argv[1], "-a") ? (admin ? " (administrator)" : " (user)") : "");
    return 0;
}
