# Localization and keyboard input

The primary user works on a **German keyboard (QWERTZ, layout `de`)**. German
input must work perfectly from the first desktop build on.

## Keyboard model

Every key event carries, separately:

1. **Scancode**: physical key (evdev/USB HID code), independent of layout.
2. **Keysym**: the layout-resolved symbol (`Z` on the key physically labelled Z
   on a German keyboard, which is the US `Y` position).
3. **Modifiers**: Shift, Strg (Ctrl), Alt, **AltGr** (ISO Level 3), Win, plus
   Caps Lock and Num Lock state.
4. **Text**: the Unicode text the key produced (UTF-8), possibly empty.

Shortcuts are matched on keysym + modifiers; text fields consume only *text*.
This avoids the classic bug where AltGr+Q (`@`) also triggers a Ctrl+Alt+Q shortcut.

Must work:
- `ä ö ü Ä Ö Ü ß`, Shift number row `! " § $ % & / ( ) = ?`
- AltGr: `@ € { [ ] } \ ~ | µ ² ³`
- The `< > |` key left of Y (ISO key, evdev code 86 / X keycode 94)
- Dead keys `^ ´ `` composing: `´ + e = é`, `^ + Leertaste = ^`, `` ` + a = à``
- Numpad with Num Lock, decimal key gives `,`

## Backends

- **Hosted (X11)**: the host X server's layout is used through XLookupString
  (or libxkbcommon, loaded with dlopen).
- **Bare metal (evdev)**: libxkbcommon (dlopen'ed, `libxkbcommon.so.0`) with
  layout `de`, variant `nodeadkeys` optional; configurable in
  Systemsteuerung → Tastatur. Layout switching (e.g. `de`/`us`) via the
  Win2000-style language indicator in the tray.

## Locale

- UI language: English first, German translation planned; all user-visible
  strings go through a string table (`ui_tr("…")`) from the first widget on.
- Formats: 24-hour clock, date `15.12.2026`, decimal comma in number widgets,
  € currency, ISO week numbers in calendars, A4 paper.
- Fonts must contain at least Latin-1 + `€`.
