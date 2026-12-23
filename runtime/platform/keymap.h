/* Keyboard layout translation: physical scancodes -> keysyms, modifiers and
 * composed text. Used by every backend (X11 now, evdev later) so that
 * Kestrel's keyboard behaves the same everywhere.
 *
 * Built-in layouts:
 *   "de"  German QWERTZ (T1/ISO): umlauts, ß, Shift number row ! " § $ % & /
 *         ( ) = ?, AltGr (right Alt, or Ctrl+Alt) for @ € { [ ] } \ ~ | µ ² ³,
 *         the <>| key (KEY_102ND), and dead keys ^ ´ ` that compose with the
 *         next character (´ + e = é, ^ + space = ^, ^ + x = ^x).
 *   "us"  US QWERTY (no AltGr, no dead keys).
 * A libxkbcommon-based implementation can replace this behind the same API. */
#ifndef KESTREL_PLATFORM_KEYMAP_H
#define KESTREL_PLATFORM_KEYMAP_H

#include "platform/platform.h"

typedef struct plat_keymap plat_keymap;

/* NULL if the layout is unknown. */
plat_keymap *plat_keymap_create(const char *layout);
void plat_keymap_destroy(plat_keymap *km);
const char *plat_keymap_layout(const plat_keymap *km);

#define PLAT_KEYMAP_MAX_OUT 2

/* Process one physical key transition. Writes up to PLAT_KEYMAP_MAX_OUT
 * events to `out` (KEY_DOWN or KEY_UP, then an optional TEXT) and returns how
 * many. `repeat` marks auto-repeated presses (modifiers/locks are not
 * re-toggled by repeats). */
int plat_keymap_process(plat_keymap *km, u32 scancode, bool pressed, bool repeat, u64 time_ms,
                        plat_event out[PLAT_KEYMAP_MAX_OUT]);

/* Current modifier/lock state (PLAT_MOD_*). */
u32 plat_keymap_mods(const plat_keymap *km);
/* Force lock states (e.g. synchronise with the host at focus-in). */
void plat_keymap_set_locks(plat_keymap *km, bool caps, bool num);
/* Forget held keys and pending dead keys (on focus loss). */
void plat_keymap_reset(plat_keymap *km);

/* Keysym a scancode produces with the given modifiers (no side effects). */
u32 plat_keymap_keysym(const plat_keymap *km, u32 scancode, u32 mods);

/* Append the UTF-8 encoding of cp to buf (needs 5 bytes); returns length. */
int plat_utf8_encode(u32 cp, char *buf);

#endif
