# Kestrel shell (`ksh`)

Status: implemented (KST-97; `runtime/shell/`, tests `tests/shell/`). Rationale:
ADR-0010 (Unix principle), ADR-0013 (the shell is a trusted runtime component).

## 1. Where it runs
- `kestrel --console` starts `ksh` on the terminal (`--run IMAGE` and
  `-c "COMMAND"` bypass it; `--path DIRS` and `--perms GRANTS` preset it).
- The desktop's **"Kestrel Shell" window** is the program `terminal.kxe`
  (KST-162, `programs/terminal`), nothing built into the runtime: it starts
  `shell -i` with two terminal pipes (`k_tpipe`) as its streams, draws what
  it writes on a canvas (mono font; ESC [ K / n D / n C / 2 J / H), and
  sends the keys typed (German layout, AltGr, umlauts; Enter, Backspace,
  Delete, Home/End, arrows, Tab / Shift+Tab, Ctrl+letter). While the shell
  runs a program (`k_busy`) it edits the line itself and sends it on Enter;
  Ctrl+C ends the running programs (`k_interrupt`); PageUp/PageDown scroll
  the 1000-line scrollback. `terminal PROGRAM ARGS` runs another program.
- The desktop itself has no windows of its own (KST-161): the Start menu is
  `/system/config/startmenu` ("NAME | PROGRAM ARGS" per line, entries whose
  program is missing are left out, installed programs follow) and
  `/system/config/startup` lists the programs started with the desktop
  (`welcome`, which can be switched off in its window).
- In both cases the shell is a task of the scheduler: programs it starts are
  other tasks of the same scheduler, the desktop keeps running meanwhile
  (`make run` now drives the desktop from a scheduler task; the idle desktop
  uses no measurable CPU).

## 2. Command lines
```
ksh$ cd apps            pwd        ls [DIR]     cat FILE...   ps     kill ID|NAME
ksh$ perms [GRANTS]     env        echo [-n] ARGS...          help   exit [N]
ksh$ PROG [ARGS...]     PROG.kxe   ./dir/PROG.kxe   PROG@export   run PROG ARGS
ksh$ PROG | PROG        PROG < FILE   PROG > FILE   PROG >> FILE   cmd ; cmd
```
- Words are split on spaces; `'...'` is literal, `"..."` allows `\\` escapes,
  a backslash outside quotes escapes the next byte. `$?` expands to the status
  of the last command (negative for a killed program), `$NAME`/`${NAME}` to
  host environment variables.
- **Built-ins** act on the host (the shell is trusted): `cd`, `pwd`, `ls`,
  `cat`, `ps` (loaded programs with id, state, name), `kill` (ends a running
  program like SIGKILL), `perms` (shows or sets the grant set programs are
  started with; default `log,time`), `env`, `echo`, `help`, `exit`. A built-in
  is chosen only as a single command: `cat.kxe` or `./cat` selects the program.
- **Programs** are verified `.kxe` images. A name with `/` is a path (`.kxe` is
  added when missing); otherwise every directory of the search path (`.` then
  `$KESTREL_PATH`, or `--path`) is tried with `.kxe` appended. `PROG@export`
  starts a named export instead of the entry (`crash@div`). The words after the
  name are the program's arguments (`argv[0]` is the name). The program gets
  the shell's grant set, its stdin/stdout/stderr as handles 0..2 and runs as a
  domain until it returns.
- **Pipelines**: `a | b` runs both programs at once, connected by a pipe (a
  runtime stream, 64 KiB): `a`'s stdout is `b`'s stdin. The status is the one of
  the last program. **Redirection**: `< FILE`, `> FILE` and `>> FILE` are opened
  by the shell (the user's command line is the grant) and handed to the
  program as its stdin/stdout. `;` runs pipelines one after the other.
- **Reporting**: the exit code of a program is `$?`. A non-zero code prints
  `ksh: NAME: exit status N`; a program killed by a fault in its code prints
  `ksh: NAME: division fault at pc ...` (exit code -14 = -EFAULT), one killed
  with `kill` prints `killed by request`; a trapped program `trapped`.

## 3. Line editor
On a terminal the input is raw and the shell echoes: character keys insert at
the cursor (UTF-8 from the host terminal, which also handles the keyboard
layout, AltGr and dead keys), arrows / Home / End move by characters,
Backspace / Delete delete, Ctrl-A/E go to the start/end, Ctrl-B/F and Ctrl-P/N
move and walk the history (64 lines, also with Up/Down), Ctrl-K deletes to the
end, Ctrl-U the line, Ctrl-W the word before the cursor, Ctrl-L redraws,
Ctrl-C cancels the line, Ctrl-D on an empty line ends the shell. The line is
redrawn after every change, so no terminal width is needed. On a pipe or file
input the lines are read as they are (no prompt, no editing).

## 4. Demo programs
`ksh_install_apps` (run at startup by the console and the desktop; directory
`$KESTREL_APPS` or `~/.kestrel/apps`) writes `hello`, `crash`, `fs`, `args`,
`branch`, `echo`, `cat`, `upper` there (compiled in-process from the test
modules when missing), so after a plain build `run hello`, `run crash@div`,
`echo.kxe hello | upper` and `cat.kxe /etc/passwd` (denied; `perms fs:read:/`
grants it) work without further steps.

## 5. Gaps
- The console window has no selection/copy, no blinking cursor, a fixed font
  and no resize-driven rewrap; it understands only the escape sequences the
  line editor emits (no colours, no cursor positioning beyond column moves).
- No background jobs (`&`), no `2>` redirection, no quoting of `|`/`;` inside
  built-in arguments beyond the quotes above, no variables to assign.
- History is kept in memory only; no completion; no reverse search.
- Programs see the host terminal through fd 0 only when the shell is run from
  a terminal; a program reading stdin blocks until input arrives.

## Commands (KST-164)
Every command is its own verified program in /system/programs with its own
permissions (`help` lists them):
- files: `ls [-laAhRSrtd1]`, `cat [-n]`, `cp [-rnv]`, `mv [-nv]`, `rm [-rfv]`,
  `mkdir [-pv]`, `rmdir`, `touch`, `tree [-ad] [-L N]`, `find PATH [-name P]
  [-iname P] [-type f|d] [-maxdepth N] [-size +N]`, `du [-shac]`, `df [-h]`,
  `basename`, `dirname`, `which`
- text: `grep [-ivnclrHhFw] PATTERN` (. [] * + ? ^ $), `head`/`tail
  [-n N] [-c N]` (and `-5`), `wc [-lwc]`, `sort [-rnuf]`, `uniq [-cdu]`,
  `echo [-ne]`
- system: `date [-u] [+FORMAT]`, `sleep SECONDS`, `clear`, `ps`, `kill`, `log`
Options may be combined (`ls -la`) and mixed with names. Programs share
`<cmd.h>` (options, listings, sizes, local time, patterns).
A program's own folder (~/appdata/NAME) is made only when it is used.

## Users and administrators (KST-165)
- `/system/config/users` (readable only by the runtime): name, administrator,
  PBKDF2-HMAC-SHA256 hash with a random salt (20000 rounds); passwords are
  never stored. A new system has one administrator, `user`, without a
  password: it signs in by itself. With more users or a password, Kestrel
  starts `login.kxe` ("Log On to Kestrel"); Start > Log Off ends every
  program of the session and shows it again.
- `~` is /users/NAME of the signed-in user; no program may open another
  user's folder.
- Only an administrator may install / uninstall programs, change
  permissions (`allow`, the permission dialog) or manage users.
- Commands: `whoami [-a]`, `passwd [NAME]`, `users`, `users add NAME [-a]
  [FULL NAME]`, `users del NAME`, `users admin NAME on|off`. Passwords are
  typed hidden: a program writes ESC[8m and the terminal shows `*`.
- API: `k_whoami`, `k_users`, `k_user_add/remove/admin`, `k_passwd`
  ("users" permission), `k_login` ("session": login only); `UI_PASSWORD`.

## The Start menu (KST-181)
/system/config/startmenu has sections [Programs], [Documents], [Settings],
[Search] (submenus) and [Help], [Run] (commands); lines
`NAME | PROGRAM ARGS | ICON` (ICON: a name from kestrel_iconart.h; "~" is
the user's folder). Run (run.kxe) opens programs, folders, files and web
addresses; other commands run in a Kestrel Shell window that stays open.
Help (help.kxe) and Search (search.kxe: name patterns, text, folder) are
programs like all others. sdk/include/open.h opens a path in the
right program (ko_open) or runs a command line (ko_run).
