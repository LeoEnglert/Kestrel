/* crash [div]: a program that breaks the rules on purpose (memory outside
 * its own, or a division by zero). Kestrel ends it; nothing else is hurt. */
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    volatile int zero = 0;
    if (argc > 1 && !strcmp(argv[1], "div")) return (argc + 40) / zero;
    volatile unsigned *far = (volatile unsigned *)0xFFFFFFF0u; /* beyond its memory */
    *far = 1;
    return 0;
}
