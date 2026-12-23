#!/usr/bin/env python3
"""Feedback reports from Kestrel to the board (KST-52, docs/feedback.md).

Kestrel's Feedback program (Ctrl+Alt+F) saves each report as a folder
KR-YYYYMMDD-HHMMSS-XXXX/ in the user's outbox, ~/appdata/feedback/outbox/,
inside a Kestrel root: ~/.kestrel/root when Kestrel runs in a window here, or
the Kestrel partition of the USB stick when it is plugged in (mounted under
/media/$USER/ or /run/media/$USER/). This tool brings them here:

  triage.py collect [ROOT ...]   copy new reports from the roots (default: the
                                 hosted root and every mounted Kestrel stick)
                                 into feedback/inbox/; the stick is only read
  triage.py [list]               the reports in feedback/inbox/, oldest first
  triage.py show ID              one report whole, with its files
  triage.py done ID KST-n        triaged: record the board item in the
                                 report and move it to feedback/triaged/
  triage.py fixed ID             its board item is done: status "fixed"
  triage.py back [ROOT ...]      tell Kestrel what became of its reports: a
                                 writable root's outbox reports get the
                                 status and item of their triaged copy

ID may be the folder name or a unique part of it. feedback/ is not committed
(screenshots and logs can be private); the board item says what matters.
"""
import getpass
import glob
import json
import os
import shutil
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
INBOX = os.path.join(REPO, 'feedback', 'inbox')
TRIAGED = os.path.join(REPO, 'feedback', 'triaged')


def default_roots():
    roots = [os.path.expanduser('~/.kestrel/root')]
    user = getpass.getuser()
    for base in ('/media/' + user, '/run/media/' + user, '/mnt'):
        for d in sorted(glob.glob(os.path.join(base, '*'))):
            if os.path.exists(os.path.join(d, 'system', 'kestrel')) or os.path.isdir(os.path.join(d, 'users')):
                roots.append(d)
    return [r for r in roots if os.path.isdir(r)]


def outboxes(root):
    return sorted(glob.glob(os.path.join(root, 'users', '*', 'appdata', 'feedback', 'outbox')))


def read_report(folder):
    try:
        with open(os.path.join(folder, 'report.json'), encoding='utf-8') as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def known():
    have = set()
    for d in (INBOX, TRIAGED):
        if os.path.isdir(d):
            have.update(os.listdir(d))
    return have


def collect(roots):
    roots = roots or default_roots()
    if not roots:
        print('no Kestrel root found (hosted: ~/.kestrel/root; the stick: plug it in)')
        return 1
    os.makedirs(INBOX, exist_ok=True)
    have, n = known(), 0
    for root in roots:
        for box in outboxes(root):
            user = box.split(os.sep)[-4]
            for folder in sorted(glob.glob(os.path.join(box, 'KR-*'))):
                name = os.path.basename(folder)
                if name in have or not os.path.isfile(os.path.join(folder, 'report.json')):
                    continue
                try:
                    shutil.copytree(folder, os.path.join(INBOX, name))
                except OSError as e:
                    print(f'{name}: cannot copy ({e.strerror}); try: sudo {sys.argv[0]} collect {root}')
                    continue
                rep = read_report(os.path.join(INBOX, name)) or {}
                rep.setdefault('from', f'{root} ({user})')
                with open(os.path.join(INBOX, name, 'report.json'), 'w', encoding='utf-8') as f:
                    json.dump(rep, f, indent=2, ensure_ascii=False)
                    f.write('\n')
                have.add(name)
                n += 1
                print(f'+ {name}  {rep.get("category", "?")}: {first_line(rep.get("text", ""))}')
    print(f'{n} new report(s) in feedback/inbox/ (from {", ".join(roots)})')
    return 0


def first_line(text, n=70):
    line = (text or '').strip().split('\n')[0]
    return line if len(line) <= n else line[:n - 3] + '...'


def reports(where):
    if not os.path.isdir(where):
        return []
    out = []
    for name in sorted(os.listdir(where)):
        rep = read_report(os.path.join(where, name))
        if rep is not None:
            out.append((name, rep))
    return out


def list_inbox():
    rs = reports(INBOX)
    if not rs:
        print('feedback/inbox/ is empty (triage.py collect brings new reports)')
        return 0
    for name, rep in rs:
        files = [f for f in sorted(os.listdir(os.path.join(INBOX, name))) if f != 'report.json']
        print(f'{name}  {rep.get("category", "?"):7} {rep.get("severity", "?"):11} '
              f'[{rep.get("app") or "-"}]  {first_line(rep.get("text", ""))}  ({", ".join(files)})')
    print(f'{len(rs)} report(s) to triage')
    return 0


def find(ident):
    hits = [(w, n) for w in (INBOX, TRIAGED) if os.path.isdir(w) for n in os.listdir(w) if ident in n]
    exact = [h for h in hits if h[1] == ident]
    if exact:
        return exact[0]
    if len(hits) != 1:
        print(f'{ident}: {"no report" if not hits else "more than one report"} matches')
        sys.exit(1)
    return hits[0]


def show(ident):
    where, name = find(ident)
    folder = os.path.join(where, name)
    print(f'{folder}\n')
    print(json.dumps(read_report(folder), indent=2, ensure_ascii=False))
    for f in sorted(os.listdir(folder)):
        if f != 'report.json':
            print(f'  {f}  {os.path.getsize(os.path.join(folder, f))} bytes')
    log = os.path.join(folder, 'logs.txt')
    if os.path.exists(log):
        with open(log, encoding='utf-8', errors='replace') as f:
            tail = f.read().splitlines()[-15:]
        print('\nlast log lines:\n  ' + '\n  '.join(tail))
    return 0


def done(ident, item):
    where, name = find(ident)
    if where == TRIAGED:
        print(f'{name} is already triaged')
        return 1
    folder = os.path.join(INBOX, name)
    rep = read_report(folder) or {}
    rep['status'], rep['item'] = 'triaged', item
    with open(os.path.join(folder, 'report.json'), 'w', encoding='utf-8') as f:
        json.dump(rep, f, indent=2, ensure_ascii=False)
        f.write('\n')
    os.makedirs(TRIAGED, exist_ok=True)
    shutil.move(folder, os.path.join(TRIAGED, name))
    print(f'{name} -> feedback/triaged/ ({item})')
    return 0


def fixed(ident):
    where, name = find(ident)
    if where != TRIAGED:
        print(f'{name} is not triaged yet (triage.py done {name} KST-n)')
        return 1
    folder = os.path.join(TRIAGED, name)
    rep = read_report(folder) or {}
    rep['status'] = 'fixed'
    with open(os.path.join(folder, 'report.json'), 'w', encoding='utf-8') as f:
        json.dump(rep, f, indent=2, ensure_ascii=False)
        f.write('\n')
    print(f'{name}: fixed ({rep.get("item", "-")}); triage.py back tells Kestrel')
    return 0


def back(roots):
    triaged = dict(reports(TRIAGED))
    n = 0
    for root in roots or default_roots():
        for box in outboxes(root):
            for folder in sorted(glob.glob(os.path.join(box, 'KR-*'))):
                t = triaged.get(os.path.basename(folder))
                rep = read_report(folder)
                if not t or rep is None or (rep.get('status'), rep.get('item')) == (t.get('status'), t.get('item')):
                    continue
                rep['status'], rep['item'] = t.get('status'), t.get('item')
                try:
                    with open(os.path.join(folder, 'report.json'), 'w', encoding='utf-8') as f:
                        json.dump(rep, f, indent=2, ensure_ascii=False)
                        f.write('\n')
                    n += 1
                except OSError as e:
                    print(f'{folder}: {e.strerror}')
    print(f'{n} report(s) in Kestrel now say what became of them')
    return 0


def main(argv):
    cmd = argv[1] if len(argv) > 1 else 'list'
    if cmd == 'collect':
        return collect(argv[2:])
    if cmd == 'list':
        return list_inbox()
    if cmd == 'show' and len(argv) == 3:
        return show(argv[2])
    if cmd == 'done' and len(argv) == 4:
        return done(argv[2], argv[3])
    if cmd == 'fixed' and len(argv) == 3:
        return fixed(argv[2])
    if cmd == 'back':
        return back(argv[2:])
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
