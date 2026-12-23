/* echo [-ne] WORDS: writes the words.   -n no new line at the end
 *   -e understand \n \t \\ \e (escape) */
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    int nl = 1, esc = 0, first = 1;
    for (; first < argc && argv[first][0] == '-' && argv[first][1] && strspn(argv[first] + 1, "ne") == strlen(argv[first] + 1); first++) {
        if (strchr(argv[first], 'n')) nl = 0;
        if (strchr(argv[first], 'e')) esc = 1;
    }
    for (int i = first; i < argc; i++) {
        if (i > first) putchar(' ');
        for (const char *s = argv[i]; *s; s++) {
            if (esc && *s == '\\' && s[1]) {
                s++;
                putchar(*s == 'n' ? '\n' : *s == 't' ? '\t' : *s == 'e' ? 27 : *s);
            } else putchar(*s);
        }
    }
    if (nl) putchar('\n');
    return 0;
}
