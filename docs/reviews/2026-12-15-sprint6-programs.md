# Review: Sprint 6 - no exceptions: the shell and Notes are verified programs

Start: `make vm` (the disk keeps your files; the system part is new).

1. Notes opens readme.txt at start: it is now `/system/programs/notes.kxe`, a
   verified program. Type, use File/Edit/Help, Ctrl+S, close with changes
   (it asks). Start > Programs > Notes opens another one.
2. Start > Programs > Kestrel Shell. The window is only the terminal; the
   shell is `shell.kxe`. Try `ps`: shell and ps are separate programs.
3. `ls /`  ->  `/system`, `/programs`, `/users` (+ Linux's /dev /proc ...).
   `ls -l /system/programs`: every command is a program there.
4. `echo hallo | upper`, `echo x > a.txt; cat a.txt`, `mkdir d; mv a.txt d; ls d`
5. `echo x > /system/x`  ->  Not allowed: the shell itself cannot change the system.
6. Permissions: `allow` (list), `allow fs` (fs may: ... (default)), `fs`
   (-13), `allow fs log fs:write`, `fs` (1020), `cat $HOME/appdata/fs/secret.txt`
   -> written by a domain; `allow fs default`.
7. `net`, `net lookup example.com`, `log 5`, `crash` (only crash ends), `help`.
