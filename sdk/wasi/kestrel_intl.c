/* gettext without message catalogs (KST-198): see include/libintl.h */
#include <libintl.h>
#include <string.h>

static char domain[64] = "messages";

char *gettext(const char *id) { return (char *)id; }
char *dgettext(const char *d, const char *id) { (void)d; return (char *)id; }
char *dcgettext(const char *d, const char *id, int c) { (void)d, (void)c; return (char *)id; }
char *ngettext(const char *id, const char *pl, unsigned long n) { return (char *)(n == 1 ? id : pl); }
char *dngettext(const char *d, const char *id, const char *pl, unsigned long n) { (void)d; return ngettext(id, pl, n); }
char *dcngettext(const char *d, const char *id, const char *pl, unsigned long n, int c) { (void)d, (void)c; return ngettext(id, pl, n); }
char *textdomain(const char *d)
{
    if (d && *d && strlen(d) < sizeof domain) strcpy(domain, d);
    return domain;
}
char *bindtextdomain(const char *d, const char *dir) { (void)d; return (char *)(dir ? dir : "/system/locale"); }
char *bind_textdomain_codeset(const char *d, const char *cs) { (void)d; return (char *)(cs ? cs : "UTF-8"); }
