/* hello: the smallest Kestrel program. */
#include <stdio.h>

int main(int argc, char **argv) {
    printf("Hello from a verified Kestrel program (%d argument%s).\n", argc - 1, argc == 2 ? "" : "s");
    return 7;
}
