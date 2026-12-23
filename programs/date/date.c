/* date [-u] [+FORMAT]: the date and time (local; -u UTC).
 * FORMAT: %Y %m %d %H %M %S %a %b %j %s %F (%Y-%m-%d) %T (%H:%M:%S) %% */
#include <cmd.h>

static const char *DAYS[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
static const char *MONTHS[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

int main(int argc, char **argv) {
    char F[128];
    int first = kc_opts(argc, argv, "u", NULL, F, NULL, "date [-u] [+FORMAT]");
    if (first < 0) return 2;
    int64_t now = k_now_ms();
    int off = F['u'] ? 0 : k_utc_offset(now);
    kc_tm t = kc_localtime(now);
    if (F['u']) t = kc_localtime(now - (int64_t)k_utc_offset(now) * 60000);
    const char *fmt = first < argc && argv[first][0] == '+' ? argv[first] + 1 : "%a %b %d %T %Z %Y";
    int yday = 0;
    static const int cum[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    yday = cum[t.month - 1] + t.day + (t.month > 2 && t.year % 4 == 0 && (t.year % 100 || t.year % 400 == 0));
    for (const char *p = fmt; *p; p++) {
        if (*p != '%' || !p[1]) { putchar(*p); continue; }
        switch (*++p) {
        case 'Y': printf("%04d", t.year); break;
        case 'm': printf("%02d", t.month); break;
        case 'd': printf("%02d", t.day); break;
        case 'H': printf("%02d", t.hour); break;
        case 'M': printf("%02d", t.min); break;
        case 'S': printf("%02d", t.sec); break;
        case 'a': printf("%s", DAYS[t.wday]); break;
        case 'b': printf("%s", MONTHS[t.month - 1]); break;
        case 'j': printf("%03d", yday); break;
        case 's': printf("%lld", (long long)(now / 1000)); break;
        case 'F': printf("%04d-%02d-%02d", t.year, t.month, t.day); break;
        case 'T': printf("%02d:%02d:%02d", t.hour, t.min, t.sec); break;
        case 'Z': if (off) printf("UTC%+d", off / 60); else printf("UTC"); if (off % 60) printf(":%02d", abs(off % 60)); break;
        case '%': putchar('%'); break;
        default: putchar('%'); putchar(*p);
        }
    }
    putchar('\n');
    return 0;
}
