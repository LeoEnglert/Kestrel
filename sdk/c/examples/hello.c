/* Your first Kestrel program.
 *
 *     cc hello.c        (makes hello.kxe)
 *     ./hello.kxe Welt
 */
#include <stdio.h>

int main(int argc, char *argv[])
{
    const char *name = argc > 1 ? argv[1] : "Kestrel";
    printf("Hallo, %s!\n", name);
    for (int i = 1; i <= 5; i++)
        printf("%d * %d = %d\n", i, i, i * i);
    return 0;
}
