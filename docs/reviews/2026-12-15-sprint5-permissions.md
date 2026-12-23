# Review: programs see only what they are allowed to (Sprint 5)

    make vm      then Start > Programs > Kestrel Shell

1. `fs` - the demo program that reads and rewrites a file. It is refused:
   `exit status -13` (permission denied). Programs get only log + time by default.
2. `allow fs log fs:write` - the system saves this for `fs` (in /etc/kestrel/perms,
   which no program can write). `allow` lists all saved permissions.
3. `echo hello > /users/user/appdata/fs/secret.txt` (built-ins now honour > and >>)
4. `fs` again: exit status 1020, and `cat /users/user/appdata/fs/secret.txt`
   shows "written by a domain". `fs:write` means: only its own folder
   /users/user/appdata/fs.
5. `allow fs fs:write:/` is refused: write access that would include the
   system, the installed programs or the permissions is never granted.
6. `allow fs default` forgets the saved permissions again.

Under the hood the kernel enforces the folder boundary (openat2
RESOLVE_BENEATH): "..", symlinks pointing outside and races cannot escape.

## Notes works (KST-93, KST-94)

The Notes window on the desktop is now a real editor (also Start > Programs > Notes):

7. Click into the text: the caret goes there. Type (ä ö ü ß, AltGr+Q = @),
   Enter, Backspace, Delete, arrows, Home/End, Ctrl+Home/End, PageUp/Down.
8. Select with Shift+arrows or by dragging the mouse; Ctrl+X/C/V, Ctrl+A,
   Ctrl+Z (undo; again = redo).
9. Menu bar: click File / Edit / Help, slide across, or Alt+F, arrows, Enter, Esc.
   Greyed-out items (Cut without a selection) do nothing.
10. Ctrl+S saves readme.txt into /users/user; check with `cat readme.txt` in the shell.
    File > Save As... and File > Open... ask for a file name. File > New with
    unsaved changes asks "Do you want to save the changes?" (Yes/No/Cancel).
