# Feedback, crash reporting and continuous improvement

Kestrel is meant to be used daily on the owner's laptop while it is still being
built. Missing features and bugs are expected; this document defines how they
travel from "I noticed something" to a board item to a fix, with as little
effort for the user as possible.

## 1. Ways a report is created

| Source | Trigger | What is captured automatically |
|---|---|---|
| **Feedback dialog** | Hotkey `Strg+Alt+F` from anywhere, Start → "Feedback senden", or "Feedback…" in every window's system menu | Screenshot (with crop/blur tool before saving), active app + window title, last 2 minutes of logs, system info, the user's text |
| **Crash reporter** (Dr. Watson style) | An app domain faults (guard page, trap, verifier-rejected code, watchdog) | Domain name/version, fault type and address, mapped to function names, task backtraces, last logs, capabilities granted |
| **Panic recovery** | The runtime itself panics | Panic message + backtrace are written to persistent storage before abort; on next start a dialog says "Kestrel was restarted after a serious error" and offers to file the report |
| **Gap telemetry** (local only) | An app calls an unimplemented runtime API or POSIX function, uses unknown markup tags/attributes, a key has no mapping, a file type has no handler | Counted per gap with first/last time and app name. Shown in the "Gaps" tab of the feedback app; included in the next report |

The feedback dialog has three clearly labelled categories:
**Fehler (bug)**, **Fehlt mir (missing feature)**, **Idee (idea)**, plus an
optional severity slider ("stört etwas" … "kann nicht arbeiten").

## 2. The report bundle

Each report is one folder `KR-YYYYMMDD-HHMMSS-<short>/` containing:

```
report.json      category, severity, user text, app, kestrel build id, git commit, timestamps
screenshot.png   optional, user-edited
logs.txt         ring-buffer excerpt (runtime + app)
crash.json       only for crashes: fault, backtraces, domain info
gaps.json        unimplemented-API / unknown-tag counters since last report
system.json      CPU, RAM, GPU/DRM driver, screen size, keyboard layout, locale
```

Privacy: nothing leaves the machine automatically. The user sees the full
bundle in the dialog before it is saved to the outbox and can remove any part.

## 3. Transport: from the laptop to the development backlog

Reports go into an **outbox** folder: `~/appdata/feedback/outbox/` (the Feedback program, `programs/feedback`, KST-49).

- **Hosted mode** (Kestrel runs in a window on normal Linux): the outbox is
  the project's `feedback/inbox/` directory directly.
- **Installed mode** (Kestrel boots on the laptop): the outbox syncs to the
  development repository by `kestrel-feedback sync`, which commits the bundles
  to a `feedback` branch (git over SSH/HTTPS, or copies to a USB stick/shared
  partition when offline). Sync runs automatically when network is available,
  if the user enabled it.

### How it works now (KST-49, KST-52)

- In Kestrel: Ctrl+Alt+F (or Start > Programs > Send Feedback) saves the
  bundle to `~/appdata/feedback/outbox/`; File > My Reports lists the saved
  reports and what became of them (not read yet / on the board: KST-n /
  fixed: KST-n).
- Here: `make feedback` (= `tools/feedback/triage.py collect` + `list`)
  copies new bundles from `~/.kestrel/root` (Kestrel in a window) and from a
  plugged-in Kestrel stick (its partition under `/media/$USER/`; only read)
  into `feedback/inbox/`. `triage.py show ID`, `triage.py done ID KST-n`
  (moves it to `feedback/triaged/`), `triage.py fixed ID`, and
  `triage.py back` writes the status into the reports in Kestrel (a writable
  root; the stick needs `sudo`). `feedback/` is not committed: screenshots
  and logs can be private.

## 4. Triage: from report to board item

At the start of every development session (and at least once per sprint):

1. `python3 tools/feedback/triage.py` lists new bundles in `feedback/inbox/`.
2. The lead (Claude) reads each report, reproduces it where possible (the
   screenshot, logs and build id make that feasible), and
   - creates or updates a board item `KST-n` with label `feedback`, linking the
     report id; duplicates are merged and get a "+1";
   - crashes get type `bug` and go to the top of the next sprint by default;
   - missing features are estimated and prioritised with the product owner.
3. The bundle moves to `feedback/triaged/` with the item id recorded in its
   `report.json`, so the user can see what became of every report.
4. When the item is done, the "Feedback" app shows the report as **fixed in
   build X** after the next update.

## 5. Process rules

- **Bugs before features**: open crash bugs are pulled into the current sprint
  if they block daily use (severity "kann nicht arbeiten").
- **Every fixed bug gets a regression test** (Definition of Done).
- **Sprint review** includes a short "feedback report": received, fixed,
  open, top gaps by count.
- **Dogfooding milestone**: from the first installable image on, the owner uses
  Kestrel for real work and the gap telemetry drives the backlog order.

## 6. Building blocks this needs

- Log ring buffer in the runtime core (kept in memory, flushed on panic).
- Screenshot API in the compositor (already planned for testing).
- Crash handler that maps a faulting PC to domain + function (loader symbol table).
- Persistent panic area (a file written with `O_SYNC` from the panic path).
- The feedback app itself (Kestrel UI markup + C), and `tools/feedback/triage.py`.
