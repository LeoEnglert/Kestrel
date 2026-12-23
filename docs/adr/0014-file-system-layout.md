# ADR-0014: File system layout

- Status: accepted
- Date: 2026-12-15

## Context
Kestrel boots as its own OS (Sprint 4) but its files were scattered:
programs in `~/.kestrel/apps`, permissions in `/etc/kestrel/perms`, logs in
`/log`, the home folder `/user`. The PO asked for a proper file structure
for the OS.

## Decision
One tree, readable names, the system separated from the user:

    /system/                    the operating system (programs can never write here)
        kestrel                 the trusted runtime, started by the kernel as PID 1
        programs/NAME.kxe       programs that come with Kestrel (shell, notes, cat, ...)
        config/permissions/NAME saved permissions per program (ADR-0006)
        logs/                   kestrel.log, kestrel.old.log, panic-*.txt
    /programs/NAME/             programs the user installs (installer, later)
    /users/NAME/                a user's own files (the home folder)
        appdata/PROGRAM/        each program's private data folder ("fs" grants)
    /dev /proc /sys /run /tmp   kernel interfaces (Linux), not for users

- **Hosted development mode** (`make run` on Linux) uses the same tree below
  `$KESTREL_ROOT` (default `~/.kestrel/root`), so a hosted Kestrel never sees
  the developer's own files by default either.
- The user name is `user` until login exists (KST-72); `$KESTREL_USER`
  overrides it.
- Write grants that contain `/system` or `/programs` are refused (ADR-0006,
  KST-123).
- All paths come from one module (`runtime/core/paths.c`); nothing else
  hard-codes them.
- Older disks are migrated at boot (`/user` -> `/users/user`, `/log` ->
  `/system/logs`, `/etc/kestrel/perms` -> `/system/config/permissions`).

## Consequences
- The Linux FHS (`/usr`, `/etc`, `/var`) is not used: Kestrel has no Linux
  userland. Only the kernel interfaces keep their Linux names.
- Programs shipped with the OS are put into `/system/programs` when the disk
  image is built (and, hosted, at start-up); they are read-only for everyone
  except the image builder / installer.
