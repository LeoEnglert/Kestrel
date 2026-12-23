# Kestrel C SDK

    programs/hello/hello.c          ->  make programs  ->  build/programs/hello.kxe
                                                           (installed in /system/programs)

- Compiler: `clang --target=wasm32 -mcpu=mvp -O2 -nostdlib -ffreestanding -Isdk/include`,
  linked with `build/programs/libc.a` (`-Wl,--export=main`). The isolator turns
  the module into native code (`.kxe`); the verifier checks it at load time.
- `int main(int argc, char **argv)`; the isolator passes the arguments.
- libc: `string.h`, `stdlib.h` (malloc/free/realloc, strtol, qsort, exit),
  `stdio.h` (printf family, FILE over runtime handles; stdout is written at
  once), `ctype.h`, `errno.h`.
- `kestrel.h`: files, folders, programs, pipes, permissions, network, log.
  `ui.h`: windows, menus, edit control, message and input boxes.
- Existing C programs (POSIX, wasi-libc) build as ports: [ports.md](ports.md).
- What a program may do is decided by its permissions (`allow NAME`), never by
  who starts it. Functions it may not use return -EACCES (-13).

## Programming inside Kestrel (KST-29, KST-30, KST-19)

Kestrel ships a C compiler as verified programs, so programs can be written
and built inside the OS:

    cc hello.c                 # wcc (C -> WebAssembly) + isolate (-> hello.kxe)
    install hello.kxe ui       # /programs/hello, with permissions; Start menu if it has windows
    hello

- `cc` (`ports/wcc/cc.c`) starts `wcc` and `isolate` through `kestrel.proc`;
  each runs with its own permissions (read everything, write in the user's
  folder). `-c/-E/-S` and `-o x.wasm` go to wcc alone.
- `wcc` is xcc's C compiler for WebAssembly (MIT, pinned commit in
  `ports/wcc/port.mk`), built by the WASI toolchain; its C library and
  headers are built by a host wcc into `/system/sdk/c`. Temporary files go
  to `$HOME/appdata/wcc`.
- `isolate` is `isolator/` as a program (untrusted: the loader verifies its
  output like any image).
- `install` uses `kestrel.pkg` (grant `install`): the image is read with the
  caller's permissions, must pass the verifier, and may not take the name of
  a system program. Removing a program also clears its saved permissions.
- Windows and controls: `sdk/include/ui.h` (also in
  `/system/sdk/c/include`), examples in `sdk/c/examples` (installed in
  `/system/sdk/examples`).

## Signed programs (KST-46)

`cc` ends by running `sign`, which signs the program with the user's
RSA-3072 key (PKCS#1 v1.5, SHA-256; kxe-format.md 5.10). The key is made on
first use in `~/appdata/sign/key.pem`; a program's appdata folder is
private to it (only the installed program of that name reaches it, whatever
fs roots others have), and the appdata folder cannot be moved or removed.

Permissions are looked up at start, from the bytes that are then loaded:

1. installed programs: saved for the name (`allow NAME`), else shipped;
2. `sha256:HASH` of the file (`allow FILE.kxe ...`);
3. `key:ID` of a valid signature (`allow -k FILE.kxe ...`, `allow key:ID ...`);
4. else `log,time`.

A signed program whose signature does not match is not started. The
runtime only verifies (verifier/rsa.c, ~120 lines, tested against OpenSSL);
key generation and signing run in the `sign` program (mbedTLS).
`kestrel.pkg.identify(path)` reports the hash and signer of a file.

## Asking for permissions (KST-154, KST-155)

When a program uses something it has no permission for (a refused import,
or file access with no file permission at all), the desktop asks once per
permission and run: "NAME wants to open windows ... Allow / Deny" (Deny is
the default button; programs cannot send input to the dialog). Allow saves
the permission for the installed name, the signing key ("every program
signed with this key") or, unsigned, the exact file, adds it to what the
program had, and the waiting call goes on. Deny, or no desktop (console),
refuses the call; the program's error output and the log then name the
`allow` command that would grant it.

## Kestrel IDE (KST-31, KST-32, KST-33, KST-157)

`programs/ide` (Start > Programs > Kestrel IDE, `ide FILE.c` or `ide FOLDER`),
a verified program ("log time fs:read:/ fs:write:~ ui spawn"):

- projects: a project is a folder; File > New Window Project / New Console
  Project makes `~/Projects/NAME` with `main.c` (and `form.form` +
  `form.h`), Open Project picks a folder. The left panel lists its files and folders
  (double click opens; a folder opens in Explorer; several files stay
  open). File > Rename File (F2), Delete File (Shift+Del, folders with
  everything in them, after asking) and New Folder act on the file
  selected in that list (KST-192); an open file that is renamed stays open
  under its new name, one that is deleted is closed.
  Without a project, single files are edited and built alone.
- editor: the `UI_CODE` control (system text editor in code mode: C
  colours, line numbers, Tab = spaces to the next multiple of 4, Enter
  keeps the indentation, one level more after `{`); `ui_set_value` on it
  goes to a line, `ui_get_value` returns the caret's line
- form designer: opening `NAME.form` shows the window on a canvas. Toolbox:
  label, button, text field, check box, radio button, list box, canvas, text
  box, output (read-only field), drop-down list, group box, progress bar,
  password field; pick one and click into the form. Drag moves (4 px grid), the blue
  corner resizes, arrows nudge (Ctrl: 4 px), Delete removes. Properties:
  name (the C id), text (list: items `a,b,c`), left/top/width/height;
  Enter or Apply. With nothing selected they are the window's title and
  size. A double click on a control (or Code) adds `case ID_X:` to
  `main.c` before the line `/* the designer adds event handlers here */`
  and puts the caret there.
- `.form` is text: `form "Title" W H`, then `KIND ID X Y W H "text"` per
  control. Saving writes `NAME.h`: an enum of the ids and
  `NAME_create()` (ui_window and the short forms of ui.h: `ui_button`,
  `ui_field`, `ui_output`, ...), so code never repeats the layout.
- Build (F7) saves all and runs `cc -o NAME.kxe *.c` in the project folder
  (or `cc FILE.c`), Run (F5) builds and starts `./NAME.kxe`, Stop
  (Shift+F5); output appears below while they run (`kestrel.proc.poll`); a
  double click on `file.c(12): ...` goes to line 12
- Open/Save use the system file dialog (below).
- the window (KST-158): starts maximised; toolbar (New, Open, Save, Save
  All, Build, Run, Stop); a tab per open file (`*` = unsaved; middle click
  or Ctrl+W closes); status bar with the last message ("Saved ...") and the
  caret's line and column; everything follows the window's size.
- menu shortcuts: Ctrl+letter, F1..F12 with Ctrl/Shift ("F5", "Shift+F5")

## File dialog (KST-156)

`ui_file_dialog(win, UI_FILE_OPEN | UI_FILE_SAVE | UI_FILE_FOLDER, title,
dir, name, filter, out, cap)`: the Windows-style Open / Save As / folder
dialog (Look in + Up, folders first, file name field, type filter such as
`"*.c *.h"`). It lists folders with the calling program's own permissions.
Typing a folder's name and Enter goes into it; Save asks before replacing
a file; returns the path's length, -1 when cancelled.
`ui_show(win, id, on)` hides or shows a control.

## Resizable windows (KST-158)

- `UI_EV_RESIZE`: x, y = the client size below the menu bar; sent once at
  the start and whenever the window changes size (coalesced).
- `ui_place(win, id, x, y, w, h)` moves / resizes a control; a canvas keeps
  its picture's top left.
- `ui_anchor(win, id, UI_ANCHOR_LEFT | UI_ANCHOR_RIGHT ...)`: the runtime
  keeps the control's distance to these edges (left+right stretches).
- `ui_window(..., UI_MAXIMIZED)` starts maximised.
- `ui_text_state(win, id, -1)`: modified bit and caret line/column of a
  field or text control (`UI_TS_MODIFIED/LINE/COL`); 0/1 sets the bit.
- `ui_text_at` returns the text's width (it returned the end x before).

## Terminals, fonts and canvases (KST-162, KST-163)
- `k_tpipe(fds)`: a pipe that counts as a terminal for the programs that use
  it (the shell then edits its line and completes with Tab). `k_busy(proc)`
  is 1 while a program `proc` started runs, `k_interrupt(proc)` ends those
  (Ctrl+C). `k_read_nb` reads without waiting (-11 when nothing is there).
  `terminal.kxe` is built from these alone.
- `ui_text_font(win, id, x, y, text, color, UI_FONT_REGULAR|_BOLD|_MONO)`
  draws in a font; `ui_font_size(font)` gives line height `>> 16` and the
  width of "M" `& 0xFFFF`.
- `ui_set_value` on a canvas sets flags and focuses it: `UI_CANVAS_KEYS`
  (every key, Tab too), `UI_CANVAS_MODS` (mouse events carry Shift / Ctrl /
  Alt in `extra >> 8`, the button in `extra & 0xFF`). A canvas gets
  `UI_EV_WHEEL` (`extra` = steps, > 0 = up).
- Labels show several lines (`\n`).

## Explorer (KST-163)
`explorer [FOLDER]` (Start ▸ Programs ▸ Explorer, or the Welcome window):
places (Home, Documents, Projects, Desktop, Computer, System, Programs), an
address field, Back / Up, a details view sorted by a click on a column
heading. Double-click or Enter opens: folders in place, `.c .h .form` in
the IDE, `.kxe` runs, pictures in the Image Viewer, the rest in Notes;
"Open in IDE" opens the selected (or shown) folder as a project. New
folder (Ctrl+Shift+N), new text file (Ctrl+N), rename (F2), delete (Del,
asks; folders with everything in them), cut / copy / paste (Ctrl+X/C/V,
whole folders; "Copy of NAME" when the name is taken), select all
(Ctrl+A), refresh (F5), Backspace = up, Alt+Left = back, a letter jumps.
Its permissions: read the disk, change only your files, start programs.

## Desktop (KST-169)
`ui_window(title, w, h, UI_DESKTOP)` makes the desktop: no frame, the whole
work area, always below every window, no taskbar button, it takes the focus
only when clicked. `desktop.kxe` (started by /system/config/startup) uses it:
icons for My Computer, Home, the shell and everything in ~/Desktop;
double-click / Enter opens, drag moves (places kept in its appdata), click /
Ctrl+click select, right-click menu (Open, Rename, Delete, New Folder, New
Text Document, Open Shell here, Arrange Icons, Refresh), Del, F2, F5.
Changes made elsewhere appear within two seconds.

## Settings (KST-166)
`settings.kxe [about|desktop|keyboard|time|users|permissions|network]` is the
Control Panel. Only an administrator changes keyboard, time zone, users and
permissions; for others those buttons are greyed out.
- `k_sysinfo(buf, len)`: "key=value" lines (version, uptime, mem_total,
  mem_free, cpus, screen, keyboard, timezone, user, admin).
- `k_set_keyboard("de"|"us")`: at once, kept in /system/config/keyboard
  (a `--kbd` option still wins).
- `k_timezones`, `k_set_timezone("Europe/Berlin")`: from
  /system/config/zoneinfo; writes /system/config/localtime and timezone.
- `k_policy_effective(prog, buf, len)`: what a program may do now ("* "
  first when an administrator changed it).
- ~/.settings holds a user's own choices as `key=value` lines;
  `desktop_color=RRGGBB` is read by desktop.kxe.
Permissions: `settings` (keyboard, time zone) together with `users`
and `policy`.

## Started programs are cleared away (fix)
A program may start at most 16 others at a time and 64 programs may be
loaded at once. Before this fix, programs that start others without
waiting for them (desktop.kxe, explorer.kxe, welcome.kxe) kept a place
for each: after 16 starts the program got "Too many open files", after 64
nothing could be started in the whole system. Now
- `k_release(proc)`: the exit code is not needed; the place is free at once,
- a started program's memory is given back as soon as it ends, waited for
  or not,
- when a program's 16 places are used up, it gets back those of ended ones.

### Display size (live USB)
`k_setting_set("scale", "auto"|"100"|"125"|"150"|"175"|"200"|"300")`
(administrators; 125..175: UI scaling at real 1x1 pixels, 200/300: every
pixel an even square): the size of
everything on the native screen from Kestrel's next start;
`k_setting_set("restart", "1")` starts Kestrel again (all programs end, the
computer keeps running). `k_sysinfo` gives `scale=` and `physical=WxH`.

## Control Panel (KST-166)
`settings` is the Control Panel (programs/settings): an icon for each part,
each part a property sheet (sdk/include/sheet.h: tabs, OK, Cancel,
Apply): Add/Remove Programs, Date/Time, Display (Background, Screen Saver,
Appearance, Settings), Keyboard, Mouse, Network, Permissions, Regional
Options, System (General, Computer Name, Hardware = Device Manager), Users
and Passwords. `settings PART` opens one part. Settings of a user
(scheme, mouse, keyboard repeat, screen saver, formats) need no
administrator; the computer's (keyboard layout, clock, time zone, users,
programs, permissions, computer name, screen size) do. `scrnsave
blank|stars|kestrel` is the screen saver.

## The easy window API (KST-191)

`#include <ui.h>` (the old names `kestrel_ui.h`, `kestrel_icons.h`,
`kestrel_open.h`, `kestrel_sheet.h`, `kestrel_cmd.h` still work and include
`ui.h`, `icons.h`, `open.h`, `sheet.h`, `cmd.h`).

- short forms: `ui_label`, `ui_button`, `ui_field`, `ui_password`,
  `ui_text`, `ui_check`, `ui_radio`, `ui_list`, `ui_combo`, `ui_canvas`,
  `ui_group`, `ui_progress`, all `(win, ID, x, y, w, h, text)`; and
  `ui_clicked(&ev, ID)` for "the button / menu item / Enter in the field".
- text only for showing: `ui_output(...)` or `ui_readonly(win, ID, 1)` on a
  field or text box. The user can select and copy, not type, delete, paste
  or undo; the program still sets the text with `ui_set_text`. A read-only
  field is grey, like in Windows.
- window icons: every window shows the icon named like its program
  (`notes`, `browser`, ...) or Kestrel's logo. `ui_set_icon(win, "name")`
  picks another of Kestrel's icons (kestrel_iconart.h names),
  `ui_set_icon_pixels(win, rgb)` sets your own 16x16 picture (0xRRGGBB,
  `UI_PX_CLEAR` transparent). Caption and taskbar change at once.
- a program may have 32 windows (dialogs included) and 16 child programs.
