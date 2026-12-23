/* Gap telemetry (KST-51): what Kestrel does not do yet, as programs and
 * users meet it -- a call to a function the runtime only stubs (WASI
 * calls answered "not supported"), an import a program needs that the
 * runtime does not have, a key the keyboard layout has no character for.
 * Each different gap is logged once per run ("gap" in the log) and
 * appended to /system/logs/gaps.log with how it was met, so the next
 * stories can be picked from what is really missing. */
#pragma once

/* kind: "call", "import", "key", ...; who: the program (or NULL); what:
 * printf-style. Cheap after the first time (a hash lookup); thread-safe. */
void k_gap(const char *kind, const char *who, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
/* How many different gaps were met in this run. */
unsigned k_gap_count(void);
