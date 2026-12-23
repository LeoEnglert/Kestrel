/* upper: copies stdin to stdout in capital letters: ASCII and the Latin-1
 * letters in UTF-8 (ä -> Ä, é -> É; ß and ÿ stay, they have no one-character
 * capital here). */
#include <ctype.h>
#include <kestrel.h>

int main(int argc, char **argv) {
    char buf[4096];
    int n, lead = 0; /* last byte was 0xC3 (kept across reads) */
    while ((n = k_read(0, buf, sizeof buf)) > 0) {
        for (int i = 0; i < n; i++) {
            unsigned char c = (unsigned char)buf[i];
            if (lead && c >= 0xA0 && c <= 0xBE && c != 0xB7) buf[i] = (char)(c - 0x20);
            else if (!lead) buf[i] = (char)toupper(c);
            lead = c == 0xC3;
        }
        k_write(1, buf, n);
    }
    return 0;
}
