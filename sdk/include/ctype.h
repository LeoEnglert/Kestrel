#ifndef _KESTREL_CTYPE_H
#define _KESTREL_CTYPE_H
/* 1 for '0'..'9'. */
static inline int isdigit(int c) { return c >= '0' && c <= '9'; }
/* 1 for an ASCII letter a-z or A-Z (no umlauts: bytes over 127 are 0). */
static inline int isalpha(int c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }
/* 1 for a letter or a digit. */
static inline int isalnum(int c) { return isdigit(c) || isalpha(c); }
/* 1 for blank, tab, newline, vertical tab, form feed or carriage return. */
static inline int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
/* 1 for 'A'..'Z'. */
static inline int isupper(int c) { return c >= 'A' && c <= 'Z'; }
/* 1 for 'a'..'z'. */
static inline int islower(int c) { return c >= 'a' && c <= 'z'; }
/* 1 for a hex digit: 0-9, a-f, A-F. */
static inline int isxdigit(int c) { return isdigit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'); }
/* 1 for a printable ASCII character, blank included (32..126). */
static inline int isprint(int c) { return c >= 32 && c < 127; }
/* 1 for a control character (0..31 and 127). */
static inline int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
/* 1 for a printable character that is not a letter, digit or blank: !"#$%...  */
static inline int ispunct(int c) { return isprint(c) && !isalnum(c) && c != ' '; }
/* The capital of an ASCII small letter; any other c unchanged. */
static inline int toupper(int c) { return islower(c) ? c - 32 : c; }
/* The small letter of an ASCII capital; any other c unchanged. */
static inline int tolower(int c) { return isupper(c) ? c + 32 : c; }
#endif
