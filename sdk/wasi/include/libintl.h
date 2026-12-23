/* Kestrel SDK: gettext without message catalogs (sdk/wasi/kestrel_intl.c):
 * every text is returned untranslated. */
#ifndef KESTREL_LIBINTL_H
#define KESTREL_LIBINTL_H
#ifdef __cplusplus
extern "C" {
#endif
char *gettext(const char *msgid) __attribute__((format_arg(1)));
char *dgettext(const char *domain, const char *msgid) __attribute__((format_arg(2)));
char *dcgettext(const char *domain, const char *msgid, int category) __attribute__((format_arg(2)));
char *ngettext(const char *msgid, const char *plural, unsigned long n) __attribute__((format_arg(1), format_arg(2)));
char *dngettext(const char *domain, const char *msgid, const char *plural, unsigned long n) __attribute__((format_arg(2), format_arg(3)));
char *dcngettext(const char *domain, const char *msgid, const char *plural, unsigned long n, int category) __attribute__((format_arg(2), format_arg(3)));
char *textdomain(const char *domain);
char *bindtextdomain(const char *domain, const char *dir);
char *bind_textdomain_codeset(const char *domain, const char *codeset);
#ifdef __cplusplus
}
#endif
#endif
